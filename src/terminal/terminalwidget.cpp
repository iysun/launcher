#include "terminalwidget.h"
#include "ptyprocess.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDir>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

bool decodePng(void *, const GhosttyAllocator *allocator,
               const uint8_t *data, size_t dataLen, GhosttySysImage *out)
{
    if (!data || dataLen == 0 || !out) return false;
    QImage img = QImage::fromData(data, static_cast<int>(dataLen), "PNG");
    if (img.isNull()) return false;
    img = img.convertToFormat(QImage::Format_RGBA8888);
    if (img.isNull()) return false;
    const int w = img.width();
    const int h = img.height();
    if (w <= 0 || h <= 0) return false;
    const size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4;
    uint8_t *buf = ghostty_alloc(allocator, bytes);
    if (!buf) return false;
    for (int y = 0; y < h; ++y) {
        memcpy(buf + static_cast<size_t>(y) * w * 4, img.constScanLine(y), static_cast<size_t>(w) * 4);
    }
    out->width = static_cast<uint32_t>(w);
    out->height = static_cast<uint32_t>(h);
    out->data = buf;
    out->data_len = bytes;
    return true;
}

GhosttyColorRgb defaultFg() { return {0xcd, 0xd6, 0xf4}; }
GhosttyColorRgb defaultBg() { return {0x1e, 0x1e, 0x2e}; }
GhosttyColorRgb defaultCursor() { return {0xf5, 0xe0, 0xdc}; }

GhosttyKey mapKey(int key, quint32 nativeVk)
{
    if (key >= Qt::Key_A && key <= Qt::Key_Z) {
        return static_cast<GhosttyKey>(GHOSTTY_KEY_A + (key - Qt::Key_A));
    }
    if (key >= Qt::Key_0 && key <= Qt::Key_9) {
        return static_cast<GhosttyKey>(GHOSTTY_KEY_DIGIT_0 + (key - Qt::Key_0));
    }
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24) {
        return static_cast<GhosttyKey>(GHOSTTY_KEY_F1 + (key - Qt::Key_F1));
    }
    switch (key) {
    case Qt::Key_QuoteLeft:    return GHOSTTY_KEY_BACKQUOTE;
    case Qt::Key_AsciiTilde:   return GHOSTTY_KEY_BACKQUOTE;
    case Qt::Key_Backslash:    return GHOSTTY_KEY_BACKSLASH;
    case Qt::Key_Bar:          return GHOSTTY_KEY_BACKSLASH;
    case Qt::Key_BracketLeft:  return GHOSTTY_KEY_BRACKET_LEFT;
    case Qt::Key_BraceLeft:    return GHOSTTY_KEY_BRACKET_LEFT;
    case Qt::Key_BracketRight: return GHOSTTY_KEY_BRACKET_RIGHT;
    case Qt::Key_BraceRight:   return GHOSTTY_KEY_BRACKET_RIGHT;
    case Qt::Key_Comma:        return GHOSTTY_KEY_COMMA;
    case Qt::Key_Less:         return GHOSTTY_KEY_COMMA;
    case Qt::Key_Equal:        return GHOSTTY_KEY_EQUAL;
    case Qt::Key_Plus:         return GHOSTTY_KEY_EQUAL;
    case Qt::Key_Exclam:       return GHOSTTY_KEY_DIGIT_1;
    case Qt::Key_At:           return GHOSTTY_KEY_DIGIT_2;
    case Qt::Key_NumberSign:   return GHOSTTY_KEY_DIGIT_3;
    case Qt::Key_Dollar:       return GHOSTTY_KEY_DIGIT_4;
    case Qt::Key_Percent:      return GHOSTTY_KEY_DIGIT_5;
    case Qt::Key_AsciiCircum:  return GHOSTTY_KEY_DIGIT_6;
    case Qt::Key_Ampersand:    return GHOSTTY_KEY_DIGIT_7;
    case Qt::Key_Asterisk:     return GHOSTTY_KEY_DIGIT_8;
    case Qt::Key_ParenLeft:    return GHOSTTY_KEY_DIGIT_9;
    case Qt::Key_ParenRight:   return GHOSTTY_KEY_DIGIT_0;
    case Qt::Key_Minus:        return GHOSTTY_KEY_MINUS;
    case Qt::Key_Underscore:   return GHOSTTY_KEY_MINUS;
    case Qt::Key_Period:       return GHOSTTY_KEY_PERIOD;
    case Qt::Key_Greater:      return GHOSTTY_KEY_PERIOD;
    case Qt::Key_QuoteDbl:     return GHOSTTY_KEY_QUOTE;
    case Qt::Key_Apostrophe:   return GHOSTTY_KEY_QUOTE;
    case Qt::Key_Semicolon:    return GHOSTTY_KEY_SEMICOLON;
    case Qt::Key_Colon:        return GHOSTTY_KEY_SEMICOLON;
    case Qt::Key_Slash:        return GHOSTTY_KEY_SLASH;
    case Qt::Key_Question:     return GHOSTTY_KEY_SLASH;
    case Qt::Key_Space:        return GHOSTTY_KEY_SPACE;
    case Qt::Key_Backspace:    return GHOSTTY_KEY_BACKSPACE;
    case Qt::Key_Tab:
    case Qt::Key_Backtab:      return GHOSTTY_KEY_TAB;
    case Qt::Key_Return:
    case Qt::Key_Enter:        return GHOSTTY_KEY_ENTER;
    case Qt::Key_Escape:       return GHOSTTY_KEY_ESCAPE;
    case Qt::Key_Delete:       return GHOSTTY_KEY_DELETE;
    case Qt::Key_Insert:       return GHOSTTY_KEY_INSERT;
    case Qt::Key_Home:         return GHOSTTY_KEY_HOME;
    case Qt::Key_End:          return GHOSTTY_KEY_END;
    case Qt::Key_PageUp:       return GHOSTTY_KEY_PAGE_UP;
    case Qt::Key_PageDown:     return GHOSTTY_KEY_PAGE_DOWN;
    case Qt::Key_Up:           return GHOSTTY_KEY_ARROW_UP;
    case Qt::Key_Down:         return GHOSTTY_KEY_ARROW_DOWN;
    case Qt::Key_Left:         return GHOSTTY_KEY_ARROW_LEFT;
    case Qt::Key_Right:        return GHOSTTY_KEY_ARROW_RIGHT;
    case Qt::Key_CapsLock:     return GHOSTTY_KEY_CAPS_LOCK;
    case Qt::Key_NumLock:      return GHOSTTY_KEY_NUM_LOCK;
    case Qt::Key_ScrollLock:   return GHOSTTY_KEY_SCROLL_LOCK;
    case Qt::Key_Print:        return GHOSTTY_KEY_PRINT_SCREEN;
    case Qt::Key_Pause:        return GHOSTTY_KEY_PAUSE;
    case Qt::Key_Menu:         return GHOSTTY_KEY_CONTEXT_MENU;
    case Qt::Key_Shift:
#ifdef Q_OS_WIN
        return nativeVk == VK_RSHIFT ? GHOSTTY_KEY_SHIFT_RIGHT : GHOSTTY_KEY_SHIFT_LEFT;
#else
        return GHOSTTY_KEY_SHIFT_LEFT;
#endif
    case Qt::Key_Control:
#ifdef Q_OS_WIN
        return nativeVk == VK_RCONTROL ? GHOSTTY_KEY_CONTROL_RIGHT : GHOSTTY_KEY_CONTROL_LEFT;
#else
        return GHOSTTY_KEY_CONTROL_LEFT;
#endif
    case Qt::Key_Alt:
#ifdef Q_OS_WIN
        return nativeVk == VK_RMENU ? GHOSTTY_KEY_ALT_RIGHT : GHOSTTY_KEY_ALT_LEFT;
#else
        return GHOSTTY_KEY_ALT_LEFT;
#endif
    case Qt::Key_Meta:
#ifdef Q_OS_WIN
        return nativeVk == VK_RWIN ? GHOSTTY_KEY_META_RIGHT : GHOSTTY_KEY_META_LEFT;
#else
        return GHOSTTY_KEY_META_LEFT;
#endif
    default: return GHOSTTY_KEY_UNIDENTIFIED;
    }
}

