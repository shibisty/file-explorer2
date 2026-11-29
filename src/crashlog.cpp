#include "crashlog.h"

#include "appsettings.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QStandardPaths>
#include <QSysInfo>

#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <cstring>

#ifdef Q_OS_WIN
#  include <windows.h>
#endif

namespace {

QString g_logPath;
QString g_markPath;
bool g_crashedLast = false;
QtMessageHandler g_prevHandler = nullptr;
QMutex g_mutex;
char g_logPathA[1024] = {}; // для обработчика падения (без выделения памяти)

void appendRaw(const char *data, size_t len)
{
#ifdef Q_OS_WIN
    HANDLE h = CreateFileA(g_logPathA, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD w = 0;
        WriteFile(h, data, DWORD(len), &w, nullptr);
        CloseHandle(h);
    }
#else
    if (FILE *f = std::fopen(g_logPathA, "ab")) {
        std::fwrite(data, 1, len, f);
        std::fclose(f);
    }
#endif
}

void appendLine(const QString &line)
{
    const QByteArray b = (QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz ")) + line + u'\n').toUtf8();
    QMutexLocker lock(&g_mutex);
    appendRaw(b.constData(), size_t(b.size()));
}

void messageHandler(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    static const char *names[] = {"DEBUG", "WARN ", "CRIT ", "FATAL", "INFO "};
    const int t = int(type) < 5 ? int(type) : 0;
    QString line = QString::fromLatin1(names[t]) + u' ' + msg;
    if (ctx.file && type != QtDebugMsg && type != QtInfoMsg)
        line += QStringLiteral("  (%1:%2)").arg(QString::fromUtf8(ctx.file)).arg(ctx.line);
    appendLine(line);
    if (g_prevHandler)
        g_prevHandler(type, ctx, msg);
}

#ifdef Q_OS_WIN
// Модуль по адресу: имя и смещение от начала
bool moduleOf(void *addr, char *name, size_t nameLen, DWORD64 &rva, DWORD64 &preferredBase)
{
    HMODULE mod = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(addr), &mod) || !mod)
        return false;
    char full[MAX_PATH] = {};
    GetModuleFileNameA(mod, full, MAX_PATH);
    const char *base = std::strrchr(full, '\\');
    std::snprintf(name, nameLen, "%s", base ? base + 1 : full);
    rva = DWORD64(reinterpret_cast<char *>(addr) - reinterpret_cast<char *>(mod));
    // Предпочтительная база образа — для addr2line. Берём её из файла на диске:
    // в памяти загрузчик переписывает ImageBase на фактический адрес (ASLR).
    preferredBase = 0;
    HANDLE f = CreateFileA(full, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        static char head[4096];
        DWORD got = 0;
        if (ReadFile(f, head, sizeof(head), &got, nullptr) && got >= sizeof(IMAGE_DOS_HEADER)) {
            const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(head);
            if (dos->e_lfanew > 0 && DWORD(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS) <= got)
                preferredBase = DWORD64(reinterpret_cast<const IMAGE_NT_HEADERS *>(head + dos->e_lfanew)->OptionalHeader.ImageBase);
        }
        CloseHandle(f);
    }
    return true;
}

