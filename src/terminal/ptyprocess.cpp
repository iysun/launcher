#include "ptyprocess.h"

#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QStandardPaths>
#include <QDebug>
#include <algorithm>

#ifdef Q_OS_WIN

namespace {

using PfnCreatePseudoConsole = HRESULT (WINAPI *)(COORD, HANDLE, HANDLE, DWORD, HPCON *);
using PfnResizePseudoConsole = HRESULT (WINAPI *)(HPCON, COORD);
using PfnClosePseudoConsole = void (WINAPI *)(HPCON);

struct ConptyApi {
    PfnCreatePseudoConsole create = nullptr;
    PfnResizePseudoConsole resize = nullptr;
    PfnClosePseudoConsole close = nullptr;
};

// 优先加载 exe 旁的 conpty.dll / OpenConsole.exe（新版 Microsoft ConPTY），
// 系统自带 conhost 会吞掉 Kitty graphics 等 APC 序列。
const ConptyApi &conptyApi()
{
    static const ConptyApi api = [] {
        ConptyApi out;
#ifdef Q_OS_WIN
        wchar_t exePath[MAX_PATH] = {};
        const DWORD n = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        if (n > 0) {
            std::wstring path(exePath, n);
            const size_t slash = path.find_last_of(L"\\/");
            if (slash != std::wstring::npos) {
                path.resize(slash + 1);
                path += L"conpty.dll";
                HMODULE mod = LoadLibraryW(path.c_str());
                if (mod) {
                    out.create = reinterpret_cast<PfnCreatePseudoConsole>(
                        reinterpret_cast<void *>(GetProcAddress(mod, "CreatePseudoConsole")));
                    out.resize = reinterpret_cast<PfnResizePseudoConsole>(
                        reinterpret_cast<void *>(GetProcAddress(mod, "ResizePseudoConsole")));
                    out.close = reinterpret_cast<PfnClosePseudoConsole>(
                        reinterpret_cast<void *>(GetProcAddress(mod, "ClosePseudoConsole")));
                }
            }
        }
#endif
        if (!out.create || !out.resize || !out.close) {
            out.create = &CreatePseudoConsole;
            out.resize = &ResizePseudoConsole;
            out.close = &ClosePseudoConsole;
        }
        return out;
    }();
    return api;
}

QString defaultShell()
{
    const QString env = qEnvironmentVariable("LTERM_SHELL");
    if (!env.isEmpty() && QFileInfo::exists(env)) return env;

    const QString pwsh = QStandardPaths::findExecutable(QStringLiteral("pwsh.exe"));
    if (!pwsh.isEmpty()) return pwsh;
    const QString powershell = QStandardPaths::findExecutable(QStringLiteral("powershell.exe"));
    if (!powershell.isEmpty()) return powershell;
    return QStandardPaths::findExecutable(QStringLiteral("cmd.exe"));
}

QString quoteWinArg(const QString &arg)
{
    if (arg.isEmpty()) return QStringLiteral("\"\"");
    if (!arg.contains(QLatin1Char(' ')) && !arg.contains(QLatin1Char('\t')) &&
        !arg.contains(QLatin1Char('"'))) {
        return arg;
    }
    QString out = QStringLiteral("\"");
    int backslashes = 0;
    for (QChar c : arg) {
        if (c == QLatin1Char('\\')) {
            ++backslashes;
        } else if (c == QLatin1Char('"')) {
            out += QString(backslashes * 2 + 1, QLatin1Char('\\'));
            out += c;
            backslashes = 0;
        } else {
            out += QString(backslashes, QLatin1Char('\\'));
            out += c;
            backslashes = 0;
        }
    }
    out += QString(backslashes * 2, QLatin1Char('\\'));
    out += QLatin1Char('"');
    return out;
}

}  // namespace

PtyProcess::PtyProcess(QObject *parent) : QObject(parent) {}

PtyProcess::~PtyProcess()
{
    shutdown();
}

