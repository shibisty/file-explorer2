#include "fileusage.h"

#include "i18n.h"

#include "uiutil.h"
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>

#ifdef Q_OS_WIN
#  include <windows.h>
#  include <psapi.h>
#  include <shellapi.h>
#  include <tlhelp32.h>
#else
#  include <csignal>
#  include <unistd.h>
#endif

namespace {

// Сравнение путей: точное совпадение или «внутри папки»
struct Target
{
    QString path;  // нормализованный, без завершающего разделителя
    bool isDir = false;
    bool matches(const QString &p) const
    {
#ifdef Q_OS_WIN
        const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
        const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
        if (p.compare(path, cs) == 0)
            return true;
        return isDir && p.size() > path.size() && p.startsWith(path, cs) && p[path.size()] == u'/';
    }
};

Target makeTarget(const QString &path)
{
    Target t;
    const QFileInfo fi(path);
    t.path = QDir::cleanPath(QDir::fromNativeSeparators(fi.absoluteFilePath()));
    t.isDir = fi.isDir();
    if (t.path.size() > 1 && t.path.endsWith(u'/') && !t.path.endsWith(QLatin1String(":/")))
        t.path.chop(1);
    return t;
}

void addUnique(QVector<FileUser> &out, const FileUser &u)
{
    for (FileUser &x : out) {
        if (x.pid == u.pid && x.path.compare(u.path, Qt::CaseInsensitive) == 0 && x.kind == u.kind)
            return;
        // Restart Manager даёт понятное имя — переносим его к строкам того же процесса
        if (x.pid == u.pid && !u.appName.isEmpty() && x.appName.isEmpty())
            x.appName = u.appName;
    }
    out << u;
}

#ifdef Q_OS_WIN
// ---------------------------------------------------------------- Windows

QString processExe(HANDLE h)
{
    wchar_t buf[MAX_PATH * 2];
    DWORD n = DWORD(std::size(buf));
    if (QueryFullProcessImageNameW(h, 0, buf, &n))
        return QDir::fromNativeSeparators(QString::fromWCharArray(buf, int(n)));
    return {};
}

QString exeOf(DWORD pid)
{
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h)
        return {};
    const QString e = processExe(h);
    CloseHandle(h);
    return e;
}

QHash<DWORD, QString> processNames()
{
    QHash<DWORD, QString> names;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return names;
    PROCESSENTRY32W pe = {};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            names.insert(pe.th32ProcessID, QString::fromWCharArray(pe.szExeFile));
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return names;
}

