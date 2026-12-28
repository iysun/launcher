#include "terminalwindow.h"
#include "terminalwidget.h"

#include <QAbstractButton>
#include <QCursor>
#include <QEnterEvent>
#include <QEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>
#include <functional>

#ifdef Q_OS_WIN
#include <dwmapi.h>
#include <windows.h>
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#endif

namespace {

constexpr int kTitleH = 32;
constexpr int kBtnW = 46;
constexpr int kResizeBorder = 6;

const QColor kBarBg(0x1e, 0x1e, 0x2e);       // 与终端背景一致，避免顶部色带
const QColor kTitleText(0xa6, 0xad, 0xc8);   // subtext0，参考 ELYTerminal 的低对比标题
const QColor kHover(0x31, 0x32, 0x44);       // surface0
const QColor kCloseHover(0xf3, 0x8b, 0xa8);  // red

// ConPTY / PowerShell 默认窗口标题是 "Administrator: C:\...\pwsh.exe"，
// 直接展示太长太丑；只保留可执行文件名，程序自己设置的标题原样保留。
QString displayTitleFor(const QString &raw)
{
    QString t = raw.trimmed();
    if (t.isEmpty()) return QStringLiteral("lterm");
    if (t.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)) {
        const int sep = t.lastIndexOf(QStringLiteral(": "));
        if (sep >= 0) t = t.mid(sep + 2).trimmed();
        const int slash = qMax(t.lastIndexOf(QLatin1Char('\\')), t.lastIndexOf(QLatin1Char('/')));
        if (slash >= 0) t = t.mid(slash + 1);
        if (t.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)) t.chop(4);
    }
    return t.isEmpty() ? QStringLiteral("lterm") : t;
}

class WindowButton : public QAbstractButton {
public:
    enum class Kind { Minimize, Maximize, Restore, Close };

    explicit WindowButton(Kind kind, QWidget *parent = nullptr)
        : QAbstractButton(parent), m_kind(kind) {
        setFixedSize(kBtnW, kTitleH);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::ArrowCursor);
        setAttribute(Qt::WA_Hover, true);
    }

    void setKind(Kind kind) { m_kind = kind; update(); }
    Kind kind() const { return m_kind; }

protected:
    void enterEvent(QEnterEvent *event) override {
        QAbstractButton::enterEvent(event);
        update();
    }
    void leaveEvent(QEvent *event) override {
        QAbstractButton::leaveEvent(event);
        update();
    }

    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const bool hover = underMouse() || isDown();
        const bool close = (m_kind == Kind::Close);
        if (hover) {
            p.fillRect(rect(), close ? kCloseHover : kHover);
            if (isDown()) p.fillRect(rect(), QColor(0, 0, 0, 40));
        }
        const QPixmap *pm = nullptr;
        static const QPixmap minPm(QStringLiteral(":/icons/win-minimize.png"));
        static const QPixmap maxPm(QStringLiteral(":/icons/win-maximize.png"));
        static const QPixmap restorePm(QStringLiteral(":/icons/win-restore.png"));
        static const QPixmap closePm(QStringLiteral(":/icons/win-close.png"));
        static const QPixmap closeHoverPm(QStringLiteral(":/icons/win-close-hover.png"));
        switch (m_kind) {
        case Kind::Minimize: pm = &minPm; break;
        case Kind::Maximize: pm = &maxPm; break;
        case Kind::Restore:  pm = &restorePm; break;
        case Kind::Close:    pm = (hover ? &closeHoverPm : &closePm); break;
        }
        if (pm && !pm->isNull()) {
            const QPointF c(width() / 2.0, height() / 2.0);
            p.drawPixmap(QRectF(c.x() - 8, c.y() - 8, 16, 16), *pm, QRectF(pm->rect()));
        }
    }

private:
    Kind m_kind;
};

}  // namespace

