#include "pty.h"

#include "i18n.h"

#include "uiutil.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QMetaObject>
#include <QPointer>
#include <QRandomGenerator>

#include <atomic>
#include <thread>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <shellapi.h>
#else
#  include <QSocketNotifier>
#  include <csignal>
#  include <fcntl.h>
#  include <sys/ioctl.h>
#  include <sys/wait.h>
#  include <termios.h>
#  include <unistd.h>
#  if defined(Q_OS_MACOS)
#    include <util.h>
#  else
#    include <pty.h>
#  endif
#endif

#ifdef Q_OS_WIN
// ---------------------------------------------------------------- ConPTY (загрузка по имени — работает и со старыми заголовками MinGW)

namespace {

using HPCON_ = void *;
using CreatePseudoConsoleFn = HRESULT(WINAPI *)(COORD, HANDLE, HANDLE, DWORD, HPCON_ *);
using ResizePseudoConsoleFn = HRESULT(WINAPI *)(HPCON_, COORD);
using ClosePseudoConsoleFn = void(WINAPI *)(HPCON_);
constexpr DWORD_PTR kAttrPseudoConsole = 0x00020016; // PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE

struct ConPtyApi
{
    CreatePseudoConsoleFn create = nullptr;
    ResizePseudoConsoleFn resize = nullptr;
    ClosePseudoConsoleFn close = nullptr;
    bool ok() const { return create && resize && close; }
};

const ConPtyApi &conpty()
{
    static const ConPtyApi api = [] {
        ConPtyApi a;
        if (HMODULE k = GetModuleHandleW(L"kernel32.dll")) {
            a.create = reinterpret_cast<CreatePseudoConsoleFn>(reinterpret_cast<void *>(GetProcAddress(k, "CreatePseudoConsole")));
            a.resize = reinterpret_cast<ResizePseudoConsoleFn>(reinterpret_cast<void *>(GetProcAddress(k, "ResizePseudoConsole")));
            a.close = reinterpret_cast<ClosePseudoConsoleFn>(reinterpret_cast<void *>(GetProcAddress(k, "ClosePseudoConsole")));
        }
        return a;
    }();
    return api;
}

std::wstring quoteArg(const std::wstring &a)
{
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos)
        return a;
    std::wstring r = L"\"";
    int bs = 0;
    for (wchar_t c : a) {
        if (c == L'\\') {
            ++bs;
        } else if (c == L'"') {
            r.append(size_t(bs * 2 + 1), L'\\');
            r += L'"';
            bs = 0;
        } else {
            r.append(size_t(bs), L'\\');
            r += c;
            bs = 0;
        }
    }
    r.append(size_t(bs * 2), L'\\');
    r += L'"';
    return r;
}

std::wstring commandLine(const QString &program, const QStringList &args)
{
    std::wstring cmd = quoteArg(QDir::toNativeSeparators(program).toStdWString());
    for (const QString &a : args)
        cmd += L" " + quoteArg(a.toStdWString());
    return cmd;
}

struct ConPtySession
{
    HPCON_ hpc = nullptr;
    HANDLE input = nullptr;  // пишем сюда
    HANDLE output = nullptr; // читаем отсюда
    PROCESS_INFORMATION pi{};

