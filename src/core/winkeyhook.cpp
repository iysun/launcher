#include "winkeyhook.h"
#include <QtGlobal>

#ifdef Q_OS_WIN

#include <QApplication>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QProcess>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>
#include <qt_windows.h>
#include <dwmapi.h>
#include <uiautomation.h>
#include <propsys.h>
#include <propkey.h>
#include <shobjidl.h>
#include <shlobj.h>

namespace {

enum class Action {
    None, Terminal, Close, Maximize,
    FocusLeft, FocusRight,
    MoveLeft, MoveRight,
    WorkspaceNext, WorkspacePrev,
    WorkspaceMoveNext, WorkspaceMovePrev,
    ToggleLauncher,
    Lock
};

constexpr DWORD kMenuMaskVk = 0xE8;  // 未分配虚拟键：骗过系统，避免松开 Win 时弹出开始菜单
constexpr DWORD kDwmwaCloaked = 14;  // DWMWA_CLOAKED

struct State {
    bool lwinDown = false;
    bool rwinDown = false;
    QSet<DWORD> swallowed;  // 已吞掉 keydown 的目标键，keyup 也要吞
};

HHOOK g_hook = nullptr;
State *g_state = nullptr;
bool g_comInitialized = false;
IUIAutomation *g_uia = nullptr;
std::function<void()> g_toggleLauncher;
std::function<void(bool, bool)> g_workspaceAction;
std::function<void()> g_windowListAction;
bool g_passThroughWinSpace = false;

void setLockPolicyDisabled(bool disabled) {
    QSettings reg(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System"),
                  QSettings::NativeFormat);
    reg.setValue(QStringLiteral("DisableLockWorkstation"), disabled ? 1 : 0);
    reg.sync();
}

bool isDown(int vk) {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

bool anyDown(std::initializer_list<int> vks) {
    for (int vk : vks)
        if (isDown(vk)) return true;
    return false;
}

bool isDesktopLike(HWND hwnd) {
    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, 64);
    return wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 ||
           wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

bool isCloaked(HWND hwnd) {
    DWORD cloaked = 0;
    return SUCCEEDED(DwmGetWindowAttribute(hwnd, kDwmwaCloaked, &cloaked, sizeof(cloaked))) &&
           cloaked != 0;
}

void injectMenuMaskKey() {
    INPUT inputs[2] = {};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = static_cast<WORD>(kMenuMaskVk);
    inputs[1] = inputs[0];
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

void openTerminal() {
    const QString own = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("lterm.exe"));
    if (QFileInfo::exists(own)) {
        QProcess::startDetached(own, {});
        return;
    }
    const QString lterm = QStandardPaths::findExecutable(QStringLiteral("lterm.exe"));
    if (!lterm.isEmpty()) {
        QProcess::startDetached(lterm, {});
        return;
    }
    const QString exe = QStandardPaths::findExecutable(QStringLiteral("wezterm-gui.exe"));
    if (!exe.isEmpty()) {
        QProcess::startDetached(exe, {});
        return;
    }
    const QString wez = QStandardPaths::findExecutable(QStringLiteral("wezterm.exe"));
    if (!wez.isEmpty()) {
        QProcess::startDetached(wez, {QStringLiteral("start")});
        return;
    }
    const QString wt = QStandardPaths::findExecutable(QStringLiteral("wt.exe"));
    if (!wt.isEmpty()) {
        QProcess::startDetached(wt, {});
        return;
    }
    const QString pwsh = QStandardPaths::findExecutable(QStringLiteral("pwsh.exe"));
    QProcess::startDetached(pwsh.isEmpty() ? QStringLiteral("powershell.exe") : pwsh,
                            {QStringLiteral("-NoLogo")});
}

void closeForeground() {
    HWND hwnd = GetForegroundWindow();
    if (!hwnd || isDesktopLike(hwnd)) return;
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
}

void toggleMaximizeForeground() {
    HWND hwnd = GetForegroundWindow();
    if (!hwnd || isDesktopLike(hwnd)) return;
    ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
}

// ── 任务栏顺序（UI Automation） ─────────────────────────────

struct TaskbarButton {
    std::wstring appId;
    HWND window = nullptr;   // "Window: 0x..."（Never combine 模式）直接对应窗口
    RECT rect{};
    long x = 0;
    IUIAutomationElement *element = nullptr;
};

void releaseTaskbarButtons(std::vector<TaskbarButton> &buttons) {
    for (auto &b : buttons) {
        if (b.element) b.element->Release();
    }
    buttons.clear();
}

std::wstring taskbarAppIdForWindow(HWND hwnd, const std::vector<TaskbarButton> &buttons);

int findTaskbarButtonIndex(HWND hwnd, const std::vector<TaskbarButton> &buttons) {
    for (int i = 0; i < static_cast<int>(buttons.size()); ++i) {
        if (buttons[i].window == hwnd) return i;
    }
    const std::wstring app = taskbarAppIdForWindow(hwnd, buttons);
    if (!app.empty()) {
        for (int i = 0; i < static_cast<int>(buttons.size()); ++i) {
            if (!buttons[i].appId.empty() &&
                _wcsicmp(buttons[i].appId.c_str(), app.c_str()) == 0)
                return i;
        }
    }
    return -1;
}

HWND taskbarWindowForMonitor(HMONITOR monitor) {
    struct FindCtx {
        HMONITOR monitor;
        HWND match = nullptr;
        HWND primary = nullptr;
    } ctx{monitor};
    EnumWindows([](HWND hwnd, LPARAM lparam) -> BOOL {
        auto *c = reinterpret_cast<FindCtx *>(lparam);
        wchar_t cls[64] = {};
        GetClassNameW(hwnd, cls, 64);
        const bool primary = wcscmp(cls, L"Shell_TrayWnd") == 0;
        const bool secondary = wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
        if (!primary && !secondary) return TRUE;
        if (primary) c->primary = hwnd;
        if (MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) == c->monitor) {
            c->match = hwnd;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.match ? ctx.match : ctx.primary;
}

std::vector<TaskbarButton> queryTaskbarButtons(HMONITOR monitor) {
    std::vector<TaskbarButton> buttons;
    if (!g_uia) return buttons;
    HWND trayHwnd = taskbarWindowForMonitor(monitor);
    if (!trayHwnd) return buttons;

    IUIAutomationElement *tray = nullptr;
    if (FAILED(g_uia->ElementFromHandle(trayHwnd, &tray)) || !tray) return buttons;

    VARIANT v;
    VariantInit(&v);
    v.vt = VT_I4;
    v.lVal = UIA_ButtonControlTypeId;
    IUIAutomationCondition *cond = nullptr;
    if (SUCCEEDED(g_uia->CreatePropertyCondition(UIA_ControlTypePropertyId, v, &cond))) {
        IUIAutomationElementArray *arr = nullptr;
        if (SUCCEEDED(tray->FindAll(TreeScope_Descendants, cond, &arr)) && arr) {
            int len = 0;
            arr->get_Length(&len);
            for (int i = 0; i < len; ++i) {
                IUIAutomationElement *el = nullptr;
                if (FAILED(arr->GetElement(i, &el)) || !el) continue;
                BSTR aid = nullptr;
                el->get_CurrentAutomationId(&aid);
                bool keep = false;
                TaskbarButton btn;
                if (aid) {
                    std::wstring s(aid, SysStringLen(aid));
                    SysFreeString(aid);
                    RECT r{};
                    el->get_CurrentBoundingRectangle(&r);
                    if (r.right > r.left) {
                        if (s.rfind(L"Window: 0x", 0) == 0) {
                            btn.window = reinterpret_cast<HWND>(static_cast<uintptr_t>(
                                wcstoull(s.c_str() + 10, nullptr, 16)));
                            btn.rect = r;
                            btn.x = r.left;
                            btn.element = el;
                            keep = btn.window != nullptr;
                        } else if (s.rfind(L"Appid: ", 0) == 0) {
                            btn.appId = s.substr(7);
                            btn.rect = r;
                            btn.x = r.left;
                            btn.element = el;
                            keep = true;
                        }
                    }
                }
                if (keep) buttons.push_back(btn);
                else el->Release();
            }
            arr->Release();
        }
        if (cond) cond->Release();
    }
    tray->Release();

    std::sort(buttons.begin(), buttons.end(),
              [](const TaskbarButton &a, const TaskbarButton &b) { return a.x < b.x; });
    return buttons;
}

std::wstring toLower(std::wstring s) {
    for (auto &c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

std::wstring windowPropAppId(HWND hwnd) {
    IPropertyStore *store = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&store))) && store) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &pv)) &&
            pv.vt == VT_LPWSTR && pv.pwszVal)
            out = pv.pwszVal;
        PropVariantClear(&pv);
        store->Release();
    }
    return out;
}

