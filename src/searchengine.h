#pragma once

#include "searchquery.h"

#include <QObject>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

struct SearchHit
{
    QString dir;  // папка в системном виде (C:\Users\...), общая строка для всех файлов папки
    QString name;
    qint64 size = 0;
    qint64 mtime = 0; // мс от эпохи
    bool isDir = false;

    QString fullPath() const;
};

// Чтение списка файлов архива во время поиска (задаётся программой; в консольном тесте не задан).
// Вызывается для каждого файла; возвращает false сразу, если это не архив.
using ArchiveLister = std::function<bool(const QString &archivePath,
                                         const std::function<void(const QString &innerDir, const QString &name, bool isDir,
                                                                  qint64 size, qint64 mtime)> &emit)>;
void setArchiveLister(const ArchiveLister &lister);

// Многопоточный обход дерева папок. На Windows — FindFirstFileExW с FindExInfoBasic
// и FIND_FIRST_EX_LARGE_FETCH: размер и дата приходят вместе с именем, без лишних
// обращений к диску. Потоки берут папки из общей очереди, результаты копятся в
// буфере, интерфейс забирает их пачками через takeHits().
class SearchEngine : public QObject
{
    Q_OBJECT
public:
    explicit SearchEngine(QObject *parent = nullptr);
    ~SearchEngine() override;

    void start(const QStringList &roots, const SearchQuery &query, const SearchOptions &options,
               qint64 maxHits = 2000000);
    void cancel(); // останавливает и дожидается потоков
    bool isRunning() const { return m_running; }

    QVector<SearchHit> takeHits();
    qint64 scannedEntries() const { return m_scanned.load(std::memory_order_relaxed); }
    qint64 scannedDirs() const { return m_dirs.load(std::memory_order_relaxed); }
    bool limitReached() const { return m_limitReached.load(); }

signals:
    void finished(bool cancelled, qint64 elapsedMs);

private:
    void worker(SearchQuery query);
    void scanDir(const QString &dir, const SearchQuery &q, std::vector<QString> &subdirs,
                 QVector<SearchHit> &local);
    void flush(QVector<SearchHit> &local);

    SearchOptions m_opt;
    std::mutex m_qMutex;
    std::condition_variable m_cv;
    std::deque<QString> m_queue;
    int m_active = 0;

    std::mutex m_rMutex;
    QVector<SearchHit> m_pending;

    std::atomic<bool> m_cancel{false};
    std::atomic<qint64> m_scanned{0};
    std::atomic<qint64> m_dirs{0};
    std::atomic<qint64> m_hits{0};
    qint64 m_maxHits = 0;
    std::atomic<bool> m_limitReached{false};
    bool m_running = false;
    quint64 m_generation = 0;

    std::vector<std::thread> m_workers;
    std::thread m_coordinator;
};
