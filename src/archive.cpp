#include "archive.h"

#include "i18n.h"
#include "vfsmanager.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTimeZone>

// ---------------------------------------------------------------- поиск программ

QString ArchiveTool::sevenZip()
{
    static const QString path = [] {
        QStringList candidates;
#ifdef Q_OS_WIN
        for (const char *key : {"HKEY_LOCAL_MACHINE\\SOFTWARE\\7-Zip", "HKEY_CURRENT_USER\\SOFTWARE\\7-Zip"}) {
            QSettings reg(QString::fromLatin1(key), QSettings::NativeFormat);
            for (const char *v : {"Path64", "Path"}) {
                const QString dir = reg.value(QString::fromLatin1(v)).toString();
                if (!dir.isEmpty())
                    candidates << QDir(dir).filePath(QStringLiteral("7z.exe"));
            }
        }
        for (const char *env : {"ProgramFiles", "ProgramW6432", "ProgramFiles(x86)"}) {
            const QString pf = qEnvironmentVariable(env);
            if (!pf.isEmpty())
                candidates << pf + QStringLiteral("/7-Zip/7z.exe");
        }
#endif
        for (const char *exe : {"7z", "7zz", "7za"}) {
            const QString f = QStandardPaths::findExecutable(QString::fromLatin1(exe));
            if (!f.isEmpty())
                candidates << f;
        }
        for (const QString &c : std::as_const(candidates)) {
            if (QFileInfo(c).isExecutable())
                return c;
        }
        return QString();
    }();
    return path;
}

QString ArchiveTool::tar()
{
    static const QString path = [] {
#ifdef Q_OS_WIN
        const QString sys = qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows")) + QStringLiteral("/System32/tar.exe");
        if (QFileInfo::exists(sys))
            return sys;
#endif
        for (const char *exe : {"bsdtar", "tar"}) {
            const QString f = QStandardPaths::findExecutable(QString::fromLatin1(exe));
            if (!f.isEmpty())
                return f;
        }
        return QString();
    }();
    return path;
}

bool ArchiveTool::available(QString *err)
{
    if (!sevenZip().isEmpty() || !tar().isEmpty())
        return true;
    if (err)
        *err = L("Для открытия архивов нужен 7-Zip (https://7-zip.org) или tar.exe из Windows 10/11.");
    return false;
}

bool ArchiveTool::preferTar(const QString &archive)
{
    const QString n = archive.toLower();
    for (const char *s : {".tar.gz", ".tgz", ".tar.bz2", ".tbz", ".tbz2", ".tar.xz", ".txz", ".tar.zst", ".tar.lz", ".tar.lzma"}) {
        if (n.endsWith(QLatin1String(s)))
            return !tar().isEmpty();
    }
    return sevenZip().isEmpty();
}