std::wstring windowExePath(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    std::wstring out;
    if (h) {
        wchar_t buf[1024];
        DWORD n = 1024;
        if (QueryFullProcessImageNameW(h, 0, buf, &n)) out = buf;
        CloseHandle(h);
    }
    return out;
}

std::wstring taskbarAppIdForWindow(HWND hwnd, const std::vector<TaskbarButton> &buttons) {
    if (!hwnd || buttons.empty()) return L"";
    auto findExact = [&](const std::wstring &want) -> std::wstring {
        for (const auto &b : buttons) {
            if (_wcsicmp(b.appId.c_str(), want.c_str()) == 0) return b.appId;
        }
        return L"";
    };

    std::wstring prop = windowPropAppId(hwnd);
    if (!prop.empty()) {
        std::wstring hit = findExact(prop);
        if (!hit.empty()) return hit;
    }

    std::wstring exe = windowExePath(hwnd);
    if (!exe.empty()) {
        std::wstring hit = findExact(exe);
        if (!hit.empty()) return hit;

        // 未在窗口上写 AUMID 的 Win32 应用（如 WezTerm / Emacs）任务栏会用
        // 进程的显式 AUMID 或 exe 名做 Appid，用 exe 名的词元模糊匹配
        size_t slash = exe.find_last_of(L"\\/");
        std::wstring base = slash == std::wstring::npos ? exe : exe.substr(slash + 1);
        size_t dot = base.find_last_of(L'.');
        if (dot != std::wstring::npos) base = base.substr(0, dot);
        const std::wstring lowBase = toLower(base);
        std::vector<std::wstring> tokens;
        std::wstring cur;
        for (wchar_t c : lowBase) {
            if ((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9')) {
                cur.push_back(c);
            } else {
                if (cur.size() >= 3) tokens.push_back(cur);
                cur.clear();
            }
        }
        if (cur.size() >= 3) tokens.push_back(cur);
        for (const auto &t : tokens) {
            for (const auto &b : buttons) {
                if (toLower(b.appId).find(t) != std::wstring::npos)
                    return b.appId;
            }
        }
    }
    return L"";
}

// ── 窗口收集与顺序 ───────────────────────────────────────────

struct WindowEntry {
    HWND hwnd;
};

bool isNormalWindow(HWND hwnd, DWORD selfPid, HMONITOR monitor) {
    if (!IsWindowVisible(hwnd)) return false;
    if (GetWindowTextLengthW(hwnd) == 0) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == selfPid) return false;
    if (GetWindow(hwnd, GW_OWNER)) return false;
    if (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return false;
    if (isCloaked(hwnd)) return false;
    if (MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) != monitor) return false;
    return true;
}