GhosttyMods mapMods(Qt::KeyboardModifiers mods)
{
    GhosttyMods m = 0;
    if (mods & Qt::ShiftModifier) m |= GHOSTTY_MODS_SHIFT;
    if (mods & Qt::ControlModifier) m |= GHOSTTY_MODS_CTRL;
    if (mods & Qt::AltModifier) m |= GHOSTTY_MODS_ALT;
    if (mods & Qt::MetaModifier) m |= GHOSTTY_MODS_SUPER;
#ifdef Q_OS_WIN
    if (GetKeyState(VK_CAPITAL) & 1) m |= GHOSTTY_MODS_CAPS_LOCK;
    if (GetKeyState(VK_NUMLOCK) & 1) m |= GHOSTTY_MODS_NUM_LOCK;
#endif
    return m;
}

QString printableText(const QString &text)
{
    if (text.isEmpty()) return {};
    for (QChar c : text) {
        const ushort u = c.unicode();
        if (u < 0x20 || u == 0x7f) return {};
    }
    return text;
}

}  // namespace

TerminalWidget::TerminalWidget(QWidget *parent) : QWidget(parent)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_InputMethodEnabled);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(320, 200);
    setAutoFillBackground(false);
    initFont();
    initTerminal();
    m_pty = new PtyProcess(this);
    connect(m_pty, &PtyProcess::dataReceived, this, &TerminalWidget::feedData,
            Qt::QueuedConnection);
    connect(m_pty, &PtyProcess::exited, this, [this](int code) {
        emit processExited(code);
    }, Qt::QueuedConnection);

    m_blinkTimer.setInterval(530);
    connect(&m_blinkTimer, &QTimer::timeout, this, [this] {
        if (m_cursorBlinking) {
            m_cursorOn = !m_cursorOn;
            update();
        }
    });
    m_blinkTimer.start();
}

TerminalWidget::~TerminalWidget()
{
    m_blinkTimer.stop();
    if (m_pty) {
        m_pty->shutdown();
    }
    if (m_imageIter) ghostty_render_state_image_iterator_free(m_imageIter);
    if (m_rowCells) ghostty_render_state_row_cells_free(m_rowCells);
    if (m_rowIter) ghostty_render_state_row_iterator_free(m_rowIter);
    if (m_renderState) ghostty_render_state_free(m_renderState);
    if (m_keyEvent) ghostty_key_event_free(m_keyEvent);
    if (m_keyEncoder) ghostty_key_encoder_free(m_keyEncoder);
    if (m_terminal) ghostty_terminal_free(m_terminal);
}

void TerminalWidget::initFont()
{
    const QStringList families = QFontDatabase::families();
    const QStringList candidates = {
        QStringLiteral("JetBrainsMono Nerd Font"),
        QStringLiteral("JetBrains Mono"),
        QStringLiteral("Cascadia Mono"),
        QStringLiteral("Cascadia Code"),
        QStringLiteral("Consolas"),
        QStringLiteral("DejaVu Sans Mono"),
        QStringLiteral("Courier New"),
    };
    m_font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    for (const QString &name : candidates) {
        if (families.contains(name)) {
            m_font = QFont(name);
            break;
        }
    }
    m_font.setPointSize(11);
    m_font.setStyleHint(QFont::Monospace);
    m_font.setFixedPitch(true);
    const QFontMetricsF fm(m_font);
    m_cellW = qMax(6, qCeil(fm.horizontalAdvance(QLatin1Char('M'))));
    m_cellH = qMax(10, qCeil(fm.ascent() + fm.descent() + 2));
    m_baseline = qRound(fm.ascent()) + 1;
}