    bool start(const std::wstring &cmd, const std::wstring &cwd, int cols, int rows, QString *err)
    {
        const ConPtyApi &api = conpty();
        if (!api.ok()) {
            if (err)
                *err = L("Встроенный терминал требует Windows 10 версии 1809 или новее.");
            return false;
        }
        HANDLE inRead = nullptr, outWrite = nullptr;
        if (!CreatePipe(&inRead, &input, nullptr, 0) || !CreatePipe(&output, &outWrite, nullptr, 0)) {
            if (err)
                *err = L("Не удалось создать каналы терминала");
            return false;
        }
        const COORD size{SHORT(qMax(2, cols)), SHORT(qMax(2, rows))};
        if (FAILED(api.create(size, inRead, outWrite, 0, &hpc))) {
            CloseHandle(inRead);
            CloseHandle(outWrite);
            if (err)
                *err = L("Не удалось создать псевдоконсоль");
            return false;
        }
        CloseHandle(inRead);
        CloseHandle(outWrite);

        SIZE_T attrSize = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
        std::vector<char> attrBuf(attrSize);
        auto *attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
        InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize);
        UpdateProcThreadAttribute(attrs, 0, kAttrPseudoConsole, hpc, sizeof(HPCON_), nullptr, nullptr);

        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(STARTUPINFOEXW);
        // Если у нашего процесса перенаправлены stdout/stderr (запуск из Qt Creator),
        // оболочка иначе подключилась бы к ним, а не к псевдоконсоли.
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = nullptr;
        si.StartupInfo.hStdOutput = nullptr;
        si.StartupInfo.hStdError = nullptr;
        si.lpAttributeList = attrs;
        std::wstring cmdMutable = cmd;
        const BOOL ok = CreateProcessW(nullptr, cmdMutable.data(), nullptr, nullptr, FALSE,
                                       EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, nullptr,
                                       cwd.empty() ? nullptr : cwd.c_str(), &si.StartupInfo, &pi);
        DeleteProcThreadAttributeList(attrs);
        if (!ok) {
            if (err)
                *err = L("Не удалось запустить %1 (код %2)").arg(QString::fromStdWString(cmd)).arg(GetLastError());
            api.close(hpc);
            hpc = nullptr;
            return false;
        }
        return true;
    }

    void resize(int cols, int rows)
    {
        if (hpc)
            conpty().resize(hpc, COORD{SHORT(qMax(2, cols)), SHORT(qMax(2, rows))});
    }

    // Ждёт завершения процесса и закрывает консоль (это прерывает чтение вывода)
    DWORD waitAndClose()
    {
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        if (hpc) {
            conpty().close(hpc);
            hpc = nullptr;
        }
        return code;
    }

    void cleanup()
    {
        if (pi.hProcess)
            CloseHandle(pi.hProcess);
        if (pi.hThread)
            CloseHandle(pi.hThread);
        if (input)
            CloseHandle(input);
        if (output)
            CloseHandle(output);
        pi = {};
        input = output = nullptr;
    }
};

bool writeAll(HANDLE h, const char *data, DWORD size)
{
    while (size > 0) {
        DWORD n = 0;
        if (!WriteFile(h, data, size, &n, nullptr))
            return false;
        data += n;
        size -= n;
    }
    return true;
}

} // namespace

struct PtyProcess::Impl
{
    PtyProcess *q = nullptr;
    bool elevated = false;
    ConPtySession pty;
    HANDLE helper = nullptr;                                   // процесс-посредник
    HANDLE pipeIn = nullptr, pipeOut = nullptr, pipeCtl = nullptr; // каналы к посреднику
    std::thread reader, waiter;
    std::atomic<bool> running{false};

    void startReader(HANDLE h)
    {
        QPointer<PtyProcess> guard(q);
        reader = std::thread([this, h, guard] {
            char buf[16384];
            DWORD n = 0;
            while (ReadFile(h, buf, sizeof(buf), &n, nullptr) && n > 0) {
                const QByteArray chunk(buf, int(n));
                QMetaObject::invokeMethod(q, [guard, chunk] {
                    if (guard)
                        emit guard->output(chunk);
                }, Qt::QueuedConnection);
            }
        });
    }
};

PtyProcess::PtyProcess(QObject *parent)
    : QObject(parent)
    , d(new Impl)
{
    d->q = this;
}

PtyProcess::~PtyProcess()
{
    terminate();
    if (d->waiter.joinable())
        d->waiter.join();
    if (d->reader.joinable())
        d->reader.join();
    d->pty.cleanup();
    for (HANDLE h : {d->pipeIn, d->pipeOut, d->pipeCtl, d->helper}) {
        if (h)
            CloseHandle(h);
    }
}

bool PtyProcess::elevationSupported()
{
    return true;
}

