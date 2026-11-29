#pragma once

#include "vfs.h"

#include <QHash>
#include <QPair>

// Внешний архиватор: 7-Zip (если установлен) или tar.exe, встроенный в Windows 10/11 (bsdtar).
class ArchiveTool
{
public:
    static QString sevenZip();
    static QString tar();
    static bool available(QString *err);
    static bool preferTar(const QString &archive); // .tar.gz и подобные tar понимает целиком

    struct Item
    {
        QString raw;  // имя в архиве как есть (для извлечения)
        QString path; // нормализованный путь "/a/b"
        bool isDir = false;
        qint64 size = 0;
        qint64 mtime = 0;
    };
    // password: пусто — без пароля; needPassword выставляется, если архив зашифрован
    static bool list(const QString &archive, const QString &password, QVector<Item> &out, QString *err,
                     bool *needPassword = nullptr);
    static bool extract(const QString &archive, const QString &password, const QStringList &rawPaths,
                        const QString &destDir, const Provider::Progress &progress, QString *err,
                        bool *needPassword = nullptr);
};

class ArchiveProvider : public Provider
{
public:
    explicit ArchiveProvider(const QString &archivePath);

    bool open(QString *err) override;
    bool list(const QString &path, QVector<VEntry> &out, QString *err) override;
    bool listAll(QVector<QPair<QString, VEntry>> &out, QString *err) override;
    bool download(const QString &path, const QString &localFile, const Progress &progress, QString *err) override;
    bool downloadMany(const QVector<DownloadItem> &items, const Progress &progress, QString *err) override;

private:
    bool load(QString *err);
    QString m_archive;
    QString m_password;
    qint64 m_loadedMtime = 0;
    QHash<QString, QVector<VEntry>> m_dirs; // папка -> содержимое
    QVector<QPair<QString, VEntry>> m_all;
    QHash<QString, QString> m_raw; // путь -> имя в архиве
};