struct CollectCtx {
    DWORD selfPid;
    HMONITOR monitor;
    std::vector<WindowEntry> *out;
};

BOOL CALLBACK collectProc(HWND hwnd, LPARAM lparam) {
    auto *ctx = reinterpret_cast<CollectCtx *>(lparam);
    if (isNormalWindow(hwnd, ctx->selfPid, ctx->monitor))
        ctx->out->push_back({hwnd});
    return TRUE;
}

std::vector<HWND> g_windowOrder;

void syncWindowOrder(const std::vector<WindowEntry> &entries,
                     const std::vector<TaskbarButton> &buttons) {
    // 删掉已消失的窗口，新窗口按 EnumWindows 顺序追加
    std::vector<HWND> order;
    for (HWND h : g_windowOrder) {
        if (!IsWindow(h)) continue;
        for (const auto &e : entries) {
            if (e.hwnd == h) { order.push_back(h); break; }
        }
    }
    for (const auto &e : entries) {
        if (std::find(order.begin(), order.end(), e.hwnd) == order.end())
            order.push_back(e.hwnd);
    }

    // 按任务栏图标从左到右排序；同一图标的多个窗口保持原有相对顺序
    if (!buttons.empty()) {
        struct Ranked {
            long rank;
            HWND hwnd;
        };
        std::vector<Ranked> ranked;
        ranked.reserve(order.size());
        for (HWND h : order) {
            long rank = LONG_MAX;
            const int idx = findTaskbarButtonIndex(h, buttons);
            if (idx >= 0) rank = buttons[idx].x;
            ranked.push_back({rank, h});
        }
        std::stable_sort(ranked.begin(), ranked.end(),
                         [](const Ranked &a, const Ranked &b) { return a.rank < b.rank; });
        order.clear();
        for (const auto &r : ranked) order.push_back(r.hwnd);
    }
    g_windowOrder.swap(order);
}

