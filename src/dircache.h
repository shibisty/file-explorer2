#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QStringList>

class QThreadPool;
class QTimer;

// Кэш списков подпапок для дерева навигации, с проверкой по дате изменения папки.
//  • Открывали папку раньше и она не менялась (дата изменения та же) — список берётся из
//    кэша мгновенно, без чтения диска; проверка даты идёт в фоне.
//  • Папка изменилась — фоновое чтение и обновление только этой ветки.
//  • Новые ветки читаются только при раскрытии.
// Кэш переживает перезапуск: dircache.bin в папке кэша программы.
// Дата изменения папки меняется, когда в ней создают, удаляют или переименовывают
// элементы, — этого достаточно для списка подпапок.
class DirCache : public QObject
{
    Q_OBJECT
public:
    enum Flag : char {
        Probed = 1,      // проверено, есть ли у подпапки свои подпапки
        HasChildren = 2, // есть
        Special = 4,     // особая папка (desktop.ini, ссылка) — свой значок
        Hidden = 8,
    };

    struct Listing
    {
        qint64 mtime = -1;   // дата изменения папки, мс
        QStringList names;   // подпапки, отсортированы
        QByteArray flags;    // по одному байту Flag на подпапку
        qint64 used = 0;     // для вытеснения старых записей
        bool valid() const { return mtime >= 0; }
    };

    static DirCache *instance();

    // Только память, без обращения к диску
    bool lookup(const QString &path, Listing *out);
    // Фоновая проверка/чтение. force — читать заново, даже если дата не изменилась.
    // Ответ: updated (список новый или изменился) или unchanged.
    void request(const QString &path, bool force = false);

    void save();
    static int compareNames(const QString &a, const QString &b); // порядок в дереве

signals:
    void updated(const QString &path, const DirCache::Listing &listing);
    void unchanged(const QString &path);
    void failed(const QString &path);

private:
    explicit DirCache(QObject *parent = nullptr);
    void load();
    void scheduleSave();
    void finished(const QString &path, const Listing &listing, bool changed, bool ok);
    static QString key(const QString &path);

    QHash<QString, Listing> m_map;
    QSet<QString> m_inFlight;
    QThreadPool *m_pool;
    QTimer *m_saveTimer;
    bool m_dirty = false;
};

Q_DECLARE_METATYPE(DirCache::Listing)
