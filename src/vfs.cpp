#include "vfs.h"

#include "i18n.h"

#include <QDir>
#include <QFileInfo>
#include <QSet>

QString vJoin(const QString &dir, const QString &name)
{
    if (dir.isEmpty() || dir == u"/")
        return u'/' + name;
    return dir.endsWith(u'/') ? dir + name : dir + u'/' + name;
}

QString vParent(const QString &path)
{
    const int i = path.lastIndexOf(u'/');
    if (i <= 0)
        return QStringLiteral("/");
    return path.left(i);
}

QString vName(const QString &path)
{
    return path.mid(path.lastIndexOf(u'/') + 1);
}

bool isArchiveFileName(const QString &name)
{
    static const QSet<QString> exts = {
        QStringLiteral("zip"), QStringLiteral("7z"), QStringLiteral("rar"), QStringLiteral("tar"),
        QStringLiteral("gz"), QStringLiteral("tgz"), QStringLiteral("bz2"), QStringLiteral("tbz"),
        QStringLiteral("tbz2"), QStringLiteral("xz"), QStringLiteral("txz"), QStringLiteral("zst"),
        QStringLiteral("lz"), QStringLiteral("lzma"), QStringLiteral("cab"), QStringLiteral("iso"),
        QStringLiteral("arj"), QStringLiteral("lzh"), QStringLiteral("cpio"), QStringLiteral("rpm"),
        QStringLiteral("deb"), QStringLiteral("wim"), QStringLiteral("jar"), QStringLiteral("war"),
        QStringLiteral("apk"), QStringLiteral("xpi"), QStringLiteral("nupkg"), QStringLiteral("vsix"),
        QStringLiteral("whl"), QStringLiteral("z"), QStringLiteral("001")};
    const int dot = name.lastIndexOf(u'.');
    if (dot <= 0)
        return false;
    return exts.contains(name.mid(dot + 1).toLower());
}

VLocation parseLocation(const QString &path)
{
    VLocation loc;
    const int sch = path.indexOf(QStringLiteral("://"));
    if (sch > 1) {
        loc.kind = VLocation::Remote;
        loc.scheme = path.left(sch).toLower();
        const QString rest = path.mid(sch + 3);
        const int slash = rest.indexOf(u'/');
        const QString id = slash < 0 ? rest : rest.left(slash);
        loc.root = loc.scheme + QStringLiteral("://") + id;
        QString inner = slash < 0 ? QStringLiteral("/") : rest.mid(slash);
        inner = QDir::cleanPath(inner);
        if (inner.isEmpty() || inner == u".")
            inner = QStringLiteral("/");
        if (!inner.startsWith(u'/'))
            inner.prepend(u'/');
        loc.inner = inner;
        return loc;
    }

    loc.root = path;
    if (path.isEmpty() || path.startsWith(QStringLiteral("//")))
        return loc; // архивы на сетевых путях \\server\share не разбираем
    // Ищем компонент пути, который является файлом-архивом.
    const QStringList parts = path.split(u'/');
    QString prefix;
    for (int i = 0; i < parts.size(); ++i) {
        if (i == 0)
            prefix = parts[0].isEmpty() ? QStringLiteral("/") : parts[0];
        else
            prefix = prefix.endsWith(u'/') ? prefix + parts[i] : prefix + u'/' + parts[i];
        if (i == 0 || parts[i].isEmpty() || !isArchiveFileName(parts[i]))
            continue;
        if (QFileInfo(prefix).isFile()) {
            loc.kind = VLocation::Archive;
            loc.root = prefix;
            QString inner = QStringList(parts.mid(i + 1)).join(u'/');
            loc.inner = QDir::cleanPath(u'/' + inner);
            if (loc.inner.isEmpty() || loc.inner == u".")
                loc.inner = QStringLiteral("/");
            return loc;
        }
    }
    return loc;
}

QString VLocation::full() const
{
    switch (kind) {
    case Local:
        return root;
    case Archive:
        return inner == u"/" ? root : root + inner;
    case Remote:
        return root + inner;
    }
    return root;
}

bool Provider::upload(const QString &, const QString &, const Progress &, QString *err)
{
    if (err)
        *err = L("Это расположение доступно только для чтения");
    return false;
}

bool Provider::mkdir(const QString &, QString *err)
{
    if (err)
        *err = L("Это расположение доступно только для чтения");
    return false;
}

bool Provider::remove(const QString &, bool, QString *err)
{
    if (err)
        *err = L("Это расположение доступно только для чтения");
    return false;
}

bool Provider::rename(const QString &, const QString &, QString *err)
{
    if (err)
        *err = L("Переименование здесь не поддерживается");
    return false;
}

bool Provider::removeRecursive(const QString &path, QString *err)
{
    QVector<VEntry> entries;
    if (!list(path, entries, err))
        return false;
    for (const VEntry &e : std::as_const(entries)) {
        const QString child = vJoin(path, e.name);
        if (e.isDir) {
            if (!removeRecursive(child, err))
                return false;
        } else if (!remove(child, false, err)) {
            return false;
        }
    }
    return remove(path, true, err);
}

bool Provider::downloadMany(const QVector<DownloadItem> &items, const Progress &progress, QString *err)
{
    qint64 done = 0;
    std::function<bool(const QString &, const QString &)> pullDir = [&](const QString &src, const QString &dst) -> bool {
        if (!QDir().mkpath(dst)) {
            if (err)
                *err = L("Не удалось создать папку %1").arg(QDir::toNativeSeparators(dst));
            return false;
        }
        QVector<VEntry> entries;
        if (!list(src, entries, err))
            return false;
        for (const VEntry &e : std::as_const(entries)) {
            const QString s = vJoin(src, e.name);
            const QString d = dst + u'/' + e.name;
            if (e.isDir) {
                if (!pullDir(s, d))
                    return false;
            } else {
                const qint64 base = done;
                if (!download(s, d, [&](qint64 n, qint64) { return !progress || progress(base + n, -1); }, err))
                    return false;
                done += QFileInfo(d).size();
            }
        }
        return true;
    };
    for (const DownloadItem &it : items) {
        if (it.isDir) {
            if (!pullDir(it.path, it.localPath))
                return false;
        } else {
            QDir().mkpath(QFileInfo(it.localPath).absolutePath());
            const qint64 base = done;
            if (!download(it.path, it.localPath, [&](qint64 n, qint64) { return !progress || progress(base + n, -1); }, err))
                return false;
            done += QFileInfo(it.localPath).size();
        }
    }
    return true;
}

QVector<ConnectionType> connectionTypes()
{
    return {
        {QStringLiteral("sftp"), QStringLiteral("SFTP / SSH"), 0xE968},
        {QStringLiteral("ftp"), QStringLiteral("FTP"), 0xE968},
        {QStringLiteral("ftps"), QStringLiteral("FTPS (FTP + TLS)"), 0xE968},
        {QStringLiteral("s3"), QStringLiteral("S3 (AWS, MinIO, R2, Wasabi…)"), 0xE753},
        {QStringLiteral("dropbox"), QStringLiteral("Dropbox"), 0xE753},
        {QStringLiteral("gdrive"), QStringLiteral("Google Drive"), 0xE753},
        {QStringLiteral("onedrive"), QStringLiteral("OneDrive"), 0xE753},
        {QStringLiteral("box"), QStringLiteral("Box"), 0xE753},
        {QStringLiteral("github"), QStringLiteral("GitHub"), 0xE943},
        {QStringLiteral("gitlab"), QStringLiteral("GitLab"), 0xE943},
        {QStringLiteral("bitbucket"), QStringLiteral("Bitbucket"), 0xE943},
    };
}