void TerminalWidget::initTerminal()
{
    ghostty_sys_set(GHOSTTY_SYS_OPT_DECODE_PNG,
                    reinterpret_cast<const void *>(&decodePng));
    if (ghostty_terminal_new(nullptr, &m_terminal, m_cols, m_rows) != GHOSTTY_SUCCESS) {
        return;
    }
    GhosttyColorRgb fg = defaultFg();
    GhosttyColorRgb bg = defaultBg();
    GhosttyColorRgb cursor = defaultCursor();
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_COLOR_FOREGROUND, &fg);
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_COLOR_BACKGROUND, &bg);
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_COLOR_CURSOR, &cursor);
    GhosttyColorRgb palette[256];
    ghostty_color_palette_default(palette);
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_COLOR_PALETTE, palette);

    setupCallbacks();

    ghostty_render_state_new(nullptr, &m_renderState);
    ghostty_key_encoder_new(nullptr, &m_keyEncoder);
    ghostty_key_event_new(nullptr, &m_keyEvent);
    ghostty_render_state_row_iterator_new(nullptr, &m_rowIter);
    ghostty_render_state_row_cells_new(nullptr, &m_rowCells);
    ghostty_render_state_image_iterator_new(nullptr, &m_imageIter);
    if (m_terminal && m_renderState)
        ghostty_terminal_resize(m_terminal, m_cols, m_rows, m_cellW, m_cellH);
}

void TerminalWidget::setupCallbacks()
{
    if (!m_terminal) return;
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_USERDATA, this);
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_WRITE_PTY,
                         reinterpret_cast<const void *>(&TerminalWidget::onWritePty));
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_TITLE_CHANGED,
                         reinterpret_cast<const void *>(&TerminalWidget::onTitleChanged));
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_BELL,
                         reinterpret_cast<const void *>(&TerminalWidget::onBell));
}

void TerminalWidget::onWritePty(GhosttyTerminal, void *userdata,
                                const uint8_t *data, size_t len)
{
    auto *self = static_cast<TerminalWidget *>(userdata);
    if (!self || !self->m_pty) return;
    self->writePty(QByteArray(reinterpret_cast<const char *>(data), static_cast<int>(len)));
}

void TerminalWidget::onTitleChanged(GhosttyTerminal terminal, void *userdata)
{
    auto *self = static_cast<TerminalWidget *>(userdata);
    if (!self) return;
    GhosttyString title{};
    if (ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_TITLE, &title) == GHOSTTY_SUCCESS) {
        self->m_pendingTitle = QString::fromUtf8(
            reinterpret_cast<const char *>(title.ptr), static_cast<int>(title.len));
        self->m_titleDirty = true;
    }
}

void TerminalWidget::onBell(GhosttyTerminal, void *userdata)
{
    Q_UNUSED(userdata)
    QApplication::beep();
}

bool TerminalWidget::startShell(const QString &program, const QStringList &args,
                                const QString &cwd)
{
    updateTerminalSize();
    return m_pty && m_pty->start(m_cols, m_rows, program, args, cwd);
}

void TerminalWidget::writePty(const QByteArray &data)
{
    if (m_pty) m_pty->write(data);
}

void TerminalWidget::feedData(const QByteArray &data)
{
    if (!m_terminal) return;
    ghostty_terminal_vt_write(m_terminal,
                              reinterpret_cast<const uint8_t *>(data.constData()),
                              static_cast<size_t>(data.size()));
    if (m_titleDirty) {
        m_titleDirty = false;
        emit titleChanged(m_pendingTitle);
    }
    m_cursorOn = true;
    update();
}

void TerminalWidget::updateTerminalSize()
{
    const int availW = qMax(1, width() - 2 * kPad);
    const int availH = qMax(1, height() - 2 * kPad);
    const int cols = qMax(1, availW / m_cellW);
    const int rows = qMax(1, availH / m_cellH);
    if (cols == m_cols && rows == m_rows) return;
    m_cols = cols;
    m_rows = rows;
    if (m_terminal)
        ghostty_terminal_resize(m_terminal, static_cast<uint16_t>(m_cols),
                                static_cast<uint16_t>(m_rows),
                                static_cast<uint32_t>(m_cellW),
                                static_cast<uint32_t>(m_cellH));
    if (m_pty) m_pty->resize(m_cols, m_rows);
}

void TerminalWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateTerminalSize();
}

QColor TerminalWidget::colorOf(GhosttyColorRgb c) const
{
    return QColor(c.r, c.g, c.b);
}

QPoint TerminalWidget::cellAt(const QPointF &pos) const
{
    int x = static_cast<int>((pos.x() - kPad) / m_cellW);
    int y = static_cast<int>((pos.y() - kPad) / m_cellH);
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= m_cols) x = m_cols - 1;
    if (y >= m_rows) y = m_rows - 1;
    return {x, y};
}

void TerminalWidget::setSelectionByViewport(const QPoint &a, const QPoint &b)
{
    if (!m_terminal) return;
    GhosttyPoint pa{};
    pa.tag = GHOSTTY_POINT_TAG_VIEWPORT;
    pa.value.coordinate.x = static_cast<uint16_t>(qMax(0, a.x()));
    pa.value.coordinate.y = static_cast<uint32_t>(qMax(0, a.y()));
    GhosttyPoint pb{};
    pb.tag = GHOSTTY_POINT_TAG_VIEWPORT;
    pb.value.coordinate.x = static_cast<uint16_t>(qMax(0, b.x()));
    pb.value.coordinate.y = static_cast<uint32_t>(qMax(0, b.y()));
    GhosttySelection sel{};
    if (ghostty_terminal_grid_ref(m_terminal, pa, &sel.start) != GHOSTTY_SUCCESS) return;
    if (ghostty_terminal_grid_ref(m_terminal, pb, &sel.end) != GHOSTTY_SUCCESS) return;
    sel.rectangle = false;
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_SELECTION, &sel);
    update();
}