void activateWindow(HWND target) {
    if (!target || !IsWindow(target)) return;
    if (IsIconic(target)) ShowWindow(target, SW_RESTORE);

    HWND fg = GetForegroundWindow();
    const DWORD selfTid = GetCurrentThreadId();
    const DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const DWORD targetTid = GetWindowThreadProcessId(target, nullptr);
    if (fgTid && fgTid != selfTid) AttachThreadInput(selfTid, fgTid, TRUE);
    if (targetTid && targetTid != selfTid) AttachThreadInput(selfTid, targetTid, TRUE);
    SetForegroundWindow(target);
    BringWindowToTop(target);
    SetFocus(target);
    if (targetTid && targetTid != selfTid) AttachThreadInput(selfTid, targetTid, FALSE);
    if (fgTid && fgTid != selfTid) AttachThreadInput(selfTid, fgTid, FALSE);
}

void focusOrdered(HWND current, Action action) {
    const int n = static_cast<int>(g_windowOrder.size());
    if (n == 0) return;
    const bool next = (action == Action::FocusRight);
    int idx = -1;
    for (int i = 0; i < n; ++i) {
        if (g_windowOrder[i] == current) { idx = i; break; }
    }
    int targetIdx;
    if (idx < 0) {
        // 当前窗口不在候选内（例如前台是 launcher 自身）：下一个取任务栏最左，上一个取最右
        targetIdx = next ? 0 : n - 1;
    } else {
        if (n == 1) return;
        targetIdx = (idx + (next ? 1 : -1) + n) % n;
    }
    activateWindow(g_windowOrder[targetIdx]);
}

void focusDirection(Action action) {
    HWND current = GetForegroundWindow();
    if (!current) return;
    const HMONITOR monitor = MonitorFromWindow(current, MONITOR_DEFAULTTONEAREST);

    std::vector<WindowEntry> entries;
    CollectCtx ctx{GetCurrentProcessId(), monitor, &entries};
    EnumWindows(collectProc, reinterpret_cast<LPARAM>(&ctx));
    auto buttons = queryTaskbarButtons(monitor);
    syncWindowOrder(entries, buttons);
    releaseTaskbarButtons(buttons);

    focusOrdered(current, action);
}

struct MoveRepeatState {
    bool active = false;
    int gen = 0;
    Action action = Action::None;
    DWORD vk = 0;
    HWND target = nullptr;
    ULONGLONG lastTick = 0;
};
MoveRepeatState g_move;
QTimer *g_repeatTimer = nullptr;