bool PtyProcess::start(int cols, int rows, const QString &program,
                       const QStringList &args, const QString &cwd)
{
    shutdown();
    m_stopping = false;

    QString shell = program.isEmpty() ? defaultShell() : program;
    if (shell.isEmpty()) return false;
    QStringList shellArgs = args;
    if (program.isEmpty() && shellArgs.isEmpty()) {
        const QString base = QFileInfo(shell).fileName().toLower();
        if (base.startsWith(QStringLiteral("pwsh")) || base.startsWith(QStringLiteral("powershell")))
            shellArgs << QStringLiteral("-NoLogo");
    }

    HANDLE inRead = nullptr, inWrite = nullptr;
    HANDLE outRead = nullptr, outWrite = nullptr;
    if (!CreatePipe(&inRead, &inWrite, nullptr, 0)) return false;
    if (!CreatePipe(&outRead, &outWrite, nullptr, 0)) {
        CloseHandle(inRead);
        CloseHandle(inWrite);
        return false;
    }

    HPCON hpc = nullptr;
    COORD size{static_cast<SHORT>(qMax(1, cols)), static_cast<SHORT>(qMax(1, rows))};
    HRESULT hr = conptyApi().create(size, inRead, outWrite, 0, &hpc);
    CloseHandle(inRead);
    CloseHandle(outWrite);
    if (FAILED(hr) || !hpc) {
        CloseHandle(inWrite);
        CloseHandle(outRead);
        return false;
    }

    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    auto *attr = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(HeapAlloc(GetProcessHeap(), 0, attrSize));
    if (!attr || !InitializeProcThreadAttributeList(attr, 1, 0, &attrSize)) {
        if (attr) HeapFree(GetProcessHeap(), 0, attr);
        conptyApi().close(hpc);
        CloseHandle(inWrite);
        CloseHandle(outRead);
        return false;
    }
    if (!UpdateProcThreadAttribute(attr, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                   hpc, sizeof(hpc), nullptr, nullptr)) {
        DeleteProcThreadAttributeList(attr);
        HeapFree(GetProcessHeap(), 0, attr);
        conptyApi().close(hpc);
        CloseHandle(inWrite);
        CloseHandle(outRead);
        return false;
    }

    QString cmdLine = quoteWinArg(shell);
    for (const QString &a : shellArgs) cmdLine += QLatin1Char(' ') + quoteWinArg(a);
    std::wstring cmdW = cmdLine.toStdWString();
    QString workDir = cwd.isEmpty() ? QDir::homePath() : cwd;
    std::wstring cwdW = QDir::toNativeSeparators(workDir).toStdWString();

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(STARTUPINFOEXW);
    si.lpAttributeList = attr;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, cmdW.data(), nullptr, nullptr, FALSE,
                                   EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                   cwdW.empty() ? nullptr : cwdW.data(),
                                   &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(attr);
    HeapFree(GetProcessHeap(), 0, attr);
    if (!ok) {
        qWarning() << "PtyProcess: CreateProcess failed:" << GetLastError();
        conptyApi().close(hpc);
        CloseHandle(inWrite);
        CloseHandle(outRead);
        return false;
    }
    CloseHandle(pi.hThread);

    m_hpc = hpc;
    m_hInWrite = inWrite;
    m_hOutRead = outRead;
    m_hProcess = pi.hProcess;
    m_reader = std::thread([this] { readerLoop(); });
    return true;
}

void PtyProcess::readerLoop()
{
    HANDLE outRead = m_hOutRead;
    HANDLE proc = m_hProcess;
    char buf[16384];
    for (;;) {
        DWORD n = 0;
        const BOOL ok = ReadFile(outRead, buf, sizeof(buf), &n, nullptr);
        if (!ok || n == 0) break;
        QByteArray data(buf, static_cast<int>(n));
        QMetaObject::invokeMethod(this, [this, data] {
            if (!m_stopping) emit dataReceived(data);
        }, Qt::QueuedConnection);
    }
    DWORD code = 0;
    if (proc) {
        WaitForSingleObject(proc, 500);
        GetExitCodeProcess(proc, &code);
    }
    QMetaObject::invokeMethod(this, [this, code] {
        if (!m_stopping) emit exited(static_cast<int>(code));
    }, Qt::QueuedConnection);
}

void PtyProcess::write(const QByteArray &data)
{
    if (data.isEmpty()) return;
    std::lock_guard<std::mutex> lock(m_writeMutex);
    if (!m_hInWrite) return;
    const char *p = data.constData();
    size_t left = static_cast<size_t>(data.size());
    while (left > 0) {
        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>(qMin<size_t>(left, 8192));
        if (!WriteFile(m_hInWrite, p, chunk, &written, nullptr) || written == 0) break;
        p += written;
        left -= written;
    }
}

void PtyProcess::resize(int cols, int rows)
{
    if (!m_hpc) return;
    COORD size{static_cast<SHORT>(qMax(1, cols)), static_cast<SHORT>(qMax(1, rows))};
    conptyApi().resize(m_hpc, size);
}

void PtyProcess::shutdown()
{
    m_stopping = true;
    HANDLE proc = m_hProcess;
    m_hProcess = nullptr;
    if (proc) {
        TerminateProcess(proc, 0);
        WaitForSingleObject(proc, 1000);
    }
    if (m_hpc) {
        conptyApi().close(m_hpc);
        m_hpc = nullptr;
    }
    if (m_hInWrite) {
        CloseHandle(m_hInWrite);
        m_hInWrite = nullptr;
    }
    if (m_hOutRead) {
        CloseHandle(m_hOutRead);
        m_hOutRead = nullptr;
    }
    if (m_reader.joinable()) m_reader.join();
    if (proc) CloseHandle(proc);
}

bool PtyProcess::isRunning() const
{
    return m_hProcess != nullptr && WaitForSingleObject(m_hProcess, 0) == WAIT_TIMEOUT;
}

#else

PtyProcess::PtyProcess(QObject *parent) : QObject(parent) {}
PtyProcess::~PtyProcess() {}
bool PtyProcess::start(int, int, const QString &, const QStringList &, const QString &) { return false; }
void PtyProcess::write(const QByteArray &) {}
void PtyProcess::resize(int, int) {}
void PtyProcess::shutdown() {}
bool PtyProcess::isRunning() const { return false; }

#endif