void TerminalWidget::clearSelection()
{
    if (!m_terminal) return;
    ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_SELECTION, nullptr);
    m_selecting = false;
    update();
}

void TerminalWidget::copySelection()
{
    if (!m_terminal) return;
    GhosttySelection sel{};
    if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_SELECTION, &sel) != GHOSTTY_SUCCESS)
        return;
    GhosttyFormatter formatter = nullptr;
    if (ghostty_formatter_terminal_new(nullptr, &formatter, m_terminal) != GHOSTTY_SUCCESS ||
        !formatter)
        return;
    GhosttyFormatterFormat emitFmt = GHOSTTY_FORMATTER_FORMAT_PLAIN;
    ghostty_formatter_set(formatter, GHOSTTY_FORMATTER_OPT_EMIT, &emitFmt);
    bool trim = true;
    ghostty_formatter_set(formatter, GHOSTTY_FORMATTER_OPT_TRIM, &trim);
    ghostty_formatter_set(formatter, GHOSTTY_FORMATTER_OPT_SELECTION, &sel);
    uint8_t *buf = nullptr;
    size_t len = 0;
    if (ghostty_formatter_format_alloc(formatter, nullptr, &buf, &len) == GHOSTTY_SUCCESS &&
        buf && len > 0) {
        const QString text = QString::fromUtf8(reinterpret_cast<const char *>(buf),
                                               static_cast<int>(len));
        QApplication::clipboard()->setText(text);
        ghostty_free(nullptr, buf, len);
    } else if (buf) {
        ghostty_free(nullptr, buf, len);
    }
    ghostty_formatter_free(formatter);
}

void TerminalWidget::pasteClipboard()
{
    if (!m_terminal || !m_pty) return;
    const QString text = QApplication::clipboard()->text();
    if (text.isEmpty()) return;
    bool bracketed = false;
    GhosttyTerminalModeConfig cfg{GHOSTTY_MODE_BRACKETED_PASTE, false};
    if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_MODE, &cfg) == GHOSTTY_SUCCESS)
        bracketed = cfg.value;
    QByteArray data = text.toUtf8();
    size_t needed = 0;
    GhosttyResult r = ghostty_paste_encode(data.data(), static_cast<size_t>(data.size()),
                                           bracketed, nullptr, 0, &needed);
    if (r == GHOSTTY_SUCCESS && needed == 0) return;
    if (r != GHOSTTY_OUT_OF_SPACE) return;
    QByteArray out(static_cast<int>(needed), Qt::Uninitialized);
    size_t written = 0;
    r = ghostty_paste_encode(data.data(), static_cast<size_t>(data.size()), bracketed,
                             reinterpret_cast<uint8_t *>(out.data()),
                             static_cast<size_t>(out.size()), &written);
    if (r == GHOSTTY_SUCCESS && written > 0) {
        out.resize(static_cast<int>(written));
        writePty(out);
    }
    m_cursorOn = true;
    update();
}

void TerminalWidget::encodeKey(QKeyEvent *event, GhosttyKeyAction action)
{
    if (!m_terminal || !m_keyEncoder || !m_keyEvent || !m_pty) return;
    const GhosttyKey key = mapKey(event->key(), static_cast<quint32>(event->nativeVirtualKey()));
    const GhosttyMods mods = mapMods(event->modifiers());
    const bool hasCtrlAltSuper = (mods & (GHOSTTY_MODS_CTRL | GHOSTTY_MODS_ALT | GHOSTTY_MODS_SUPER)) != 0;

    QString text = printableText(event->text());
    if (action == GHOSTTY_KEY_ACTION_RELEASE) text.clear();

    if (key == GHOSTTY_KEY_UNIDENTIFIED && text.isEmpty()) return;

    ghostty_key_encoder_set_from_terminal(m_keyEncoder, m_terminal);
    ghostty_key_event_set_action(m_keyEvent, action);
    ghostty_key_event_set_key(m_keyEvent, key);
    ghostty_key_event_set_mods(m_keyEvent, mods);
    const QByteArray utf8 = text.toUtf8();
    GhosttyString gs{};
    gs.ptr = reinterpret_cast<const uint8_t *>(utf8.constData());
    gs.len = static_cast<size_t>(utf8.size());
    ghostty_key_event_set_utf8(m_keyEvent, gs);

    uint8_t buf[256];
    size_t written = 0;
    GhosttyResult r = ghostty_key_encoder_encode(m_keyEncoder, m_keyEvent, buf, sizeof(buf), &written);
    if (r == GHOSTTY_OUT_OF_SPACE && written > 0) {
        QByteArray dyn(static_cast<int>(written), Qt::Uninitialized);
        r = ghostty_key_encoder_encode(m_keyEncoder, m_keyEvent,
                                       reinterpret_cast<uint8_t *>(dyn.data()),
                                       static_cast<size_t>(dyn.size()), &written);
        if (r == GHOSTTY_SUCCESS && written > 0) {
            dyn.resize(static_cast<int>(written));
            writePty(dyn);
        }
        return;
    }
    if (r == GHOSTTY_SUCCESS && written > 0) {
        writePty(QByteArray(reinterpret_cast<const char *>(buf), static_cast<int>(written)));
    } else if (r == GHOSTTY_SUCCESS && action != GHOSTTY_KEY_ACTION_RELEASE &&
               !hasCtrlAltSuper && !text.isEmpty()) {
        writePty(utf8);
    }
}

