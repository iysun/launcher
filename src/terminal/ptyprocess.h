#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QByteArray>
#include <atomic>
#include <mutex>
#include <thread>

#ifdef Q_OS_WIN
#include <windows.h>
#include <wincon.h>
#endif

// 独立进程的 ConPTY 客户端：负责启动 shell、转发输入输出与窗口尺寸变化。
class PtyProcess : public QObject {
    Q_OBJECT
public:
    explicit PtyProcess(QObject *parent = nullptr);
    ~PtyProcess() override;

    bool start(int cols, int rows, const QString &program = QString(),
               const QStringList &args = {}, const QString &cwd = QString());
    void write(const QByteArray &data);
    void resize(int cols, int rows);
    void shutdown();
    bool isRunning() const;

signals:
    void dataReceived(const QByteArray &data);
    void exited(int code);

private:
    void readerLoop();

#ifdef Q_OS_WIN
    HPCON m_hpc = nullptr;
    HANDLE m_hInWrite = nullptr;
    HANDLE m_hOutRead = nullptr;
    HANDLE m_hProcess = nullptr;
#endif
    std::thread m_reader;
    std::atomic<bool> m_stopping{false};
    std::mutex m_writeMutex;
};
