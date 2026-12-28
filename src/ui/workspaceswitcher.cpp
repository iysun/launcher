#include "workspaceswitcher.h"
#include "core/winkeyhook.h"
#include <QApplication>
#include <QCursor>
#include <QDebug>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPainter>
#include <QScreen>
#include <QTimer>
#include <QtGlobal>
#include <cstring>
#include <vector>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <shobjidl.h>
#include <dwmapi.h>

namespace {
constexpr int kPad = 16;
constexpr int kGap = 10;
constexpr int kIconSize = 36;
constexpr int kTile = 56;

// 未公开的虚拟桌面 COM 接口（Windows 11 22000+）：公开的 IVirtualDesktopManager
// 只能读桌面归属，跨进程 MoveWindowToDesktop 会返回 E_ACCESSDENIED；移动窗口必须走
// explorer 的 ImmersiveShell -> IVirtualDesktopManagerInternal::MoveViewToDesktop。
// 参考 Ciantic/VirtualDesktopAccessor / SpikePy/Windows-Virtual-Desktop-Shortcuts。
static const GUID kClsidImmersiveShell =
    {0xC2F03A33, 0x21F5, 0x47FA, {0xB4, 0xBB, 0x15, 0x63, 0x62, 0xA2, 0xF2, 0x39}};
static const GUID kClsidVDManagerInternal =
    {0xC5E0CDCA, 0x7B6E, 0x41B2, {0x9F, 0xC4, 0xD9, 0x39, 0x75, 0xCC, 0x46, 0x7B}};
static const GUID kIidIServiceProvider =
    {0x6D5140C1, 0x7436, 0x11CE, {0x80, 0x34, 0x00, 0xAA, 0x00, 0x60, 0x09, 0xFA}};
static const GUID kIidVDManagerInternalWin11 =
    {0x53F5CA0B, 0x158F, 0x4124, {0x90, 0x0C, 0x05, 0x71, 0x58, 0x06, 0x0B, 0x27}};
static const GUID kIidIVirtualDesktopWin11 =
    {0x3F07F4BE, 0xB107, 0x441A, {0xAF, 0x0F, 0x39, 0xD8, 0x25, 0x29, 0x07, 0x2C}};
static const GUID kIidIApplicationViewCollection =
    {0x1841C6D7, 0x4F9D, 0x42C0, {0xAF, 0x41, 0x87, 0x47, 0x53, 0x8F, 0x10, 0xE5}};

using ReleaseFn = ULONG (STDMETHODCALLTYPE *)(void *);
using QueryServiceFn = HRESULT (STDMETHODCALLTYPE *)(void *, const GUID *, const GUID *, void **);
using GetDesktopsFn = HRESULT (STDMETHODCALLTYPE *)(void *, void **);
using GetCurrentDesktopFn = HRESULT (STDMETHODCALLTYPE *)(void *, void **);
using GetCountFn = HRESULT (STDMETHODCALLTYPE *)(void *, UINT *);
using GetAtFn = HRESULT (STDMETHODCALLTYPE *)(void *, UINT, const GUID *, void **);
using GetIdFn = HRESULT (STDMETHODCALLTYPE *)(void *, GUID *);
using SwitchDesktopFn = HRESULT (STDMETHODCALLTYPE *)(void *, void *);
using MoveViewToDesktopFn = HRESULT (STDMETHODCALLTYPE *)(void *, void *, void *);
using GetViewForHwndFn = HRESULT (STDMETHODCALLTYPE *)(void *, HWND, void **);

template <typename Fn>
static Fn vfn(void *obj, int slot) {
    void **vt = *reinterpret_cast<void ***>(obj);
    return reinterpret_cast<Fn>(vt[slot]);
}

static void comRelease(void *obj) {
    if (obj) vfn<ReleaseFn>(obj, 2)(obj);
}

struct VdSession {
    void *provider = nullptr;
    void *manager = nullptr;
    void *collection = nullptr;
    std::vector<void *> desktops;
    std::vector<GUID> ids;
    int current = -1;

    ~VdSession() { close(); }

    void close() {
        for (void *d : desktops) comRelease(d);
        desktops.clear();
        comRelease(collection);
        collection = nullptr;
        comRelease(manager);
        manager = nullptr;
        comRelease(provider);
        provider = nullptr;
        ids.clear();
        current = -1;
    }

