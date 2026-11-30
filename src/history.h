#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QVector>

#include <functional>

class QFileSystemWatcher;
class QThreadPool;
class QTimer;

// История изменений отдельных файлов («Писать историю изменений» в контекстном меню).
//
// Хранилище (по умолчанию — папка программы, её можно сменить в настройках):
//   tracked.json                       — какие файлы под наблюдением и с каким бюджетом
//   files/<id>/manifest.json           — версии файла: время, размер, хеш, пометка
//   files/<id>/packs/<n>.pack          — версия n: только новые чанки + список всех чанков версии
// Версия 1 — «оригинал»: весь файл. Дальше — только изменившиеся куски (FastCDC + BLAKE2b),
// сжатые zlib. Каждая версия — один файл, поэтому история удобно копируется в облако:
// после каждой версии новые пачки и manifest уходят во все выбранные места (папка — например,
// папка Google Диска для компьютера — или подключение: SFTP, S3, Google Drive…).
//
// Бюджет: версии снимаются не чаще, чем раз в заданный интервал; изменения между ними
// собираются в одну версию. Версия не создаётся, если содержимое не изменилось.
class History : public QObject
{
    Q_OBJECT
public:
    struct Version
    {
        int n = 0;
        QDateTime time;
        qint64 size = 0;
        qint64 mtime = 0;     // дата изменения файла, мс
        QString hash;         // BLAKE2b-256 всего файла (hex)
        qint64 newBytes = 0;  // новых данных в этой версии (до сжатия)
        qint64 packBytes = 0; // сколько заняла на диске
        int chunks = 0;
        int newChunks = 0;
        QString note;
    };

    struct Destination
    {
        QString id;
        QString type;         // folder | connection
        QString name;
        QString path;         // папка (folder) или путь на сервере (connection)
        QString connectionId;
    };

    struct Tracked
    {
        QString id;
        QString path;
        int budgetSec = 300;
        QStringList destinations;      // id мест, кроме встроенного хранилища
        QHash<QString, int> replicated; // место → до какой версии скопировано
        qint64 lastSnapshotMs = 0;
        bool missing = false;
    };

    static History *instance();

    // Хранилище и места
    static QString defaultStoreDir();
    QString storeDir() const { return m_root; }
    void setStoreDir(const QString &dir);
    QVector<Destination> destinations() const;
    void setDestinations(const QVector<Destination> &list);
    static int defaultBudget();
    static void setDefaultBudget(int sec);
    static QVector<QPair<int, QString>> budgetChoices();

    // Наблюдение
    bool isTracked(const QString &path) const;
    QVector<Tracked> tracked() const;
    Tracked trackedInfo(const QString &path) const;
    void track(const QString &path, int budgetSec, const QStringList &destinations);
    void setBudget(const QString &path, int budgetSec);
    void untrack(const QString &path, bool deleteHistory);

    // Версии
    QVector<Version> versions(const QString &path) const;
    qint64 storedBytes(const QString &path) const;
    void snapshotNow(const QString &path, const QString &note = QString());
    // Восстановить версию в сам файл (текущее состояние сначала сохраняется как версия)
    void restore(const QString &path, int n, std::function<void(bool ok, const QString &error)> done);
    // Записать версию в другой файл (копия рядом, сравнение)
    void exportVersion(const QString &path, int n, const QString &target, std::function<void(bool ok, const QString &error)> done);
    // Сколько чанков версий a и b совпадает (для сравнения двоичных файлов)
    QPair<int, int> sharedChunks(const QString &path, int a, int b) const;

signals:
    void versionAdded(const QString &path, int n);
    void trackedChanged();
    void message(const QString &text);

private:
    explicit History(QObject *parent = nullptr);
    void load();
    void saveTracked();
    QString fileDir(const QString &id) const;
    Tracked *find(const QString &path);
    const Tracked *find(const QString &path) const;
    void watch(const Tracked &t);
    void onChanged(const QString &path);
    void schedule(const QString &path, bool immediate);
    void runSnapshot(const QString &path, const QString &note, bool force);
    void replicate(const QString &id);
    void checkAll();

    QString m_root;
    QVector<Tracked> m_tracked;
    QFileSystemWatcher *m_watcher;
    QHash<QString, QTimer *> m_timers;   // id → отложенная версия
    QSet<QString> m_running;             // id, для которых сейчас пишется версия
    QSet<QString> m_again;               // во время записи файл снова изменился
    QSet<QString> m_replicating;
    QThreadPool *m_pool;
    QTimer *m_poll;
};
