#pragma once

#include <QWidget>
#include <QImage>
#include <QHash>
#include <QPoint>
#include <QTimer>
#include <QVector>
#include <ghostty/vt.h>

class PtyProcess;

class TerminalWidget : public QWidget {
    Q_OBJECT
public:
    explicit TerminalWidget(QWidget *parent = nullptr);
    ~TerminalWidget() override;

    bool startShell(const QString &program = QString(),
                    const QStringList &args = {}, const QString &cwd = QString());
    void copySelection();
    void pasteClipboard();
    void clearSelection();

signals:
    void titleChanged(const QString &title);
    void processExited(int code);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    struct ImagePlacement {
        int layer = 0;
        int z = 0;
        int col = 0;
        int row = 0;
        quint32 imageId = 0;
        quint64 generation = 0;
        quint32 pixelW = 0;
        quint32 pixelH = 0;
        quint32 cellOffX = 0;
        quint32 cellOffY = 0;
        quint32 sourceX = 0;
        quint32 sourceY = 0;
        quint32 sourceW = 0;
        quint32 sourceH = 0;
    };

    void initTerminal();
    void initFont();
    void setupCallbacks();
    void feedData(const QByteArray &data);
    void updateTerminalSize();
    void writePty(const QByteArray &data);
    void encodeKey(QKeyEvent *event, GhosttyKeyAction action);
    void setSelectionByViewport(const QPoint &a, const QPoint &b);
    QPoint cellAt(const QPointF &pos) const;
    QImage imageForPlacement(const ImagePlacement &p);
    QVector<ImagePlacement> collectImages();
    void drawImages(QPainter &p, const QVector<ImagePlacement> &images, int layer);
    QColor colorOf(GhosttyColorRgb c) const;

    static void onWritePty(GhosttyTerminal terminal, void *userdata,
                           const uint8_t *data, size_t len);
    static void onTitleChanged(GhosttyTerminal terminal, void *userdata);
    static void onBell(GhosttyTerminal terminal, void *userdata);

    PtyProcess *m_pty = nullptr;
    GhosttyTerminal m_terminal = nullptr;
    GhosttyRenderState m_renderState = nullptr;
    GhosttyKeyEncoder m_keyEncoder = nullptr;
    GhosttyKeyEvent m_keyEvent = nullptr;
    GhosttyRenderStateRowIterator m_rowIter = nullptr;
    GhosttyRenderStateRowCells m_rowCells = nullptr;
    GhosttyRenderStateImageIterator m_imageIter = nullptr;

    QFont m_font;
    int m_cellW = 9;
    int m_cellH = 18;
    int m_baseline = 14;
    int m_cols = 80;
    int m_rows = 24;

    static constexpr int kPad = 6;

    QString m_pendingTitle;
    bool m_titleDirty = false;

    QHash<quint64, QImage> m_imageCache;

    bool m_selecting = false;
    QPoint m_selStart;
    QPoint m_selEnd;

    QTimer m_blinkTimer;
    bool m_cursorOn = true;
    bool m_cursorBlinking = false;

    QVector<quint32> m_graphemeBuf;
};