bool PtyProcess::start(const QString &program, const QStringList &args, const QString &cwd, int cols, int rows,
                       bool elevated, QString *err)
{
    d->elevated = elevated;
    const std::wstring wcwd = QDir::toNativeSeparators(cwd).toStdWString();
    QPointer<PtyProcess> guard(this);
    if (!elevated) {
        if (!d->pty.start(commandLine(program, args), wcwd, cols, rows, err))
            return false;
        d->running = true;
        d->startReader(d->pty.output);
        d->waiter = std::thread([this, guard] {
            const DWORD code = d->pty.waitAndClose();
            if (d->reader.joinable())
                d->reader.join();
            d->running = false;
            QMetaObject::invokeMethod(qApp, [guard, code] {
                if (guard)
                    emit guard->finished(int(code));
            }, Qt::QueuedConnection);
        });
        return true;
    }

    // ---- от имени администратора: каналы + повышенный посредник
    const QString base = QStringLiteral("\\\\.\\pipe\\explorer2-pty-%1-%2")
                             .arg(GetCurrentProcessId())
                             .arg(QRandomGenerator::system()->generate64(), 0, 16);
    const auto makePipe = [](const QString &name, DWORD dir) {
        return CreateNamedPipeW(reinterpret_cast<LPCWSTR>(name.utf16()), dir | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0, nullptr);
    };
    d->pipeIn = makePipe(base + QStringLiteral("-in"), PIPE_ACCESS_OUTBOUND);
    d->pipeOut = makePipe(base + QStringLiteral("-out"), PIPE_ACCESS_INBOUND);
    d->pipeCtl = makePipe(base + QStringLiteral("-ctl"), PIPE_ACCESS_OUTBOUND);
    if (d->pipeIn == INVALID_HANDLE_VALUE || d->pipeOut == INVALID_HANDLE_VALUE || d->pipeCtl == INVALID_HANDLE_VALUE) {
        if (err)
            *err = L("Не удалось создать каналы для терминала администратора");
        return false;
    }

    QStringList helperArgs = {QStringLiteral("--pty-helper"), base, QString::number(cols), QString::number(rows),
                              QDir::toNativeSeparators(cwd), QDir::toNativeSeparators(program)};
    helperArgs << args;
    std::wstring params;
    for (const QString &a : std::as_const(helperArgs))
        params += quoteArg(a.toStdWString()) + L" ";
    const std::wstring exe = launchCommandPath().toStdWString(); // из Store — через псевдоним (allowElevation)
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) {
        if (err)
            *err = GetLastError() == ERROR_CANCELLED ? L("Запуск от имени администратора отменён")
                                                     : L("Не удалось запустить терминал от имени администратора");
        return false;
    }
    d->helper = sei.hProcess;
    d->running = true;

    d->waiter = std::thread([this, guard] {
        // Если посредник завершится, не подключившись, ConnectNamedPipe ждал бы вечно:
        // сторож отменяет синхронное ожидание этого потока. У сторожа свои копии описателей.
        auto connectedFlag = std::make_shared<std::atomic<bool>>(false);
        HANDLE self = nullptr, helperDup = nullptr;
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self, 0, FALSE, DUPLICATE_SAME_ACCESS);
        DuplicateHandle(GetCurrentProcess(), d->helper, GetCurrentProcess(), &helperDup, 0, FALSE, DUPLICATE_SAME_ACCESS);
        std::thread([self, helperDup, connectedFlag] {
            WaitForSingleObject(helperDup, INFINITE);
            if (!connectedFlag->load())
                CancelSynchronousIo(self);
            CloseHandle(self);
            CloseHandle(helperDup);
        }).detach();

        bool connected = true;
        for (HANDLE h : {d->pipeIn, d->pipeOut, d->pipeCtl}) {
            if (!ConnectNamedPipe(h, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) {
                connected = false;
                break;
            }
        }
        connectedFlag->store(true);
        if (connected) {
            d->startReader(d->pipeOut);
            WaitForSingleObject(d->helper, INFINITE);
            if (d->reader.joinable())
                d->reader.join();
        }
        DWORD code = 0;
        GetExitCodeProcess(d->helper, &code);
        d->running = false;
        QMetaObject::invokeMethod(qApp, [guard, code] {
            if (guard)
                emit guard->finished(int(code));
        }, Qt::QueuedConnection);
    });
    return true;
}