class TitleBar : public QWidget {
public:
    TitleBar(QWidget *parent,
             std::function<void()> onMinimize,
             std::function<void()> onToggleMaximize,
             std::function<void()> onClose,
             std::function<void()> onBeginMove)
        : QWidget(parent),
          m_onMinimize(std::move(onMinimize)),
          m_onToggleMaximize(std::move(onToggleMaximize)),
          m_onClose(std::move(onClose)),
          m_onBeginMove(std::move(onBeginMove)) {
        setFixedHeight(kTitleH);
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        layout->addStretch();

        m_minBtn = new WindowButton(WindowButton::Kind::Minimize, this);
        m_maxBtn = new WindowButton(WindowButton::Kind::Maximize, this);
        m_closeBtn = new WindowButton(WindowButton::Kind::Close, this);
        layout->addWidget(m_minBtn);
        layout->addWidget(m_maxBtn);
        layout->addWidget(m_closeBtn);

        connect(m_minBtn, &QAbstractButton::clicked, this, [this] {
            if (m_onMinimize) m_onMinimize();
        });
        connect(m_maxBtn, &QAbstractButton::clicked, this, [this] {
            if (m_onToggleMaximize) m_onToggleMaximize();
        });
        connect(m_closeBtn, &QAbstractButton::clicked, this, [this] {
            if (m_onClose) m_onClose();
        });
    }

    void setTitle(const QString &title) {
        if (m_title == title) return;
        m_title = title;
        update();
    }

    void setMaximized(bool maximized) {
        m_maxBtn->setKind(maximized ? WindowButton::Kind::Restore : WindowButton::Kind::Maximize);
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), kBarBg);
        p.setRenderHint(QPainter::Antialiasing, true);

        QFont f = font();
        f.setPointSize(10);
        f.setWeight(QFont::Normal);
        p.setFont(f);
        p.setPen(kTitleText);
        const int buttonsW = kBtnW * 3;
        const int maxTextW = qMax(40, width() - 16 - buttonsW - 14);
        const QFontMetrics fm(f);
        const QString shown = fm.elidedText(m_title, Qt::ElideRight, maxTextW);
        p.drawText(QRect(16, 0, maxTextW, height()), Qt::AlignVCenter | Qt::AlignLeft, shown);
    }

    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton) {
            if (m_onBeginMove) m_onBeginMove();
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton) {
            if (m_onToggleMaximize) m_onToggleMaximize();
            event->accept();
            return;
        }
        QWidget::mouseDoubleClickEvent(event);
    }

private:
    QString m_title = QStringLiteral("lterm");
    WindowButton *m_minBtn = nullptr;
    WindowButton *m_maxBtn = nullptr;
    WindowButton *m_closeBtn = nullptr;
    std::function<void()> m_onMinimize;
    std::function<void()> m_onToggleMaximize;
    std::function<void()> m_onClose;
    std::function<void()> m_onBeginMove;
};

TerminalWindow::TerminalWindow(QWidget *parent) : QWidget(parent)
{
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_DeleteOnClose, false);
    setMinimumSize(460, 280);
    setWindowTitle(QStringLiteral("lterm"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_titleBar = new TitleBar(
        this,
        [this] { showMinimized(); },
        [this] { toggleMaximize(); },
        [this] { close(); },
        [this] { beginMove(); });
    root->addWidget(m_titleBar);

    m_terminal = new TerminalWidget(this);
    root->addWidget(m_terminal, 1);

    connect(m_terminal, &TerminalWidget::titleChanged, this, [this](const QString &title) {
        applyTitle(title);
    });
    connect(m_terminal, &TerminalWidget::processExited, this, [this](int) {
        QTimer::singleShot(0, this, &QWidget::close);
    });
}

TerminalWindow::~TerminalWindow() = default;

bool TerminalWindow::startShell(const QString &program, const QStringList &args,
                                const QString &cwd)
{
    const bool ok = m_terminal->startShell(program, args, cwd);
    if (!ok) {
        applyTitle(QStringLiteral("lterm (启动 shell 失败)"));
    }
    return ok;
}

void TerminalWindow::applyTitle(const QString &terminalTitle)
{
    const QString shown = displayTitleFor(terminalTitle);
    setWindowTitle(shown == QStringLiteral("lterm")
                       ? QStringLiteral("lterm")
                       : QStringLiteral("%1 — lterm").arg(shown));
    if (m_titleBar) m_titleBar->setTitle(shown);
}

void TerminalWindow::toggleMaximize()
{
    if (isMaximized()) showNormal();
    else showMaximized();
    if (m_titleBar) m_titleBar->setMaximized(isMaximized());
}

void TerminalWindow::beginMove()
{
    QWindow *wh = windowHandle();
    if (!wh) return;
    if (isMaximized()) {
        const QPoint cursor = QCursor::pos();
        const qreal ratioX = width() > 0 ? static_cast<qreal>(cursor.x() - x()) / width() : 0.5;
        showNormal();
        const QSize normalSize = size();
        const int nx = cursor.x() - static_cast<int>(ratioX * normalSize.width());
        const int ny = cursor.y() - kTitleH / 2;
        move(nx, ny);
        wh = windowHandle();
    }
    if (wh) wh->startSystemMove();
}

void TerminalWindow::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange && m_titleBar) {
        m_titleBar->setMaximized(isMaximized());
    }
}

void TerminalWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
#ifdef Q_OS_WIN
    // Frameless 窗口默认没有 WS_THICKFRAME，Windows 不会按 WM_NCHITTEST 做边缘缩放；
    // 补上 thick frame（不加 WS_CAPTION，标题栏仍由自绘），同时保留系统缩放/贴靠能力。
    static bool styleApplied = false;
    if (!styleApplied) {
        styleApplied = true;
        HWND hwnd = reinterpret_cast<HWND>(winId());
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        style |= WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU;
        SetWindowLongPtrW(hwnd, GWL_STYLE, style);
        // Frameless 顶层窗口默认没有任务栏按钮：显式加 WS_EX_APPWINDOW。
        LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        exStyle |= WS_EX_APPWINDOW;
        exStyle &= ~WS_EX_TOOLWINDOW;
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        // 深色圆角 + 深色边框：去掉浅色主题下 WS_THICKFRAME 的白色非客户区边线。
        const BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        const DWORD corner = 2;  // DWMWCP_ROUND
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        const COLORREF borderColor = RGB(0x18, 0x18, 0x25);
        DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &borderColor, sizeof(borderColor));
    }
#endif
}

bool TerminalWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result)
{
#ifdef Q_OS_WIN
    if (eventType == "windows_generic_MSG" || eventType == "windows_dispatcher_MSG") {
        MSG *msg = static_cast<MSG *>(message);
        if (msg->message == WM_NCCALCSIZE && msg->wParam) {
            // 让客户区覆盖整个窗口，去掉残留的浅色非客户区边框。
            if (result) *result = 0;
            return true;
        }
        if (msg->message == WM_NCPAINT) {
            // 客户区已经铺满，不允许默认过程再在客户区顶部画一条非客户区边框。
            if (result) *result = 0;
            return true;
        }
        if (msg->message == WM_NCACTIVATE) {
            if (result) *result = 1;
            return true;
        }
        if (msg->message == WM_NCHITTEST && !isMaximized() && !isFullScreen()) {
            const POINT pt{static_cast<short>(LOWORD(msg->lParam)),
                           static_cast<short>(HIWORD(msg->lParam))};
            RECT wr{};
            if (GetWindowRect(reinterpret_cast<HWND>(winId()), &wr)) {
                const bool left = pt.x >= wr.left && pt.x < wr.left + kResizeBorder;
                const bool right = pt.x <= wr.right && pt.x > wr.right - kResizeBorder;
                const bool top = pt.y >= wr.top && pt.y < wr.top + kResizeBorder;
                const bool bottom = pt.y <= wr.bottom && pt.y > wr.bottom - kResizeBorder;
                if (top && left) { *result = HTTOPLEFT; return true; }
                if (top && right) { *result = HTTOPRIGHT; return true; }
                if (bottom && left) { *result = HTBOTTOMLEFT; return true; }
                if (bottom && right) { *result = HTBOTTOMRIGHT; return true; }
                if (left) { *result = HTLEFT; return true; }
                if (right) { *result = HTRIGHT; return true; }
                if (top) { *result = HTTOP; return true; }
                if (bottom) { *result = HTBOTTOM; return true; }
            }
        }
    }
#endif
    return QWidget::nativeEvent(eventType, message, result);
}