void TerminalWidget::keyPressEvent(QKeyEvent *event)
{
    if (!m_terminal || !m_pty) {
        QWidget::keyPressEvent(event);
        return;
    }
    const Qt::KeyboardModifiers mods = event->modifiers();
    const int key = event->key();

    if ((mods & Qt::ControlModifier) && (mods & Qt::ShiftModifier) && key == Qt::Key_C) {
        copySelection();
        event->accept();
        return;
    }
    if ((mods & Qt::ControlModifier) && (mods & Qt::ShiftModifier) && key == Qt::Key_V) {
        pasteClipboard();
        event->accept();
        return;
    }
    if ((mods & Qt::ControlModifier) && !(mods & Qt::ShiftModifier) && key == Qt::Key_Insert) {
        copySelection();
        event->accept();
        return;
    }
    if ((mods & Qt::ShiftModifier) && !(mods & Qt::ControlModifier) && key == Qt::Key_Insert) {
        pasteClipboard();
        event->accept();
        return;
    }
    if (key == Qt::Key_PageUp && (mods & Qt::ShiftModifier)) {
        GhosttyTerminalScrollViewport sv{};
        sv.tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_DELTA;
        sv.value.delta = -qMax(1, m_rows - 2);
        ghostty_terminal_scroll_viewport(m_terminal, sv);
        update();
        event->accept();
        return;
    }
    if (key == Qt::Key_PageDown && (mods & Qt::ShiftModifier)) {
        GhosttyTerminalScrollViewport sv{};
        sv.tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_DELTA;
        sv.value.delta = qMax(1, m_rows - 2);
        ghostty_terminal_scroll_viewport(m_terminal, sv);
        update();
        event->accept();
        return;
    }
    if (!(mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)))
        clearSelection();

    m_cursorOn = true;
    encodeKey(event, event->isAutoRepeat() ? GHOSTTY_KEY_ACTION_REPEAT : GHOSTTY_KEY_ACTION_PRESS);
    event->accept();
}

void TerminalWidget::keyReleaseEvent(QKeyEvent *event)
{
    if (!m_terminal || !m_pty) {
        QWidget::keyReleaseEvent(event);
        return;
    }
    if (event->isAutoRepeat()) {
        event->accept();
        return;
    }
    encodeKey(event, GHOSTTY_KEY_ACTION_RELEASE);
    event->accept();
}

void TerminalWidget::inputMethodEvent(QInputMethodEvent *event)
{
    if (!event->commitString().isEmpty() && m_pty) {
        clearSelection();
        writePty(event->commitString().toUtf8());
        m_cursorOn = true;
        update();
    }
    event->accept();
}

void TerminalWidget::mousePressEvent(QMouseEvent *event)
{
    setFocus(Qt::MouseFocusReason);
    if (event->button() == Qt::LeftButton) {
        m_selecting = true;
        m_selStart = cellAt(event->position());
        m_selEnd = m_selStart;
        clearSelection();
        m_selecting = true;
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void TerminalWidget::mouseMoveEvent(QMouseEvent *event)
{
    if (m_selecting && (event->buttons() & Qt::LeftButton)) {
        const QPoint cell = cellAt(event->position());
        if (cell != m_selEnd) {
            m_selEnd = cell;
            setSelectionByViewport(m_selStart, m_selEnd);
        }
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void TerminalWidget::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && m_selecting) {
        m_selecting = false;
        if (m_selStart == m_selEnd) clearSelection();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void TerminalWidget::wheelEvent(QWheelEvent *event)
{
    if (!m_terminal) {
        QWidget::wheelEvent(event);
        return;
    }
    int steps = event->angleDelta().y() / 120;
    if (steps == 0) steps = event->pixelDelta().y() > 0 ? 1 : (event->pixelDelta().y() < 0 ? -1 : 0);
    if (steps != 0) {
        GhosttyTerminalScrollViewport sv{};
        sv.tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_DELTA;
        sv.value.delta = -steps * 3;
        ghostty_terminal_scroll_viewport(m_terminal, sv);
        update();
    }
    event->accept();
}

void TerminalWidget::contextMenuEvent(QContextMenuEvent *event)
{
    QMenu menu(this);
    QAction *copy = menu.addAction(QStringLiteral("复制"));
    QAction *paste = menu.addAction(QStringLiteral("粘贴"));
    copy->setEnabled(m_terminal != nullptr);
    connect(copy, &QAction::triggered, this, &TerminalWidget::copySelection);
    connect(paste, &QAction::triggered, this, &TerminalWidget::pasteClipboard);
    menu.exec(event->globalPos());
}

void TerminalWidget::focusInEvent(QFocusEvent *event)
{
    QWidget::focusInEvent(event);
    m_cursorOn = true;
    update();
}

void TerminalWidget::focusOutEvent(QFocusEvent *event)
{
    QWidget::focusOutEvent(event);
    update();
}

QVector<TerminalWidget::ImagePlacement> TerminalWidget::collectImages()
{
    QVector<ImagePlacement> result;
    if (!m_renderState || !m_imageIter) return result;
    if (ghostty_render_state_get(m_renderState,
                                 GHOSTTY_RENDER_STATE_DATA_IMAGE_ITERATOR,
                                 &m_imageIter) != GHOSTTY_SUCCESS)
        return result;

    while (ghostty_render_state_image_iterator_next(m_imageIter)) {
        int protocol = 0;
        if (ghostty_render_state_image_get(m_imageIter,
                                           GHOSTTY_RENDER_STATE_IMAGE_DATA_PROTOCOL,
                                           &protocol) != GHOSTTY_SUCCESS ||
            protocol != GHOSTTY_IMAGE_PROTOCOL_KITTY)
            continue;
        ImagePlacement p;
        int layer = 0;
        qint32 z = 0, col = 0, row = 0;
        quint32 id = 0, gridCols = 0, gridRows = 0, offX = 0, offY = 0;
        quint32 pw = 0, ph = 0, sx = 0, sy = 0, sw = 0, sh = 0;
        quint64 gen = 0;
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_LAYER, &layer);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_Z, &z);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_VIEWPORT_COL, &col);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_VIEWPORT_ROW, &row);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_IMAGE_ID, &id);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_IMAGE_GENERATION, &gen);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_GRID_COLS, &gridCols);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_GRID_ROWS, &gridRows);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_CELL_OFFSET_X, &offX);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_CELL_OFFSET_Y, &offY);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_PIXEL_WIDTH, &pw);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_PIXEL_HEIGHT, &ph);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_X, &sx);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_Y, &sy);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_WIDTH, &sw);
        ghostty_render_state_image_get(m_imageIter, GHOSTTY_RENDER_STATE_IMAGE_DATA_SOURCE_HEIGHT, &sh);
        Q_UNUSED(gridCols)
        Q_UNUSED(gridRows)
        p.layer = layer;
        p.z = z;
        p.col = col;
        p.row = row;
        p.imageId = id;
        p.generation = gen;
        p.pixelW = pw;
        p.pixelH = ph;
        p.cellOffX = offX;
        p.cellOffY = offY;
        p.sourceX = sx;
        p.sourceY = sy;
        p.sourceW = sw;
        p.sourceH = sh;
        result.push_back(p);
    }
    std::sort(result.begin(), result.end(), [](const ImagePlacement &a, const ImagePlacement &b) {
        if (a.layer != b.layer) return a.layer < b.layer;
        if (a.z != b.z) return a.z < b.z;
        return a.imageId < b.imageId;
    });
    return result;
}