QString dosPath(HANDLE h)
{
    wchar_t buf[2048];
    const DWORD n = GetFinalPathNameByHandleW(h, buf, DWORD(std::size(buf)), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (n == 0 || n >= std::size(buf))
        return {};
    QString p = QString::fromWCharArray(buf, int(n));
    if (p.startsWith(QLatin1String("\\\\?\\UNC\\")))
        p = QStringLiteral("\\\\") + p.mid(8);
    else if (p.startsWith(QLatin1String("\\\\?\\")))
        p = p.mid(4);
    return QDir::fromNativeSeparators(p);
}

// --- Restart Manager (Rstrtmgr.dll загружается при надобности)
struct RmProcessInfo
{
    struct { DWORD dwProcessId; FILETIME ProcessStartTime; } Process;
    WCHAR strAppName[256];
    WCHAR strServiceShortName[64];
    int ApplicationType;
    ULONG AppStatus;
    DWORD TSSessionId;
    BOOL bRestartable;
};
using RmStartSessionFn = DWORD(WINAPI *)(DWORD *, DWORD, WCHAR *);
using RmEndSessionFn = DWORD(WINAPI *)(DWORD);
using RmRegisterResourcesFn = DWORD(WINAPI *)(DWORD, UINT, LPCWSTR *, UINT, void *, UINT, LPCWSTR *);
using RmGetListFn = DWORD(WINAPI *)(DWORD, UINT *, UINT *, RmProcessInfo *, DWORD *);

void queryRestartManager(const Target &t, QVector<FileUser> &out, const QHash<DWORD, QString> &names)
{
    static HMODULE lib = LoadLibraryW(L"Rstrtmgr.dll");
    if (!lib)
        return;
    auto start = reinterpret_cast<RmStartSessionFn>(reinterpret_cast<void *>(GetProcAddress(lib, "RmStartSession")));
    auto end = reinterpret_cast<RmEndSessionFn>(reinterpret_cast<void *>(GetProcAddress(lib, "RmEndSession")));
    auto reg = reinterpret_cast<RmRegisterResourcesFn>(reinterpret_cast<void *>(GetProcAddress(lib, "RmRegisterResources")));
    auto list = reinterpret_cast<RmGetListFn>(reinterpret_cast<void *>(GetProcAddress(lib, "RmGetList")));
    if (!start || !end || !reg || !list)
        return;

    // Файлы: сам файл или файлы внутри папки (до 2000)
    QStringList files;
    if (t.isDir) {
        QDirIterator it(t.path, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
        while (it.hasNext() && files.size() < 2000)
            files << QDir::toNativeSeparators(it.next());
    } else {
        files << QDir::toNativeSeparators(t.path);
    }
    // по 200 файлов за сеанс: иначе на одном «плохом» файле RmGetList отказывает целиком
    for (int from = 0; from < files.size(); from += 200) {
        DWORD session = 0;
        WCHAR key[64] = {};
        if (start(&session, 0, key) != ERROR_SUCCESS)
            return;
        const QStringList part = files.mid(from, 200);
        std::vector<std::wstring> storage;
        std::vector<LPCWSTR> ptrs;
        for (const QString &f : part)
            storage.push_back(f.toStdWString());
        for (const auto &s : storage)
            ptrs.push_back(s.c_str());
        if (reg(session, UINT(ptrs.size()), ptrs.data(), 0, nullptr, 0, nullptr) == ERROR_SUCCESS) {
            UINT needed = 0, count = 0;
            DWORD reasons = 0;
            DWORD r = list(session, &needed, &count, nullptr, &reasons);
            if (r == ERROR_MORE_DATA && needed > 0) {
                std::vector<RmProcessInfo> info(needed);
                count = needed;
                if (list(session, &needed, &count, info.data(), &reasons) == ERROR_SUCCESS) {
                    for (UINT i = 0; i < count; ++i) {
                        FileUser u;
                        u.pid = info[i].Process.dwProcessId;
                        u.kind = FileUser::RestartManager;
                        u.appName = QString::fromWCharArray(info[i].strAppName);
                        const QString svc = QString::fromWCharArray(info[i].strServiceShortName);
                        if (!svc.isEmpty())
                            u.appName += QStringLiteral(" (") + L("служба %1").arg(svc) + u')';
                        u.process = names.value(u.pid);
                        u.exe = exeOf(u.pid);
                        u.path = t.isDir ? t.path : t.path;
                        addUnique(out, u);
                    }
                }
            }
        }
        end(session);
    }
}

// --- Дескрипторы всех процессов
struct HandleEntry
{
    PVOID Object;
    ULONG_PTR UniqueProcessId;
    ULONG_PTR HandleValue;
    ULONG GrantedAccess;
    USHORT CreatorBackTraceIndex;
    USHORT ObjectTypeIndex;
    ULONG HandleAttributes;
    ULONG Reserved;
};
struct HandleInfo
{
    ULONG_PTR NumberOfHandles;
    ULONG_PTR Reserved;
    HandleEntry Handles[1];
};
using NtQuerySystemInformationFn = LONG(WINAPI *)(ULONG, PVOID, ULONG, PULONG);
constexpr ULONG kSystemExtendedHandleInformation = 64;
constexpr LONG kStatusInfoLengthMismatch = LONG(0xC0000004);

void queryHandles(const Target &t, FileUsage &res, const QHash<DWORD, QString> &names)
{
    auto ntq = reinterpret_cast<NtQuerySystemInformationFn>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation")));
    if (!ntq)
        return;

    // Свой дескриптор на цель — узнать номер типа «File» в таблице
    const std::wstring native = QDir::toNativeSeparators(t.path).toStdWString();
    HANDLE probe = CreateFileW(native.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (probe == INVALID_HANDLE_VALUE)
        probe = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);

    std::vector<char> buf(4 * 1024 * 1024);
    ULONG need = 0;
    LONG st;
    while ((st = ntq(kSystemExtendedHandleInformation, buf.data(), ULONG(buf.size()), &need)) == kStatusInfoLengthMismatch) {
        if (buf.size() > 512u * 1024 * 1024)
            break;
        buf.resize(qMax<size_t>(buf.size() * 2, need + 1024 * 1024));
    }
    if (st < 0) {
        if (probe != INVALID_HANDLE_VALUE)
            CloseHandle(probe);
        res.error = L("Не удалось получить список дескрипторов (0x%1)").arg(quint32(st), 8, 16, QLatin1Char('0'));
        return;
    }
    const auto *info = reinterpret_cast<const HandleInfo *>(buf.data());
    const DWORD self = GetCurrentProcessId();
    USHORT fileType = 0;
    for (ULONG_PTR i = 0; i < info->NumberOfHandles; ++i) {
        const HandleEntry &e = info->Handles[i];
        if (e.UniqueProcessId == self && reinterpret_cast<HANDLE>(e.HandleValue) == probe) {
            fileType = e.ObjectTypeIndex;
            break;
        }
    }
    if (probe != INVALID_HANDLE_VALUE)
        CloseHandle(probe);
    if (!fileType)
        return;

    QHash<DWORD, HANDLE> procs;
    QSet<DWORD> denied;
    for (ULONG_PTR i = 0; i < info->NumberOfHandles; ++i) {
        const HandleEntry &e = info->Handles[i];
        const DWORD pid = DWORD(e.UniqueProcessId);
        if (e.ObjectTypeIndex != fileType || pid == self || pid == 0 || pid == 4)
            continue;
        // Права, типичные для именованных каналов: запрос имени у них может зависнуть
        if (e.GrantedAccess == 0x0012019f || e.GrantedAccess == 0x00120189 || e.GrantedAccess == 0x001a019f
            || e.GrantedAccess == 0x0012008d || e.GrantedAccess == 0x00100000)
            continue;
        if (denied.contains(pid))
            continue;
        HANDLE hp = procs.value(pid);
        if (!hp) {
            hp = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (!hp) {
                denied.insert(pid);
                continue;
            }
            procs.insert(pid, hp);
        }
        HANDLE dup = nullptr;
        if (!DuplicateHandle(hp, reinterpret_cast<HANDLE>(e.HandleValue), GetCurrentProcess(), &dup, 0, FALSE, DUPLICATE_SAME_ACCESS))
            continue;
        if (GetFileType(dup) == FILE_TYPE_DISK) {
            const QString p = dosPath(dup);
            if (!p.isEmpty() && t.matches(p)) {
                FileUser u;
                u.pid = pid;
                u.kind = FileUser::Handle;
                u.handle = quint64(e.HandleValue);
                u.path = p;
                u.process = names.value(pid);
                u.exe = processExe(hp);
                if (QFileInfo(p).isDir())
                    u.kind = FileUser::WorkDir; // папка открыта: чаще всего рабочая папка процесса
                addUnique(res.users, u);
            }
        }
        CloseHandle(dup);
    }
    for (HANDLE h : std::as_const(procs))
        CloseHandle(h);
    res.inaccessible += int(denied.size());
}

// --- Загруженные модули (.dll, .exe и т. п.)
void queryModules(const Target &t, FileUsage &res, const QHash<DWORD, QString> &names)
{
    static const QSet<QString> moduleExt = {QStringLiteral("dll"), QStringLiteral("exe"), QStringLiteral("pyd"), QStringLiteral("node"),
                                            QStringLiteral("ocx"), QStringLiteral("cpl"), QStringLiteral("drv"), QStringLiteral("so"),
                                            QStringLiteral("mui"), QStringLiteral("ax"), QStringLiteral("winmd")};
    if (!t.isDir && !moduleExt.contains(QFileInfo(t.path).suffix().toLower()))
        return;
    for (auto it = names.cbegin(); it != names.cend(); ++it) {
        const DWORD pid = it.key();
        if (pid == 0 || pid == 4 || pid == GetCurrentProcessId())
            continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (!h)
            continue;
        HMODULE mods[2048];
        DWORD needed = 0;
        if (EnumProcessModulesEx(h, mods, sizeof(mods), &needed, LIST_MODULES_ALL)) {
            const int n = int(qMin<DWORD>(needed / sizeof(HMODULE), DWORD(std::size(mods))));
            for (int i = 0; i < n; ++i) {
                wchar_t buf[MAX_PATH * 2];
                const DWORD len = GetModuleFileNameExW(h, mods[i], buf, DWORD(std::size(buf)));
                if (!len)
                    continue;
                const QString p = QDir::fromNativeSeparators(QString::fromWCharArray(buf, int(len)));
                if (t.matches(p)) {
                    FileUser u;
                    u.pid = pid;
                    u.kind = FileUser::Module;
                    u.path = p;
                    u.process = it.value();
                    u.exe = processExe(h);
                    addUnique(res.users, u);
                }
            }
        }
        CloseHandle(h);
    }
}
#else
// ---------------------------------------------------------------- Linux

QString readLinkStr(const QString &p)
{
    return QFile::symLinkTarget(p);
}

QString procName(const QString &pid)
{
    QFile f(QStringLiteral("/proc/%1/comm").arg(pid));
    if (f.open(QIODevice::ReadOnly))
        return QString::fromUtf8(f.readAll()).trimmed();
    return {};
}
#endif

} // namespace

// ================================================================ API

FileUsage FileUsage::query(const QString &path)
{
    FileUsage res;
    res.elevated = isElevated();
    const Target t = makeTarget(path);
    if (!QFileInfo::exists(t.path)) {
        res.error = L("Файл не найден");
        return res;
    }
#ifdef Q_OS_WIN
    const QHash<DWORD, QString> names = processNames();
    queryRestartManager(t, res.users, names);
    queryHandles(t, res, names);
    queryModules(t, res, names);
    // Восполняем имя процесса там, где его не было
    for (FileUser &u : res.users) {
        if (u.process.isEmpty())
            u.process = names.value(u.pid);
        if (u.process.isEmpty() && !u.exe.isEmpty())
            u.process = QFileInfo(u.exe).fileName();
    }
#else
    const QString self = QString::number(QCoreApplication::applicationPid());
    const QStringList pids = QDir(QStringLiteral("/proc")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &pid : pids) {
        bool ok = false;
        const quint32 n = pid.toUInt(&ok);
        if (!ok || pid == self)
            continue;
        const QString base = QStringLiteral("/proc/") + pid;
        const QString exe = readLinkStr(base + QStringLiteral("/exe"));
        const QString name = procName(pid);
        QDir fdDir(base + QStringLiteral("/fd"));
        if (!fdDir.isReadable()) {
            ++res.inaccessible;
            continue;
        }
        const auto add = [&](const QString &p, FileUser::Kind kind, quint64 handle) {
            FileUser u;
            u.pid = n;
            u.process = name;
            u.exe = exe;
            u.path = p;
            u.kind = kind;
            u.handle = handle;
            addUnique(res.users, u);
        };
        for (const QString &fd : fdDir.entryList(QDir::System | QDir::Files | QDir::NoDotAndDotDot)) {
            const QString p = readLinkStr(fdDir.filePath(fd));
            if (!p.isEmpty() && t.matches(p))
                add(p, FileUser::Handle, fd.toULongLong());
        }
        const QString cwd = readLinkStr(base + QStringLiteral("/cwd"));
        if (!cwd.isEmpty() && t.matches(cwd))
            add(cwd, FileUser::WorkDir, 0);
        QFile maps(base + QStringLiteral("/maps"));
        if (maps.open(QIODevice::ReadOnly)) {
            const QList<QByteArray> lines = maps.readAll().split('\n');
            for (const QByteArray &l : lines) {
                const int slash = l.indexOf('/');
                if (slash < 0)
                    continue;
                const QString p = QString::fromUtf8(l.mid(slash)).trimmed();
                if (t.matches(p))
                    add(p, FileUser::Module, 0);
            }
        }
    }
#endif
    std::sort(res.users.begin(), res.users.end(), [](const FileUser &a, const FileUser &b) {
        return a.process.compare(b.process, Qt::CaseInsensitive) < 0 || (a.process == b.process && a.pid < b.pid);
    });
    return res;
}

bool FileUsage::isElevated()
{
#ifdef Q_OS_WIN
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION e = {};
    DWORD sz = 0;
    const bool ok = GetTokenInformation(token, TokenElevation, &e, sizeof(e), &sz) && e.TokenIsElevated;
    CloseHandle(token);
    return ok;
#else
    return geteuid() == 0;
#endif
}

bool FileUsage::terminate(quint32 pid, bool elevatedFallback, QString *error)
{
#ifdef Q_OS_WIN
    HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (h) {
        const bool ok = TerminateProcess(h, 1);
        CloseHandle(h);
        if (ok)
            return true;
    }
    if (elevatedFallback) {
        // нет прав — taskkill от имени администратора (запрос UAC)
        const std::wstring args = QStringLiteral("/PID %1 /F").arg(pid).toStdWString();
        SHELLEXECUTEINFOW sei = {};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpVerb = L"runas";
        sei.lpFile = L"taskkill.exe";
        sei.lpParameters = args.c_str();
        sei.nShow = SW_HIDE;
        if (ShellExecuteExW(&sei) && sei.hProcess) {
            WaitForSingleObject(sei.hProcess, 15000);
            DWORD code = 1;
            GetExitCodeProcess(sei.hProcess, &code);
            CloseHandle(sei.hProcess);
            if (code == 0)
                return true;
        }
    }
    if (error)
        *error = L("Не удалось завершить процесс %1").arg(pid);
    return false;
#else
    Q_UNUSED(elevatedFallback)
    if (::kill(pid_t(pid), SIGTERM) == 0)
        return true;
    if (error)
        *error = L("Не удалось завершить процесс %1").arg(pid);
    return false;
#endif
}

bool FileUsage::closeHandle(quint32 pid, quint64 handle, QString *error)
{
#ifdef Q_OS_WIN
    HANDLE hp = OpenProcess(PROCESS_DUP_HANDLE, FALSE, pid);
    bool ok = false;
    if (hp) {
        ok = DuplicateHandle(hp, reinterpret_cast<HANDLE>(quintptr(handle)), nullptr, nullptr, 0, FALSE, DUPLICATE_CLOSE_SOURCE);
        CloseHandle(hp);
    }
    if (!ok && error)
        *error = L("Не удалось закрыть дескриптор (нет прав или он уже закрыт)");
    return ok;
#else
    Q_UNUSED(pid)
    Q_UNUSED(handle)
    if (error)
        *error = L("Закрыть чужой дескриптор в Linux нельзя — завершите процесс");
    return false;
#endif
}

QString FileUsage::kindText(FileUser::Kind k)
{
    switch (k) {
    case FileUser::Handle: return L("открыт");
    case FileUser::Module: return L("загружен как модуль");
    case FileUser::RestartManager: return L("занят");
    case FileUser::WorkDir: return L("открыта папка");
    }
    return {};
}

QByteArray FileUsage::toJson() const
{
    QJsonArray arr;
    for (const FileUser &u : users) {
        arr.append(QJsonObject{{QStringLiteral("pid"), double(u.pid)}, {QStringLiteral("process"), u.process},
                               {QStringLiteral("exe"), u.exe}, {QStringLiteral("app"), u.appName}, {QStringLiteral("path"), u.path},
                               {QStringLiteral("kind"), int(u.kind)}, {QStringLiteral("handle"), QString::number(u.handle)}});
    }
    return QJsonDocument(QJsonObject{{QStringLiteral("users"), arr}, {QStringLiteral("elevated"), elevated},
                                     {QStringLiteral("inaccessible"), inaccessible}, {QStringLiteral("error"), error}})
        .toJson(QJsonDocument::Compact);
}

FileUsage FileUsage::fromJson(const QByteArray &json)
{
    FileUsage r;
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    r.elevated = o.value(QStringLiteral("elevated")).toBool();
    r.inaccessible = o.value(QStringLiteral("inaccessible")).toInt();
    r.error = o.value(QStringLiteral("error")).toString();
    for (const QJsonValue &v : o.value(QStringLiteral("users")).toArray()) {
        const QJsonObject u = v.toObject();
        FileUser f;
        f.pid = quint32(u.value(QStringLiteral("pid")).toDouble());
        f.process = u.value(QStringLiteral("process")).toString();
        f.exe = u.value(QStringLiteral("exe")).toString();
        f.appName = u.value(QStringLiteral("app")).toString();
        f.path = u.value(QStringLiteral("path")).toString();
        f.kind = FileUser::Kind(u.value(QStringLiteral("kind")).toInt());
        f.handle = u.value(QStringLiteral("handle")).toString().toULongLong();
        r.users << f;
    }
    return r;
}

FileUsage FileUsage::queryElevated(const QString &path, QString *error)
{
#ifdef Q_OS_WIN
    QTemporaryDir tmp;
    const QString out = tmp.filePath(QStringLiteral("who-uses.json"));
    const QString params = QStringLiteral("--who-uses \"%1\" \"%2\"").arg(QDir::toNativeSeparators(path), QDir::toNativeSeparators(out));
    const std::wstring exe = launchCommandPath().toStdWString(); // из Store — через псевдоним (allowElevation)
    const std::wstring p = params.toStdWString();
    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = p.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) {
        if (error)
            *error = L("Запуск с правами администратора отменён");
        return {};
    }
    WaitForSingleObject(sei.hProcess, 120000);
    CloseHandle(sei.hProcess);
    QFile f(out);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = L("Проверка с правами администратора не вернула результат");
        return {};
    }
    return fromJson(f.readAll());
#else
    Q_UNUSED(path)
    if (error)
        *error = L("Запустите программу через sudo, чтобы видеть процессы других пользователей");
    return {};
#endif
}

int FileUsage::runHelper(int argc, char **argv)
{
    // explorer2 --who-uses <путь> <файл-результат>
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() < 4)
        return 2;
    const FileUsage r = query(QDir::fromNativeSeparators(args.at(2)));
    QFile f(args.at(3));
    if (!f.open(QIODevice::WriteOnly))
        return 3;
    f.write(r.toJson());
    return 0;
}