    bool open() {
        close();
        if (FAILED(CoCreateInstance(kClsidImmersiveShell, nullptr, CLSCTX_LOCAL_SERVER,
                                    kIidIServiceProvider, &provider)) || !provider)
            return false;
        if (FAILED(vfn<QueryServiceFn>(provider, 3)(
                       provider, &kClsidVDManagerInternal, &kIidVDManagerInternalWin11,
                       &manager)) || !manager)
            return false;
        if (FAILED(vfn<QueryServiceFn>(provider, 3)(
                       provider, &kIidIApplicationViewCollection,
                       &kIidIApplicationViewCollection, &collection)))
            collection = nullptr;

        void *array = nullptr;
        if (FAILED(vfn<GetDesktopsFn>(manager, 7)(manager, &array)) || !array)
            return false;
        UINT count = 0;
        if (FAILED(vfn<GetCountFn>(array, 3)(array, &count))) {
            comRelease(array);
            return false;
        }
        for (UINT i = 0; i < count; ++i) {
            void *desk = nullptr;
            if (FAILED(vfn<GetAtFn>(array, 4)(array, i, &kIidIVirtualDesktopWin11, &desk)) || !desk)
                continue;
            GUID id{};
            if (SUCCEEDED(vfn<GetIdFn>(desk, 4)(desk, &id))) {
                ids.push_back(id);
                desktops.push_back(desk);
            } else {
                comRelease(desk);
            }
        }
        comRelease(array);

        void *cur = nullptr;
        if (SUCCEEDED(vfn<GetCurrentDesktopFn>(manager, 6)(manager, &cur)) && cur) {
            GUID cid{};
            if (SUCCEEDED(vfn<GetIdFn>(cur, 4)(cur, &cid))) {
                for (int i = 0; i < static_cast<int>(ids.size()); ++i) {
                    if (std::memcmp(&ids[i], &cid, 16) == 0) {
                        current = i;
                        break;
                    }
                }
            }
            comRelease(cur);
        }
        return !ids.empty() && current >= 0;
    }

    bool moveViewToDesktop(HWND hwnd, int index) {
        if (!collection || !hwnd || index < 0 || index >= static_cast<int>(desktops.size()))
            return false;
        void *view = nullptr;
        if (FAILED(vfn<GetViewForHwndFn>(collection, 6)(collection, hwnd, &view)) || !view)
            return false;
        const HRESULT hr = vfn<MoveViewToDesktopFn>(manager, 4)(manager, view, desktops[index]);
        comRelease(view);
        return SUCCEEDED(hr);
    }