void PtyProcess::write(const QByteArray &data)
{
    if (!d->running)
        return;
    HANDLE h = d->elevated ? d->pipeIn : d->pty.input;
    if (h)
        writeAll(h, data.constData(), DWORD(data.size()));
}

void PtyProcess::resize(int cols, int rows)
{
    if (!d->running)
        return;
    if (d->elevated) {
        const QByteArray msg = QByteArray::number(cols) + ' ' + QByteArray::number(rows) + '\n';
        if (d->pipeCtl)
            writeAll(d->pipeCtl, msg.constData(), DWORD(msg.size()));
    } else {
        d->pty.resize(cols, rows);
    }
}

void PtyProcess::terminate()
{
    if (!d->running)
        return;
    if (d->elevated) {
        // Посредник завершит оболочку, когда закроется входной канал
        if (d->pipeIn) {
            DisconnectNamedPipe(d->pipeIn);
            DisconnectNamedPipe(d->pipeCtl);
        }
    } else if (d->pty.pi.hProcess) {
        TerminateProcess(d->pty.pi.hProcess, 1);
    }
}

bool PtyProcess::isRunning() const
{
    return d->running;
}

// ---------------------------------------------------------------- посредник (повышенный процесс)

int runPtyHelper(int argc, char *argv[])
{
    Q_UNUSED(argv)
    int wargc = 0;
    LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (!wargv || wargc < 7 || argc < 2)
        return 2;
    const std::wstring base = wargv[2];
    const int cols = _wtoi(wargv[3]);
    const int rows = _wtoi(wargv[4]);
    const std::wstring cwd = wargv[5];
    std::wstring cmd = quoteArg(wargv[6]);
    for (int i = 7; i < wargc; ++i)
        cmd += L" " + quoteArg(wargv[i]);
    LocalFree(wargv);

    const auto open = [&](const wchar_t *suffix, DWORD access) {
        const std::wstring name = base + suffix;
        for (int i = 0; i < 50; ++i) {
            HANDLE h = CreateFileW(name.c_str(), access, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE)
                return h;
            WaitNamedPipeW(name.c_str(), 200);
        }
        return INVALID_HANDLE_VALUE;
    };
    HANDLE in = open(L"-in", GENERIC_READ);
    HANDLE out = open(L"-out", GENERIC_WRITE);
    HANDLE ctl = open(L"-ctl", GENERIC_READ);
    if (in == INVALID_HANDLE_VALUE || out == INVALID_HANDLE_VALUE || ctl == INVALID_HANDLE_VALUE)
        return 3;

    ConPtySession pty;
    QString err;
    if (!pty.start(cmd, cwd, cols, rows, &err)) {
        const QByteArray msg = "\r\n" + err.toUtf8() + "\r\n";
        writeAll(out, msg.constData(), DWORD(msg.size()));
        return 4;
    }
    std::thread toPty([&] {
        char buf[4096];
        DWORD n = 0;
        while (ReadFile(in, buf, sizeof(buf), &n, nullptr) && n > 0)
            writeAll(pty.input, buf, n);
        // Окно закрыли — завершаем оболочку
        TerminateProcess(pty.pi.hProcess, 1);
    });
    std::thread fromPty([&] {
        char buf[16384];
        DWORD n = 0;
        while (ReadFile(pty.output, buf, sizeof(buf), &n, nullptr) && n > 0) {
            if (!writeAll(out, buf, n))
                break;
        }
    });
    std::thread control([&] {
        std::string line;
        char c;
        DWORD n = 0;
        while (ReadFile(ctl, &c, 1, &n, nullptr) && n == 1) {
            if (c != '\n') {
                line += c;
                continue;
            }
            int w = 0, h = 0;
            if (sscanf(line.c_str(), "%d %d", &w, &h) == 2)
                pty.resize(w, h);
            line.clear();
        }
    });
    const DWORD code = pty.waitAndClose();
    fromPty.join();
    CloseHandle(out);
    // Остальные потоки ждут данных от родителя — просто выходим
    toPty.detach();
    control.detach();
    ExitProcess(code);
    return int(code);
}