struct FocusRepeatState {
    bool active = false;
    Action action = Action::None;
    DWORD vk = 0;
    ULONGLONG lastTick = 0;
    std::vector<HWND> order;
};
FocusRepeatState g_focus;

// 按住 Win+H/L 时只在开始时抓一次任务栏顺序，后续在本地列表里循环切前台窗口
void buildFocusOrder() {
    g_focus.order.clear();
    HWND fg = GetForegroundWindow();
    if (!fg) fg = GetDesktopWindow();
    const HMONITOR monitor = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    std::vector<WindowEntry> entries;
    CollectCtx ctx{GetCurrentProcessId(), monitor, &entries};
    EnumWindows(collectProc, reinterpret_cast<LPARAM>(&ctx));
    auto buttons = queryTaskbarButtons(monitor);
    syncWindowOrder(entries, buttons);
    releaseTaskbarButtons(buttons);
    for (HWND h : g_windowOrder) {
        if (IsWindow(h)) g_focus.order.push_back(h);
    }
}

void focusStep(Action action) {
    const int n = static_cast<int>(g_focus.order.size());
    if (n == 0) return;
    HWND current = GetForegroundWindow();
    const bool next = (action == Action::FocusRight);
    int idx = -1;
    for (int i = 0; i < n; ++i) {
        if (g_focus.order[i] == current) { idx = i; break; }
    }
    int targetIdx;
    if (idx < 0) {
        targetIdx = next ? 0 : n - 1;
    } else {
        if (n == 1) return;
        targetIdx = (idx + (next ? 1 : -1) + n) % n;
    }
    activateWindow(g_focus.order[targetIdx]);
}

void stopFocusRepeat() {
    if (!g_focus.active) return;
    g_focus.active = false;
    g_focus.vk = 0;
    g_focus.action = Action::None;
    if (!g_move.active && g_repeatTimer) g_repeatTimer->stop();
    // 弹窗只在松键后显示一次，避免每次切换都查 UI Automation 造成卡顿或打断连续操作
    QTimer::singleShot(0, qApp, [] {
        if (g_windowListAction) g_windowListAction();
    });
}

void startFocusRepeat(Action action) {
    if (g_focus.active) return;
    g_focus.active = true;
    g_focus.action = action;
    g_focus.vk = (action == Action::FocusLeft) ? 'H' : 'L';
    buildFocusOrder();
    focusStep(action);
    g_focus.lastTick = GetTickCount64();
    if (g_repeatTimer) g_repeatTimer->start();
}

void sendAltShiftArrow(Action action) {
    INPUT in[6] = {};
    auto key = [&](int i, WORD vk, DWORD flags) {
        in[i].type = INPUT_KEYBOARD;
        in[i].ki.wVk = vk;
        in[i].ki.dwFlags = flags;
    };
    const WORD arrowVk = (action == Action::MoveLeft) ? VK_LEFT : VK_RIGHT;
    key(0, VK_MENU, 0);
    key(1, VK_SHIFT, 0);
    key(2, arrowVk, 0);
    key(3, arrowVk, KEYEVENTF_KEYUP);
    key(4, VK_SHIFT, KEYEVENTF_KEYUP);
    key(5, VK_MENU, KEYEVENTF_KEYUP);
    SendInput(6, in, sizeof(INPUT));
}

// 移动当前窗口的任务栏图标一步，并立刻把前台焦点还给该窗口，保持它始终是当前窗口。
// 任务栏图标重排依赖系统原生的“任务栏按钮聚焦 + Alt+Shift+←/→”，只能短暂聚焦任务栏按钮。
bool moveTaskbarIconStep(HWND target, Action action) {
    if (!target || !IsWindow(target)) return false;
    const HMONITOR monitor = MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST);
    auto buttons = queryTaskbarButtons(monitor);
    if (buttons.empty()) return false;
    const int idx = findTaskbarButtonIndex(target, buttons);
    if (idx < 0 || !buttons[idx].element) {
        releaseTaskbarButtons(buttons);
        return false;
    }
    const HRESULT hr = buttons[idx].element->SetFocus();
    releaseTaskbarButtons(buttons);
    if (FAILED(hr)) return false;
    QThread::msleep(5);
    sendAltShiftArrow(action);
    QThread::msleep(5);
    if (IsWindow(target)) activateWindow(target);
    return true;
}