    bool switchTo(int index) {
        if (index < 0 || index >= static_cast<int>(desktops.size())) return false;
        return SUCCEEDED(vfn<SwitchDesktopFn>(manager, 9)(manager, desktops[index]));
    }
};

void sendWinCtrlKey(WORD vk) {
    INPUT in[7] = {};
    auto key = [&](int i, WORD k, DWORD flags) {
        in[i].type = INPUT_KEYBOARD;
        in[i].ki.wVk = k;
        in[i].ki.dwFlags = flags;
    };
    // 触发时物理 Shift 可能还按着（Shift+Win+J/K），不抬掉会变成 Win+Ctrl+Shift+→/← 不生效
    key(0, VK_SHIFT, KEYEVENTF_KEYUP);
    key(1, VK_LWIN, 0);
    key(2, VK_LCONTROL, 0);
    key(3, vk, 0);
    key(4, vk, KEYEVENTF_KEYUP);
    key(5, VK_LCONTROL, KEYEVENTF_KEYUP);
    key(6, VK_LWIN, KEYEVENTF_KEYUP);
    SendInput(7, in, sizeof(INPUT));
}

void activateHwnd(HWND target) {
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

bool isDesktopLike(HWND hwnd) {
    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, 64);
    return wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 ||
           wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

QString exePathOf(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return {};
    wchar_t buf[1024];
    DWORD n = 1024;
    QString out;
    if (QueryFullProcessImageNameW(h, 0, buf, &n))
        out = QString::fromWCharArray(buf, static_cast<int>(n));
    CloseHandle(h);
    return out;
}

}  // namespace
#endif

WorkspaceSwitcher::WorkspaceSwitcher(QWidget *parent) : QWidget(parent) {
#ifdef Q_OS_WIN
    m_comInit = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    setWindowFlags(Qt::FramelessWindowHint | Qt::Tool |
                   Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setFocusPolicy(Qt::NoFocus);
    HWND h = reinterpret_cast<HWND>(winId());
    const LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    SetWindowLongPtrW(h, GWL_EXSTYLE, ex | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW);
    m_hideTimer.setSingleShot(true);
    m_hideTimer.setInterval(500);
    connect(&m_hideTimer, &QTimer::timeout, this, [this] { hide(); });
    hide();
#else
    Q_UNUSED(parent)
    hide();
#endif
}

WorkspaceSwitcher::~WorkspaceSwitcher() {
#ifdef Q_OS_WIN
    if (m_comInit) CoUninitialize();
#endif
}

QPixmap WorkspaceSwitcher::iconFor(const QString &exePath) {
    if (exePath.isEmpty()) return {};
    auto it = m_iconCache.constFind(exePath);
    if (it != m_iconCache.constEnd()) return it.value();
    static QFileIconProvider provider;
    QPixmap pm = provider.icon(QFileInfo(exePath)).pixmap(kIconSize, kIconSize);
    m_iconCache.insert(exePath, pm);
    return pm;
}

void WorkspaceSwitcher::loadAndShow() {
#ifdef Q_OS_WIN
    const auto wins = winKeyHookTaskbarWindowOrder();
    const HWND fg = GetForegroundWindow();
    m_items.clear();
    m_active = -1;
    for (quintptr v : wins) {
        HWND h = reinterpret_cast<HWND>(v);
        if (!IsWindow(h)) continue;
        Item it;
        it.hwnd = v;
        it.icon = iconFor(exePathOf(h));
        if (h == fg) m_active = m_items.size();
        m_items.append(it);
    }

    QScreen *scr = QGuiApplication::screenAt(QCursor::pos());
    if (!scr) scr = QGuiApplication::primaryScreen();
    const QRect avail = scr ? scr->availableGeometry() : QRect(0, 0, 400, 200);

    int w = 180;
    int h = 2 * kPad + 44;
    if (!m_items.isEmpty()) {
        const int n = m_items.size();
        m_tile = kTile;
        const int need = 2 * kPad + n * kTile + (n - 1) * kGap;
        if (need > avail.width())
            m_tile = qMax(kIconSize + 8, (avail.width() - 2 * kPad - (n - 1) * kGap) / n);
        w = 2 * kPad + n * m_tile + (n - 1) * kGap;
        h = 2 * kPad + m_tile;
    } else {
        m_tile = kTile;
    }
    move(avail.center() - QPoint(w / 2, h / 2));
    resize(w, h);

    show();
    raise();
    HWND hwnd = reinterpret_cast<HWND>(winId());
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    update();
    m_hideTimer.start();
#endif
}

void WorkspaceSwitcher::paintEvent(QPaintEvent *) {
#ifdef Q_OS_WIN
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    p.setPen(QPen(QColor(0x45, 0x47, 0x5a), 1));
    p.setBrush(QColor(0x1e, 0x1e, 0x2e, 245));
    p.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 16, 16);

    if (m_items.isEmpty()) {
        p.setPen(QColor(0xa6, 0xad, 0xc8));
        QFont f = font();
        f.setPixelSize(13);
        p.setFont(f);
        p.drawText(rect(), Qt::AlignCenter, QStringLiteral("无窗口"));
        return;
    }

    const int iconSize = qMin(kIconSize, m_tile - 16);
    for (int i = 0; i < m_items.size(); ++i) {
        const QRect r(kPad + i * (m_tile + kGap), kPad, m_tile, m_tile);
        const bool active = (i == m_active);
        p.setPen(QPen(active ? QColor(0x89, 0xb4, 0xfa) : QColor(0x45, 0x47, 0x5a),
                      active ? 2 : 1));
        p.setBrush(active ? QColor(0x31, 0x32, 0x44) : QColor(0x24, 0x24, 0x34));
        p.drawRoundedRect(QRectF(r).adjusted(1, 1, -1, -1), 10, 10);

        if (!m_items[i].icon.isNull()) {
            const QRect iconRect(r.x() + (r.width() - iconSize) / 2,
                                 r.y() + (r.height() - iconSize) / 2,
                                 iconSize, iconSize);
            p.drawPixmap(iconRect, m_items[i].icon);
        }
    }
#endif
}

void WorkspaceSwitcher::showWindowList() {
    loadAndShow();
}

void WorkspaceSwitcher::handleKey(bool next, bool moveWindow) {
#ifdef Q_OS_WIN
    VdSession session;
    if (!session.open()) {
        loadAndShow();
        return;
    }
    const int cur = session.current;
    const int count = static_cast<int>(session.ids.size());

    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fgPid);
    const bool canMove = moveWindow && fg && IsWindow(fg) &&
                         fgPid != GetCurrentProcessId() && !isDesktopLike(fg);
    const int target = cur + (next ? 1 : -1);

    if (target < 0) {  // 已经是第一个工作区
        loadAndShow();
        return;
    }

    if (target >= count) {
        if (!next) {
            loadAndShow();
            return;
        }
        // J 在最后一个工作区：新建并切换（类似 niri 动态工作区）
        sendWinCtrlKey('D');
        const int gen = ++m_gen;
        QTimer::singleShot(480, this, [this, gen, canMove, fg] {
            if (gen != m_gen) return;
            VdSession s2;
            if (s2.open()) {
                if (canMove && fg && IsWindow(fg)) {
                    s2.moveViewToDesktop(fg, s2.current);
                    activateHwnd(fg);
                }
            }
            loadAndShow();
        });
        return;
    }

    if (canMove)
        session.moveViewToDesktop(fg, target);
    session.switchTo(target);
    const int gen = ++m_gen;
    const int delay = canMove ? 300 : 220;
    QTimer::singleShot(delay, this, [this, gen, canMove, fg] {
        if (gen != m_gen) return;
        if (canMove && fg && IsWindow(fg)) activateHwnd(fg);
        loadAndShow();
    });
#else
    Q_UNUSED(next)
    Q_UNUSED(moveWindow)
#endif
}
