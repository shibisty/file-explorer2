#pragma once

#include "searchengine.h"

#include <QAbstractTableModel>
#include <QCache>
#include <QFileIconProvider>
#include <QHash>
#include <QIcon>
#include <QTimer>

#include <functional>

// Результаты поиска: строки добавляются по мере нахождения.
class SearchModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    enum Column { Name, Folder, Modified, Type, Size, ColumnCount };

    explicit SearchModel(QObject *parent = nullptr);

    void startSearch(const QStringList &roots, const SearchQuery &query, const SearchOptions &options);
    void stop();
    void clear();
    bool isRunning() const { return m_external ? m_externalRunning : m_engine.isRunning(); }
    qint64 scannedEntries() const { return m_external ? m_extScanned : m_engine.scannedEntries(); }
    qint64 scannedDirs() const { return m_external ? m_extDirs : m_engine.scannedDirs(); }
    bool limitReached() const { return !m_external && m_engine.limitReached(); }

    // Поиск в архиве или на сервере: результаты приходят снаружи
    void startExternal(const std::function<void()> &onStop);
    void addHits(const QVector<SearchHit> &hits);
    void setExternalProgress(qint64 scanned, qint64 dirs);
    void finishExternal(bool cancelled);

    QString filePath(int row) const; // с прямыми слэшами, как принято в Qt
    bool isDir(int row) const { return m_hits.at(row).isDir; }
    qint64 fileSize(int row) const { return m_hits.at(row).size; }
    void removeMissing(const QStringList &paths); // убрать строки удалённых/перемещённых файлов
    void removePaths(const QStringList &paths);   // убрать строки (для удалённых с сервера)
    void setDisplayDir(const std::function<QString(const QString &)> &f) { m_displayDir = f; }

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role) override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    void sort(int column, Qt::SortOrder order) override;
    QStringList mimeTypes() const override;
    QMimeData *mimeData(const QModelIndexList &indexes) const override;
    Qt::DropActions supportedDragActions() const override;

signals:
    void progress();
    void searchFinished(bool cancelled, qint64 elapsedMs);

private:
    void pull();
    QIcon iconFor(const SearchHit &h) const;
    QString typeFor(const SearchHit &h) const;

    SearchEngine m_engine;
    std::function<QString(const QString &)> m_displayDir;
    bool m_external = false;
    bool m_externalRunning = false;
    qint64 m_extScanned = 0, m_extDirs = 0;
    std::function<void()> m_externalStop;
    QVector<SearchHit> m_hits;
    QTimer m_pullTimer;
    int m_sortColumn = -1;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;

    QFileIconProvider m_iconProvider;
    mutable QCache<QString, QIcon> m_fileIcons;
};

QString formatSizeKB(qint64 bytes);
