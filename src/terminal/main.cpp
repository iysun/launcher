#include "terminalwindow.h"
#include "terminalwidget.h"

#include <QApplication>
#include <QDir>
#include <QIcon>
#include <QScreen>
#include <QTimer>

namespace {

QIcon makeTerminalIcon()
{
    QIcon icon;
    for (const char *name : {":/icons/lterm-16.png", ":/icons/lterm-24.png",
                             ":/icons/lterm-32.png", ":/icons/lterm-48.png",
                             ":/icons/lterm-64.png", ":/icons/lterm-128.png",
                             ":/icons/lterm-256.png"})
        icon.addFile(QString::fromLatin1(name));
    return icon;
}

}  // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("lterm"));
    app.setApplicationDisplayName(QStringLiteral("lterm"));
    app.setWindowIcon(makeTerminalIcon());

    QString program;
    QStringList args;
    const QString cwd = QDir::homePath();
    QStringList raw = app.arguments();
    raw.removeFirst();
    if (!raw.isEmpty()) {
        int i = 0;
        if (raw.at(i) == QStringLiteral("--")) {
            ++i;
        } else if (raw.at(i) == QStringLiteral("-e")) {
            ++i;
        }
        if (i < raw.size()) {
            program = raw.at(i);
            args = raw.mid(i + 1);
        }
    }

    TerminalWindow window;
    window.resize(980, 640);
    if (QScreen *screen = QGuiApplication::primaryScreen()) {
        const QRect avail = screen->availableGeometry();
        window.move(avail.center() - window.rect().center());
    }
    window.show();
    window.terminal()->setFocus();
    QTimer::singleShot(0, &window, [&window, program, args, cwd] {
        window.startShell(program, args, cwd);
    });
    return app.exec();
}
