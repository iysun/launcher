#pragma once
#include <QHash>
#include <QPixmap>
#include <QTimer>
#include <QVector>
#include <QWidget>

// Windows 工作区切换/移动时在屏幕中央短暂弹出的 GNOME Alt+Tab 风格窗口切换列表：
// 列出当前（切换后）工作区的窗口，顺序与任务栏一致，当前窗口高亮；不覆盖任务栏、不抢焦点。
class WorkspaceSwitcher : public QWidget {
public:
    explicit WorkspaceSwitcher(QWidget *parent = nullptr);
    ~WorkspaceSwitcher() override;

    // next: J/下一个；moveWindow: Shift+J/K 把当前窗口移到目标工作区并跟随
    void handleKey(bool next, bool moveWindow);
    // Win+H/L、Win+Shift+H/L 后弹出当前窗口图标列表（当前窗口高亮）
    void showWindowList();

protected:
    void paintEvent(QPaintEvent *e) override;

private:
    struct Item {
        quintptr hwnd = 0;
        QPixmap icon;
    };

    void loadAndShow();
    QPixmap iconFor(const QString &exePath);

    QVector<Item> m_items;
    QHash<QString, QPixmap> m_iconCache;
    QTimer m_hideTimer;
    int m_tile = 56;
    int m_active = -1;
    int m_gen = 0;
    bool m_comInit = false;
};