namespace {

QString normPath(QString raw)
{
    raw.replace(u'\\', u'/');
    while (raw.startsWith(QStringLiteral("./")))
        raw.remove(0, 2);
    while (raw.startsWith(u'/'))
        raw.remove(0, 1);
    while (raw.endsWith(u'/'))
        raw.chop(1);
    return u'/' + raw;
}

qint64 parse7zTime(const QString &s)
{
    // "2024-05-01 12:34:56" или с дробной частью "2024-05-01 12:34:56.1234567"
    QDateTime dt = QDateTime::fromString(s.left(19), QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    return dt.isValid() ? dt.toMSecsSinceEpoch() : 0;
}

qint64 parseTarTime(const QString &mon, const QString &day, const QString &timeOrYear)
{
    static const QStringList months = {QStringLiteral("Jan"), QStringLiteral("Feb"), QStringLiteral("Mar"),
                                       QStringLiteral("Apr"), QStringLiteral("May"), QStringLiteral("Jun"),
                                       QStringLiteral("Jul"), QStringLiteral("Aug"), QStringLiteral("Sep"),
                                       QStringLiteral("Oct"), QStringLiteral("Nov"), QStringLiteral("Dec")};
    const int m = months.indexOf(mon) + 1;
    const int d = day.toInt();
    if (m <= 0 || d <= 0)
        return 0;
    int year = QDate::currentDate().year();
    QTime t(0, 0);
    if (timeOrYear.contains(u':')) {
        t = QTime::fromString(timeOrYear, QStringLiteral("HH:mm"));
        if (QDate(year, m, d) > QDate::currentDate())
            --year;
    } else {
        year = timeOrYear.toInt();
    }
    const QDateTime dt(QDate(year, m, d), t);
    return dt.isValid() ? dt.toMSecsSinceEpoch() : 0;
}

// Запуск с построчным чтением вывода, отменой и таймаутом бездействия.
bool runTool(const QString &program, const QStringList &args, QByteArray *out, QByteArray *errOut,
             const std::function<bool(const QByteArray &chunk)> &onChunk = nullptr, int idleTimeoutMs = 120000)
{
    QProcess p;
    p.setProgram(program);
    p.setArguments(args);
    p.setProcessChannelMode(QProcess::SeparateChannels);
    p.start();
    if (!p.waitForStarted(10000)) {
        if (errOut)
            *errOut = p.errorString().toUtf8();
        return false;
    }
    p.closeWriteChannel(); // архиватор не должен ждать ввода (например, пароля)
    bool cancelled = false;
    while (p.state() != QProcess::NotRunning) {
        if (!p.waitForReadyRead(idleTimeoutMs) && p.state() != QProcess::NotRunning) {
            if (p.bytesAvailable() == 0) {
                p.kill();
                p.waitForFinished(3000);
                if (errOut)
                    *errOut += "timeout";
                return false;
            }
        }
        const QByteArray chunk = p.readAllStandardOutput();
        if (out)
            *out += chunk;
        if (errOut)
            *errOut += p.readAllStandardError();
        if (onChunk && !chunk.isEmpty() && !onChunk(chunk)) {
            cancelled = true;
            p.kill();
            p.waitForFinished(3000);
            break;
        }
    }
    p.waitForFinished(-1);
    if (out)
        *out += p.readAllStandardOutput();
    if (errOut)
        *errOut += p.readAllStandardError();
    return !cancelled && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

// «-p» без значения заставляет 7-Zip спрашивать пароль, поэтому при пустом
// пароле передаём заведомо неверный: обычным архивам он не мешает,
// а на зашифрованных 7-Zip сразу сообщит об ошибке пароля.
QString pwArg(const QString &password)
{
    return QStringLiteral("-p") + (password.isEmpty() ? QStringLiteral("explorer2-no-password") : password);
}

// bsdtar экранирует непечатаемые байты как \\ooo — возвращаем исходные байты
QString unescapeTar(const QString &s)
{
    if (!s.contains(u'\\'))
        return s;
    const QByteArray in = s.toUtf8();
    QByteArray out;
    for (int i = 0; i < in.size(); ++i) {
        if (in[i] == char(0x5c) && i + 3 < in.size()) {
            const QByteArray oct = in.mid(i + 1, 3);
            bool ok = oct.size() == 3;
            for (char c : oct)
                ok = ok && c >= '0' && c <= '7';
            if (ok) {
                out += char(oct.toInt(nullptr, 8));
                i += 3;
                continue;
            }
            if (i + 1 < in.size() && in[i + 1] == '\\') {
                out += '\\';
                ++i;
                continue;
            }
        }
        out += in[i];
    }
    const QString utf = QString::fromUtf8(out);
    return utf.contains(QChar::ReplacementCharacter) ? QString::fromLocal8Bit(out) : utf;
}

bool looksEncrypted(const QByteArray &text)
{
    return text.contains("Wrong password") || text.contains("Can not open encrypted archive")
           || text.contains("Enter password") || text.contains("encrypted") || text.contains("Encrypted");
}

} // namespace

bool ArchiveTool::list(const QString &archive, const QString &password, QVector<Item> &out, QString *err, bool *needPassword)
{
    out.clear();
    if (needPassword)
        *needPassword = false;
    QByteArray stdOut, stdErr;
    if (!preferTar(archive)) {
        const QStringList args = {QStringLiteral("l"), QStringLiteral("-slt"), QStringLiteral("-ba"),
                                  QStringLiteral("-sccUTF-8"), pwArg(password),
                                  QDir::toNativeSeparators(archive)};
        const bool ok = runTool(sevenZip(), args, &stdOut, &stdErr);
        if (!ok) {
            if (looksEncrypted(stdErr + stdOut) && needPassword)
                *needPassword = true;
            if (err)
                *err = L("7-Zip не смог прочитать архив: %1").arg(QString::fromUtf8(stdErr).trimmed().left(300));
            return false;
        }
        Item cur;
        bool have = false;
        const auto push = [&] {
            if (have && !cur.raw.isEmpty()) {
                cur.path = normPath(cur.raw);
                out << cur;
            }
            cur = Item();
            have = false;
        };
        for (const QByteArray &lineBytes : stdOut.split('\n')) {
            const QString line = QString::fromUtf8(lineBytes).trimmed();
            if (line.isEmpty()) {
                push();
                continue;
            }
            const int eq = line.indexOf(QStringLiteral(" = "));
            const QString key = eq < 0 ? line : line.left(eq);
            const QString val = eq < 0 ? QString() : line.mid(eq + 3);
            if (key == u"Path") {
                push();
                cur.raw = val;
                have = true;
            } else if (key == u"Folder") {
                cur.isDir = val == u"+";
            } else if (key == u"Size") {
                cur.size = val.toLongLong();
            } else if (key == u"Modified") {
                cur.mtime = parse7zTime(val);
            } else if (key == u"Attributes") {
                if (val.startsWith(u'D'))
                    cur.isDir = true;
            }
        }
        push();
        return true;
    }

    if (tar().isEmpty()) {
        if (err)
            *err = L("Не найден tar для чтения этого архива");
        return false;
    }
    const bool ok = runTool(tar(), {QStringLiteral("-tvf"), QDir::toNativeSeparators(archive)}, &stdOut, &stdErr);
    if (!ok) {
        if (err)
            *err = L("tar не смог прочитать архив: %1").arg(QString::fromLocal8Bit(stdErr).trimmed().left(300));
        return false;
    }
    // -rw-r--r--  0 user   group     123 May  1 12:34 path/to/file
    static const QRegularExpression re(QStringLiteral(
        "^(\\S{10})\\s+\\S+\\s+\\S+\\s+\\S+\\s+(\\d+)\\s+(\\w{3})\\s+(\\d{1,2})\\s+(\\d{1,2}:\\d{2}|\\d{4})\\s(.+)$"));
#ifdef Q_OS_WIN
    const QString text = QString::fromLocal8Bit(stdOut);
#else
    const QString text = QString::fromUtf8(stdOut);
#endif
    for (const QString &rawLine : text.split(u'\n')) {
        const QString line = rawLine.trimmed();
        const QRegularExpressionMatch m = re.match(line);
        if (!m.hasMatch())
            continue;
        Item it;
        const QString perms = m.captured(1);
        it.isDir = perms.startsWith(u'd');
        it.size = m.captured(2).toLongLong();
        it.mtime = parseTarTime(m.captured(3), m.captured(4), m.captured(5));
        QString name = m.captured(6);
        if (perms.startsWith(u'l') || perms.startsWith(u'h')) {
            const int arrow = name.indexOf(QStringLiteral(" -> "));
            const int link = name.indexOf(QStringLiteral(" link to "));
            if (arrow > 0)
                name = name.left(arrow);
            else if (link > 0)
                name = name.left(link);
        }
        name = unescapeTar(name);
        it.raw = name;
        it.path = normPath(name);
        if (it.path != u"/")
            out << it;
    }
    return true;
}

bool ArchiveTool::extract(const QString &archive, const QString &password, const QStringList &rawPaths,
                          const QString &destDir, const Provider::Progress &progress, QString *err, bool *needPassword)
{
    if (needPassword)
        *needPassword = false;
    QDir().mkpath(destDir);
    QByteArray stdOut, stdErr;
    bool ok;
    if (!preferTar(archive)) {
        QStringList args = {QStringLiteral("x"), QStringLiteral("-y"), QStringLiteral("-bsp1"), QStringLiteral("-sccUTF-8"),
                            pwArg(password), QStringLiteral("-o") + QDir::toNativeSeparators(destDir),
                            QDir::toNativeSeparators(archive), QStringLiteral("--")};
        for (const QString &r : rawPaths)
            args << r;
        static const QRegularExpression pct(QStringLiteral("(\\d+)%"));
        ok = runTool(sevenZip(), args, &stdOut, &stdErr, [&](const QByteArray &chunk) {
            if (!progress)
                return true;
            QRegularExpressionMatchIterator it = pct.globalMatch(QString::fromLatin1(chunk));
            int last = -1;
            while (it.hasNext())
                last = it.next().captured(1).toInt();
            return progress(last < 0 ? 0 : last, 100);
        });
        if (!ok && looksEncrypted(stdErr + stdOut) && needPassword)
            *needPassword = true;
    } else {
        QStringList args = {QStringLiteral("-xf"), QDir::toNativeSeparators(archive), QStringLiteral("-C"),
                            QDir::toNativeSeparators(destDir)};
        args << rawPaths;
        ok = runTool(tar(), args, &stdOut, &stdErr, [&](const QByteArray &) { return !progress || progress(0, -1); });
    }
    if (!ok && err)
        *err = L("Не удалось извлечь из архива: %1").arg(QString::fromLocal8Bit(stdErr).trimmed().left(300));
    return ok;
}

// ---------------------------------------------------------------- провайдер

ArchiveProvider::ArchiveProvider(const QString &archivePath)
    : m_archive(archivePath)
{
}

bool ArchiveProvider::open(QString *err)
{
    return load(err);
}

bool ArchiveProvider::load(QString *err)
{
    const qint64 mt = QFileInfo(m_archive).lastModified().toMSecsSinceEpoch();
    if (mt == m_loadedMtime && !m_dirs.isEmpty())
        return true;
    QVector<ArchiveTool::Item> items;
    bool needPw = false;
    bool ok = ArchiveTool::list(m_archive, m_password, items, err, &needPw);
    while (!ok && needPw) {
        bool accepted = false;
        m_password = VfsManager::instance()->askSecret(QFileInfo(m_archive).fileName(), L("Архив защищён паролем. Пароль:"), &accepted);
        if (!accepted)
            return false;
        ok = ArchiveTool::list(m_archive, m_password, items, err, &needPw);
    }
    if (!ok)
        return false;

    m_dirs.clear();
    m_all.clear();
    m_raw.clear();
    m_dirs.insert(QStringLiteral("/"), {});
    QSet<QString> known;
    // Папки, которых нет в списке явно, создаём по путям файлов.
    std::function<void(const QString &)> ensureDir = [&](const QString &dir) {
        if (dir == u"/" || known.contains(dir))
            return;
        known.insert(dir);
        const QString parent = vParent(dir);
        ensureDir(parent);
        VEntry e;
        e.name = vName(dir);
        e.isDir = true;
        m_dirs[parent] << e;
        m_dirs.insert(dir, m_dirs.value(dir));
        m_all << qMakePair(parent, e);
    };
    for (const ArchiveTool::Item &it : std::as_const(items)) {
        if (it.path == u"/")
            continue;
        m_raw.insert(it.path, it.raw);
        if (it.isDir) {
            if (!known.contains(it.path)) {
                ensureDir(it.path);
            }
            // Точная дата папки из архива
            const QString parent = vParent(it.path);
            for (VEntry &e : m_dirs[parent]) {
                if (e.isDir && e.name == vName(it.path))
                    e.mtime = it.mtime;
            }
            continue;
        }
        const QString parent = vParent(it.path);
        ensureDir(parent);
        VEntry e;
        e.name = vName(it.path);
        e.size = it.size;
        e.mtime = it.mtime;
        m_dirs[parent] << e;
        m_all << qMakePair(parent, e);
    }
    m_loadedMtime = mt;
    return true;
}

bool ArchiveProvider::list(const QString &path, QVector<VEntry> &out, QString *err)
{
    if (!load(err))
        return false;
    auto it = m_dirs.constFind(path);
    if (it == m_dirs.constEnd()) {
        if (err)
            *err = L("Папка не найдена в архиве");
        return false;
    }
    out = *it;
    return true;
}

bool ArchiveProvider::listAll(QVector<QPair<QString, VEntry>> &out, QString *err)
{
    if (!load(err))
        return false;
    out = m_all;
    return true;
}

bool ArchiveProvider::download(const QString &path, const QString &localFile, const Progress &progress, QString *err)
{
    DownloadItem it;
    it.path = path;
    it.localPath = localFile;
    return downloadMany({it}, progress, err);
}

namespace {
bool moveTree(const QString &from, const QString &to)
{
    if (QFileInfo(to).exists()) {
        if (QFileInfo(to).isDir() && QFileInfo(from).isDir()) {
            // Слияние папок
            QDir src(from);
            const auto entries = src.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
            for (const QFileInfo &e : entries) {
                if (!moveTree(e.absoluteFilePath(), to + u'/' + e.fileName()))
                    return false;
            }
            return true;
        }
        if (QFileInfo(to).isDir())
            QDir(to).removeRecursively();
        else
            QFile::remove(to);
    }
    QDir().mkpath(QFileInfo(to).absolutePath());
    if (QDir().rename(from, to))
        return true;
    // Другой диск — копируем
    if (QFileInfo(from).isDir()) {
        QDir().mkpath(to);
        QDirIterator it(from, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
        while (it.hasNext()) {
            it.next();
            if (!moveTree(it.filePath(), to + u'/' + it.fileName()))
                return false;
        }
        return true;
    }
    return QFile::copy(from, to);
}
} // namespace

bool ArchiveProvider::downloadMany(const QVector<DownloadItem> &items, const Progress &progress, QString *err)
{
    if (!load(err))
        return false;
    QStringList raws;
    for (const DownloadItem &it : items) {
        const QString raw = m_raw.value(it.path);
        raws << (raw.isEmpty() ? it.path.mid(1) : raw);
    }
    static std::atomic<int> counter{0};
    const QString tmp = VfsManager::tempDirFor(m_archive) + QStringLiteral("/x%1-%2")
                                                               .arg(QDateTime::currentMSecsSinceEpoch())
                                                               .arg(counter++);
    bool needPw = false;
    bool ok = ArchiveTool::extract(m_archive, m_password, raws, tmp, progress, err, &needPw);
    while (!ok && needPw) {
        bool accepted = false;
        m_password = VfsManager::instance()->askSecret(QFileInfo(m_archive).fileName(), L("Архив защищён паролем. Пароль:"), &accepted);
        if (!accepted)
            break;
        ok = ArchiveTool::extract(m_archive, m_password, raws, tmp, progress, err, &needPw);
    }
    if (ok) {
        for (int i = 0; i < items.size(); ++i) {
            const QString extracted = tmp + normPath(raws[i]);
            if (!QFileInfo::exists(extracted)) {
                ok = false;
                if (err)
                    *err = L("Файл не найден после извлечения: %1").arg(raws[i]);
                break;
            }
            if (!moveTree(extracted, items[i].localPath)) {
                ok = false;
                if (err)
                    *err = L("Не удалось записать %1").arg(QDir::toNativeSeparators(items[i].localPath));
                break;
            }
        }
    }
    QDir(tmp).removeRecursively();
    return ok;
}