void resolveWithAddr2line(const char *exeAddrs)
{
    // addr2line из MinGW (Qt Creator добавляет его в PATH) — имена функций и строки
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    char cmd[8192];
    std::snprintf(cmd, sizeof(cmd), "addr2line.exe -f -C -p -e \"%s\" %s", exe, exeAddrs);
    SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
    HANDLE logFile = CreateFileA(g_logPathA, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (logFile == INVALID_HANDLE_VALUE)
        return;
    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = logFile;
    si.hStdError = logFile;
    PROCESS_INFORMATION pi = {};
    const char header[] = "--- addr2line (функции и строки explorer2.exe) ---\r\n";
    DWORD w = 0;
    WriteFile(logFile, header, DWORD(sizeof(header) - 1), &w, nullptr);
    if (CreateProcessA(nullptr, cmd, nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 15000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    } else {
        const char miss[] = "(addr2line не найден: запустите из Qt Creator или добавьте MinGW\\bin в PATH)\r\n";
        WriteFile(logFile, miss, DWORD(sizeof(miss) - 1), &w, nullptr);
    }
    CloseHandle(logFile);
}

void writeBacktrace(const char *title)
{
    char buf[512];
    int n = std::snprintf(buf, sizeof(buf), "\r\n===== %s =====\r\n", title);
    appendRaw(buf, size_t(n));
    void *frames[64];
    const USHORT count = RtlCaptureStackBackTrace(0, 64, frames, nullptr);
    char exeAddrs[4096] = {};
    size_t used = 0;
    char selfName[MAX_PATH] = {};
    {
        char full[MAX_PATH] = {};
        GetModuleFileNameA(nullptr, full, MAX_PATH);
        const char *b = std::strrchr(full, '\\');
        std::snprintf(selfName, sizeof(selfName), "%s", b ? b + 1 : full);
    }
    for (USHORT i = 0; i < count; ++i) {
        char mod[MAX_PATH] = "?";
        DWORD64 rva = 0, base = 0;
        moduleOf(frames[i], mod, sizeof(mod), rva, base);
        n = std::snprintf(buf, sizeof(buf), "#%02u %s+0x%llx\r\n", unsigned(i), mod, static_cast<unsigned long long>(rva));
        appendRaw(buf, size_t(n));
        if (_stricmp(mod, selfName) == 0 && used + 24 < sizeof(exeAddrs))
            used += size_t(std::snprintf(exeAddrs + used, sizeof(exeAddrs) - used, "0x%llx ", static_cast<unsigned long long>(base + rva)));
    }
    if (used)
        resolveWithAddr2line(exeAddrs);
}

LONG WINAPI crashFilter(EXCEPTION_POINTERS *ep)
{
    static volatile LONG inside = 0;
    if (InterlockedExchange(&inside, 1))
        return EXCEPTION_CONTINUE_SEARCH;
    char buf[512];
    char mod[MAX_PATH] = "?";
    DWORD64 rva = 0, base = 0;
    moduleOf(ep->ExceptionRecord->ExceptionAddress, mod, sizeof(mod), rva, base);
    const int n = std::snprintf(buf, sizeof(buf), "\r\n!!!!! ПАДЕНИЕ: исключение 0x%08lx по адресу %s+0x%llx (поток %lu)\r\n",
                                ep->ExceptionRecord->ExceptionCode, mod, static_cast<unsigned long long>(rva), GetCurrentThreadId());
    appendRaw(buf, size_t(n));
    writeBacktrace("цепочка вызовов");
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

void abortHandler(int)
{
    const char msg[] = "\n!!!!! ПАДЕНИЕ: abort() — обычно ASSERT/qFatal, сообщение выше\n";
    appendRaw(msg, sizeof(msg) - 1);
#ifdef Q_OS_WIN
    writeBacktrace("цепочка вызовов abort");
#endif
    std::signal(SIGABRT, SIG_DFL);
    std::abort();
}

} // namespace

namespace CrashLog {

void install()
{
    // Рядом с программой, если туда можно писать (удобно при разработке), иначе рядом с settings.ini
    QString dir = QCoreApplication::applicationDirPath();
    QFile probe(dir + QStringLiteral("/.explorer2-write-test"));
    if (probe.open(QIODevice::WriteOnly)) {
        probe.close();
        probe.remove();
    } else {
        dir = QFileInfo(AppSettings::filePath()).absolutePath();
    }
    g_logPath = dir + QStringLiteral("/explorer2.log");
    g_markPath = dir + QStringLiteral("/explorer2.running");
    std::snprintf(g_logPathA, sizeof(g_logPathA), "%s", QDir::toNativeSeparators(g_logPath).toLocal8Bit().constData());

    // журнал не растёт бесконечно
    if (QFileInfo(g_logPath).size() > 2 * 1024 * 1024) {
        QFile::remove(g_logPath + QStringLiteral(".old"));
        QFile::rename(g_logPath, g_logPath + QStringLiteral(".old"));
    }
    g_crashedLast = QFileInfo::exists(g_markPath);
    QFile mark(g_markPath);
    if (mark.open(QIODevice::WriteOnly))
        mark.write(QByteArray::number(QCoreApplication::applicationPid()));

    appendLine(QStringLiteral("===== запуск %1, Qt %2, %3%4")
                   .arg(QCoreApplication::applicationFilePath(), QString::fromLatin1(qVersion()), QSysInfo::prettyProductName(),
                        g_crashedLast ? QStringLiteral(" (прошлый запуск завершился аварийно)") : QString()));
    g_prevHandler = qInstallMessageHandler(messageHandler);
    std::signal(SIGABRT, abortHandler);
#ifdef Q_OS_WIN
    SetUnhandledExceptionFilter(crashFilter);
#endif
}

QString logPath() { return g_logPath; }
bool crashedLastTime() { return g_crashedLast; }

void markCleanExit()
{
    appendLine(QStringLiteral("===== нормальный выход"));
    QFile::remove(g_markPath);
}

} // namespace CrashLog
