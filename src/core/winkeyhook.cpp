#include "winkeyhook.h"
#include <QtGlobal>

#ifdef Q_OS_WIN

#include <QApplication>
#include <QDebug>
#include <QMetaObject>
#include <QProcess>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>
#include <vector>
#include <qt_windows.h>
#include <dwmapi.h>

namespace {

enum class Action {
    None, Terminal, Close, Maximize,
    FocusLeft, FocusDown, FocusUp, FocusRight, Lock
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

struct WindowEntry {
    HWND hwnd;
    RECT rect;
};

bool isNormalWindow(HWND hwnd, DWORD selfPid, HMONITOR monitor) {
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return false;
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
    if (!isNormalWindow(hwnd, ctx->selfPid, ctx->monitor)) return TRUE;
    RECT r;
    if (!GetWindowRect(hwnd, &r)) return TRUE;
    ctx->out->push_back({hwnd, r});
    return TRUE;
}

std::vector<HWND> g_windowOrder;

void syncWindowOrder(const std::vector<WindowEntry> &entries) {
    // 保留旧顺序，删掉已消失的窗口，新窗口按 EnumWindows 顺序追加。
    // 聚焦不能改变顺序，否则全屏下反复按会只在两个窗口间来回跳。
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
    g_windowOrder.swap(order);
}

bool isFullscreenLike(HWND hwnd, const RECT &r, HMONITOR monitor) {
    if (IsZoomed(hwnd)) return true;
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monitor, &mi)) return false;
    const double w = r.right - r.left;
    const double h = r.bottom - r.top;
    const double mw = mi.rcMonitor.right - mi.rcMonitor.left;
    const double mh = mi.rcMonitor.bottom - mi.rcMonitor.top;
    return mw > 0 && mh > 0 && w * h >= mw * mh * 0.9;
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
    const bool next = (action == Action::FocusRight || action == Action::FocusDown);
    int idx = -1;
    for (int i = 0; i < n; ++i) {
        if (g_windowOrder[i] == current) { idx = i; break; }
    }
    int targetIdx;
    if (idx < 0) {
        // 当前窗口不在候选内（例如前台是 launcher 自身）：下一个取栈顶，上一个取栈底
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
    RECT curRect;
    if (!GetWindowRect(current, &curRect)) return;

    const HMONITOR monitor = MonitorFromWindow(current, MONITOR_DEFAULTTONEAREST);
    std::vector<WindowEntry> entries;
    CollectCtx ctx{GetCurrentProcessId(), monitor, &entries};
    EnumWindows(collectProc, reinterpret_cast<LPARAM>(&ctx));
    syncWindowOrder(entries);

    // 全屏/最大化窗口没有可用的方位关系：按稳定顺序循环
    if (isFullscreenLike(current, curRect, monitor)) {
        focusOrdered(current, action);
        return;
    }

    const double curCx = (curRect.left + curRect.right) / 2.0;
    const double curCy = (curRect.top + curRect.bottom) / 2.0;
    double bestScore = 1e18;
    HWND best = nullptr;
    for (const auto &e : entries) {
        if (e.hwnd == current) continue;
        const RECT &r = e.rect;
        // 整屏覆盖当前窗口的后台窗口不算“在某个方向”
        if (r.left <= curRect.left && r.right >= curRect.right &&
            r.top <= curRect.top && r.bottom >= curRect.bottom)
            continue;
        const double dx = (r.left + r.right) / 2.0 - curCx;
        const double dy = (r.top + r.bottom) / 2.0 - curCy;
        double primary = 0, orth = 0;
        switch (action) {
        case Action::FocusLeft:  primary = -dx; orth = std::abs(dy); break;
        case Action::FocusRight: primary =  dx; orth = std::abs(dy); break;
        case Action::FocusUp:    primary = -dy; orth = std::abs(dx); break;
        case Action::FocusDown:  primary =  dy; orth = std::abs(dx); break;
        default: return;
        }
        if (primary <= 1.0) continue;
        const double score = primary + orth * 2.0;
        if (score < bestScore) {
            bestScore = score;
            best = e.hwnd;
        }
    }
    if (best) activateWindow(best);
    else focusOrdered(current, action);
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
    case Action::FocusLeft:
    case Action::FocusDown:
    case Action::FocusUp:
    case Action::FocusRight:  focusDirection(action); break;
    case Action::Lock:        lockWorkstation(); break;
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
            if (g_state->swallowed.remove(vk))
                return 1;
            return CallNextHookEx(g_hook, nCode, wParam, lParam);
        }
        if (!down)
            return CallNextHookEx(g_hook, nCode, wParam, lParam);

        const bool winDown = g_state->lwinDown || g_state->rwinDown ||
                             isDown(VK_LWIN) || isDown(VK_RWIN);
        if (!winDown)
            return CallNextHookEx(g_hook, nCode, wParam, lParam);
        if (g_state->swallowed.contains(vk))
            return 1;  // 按住不放产生的重复 keydown：吞掉，不重复执行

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
            case 'J': action = Action::FocusDown; break;
            case 'K': action = Action::FocusUp; break;
            case 'L': action = Action::FocusRight; break;
            default: break;
            }
        } else if (!ctrl && !shift && alt && vk == 'L') {
            action = Action::Lock;
        }
        if (action == Action::None)
            return CallNextHookEx(g_hook, nCode, wParam, lParam);

        g_state->swallowed.insert(vk);
        injectMenuMaskKey();
        QMetaObject::invokeMethod(qApp, [action] { performAction(action); }, Qt::QueuedConnection);
        return 1;
    }
    return CallNextHookEx(g_hook, nCode, wParam, lParam);
}

}  // namespace

WinKeyHook::WinKeyHook() {
    // Win+L 被系统保留为锁屏键；禁用后才允许钩子把 L 用于聚焦右列（锁屏改绑 Win+Alt+L）
    setLockPolicyDisabled(true);
    g_state = new State;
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
}

#else

WinKeyHook::WinKeyHook() {}
WinKeyHook::~WinKeyHook() {}

#endif