QImage TerminalWidget::imageForPlacement(const ImagePlacement &p)
{
    const quint64 key = (static_cast<quint64>(p.imageId) << 32) ^ (p.generation & 0xffffffffULL);
    auto it = m_imageCache.constFind(key);
    if (it != m_imageCache.constEnd()) return it.value();
    if (!m_terminal) return {};

    GhosttyKittyGraphics graphics = nullptr;
    if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_KITTY_GRAPHICS, &graphics) != GHOSTTY_SUCCESS ||
        !graphics)
        return {};
    GhosttyKittyGraphicsImage image = ghostty_kitty_graphics_image(graphics, p.imageId);
    if (!image) return {};

    quint32 w = 0, h = 0;
    GhosttyKittyImageFormat fmt = GHOSTTY_KITTY_IMAGE_FORMAT_RGBA;
    GhosttyString pixels{};
    if (ghostty_kitty_graphics_image_get(image, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_WIDTH, &w) != GHOSTTY_SUCCESS ||
        ghostty_kitty_graphics_image_get(image, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_HEIGHT, &h) != GHOSTTY_SUCCESS ||
        ghostty_kitty_graphics_image_get(image, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_FORMAT, &fmt) != GHOSTTY_SUCCESS ||
        ghostty_kitty_graphics_image_get(image, GHOSTTY_KITTY_GRAPHICS_IMAGE_DATA_PIXELS, &pixels) != GHOSTTY_SUCCESS)
        return {};
    if (w == 0 || h == 0 || !pixels.ptr) return {};

    QImage img;
    const int iw = static_cast<int>(w), ih = static_cast<int>(h);
    if (fmt == GHOSTTY_KITTY_IMAGE_FORMAT_RGBA) {
        img = QImage(iw, ih, QImage::Format_RGBA8888);
        if (img.isNull() || pixels.len < static_cast<size_t>(iw) * ih * 4) return {};
        for (int y = 0; y < ih; ++y)
            memcpy(img.scanLine(y), pixels.ptr + static_cast<size_t>(y) * iw * 4, static_cast<size_t>(iw) * 4);
    } else if (fmt == GHOSTTY_KITTY_IMAGE_FORMAT_RGB) {
        img = QImage(iw, ih, QImage::Format_RGB888);
        if (img.isNull() || pixels.len < static_cast<size_t>(iw) * ih * 3) return {};
        for (int y = 0; y < ih; ++y)
            memcpy(img.scanLine(y), pixels.ptr + static_cast<size_t>(y) * iw * 3, static_cast<size_t>(iw) * 3);
    } else if (fmt == GHOSTTY_KITTY_IMAGE_FORMAT_GRAY_ALPHA ||
               fmt == GHOSTTY_KITTY_IMAGE_FORMAT_GRAY) {
        const int bpp = (fmt == GHOSTTY_KITTY_IMAGE_FORMAT_GRAY_ALPHA) ? 2 : 1;
        if (pixels.len < static_cast<size_t>(iw) * ih * bpp) return {};
        img = QImage(iw, ih, QImage::Format_RGBA8888);
        if (img.isNull()) return {};
        for (int y = 0; y < ih; ++y) {
            uchar *dst = img.scanLine(y);
            const uchar *src = pixels.ptr + static_cast<size_t>(y) * iw * bpp;
            for (int x = 0; x < iw; ++x) {
                const uchar g = src[x * bpp];
                const uchar a = (bpp == 2) ? src[x * bpp + 1] : 255;
                dst[x * 4 + 0] = g;
                dst[x * 4 + 1] = g;
                dst[x * 4 + 2] = g;
                dst[x * 4 + 3] = a;
            }
        }
    } else {
        return {};
    }
    if (m_imageCache.size() > 128) m_imageCache.clear();
    m_imageCache.insert(key, img);
    return img;
}