void stopMoveRepeat() {
    if (!g_move.active) return;
    g_move.active = false;
    g_move.vk = 0;
    if (!g_focus.active && g_repeatTimer) g_repeatTimer->stop();
    const int gen = g_move.gen;
    // 等最后一次任务栏图标移动落定，再还焦点并弹出窗口列表
    QTimer::singleShot(160, qApp, [gen] {
        if (gen != g_move.gen) return;
        HWND t = g_move.target;
        g_move.target = nullptr;
        g_move.action = Action::None;
        if (t && IsWindow(t)) activateWindow(t);
        if (g_windowListAction) g_windowListAction();
    });
}

void startMoveRepeat(Action action) {
    if (g_move.active) return;
    HWND current = GetForegroundWindow();
    if (!current) return;
    DWORD curPid = 0;
    GetWindowThreadProcessId(current, &curPid);
    if (curPid == GetCurrentProcessId() || isDesktopLike(current)) return;

    auto buttons = queryTaskbarButtons(MonitorFromWindow(current, MONITOR_DEFAULTTONEAREST));
    if (buttons.empty()) return;
    const int idx = findTaskbarButtonIndex(current, buttons);
    releaseTaskbarButtons(buttons);
    if (idx < 0) return;

    g_move.active = true;
    g_move.action = action;
    g_move.vk = (action == Action::MoveLeft) ? 'H' : 'L';
    g_move.target = current;
    ++g_move.gen;

    if (!moveTaskbarIconStep(current, action)) {
        g_move.active = false;
        g_move.target = nullptr;
        g_move.action = Action::None;
        return;
    }
    g_move.lastTick = GetTickCount64();
    if (g_repeatTimer) g_repeatTimer->start();
}

// 不依赖系统按键重复：轮询期间按键仍按住就按节流继续推进，按键重复关闭或延迟较长也能连续操作。
// 注意不能用 GetAsyncKeyState 查被钩子吞掉的目标键（吞掉的键不会更新异步状态），以钩子 keyup 停，Win 释放兜底。
void repeatTick() {
    const ULONGLONG now = GetTickCount64();
    const bool winDown = g_state && (g_state->lwinDown || g_state->rwinDown ||
                                     isDown(VK_LWIN) || isDown(VK_RWIN));
    if (!winDown) {
        if (g_focus.active) stopFocusRepeat();
        if (g_move.active) stopMoveRepeat();
    }
    if (g_focus.active) {
        if (now - g_focus.lastTick >= 140) {
            g_focus.lastTick = now;
            focusStep(g_focus.action);
        }
    }
    if (g_move.active) {
        if (now - g_move.lastTick >= 140) {
            g_move.lastTick = now;
            if (!moveTaskbarIconStep(g_move.target, g_move.action))
                stopMoveRepeat();
        }
    }
    if (!g_focus.active && !g_move.active && g_repeatTimer)
        g_repeatTimer->stop();
}

void lockWorkstation() {
    // 禁用 Win+L 的策略同时会让 LockWorkStation() 失效：临时放开再锁，锁完恢复
    setLockPolicyDisabled(false);
    LockWorkStation();
    setLockPolicyDisabled(true);
}

void performAction(Action action) {
    switch (action) {
    case Action::Terminal:    openTerminal(); break;
    case Action::Close:       closeForeground(); break;
    case Action::Maximize:    toggleMaximizeForeground(); break;
    default: break;
    }
}

