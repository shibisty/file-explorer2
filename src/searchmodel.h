#pragma once

#include "searchengine.h"

#include <QAbstractTableModel>
#include <QCache>
#include <QFileIconProvider>
#include <QHash>
#include <QIcon>
#include <QTimer>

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
    bool isRunning() const { return m_engine.isRunning(); }
    qint64 scannedEntries() const { return m_engine.scannedEntries(); }
    qint64 scannedDirs() const { return m_engine.scannedDirs(); }
    bool limitReached() const { return m_engine.limitReached(); }

    QString filePath(int row) const; // с прямыми слэшами, как принято в Qt
    bool isDir(int row) const { return m_hits.at(row).isDir; }
    qint64 fileSize(int row) const { return m_hits.at(row).size; }
    void removeMissing(const QStringList &paths); // убрать строки удалённых/перемещённых файлов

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
    QVector<SearchHit> m_hits;
    QTimer m_pullTimer;
    int m_sortColumn = -1;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;

    QFileIconProvider m_iconProvider;
    mutable QHash<QString, QIcon> m_extIcons;
    mutable QHash<QString, QString> m_extTypes;
    mutable QCache<QString, QIcon> m_fileIcons;
};

QString formatSizeKB(qint64 bytes);