#else
// ---------------------------------------------------------------- forkpty

struct PtyProcess::Impl
{
    int master = -1;
    pid_t pid = -1;
    QSocketNotifier *notifier = nullptr;
};

PtyProcess::PtyProcess(QObject *parent)
    : QObject(parent)
    , d(new Impl)
{
}

PtyProcess::~PtyProcess()
{
    terminate();
    if (d->master >= 0)
        ::close(d->master);
}

bool PtyProcess::elevationSupported()
{
    return false;
}

bool PtyProcess::start(const QString &program, const QStringList &args, const QString &cwd, int cols, int rows,
                       bool elevated, QString *err)
{
    if (elevated) {
        if (err)
            *err = L("Запуск от имени администратора доступен только в Windows");
        return false;
    }
    winsize ws{};
    ws.ws_col = static_cast<unsigned short>(qMax(2, cols));
    ws.ws_row = static_cast<unsigned short>(qMax(2, rows));
    QList<QByteArray> argBytes;
    argBytes << QFile::encodeName(program);
    for (const QString &a : args)
        argBytes << a.toLocal8Bit();
    const QByteArray dir = QFile::encodeName(cwd);

    const pid_t pid = forkpty(&d->master, nullptr, nullptr, &ws);
    if (pid < 0) {
        if (err)
            *err = L("Не удалось создать псевдотерминал");
        return false;
    }
    if (pid == 0) {
        if (!dir.isEmpty())
            if (chdir(dir.constData()) != 0) {
            }
        setenv("TERM", "xterm-256color", 1);
        std::vector<char *> argv;
        for (QByteArray &a : argBytes)
            argv.push_back(a.data());
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    d->pid = pid;
    fcntl(d->master, F_SETFL, fcntl(d->master, F_GETFL) | O_NONBLOCK);
    d->notifier = new QSocketNotifier(d->master, QSocketNotifier::Read, this);
    connect(d->notifier, &QSocketNotifier::activated, this, [this] {
        char buf[16384];
        for (;;) {
            const ssize_t n = ::read(d->master, buf, sizeof(buf));
            if (n > 0) {
                emit output(QByteArray(buf, int(n)));
                continue;
            }
            if (n < 0 && errno == EAGAIN)
                return;
            // EOF/EIO — процесс завершился
            d->notifier->setEnabled(false);
            int status = 0;
            waitpid(d->pid, &status, 0);
            d->pid = -1;
            emit finished(WIFEXITED(status) ? WEXITSTATUS(status) : 1);
            return;
        }
    });
    return true;
}

void PtyProcess::write(const QByteArray &data)
{
    if (d->master < 0)
        return;
    const char *p = data.constData();
    qint64 left = data.size();
    while (left > 0) {
        const ssize_t n = ::write(d->master, p, size_t(left));
        if (n <= 0) {
            if (errno == EAGAIN)
                continue;
            return;
        }
        p += n;
        left -= n;
    }
}

void PtyProcess::resize(int cols, int rows)
{
    if (d->master < 0)
        return;
    winsize ws{};
    ws.ws_col = static_cast<unsigned short>(qMax(2, cols));
    ws.ws_row = static_cast<unsigned short>(qMax(2, rows));
    ioctl(d->master, TIOCSWINSZ, &ws);
}

void PtyProcess::terminate()
{
    if (d->pid > 0) {
        ::kill(d->pid, SIGHUP);
        int status = 0;
        waitpid(d->pid, &status, WNOHANG);
    }
}

bool PtyProcess::isRunning() const
{
    return d->pid > 0;
}

int runPtyHelper(int, char *[])
{
    return 1;
}

#endif