LRESULT CALLBACK keyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && g_state) {
        const auto *kb = reinterpret_cast<const KBDLLHOOKSTRUCT *>(lParam);
        const DWORD vk = kb->vkCode;
        const bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
        const bool up = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);

        if (vk == VK_LWIN) {
            if (down) g_state->lwinDown = true;
            else if (up) g_state->lwinDown = false;
            return CallNextHookEx(g_hook, nCode, wParam, lParam);
        }
        if (vk == VK_RWIN) {
            if (down) g_state->rwinDown = true;
            else if (up) g_state->rwinDown = false;
            return CallNextHookEx(g_hook, nCode, wParam, lParam);
        }

        if (up) {
            if (g_state->swallowed.remove(vk)) {
                if (g_move.active && vk == g_move.vk)
                    stopMoveRepeat();
                if (g_focus.active && vk == g_focus.vk)
                    stopFocusRepeat();
                return 1;
            }
            return CallNextHookEx(g_hook, nCode, wParam, lParam);
        }
        if (!down)
            return CallNextHookEx(g_hook, nCode, wParam, lParam);

        const bool winDown = g_state->lwinDown || g_state->rwinDown ||
                             isDown(VK_LWIN) || isDown(VK_RWIN);
        if (!winDown)
            return CallNextHookEx(g_hook, nCode, wParam, lParam);
        if (g_state->swallowed.contains(vk)) {
            // 按住不放的系统重复 keydown：直接在钩子里推进下一步，不依赖 Qt 定时器
            // （物理键盘连续重复事件会把 Qt 事件循环的定时器饿死，导致只能移一格）
            const ULONGLONG now = GetTickCount64();
            if (g_focus.active && vk == g_focus.vk) {
                if (now - g_focus.lastTick >= 140) {
                    g_focus.lastTick = now;
                    focusStep(g_focus.action);
                }
            } else if (g_move.active && vk == g_move.vk) {
                if (now - g_move.lastTick >= 140) {
                    g_move.lastTick = now;
                    if (!moveTaskbarIconStep(g_move.target, g_move.action))
                        stopMoveRepeat();
                }
            }
            return 1;
        }

        const bool ctrl = anyDown({VK_CONTROL, VK_LCONTROL, VK_RCONTROL});
        const bool shift = anyDown({VK_SHIFT, VK_LSHIFT, VK_RSHIFT});
        const bool alt = anyDown({VK_MENU, VK_LMENU, VK_RMENU});

        Action action = Action::None;
        if (!ctrl && !shift && !alt) {
            switch (vk) {
            case 'T': action = Action::Terminal; break;
            case 'Q': action = Action::Close; break;
            case 'F': action = Action::Maximize; break;
            case 'H': action = Action::FocusLeft; break;
            case 'L': action = Action::FocusRight; break;
            case 'J': action = Action::WorkspaceNext; break;
            case 'K': action = Action::WorkspacePrev; break;
            case VK_SPACE: action = Action::ToggleLauncher; break;
            default: break;
            }
        } else if (!ctrl && !alt && shift) {
            switch (vk) {
            case 'H': action = Action::MoveLeft; break;
            case 'J': action = Action::WorkspaceMoveNext; break;
            case 'K': action = Action::WorkspaceMovePrev; break;
            case 'L': action = Action::MoveRight; break;
            default: break;
            }
        } else if (!ctrl && !shift && alt && vk == 'L') {
            action = Action::Lock;
        }
        if (action == Action::None)
            return CallNextHookEx(g_hook, nCode, wParam, lParam);
        if (action == Action::ToggleLauncher && g_passThroughWinSpace)
            return CallNextHookEx(g_hook, nCode, wParam, lParam);

        g_state->swallowed.insert(vk);
        injectMenuMaskKey();
        if (action == Action::FocusLeft || action == Action::FocusRight) {
            startFocusRepeat(action);
        } else if (action == Action::MoveLeft || action == Action::MoveRight) {
            startMoveRepeat(action);
        } else {
            const bool toggle = (action == Action::ToggleLauncher);
            const bool lock = (action == Action::Lock);
            const bool wsNext = (action == Action::WorkspaceNext);
            const bool wsPrev = (action == Action::WorkspacePrev);
            const bool wsMoveNext = (action == Action::WorkspaceMoveNext);
            const bool wsMovePrev = (action == Action::WorkspaceMovePrev);
            QMetaObject::invokeMethod(qApp, [action, toggle, lock, wsNext, wsPrev, wsMoveNext, wsMovePrev] {
                if (toggle) { if (g_toggleLauncher) g_toggleLauncher(); }
                else if (lock) lockWorkstation();
                else if (wsNext) { if (g_workspaceAction) g_workspaceAction(true, false); }
                else if (wsPrev) { if (g_workspaceAction) g_workspaceAction(false, false); }
                else if (wsMoveNext) { if (g_workspaceAction) g_workspaceAction(true, true); }
                else if (wsMovePrev) { if (g_workspaceAction) g_workspaceAction(false, true); }
                else performAction(action);
            }, Qt::QueuedConnection);
        }
        return 1;
    }
    return CallNextHookEx(g_hook, nCode, wParam, lParam);
}

}  // namespace

