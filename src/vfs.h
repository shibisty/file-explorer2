#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

// ---------------------------------------------------------------------------
// Виртуальная файловая система: архивы, FTP/SFTP, облака, git-хостинги.
//
// Адреса:
//   архив:     C:/data/photos.zip/2024/img.jpg   (обычный путь, внутри которого файл-архив)
//   удалённые: sftp://<id подключения>/var/www   (схема = тип подключения)
// ---------------------------------------------------------------------------

struct VEntry
{
    QString name;
    bool isDir = false;
    qint64 size = 0;
    qint64 mtime = 0; // мс от эпохи, 0 — неизвестно
    QString id;       // служебный идентификатор провайдера (Google Drive file id и т.п.)
};

// Путь внутри провайдера всегда начинается с '/', корень — "/".
QString vJoin(const QString &dir, const QString &name);
QString vParent(const QString &path);
QString vName(const QString &path);

// Разбор адреса на «корень» (сессию) и путь внутри.
struct VLocation
{
    enum Kind { Local, Archive, Remote };
    Kind kind = Local;
    QString root;  // Archive: путь к файлу архива; Remote: "sftp://id"
    QString inner; // путь внутри: "/a/b"
    QString scheme;

    bool isVirtual() const { return kind != Local; }
    QString full() const; // обратно в строку адреса
};

VLocation parseLocation(const QString &path);
// Элемент лежит внутри архива или на сервере. Сам файл архива на диске — обычный локальный файл.
inline bool isVirtualItem(const QString &path)
{
    const VLocation l = parseLocation(path);
    return l.isVirtual() && !(l.kind == VLocation::Archive && l.inner == QLatin1String("/"));
}
bool isArchiveFileName(const QString &name);

// Провайдер работает в отдельном потоке сессии; все методы блокирующие.
class Provider
{
public:
    // Возврат false из колбэка — отмена.
    using Progress = std::function<bool(qint64 done, qint64 total)>;

    struct DownloadItem
    {
        QString path;      // путь внутри провайдера
        bool isDir = false;
        QString localPath; // куда положить (файл или папка)
    };

    virtual ~Provider() = default;

    virtual bool open(QString *err) = 0;
    virtual void close() {}
    virtual bool list(const QString &path, QVector<VEntry> &out, QString *err) = 0;
    virtual bool download(const QString &path, const QString &localFile, const Progress &progress, QString *err) = 0;

    virtual bool writable() const { return false; }
    // Папка, которую показать при открытии подключения (домашняя на SFTP и т.п.)
    virtual QString initialPath() { return QStringLiteral("/"); }
    virtual bool upload(const QString &localFile, const QString &path, const Progress &progress, QString *err);
    virtual bool mkdir(const QString &path, QString *err);
    virtual bool remove(const QString &path, bool isDir, QString *err);
    virtual bool rename(const QString &from, const QString &to, QString *err);

    // Весь список сразу (архивы, git-деревья) — для мгновенного поиска. По умолчанию не поддерживается.
    virtual bool listAll(QVector<QPair<QString, VEntry>> &out, QString *err)
    {
        Q_UNUSED(out)
        Q_UNUSED(err)
        return false;
    }

    // Скачивание набора файлов и папок (рекурсивно). Архив переопределяет — одним вызовом 7-Zip.
    virtual bool downloadMany(const QVector<DownloadItem> &items, const Progress &progress, QString *err);

    // Удаление папки целиком (по умолчанию — обходом).
    bool removeRecursive(const QString &path, QString *err);
};

// Описание типов подключений
struct ConnectionType
{
    QString id;   // "sftp", "ftp", "s3", "github"...
    QString name; // для показа
    ushort glyph; // значок из Segoe Fluent Icons
};
QVector<ConnectionType> connectionTypes();
