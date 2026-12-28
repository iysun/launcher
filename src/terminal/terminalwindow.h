#pragma once

#include <QWidget>
#include <QString>
#include <QStringList>

class TerminalWidget;
class TitleBar;

// 顶层终端窗口：无系统标题栏，顶部为自绘标题栏，窗口边缘仍可拖拽缩放。
class TerminalWindow : public QWidget {
    Q_OBJECT
public:
    explicit TerminalWindow(QWidget *parent = nullptr);
    ~TerminalWindow() override;

    TerminalWidget *terminal() const { return m_terminal; }
    bool startShell(const QString &program = QString(),
                    const QStringList &args = {}, const QString &cwd = QString());

protected:
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
    void changeEvent(QEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    void applyTitle(const QString &terminalTitle);
    void toggleMaximize();
    void beginMove();

    TitleBar *m_titleBar = nullptr;
    TerminalWidget *m_terminal = nullptr;
};