WinKeyHook::WinKeyHook(std::function<void()> toggleLauncher,
                       std::function<void(bool, bool)> workspaceAction,
                       std::function<void()> windowListAction) {
    g_toggleLauncher = std::move(toggleLauncher);
    g_workspaceAction = std::move(workspaceAction);
    g_windowListAction = std::move(windowListAction);
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    g_comInitialized = SUCCEEDED(hr);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE)
        qWarning() << "WinKeyHook: CoInitializeEx failed:" << hr;
    hr = CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(&g_uia));
    if (FAILED(hr)) {
        g_uia = nullptr;
        qWarning() << "WinKeyHook: UI Automation init failed:" << hr;
    }

    // Win+L 被系统保留为锁屏键；禁用后才允许钩子把 L 用于切换/移动窗口（锁屏改绑 Win+Alt+L）
    setLockPolicyDisabled(true);
    g_state = new State;
    g_repeatTimer = new QTimer(qApp);
    g_repeatTimer->setInterval(30);
    QObject::connect(g_repeatTimer, &QTimer::timeout, qApp, [] { repeatTick(); });
    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, keyboardProc, GetModuleHandleW(nullptr), 0);
    if (!g_hook)
        qWarning() << "WinKeyHook: SetWindowsHookEx failed:" << GetLastError();
}

WinKeyHook::~WinKeyHook() {
    if (g_hook) {
        UnhookWindowsHookEx(g_hook);
        g_hook = nullptr;
    }
    delete g_state;
    g_state = nullptr;
    g_toggleLauncher = nullptr;
    g_workspaceAction = nullptr;
    g_windowListAction = nullptr;
    g_move.active = false;
    g_focus.active = false;
    if (g_repeatTimer) {
        g_repeatTimer->stop();
        g_repeatTimer = nullptr;
    }
    if (g_uia) {
        g_uia->Release();
        g_uia = nullptr;
    }
    if (g_comInitialized) {
        CoUninitialize();
        g_comInitialized = false;
    }
}

void winKeyHookSetPassThroughWinSpace(bool pass) {
    g_passThroughWinSpace = pass;
}

QVector<quintptr> winKeyHookTaskbarWindowOrder() {
    QVector<quintptr> out;
    HWND fg = GetForegroundWindow();
    if (!fg) fg = GetDesktopWindow();
    const HMONITOR monitor = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    std::vector<WindowEntry> entries;
    CollectCtx ctx{GetCurrentProcessId(), monitor, &entries};
    EnumWindows(collectProc, reinterpret_cast<LPARAM>(&ctx));
    auto buttons = queryTaskbarButtons(monitor);
    syncWindowOrder(entries, buttons);
    releaseTaskbarButtons(buttons);
    for (HWND h : g_windowOrder) out.append(reinterpret_cast<quintptr>(h));
    return out;
}

#else

WinKeyHook::WinKeyHook(std::function<void()>, std::function<void(bool, bool)>,
                       std::function<void()>) {}
WinKeyHook::~WinKeyHook() {}

void winKeyHookSetPassThroughWinSpace(bool) {}
QVector<quintptr> winKeyHookTaskbarWindowOrder() { return {}; }

#endif