void TerminalWidget::drawImages(QPainter &p, const QVector<ImagePlacement> &images, int layer)
{
    for (const ImagePlacement &pl : images) {
        if (pl.layer != layer) continue;
        if (pl.pixelW == 0 || pl.pixelH == 0) continue;
        const QImage img = imageForPlacement(pl);
        if (img.isNull()) continue;
        const qreal x = kPad + static_cast<qreal>(pl.col) * m_cellW + pl.cellOffX;
        const qreal y = kPad + static_cast<qreal>(pl.row) * m_cellH + pl.cellOffY;
        const QRectF dst(x, y, pl.pixelW, pl.pixelH);
        const qreal sw = pl.sourceW > 0 ? pl.sourceW : img.width();
        const qreal sh = pl.sourceH > 0 ? pl.sourceH : img.height();
        const QRectF src(pl.sourceX, pl.sourceY, sw, sh);
        p.drawImage(dst, img, src);
    }
}

void TerminalWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    if (!m_terminal || !m_renderState) {
        painter.fillRect(rect(), colorOf(defaultBg()));
        return;
    }
    ghostty_render_state_update(m_renderState, m_terminal);

    GhosttyRenderStateColors colors = GHOSTTY_INIT_SIZED(GhosttyRenderStateColors);
    if (ghostty_render_state_get(m_renderState, GHOSTTY_RENDER_STATE_DATA_COLORS, &colors) != GHOSTTY_SUCCESS) {
        colors.background = defaultBg();
        colors.foreground = defaultFg();
        colors.cursor_has_value = false;
    }
    const QColor bgColor = colorOf(colors.background);
    const QColor fgColor = colorOf(colors.foreground);
    const QColor cursorColor = colors.cursor_has_value ? colorOf(colors.cursor) : fgColor;

    const auto images = collectImages();

    painter.fillRect(rect(), bgColor);
    painter.setRenderHint(QPainter::Antialiasing, false);
    drawImages(painter, images, GHOSTTY_IMAGE_LAYER_BELOW_BACKGROUND);

    // Pass 1: cell backgrounds and selection highlight.
    if (m_rowIter) {
        if (ghostty_render_state_get(m_renderState, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR,
                                     &m_rowIter) == GHOSTTY_SUCCESS) {
            while (ghostty_render_state_row_iterator_next(m_rowIter)) {
                qint32 vy = 0;
                if (ghostty_render_state_row_get(m_rowIter, GHOSTTY_RENDER_STATE_ROW_DATA_VIEWPORT_Y, &vy) != GHOSTTY_SUCCESS)
                    continue;
                const int rowY = kPad + vy * m_cellH;
                GhosttyRenderStateRowSelection sel = GHOSTTY_INIT_SIZED(GhosttyRenderStateRowSelection);
                bool hasSel = ghostty_render_state_row_get(m_rowIter, GHOSTTY_RENDER_STATE_ROW_DATA_SELECTION, &sel) == GHOSTTY_SUCCESS;
                if (m_rowCells &&
                    ghostty_render_state_row_get(m_rowIter, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &m_rowCells) == GHOSTTY_SUCCESS) {
                    for (int x = 0; x < m_cols; ++x) {
                        if (ghostty_render_state_row_cells_select(m_rowCells, static_cast<uint16_t>(x)) != GHOSTTY_SUCCESS)
                            continue;
                        GhosttyColorRgb cbg{};
                        const bool hasBg = ghostty_render_state_row_cells_get(
                            m_rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_BG_COLOR, &cbg) == GHOSTTY_SUCCESS;
                        if (hasBg) {
                            const QColor qcbg = colorOf(cbg);
                            if (qcbg != bgColor) {
                                GhosttyStyle style{};
                                if (ghostty_render_state_row_cells_get(m_rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_STYLE, &style) == GHOSTTY_SUCCESS &&
                                    (style.flags & GHOSTTY_STYLE_FLAG_INVERSE)) {
                                    painter.fillRect(kPad + x * m_cellW, rowY, m_cellW, m_cellH, fgColor);
                                } else {
                                    painter.fillRect(kPad + x * m_cellW, rowY, m_cellW, m_cellH, qcbg);
                                }
                            }
                        }
                    }
                }
                if (hasSel) {
                    const int sx = qMax(0, static_cast<int>(sel.start_x));
                    const int ex = qMin(m_cols - 1, static_cast<int>(sel.end_x));
                    if (ex >= sx) {
                        const int x1 = kPad + sx * m_cellW;
                        const int x2 = kPad + (ex + 1) * m_cellW;
                        painter.fillRect(x1, rowY, x2 - x1, m_cellH, QColor(0x89, 0xb4, 0xfa, 70));
                    }
                }
            }
        }
    }

    drawImages(painter, images, GHOSTTY_IMAGE_LAYER_BELOW_TEXT);

    // Pass 2: text and decorations.
    QFont boldFont = m_font;
    boldFont.setBold(true);
    QFont italicFont = m_font;
    italicFont.setItalic(true);
    QFont boldItalicFont = m_font;
    boldItalicFont.setBold(true);
    boldItalicFont.setItalic(true);

    if (m_rowIter && m_rowCells) {
        if (ghostty_render_state_get(m_renderState, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR,
                                     &m_rowIter) == GHOSTTY_SUCCESS) {
            while (ghostty_render_state_row_iterator_next(m_rowIter)) {
                qint32 vy = 0;
                if (ghostty_render_state_row_get(m_rowIter, GHOSTTY_RENDER_STATE_ROW_DATA_VIEWPORT_Y, &vy) != GHOSTTY_SUCCESS)
                    continue;
                if (ghostty_render_state_row_get(m_rowIter, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &m_rowCells) != GHOSTTY_SUCCESS)
                    continue;
                const int rowY = kPad + vy * m_cellH;
                for (int x = 0; x < m_cols; ++x) {
                    if (ghostty_render_state_row_cells_select(m_rowCells, static_cast<uint16_t>(x)) != GHOSTTY_SUCCESS)
                        continue;
                    GhosttyCell raw = 0;
                    ghostty_render_state_row_cells_get(m_rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_RAW, &raw);
                    GhosttyCellWide wide = GHOSTTY_CELL_WIDE_NARROW;
                    ghostty_cell_get(raw, GHOSTTY_CELL_DATA_WIDE, &wide);
                    if (wide == GHOSTTY_CELL_WIDE_SPACER_TAIL || wide == GHOSTTY_CELL_WIDE_SPACER_HEAD)
                        continue;
                    quint32 glen = 0;
                    ghostty_render_state_row_cells_get(m_rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_LEN, &glen);
                    if (glen == 0) continue;
                    if (m_graphemeBuf.size() < static_cast<int>(glen))
                        m_graphemeBuf.resize(static_cast<int>(glen));
                    GhosttyCodepointBuffer cbuf{};
                    cbuf.ptr = m_graphemeBuf.data();
                    cbuf.cap = static_cast<size_t>(m_graphemeBuf.size());
                    cbuf.len = 0;
                    ghostty_render_state_row_cells_get(m_rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_BUF, &cbuf);
                    const QString text = QString::fromUcs4(
                        reinterpret_cast<const char32_t *>(m_graphemeBuf.constData()),
                        static_cast<qsizetype>(qMin<quint32>(glen, static_cast<quint32>(m_graphemeBuf.size()))));
                    if (text.isEmpty()) continue;

                    GhosttyStyle style{};
                    ghostty_render_state_row_cells_get(m_rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_STYLE, &style);
                    if (style.flags & GHOSTTY_STYLE_FLAG_INVISIBLE) continue;

                    GhosttyColorRgb cfg{};
                    GhosttyColorRgb cbg{};
                    QColor fg = colorOf(ghostty_render_state_row_cells_get(
                        m_rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_FG_COLOR, &cfg) == GHOSTTY_SUCCESS ? cfg : colors.foreground);
                    QColor bg = colorOf(ghostty_render_state_row_cells_get(
                        m_rowCells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_BG_COLOR, &cbg) == GHOSTTY_SUCCESS ? cbg : colors.background);
                    if (style.flags & GHOSTTY_STYLE_FLAG_INVERSE) qSwap(fg, bg);
                    if (style.flags & GHOSTTY_STYLE_FLAG_FAINT) fg.setAlpha(150);

                    const bool bold = (style.flags & GHOSTTY_STYLE_FLAG_BOLD) != 0;
                    const bool italic = (style.flags & GHOSTTY_STYLE_FLAG_ITALIC) != 0;
                    if (bold && italic) painter.setFont(boldItalicFont);
                    else if (bold) painter.setFont(boldFont);
                    else if (italic) painter.setFont(italicFont);
                    else painter.setFont(m_font);

                    const qreal x0 = kPad + x * m_cellW;
                    const qreal baseY = rowY + m_baseline;
                    painter.setPen(fg);
                    painter.drawText(QPointF(x0, baseY), text);

                    const int underline = GHOSTTY_STYLE_UNDERLINE(style);
                    if (underline != GHOSTTY_SGR_UNDERLINE_NONE) {
                        QColor uc = fg;
                        if (style.underline_color.tag == GHOSTTY_STYLE_COLOR_RGB)
                            uc = colorOf(style.underline_color.value.rgb);
                        else if (style.underline_color.tag == GHOSTTY_STYLE_COLOR_PALETTE)
                            uc = colorOf(colors.palette[style.underline_color.value.palette]);
                        painter.fillRect(QRectF(x0, baseY + 1, m_cellW, 1), uc);
                    }
                    if (style.flags & GHOSTTY_STYLE_FLAG_STRIKETHROUGH)
                        painter.fillRect(QRectF(x0, rowY + m_cellH * 0.55, m_cellW, 1), fg);
                    if (style.flags & GHOSTTY_STYLE_FLAG_OVERLINE)
                        painter.fillRect(QRectF(x0, rowY, m_cellW, 1), fg);
                }
            }
        }
    }

    // Cursor.
    GhosttyRenderStateCursor cur = GHOSTTY_INIT_SIZED(GhosttyRenderStateCursor);
    if (ghostty_render_state_get(m_renderState, GHOSTTY_RENDER_STATE_DATA_CURSOR, &cur) == GHOSTTY_SUCCESS) {
        m_cursorBlinking = cur.blinking;
        if (cur.visible && cur.viewport_has_value && !(cur.blinking && !m_cursorOn)) {
            const qreal x0 = kPad + cur.viewport_x * m_cellW;
            const qreal y0 = kPad + cur.viewport_y * m_cellH;
            QColor c = cursorColor;
            if (cur.visual_style == GHOSTTY_CURSOR_STYLE_BAR) {
                painter.fillRect(QRectF(x0, y0, 2, m_cellH), c);
            } else if (cur.visual_style == GHOSTTY_CURSOR_STYLE_UNDERLINE) {
                painter.fillRect(QRectF(x0, y0 + m_cellH - 2, m_cellW, 2), c);
            } else if (cur.visual_style == GHOSTTY_CURSOR_STYLE_BLOCK_HOLLOW) {
                painter.setPen(QPen(c, 1));
                painter.setBrush(Qt::NoBrush);
                painter.drawRect(QRectF(x0 + 0.5, y0 + 0.5, m_cellW - 1, m_cellH - 1));
            } else {
                c.setAlpha(190);
                painter.fillRect(QRectF(x0, y0, m_cellW, m_cellH), c);
            }
        }
    }

    drawImages(painter, images, GHOSTTY_IMAGE_LAYER_ABOVE_TEXT);
}
