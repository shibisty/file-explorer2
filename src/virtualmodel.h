#pragma once

#include "vfs.h"

#include <QAbstractTableModel>
#include <QPointer>

class VfsSession;

// Содержимое папки архива или удалённого сервера. Колонки — как у FsModel.
class VirtualModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    enum Column { Name, Size, Type, Modified, ColumnCount };
    static const char *kMime; // перетаскивание и буфер обмена: список адресов

    explicit VirtualModel(QObject *parent = nullptr);

    void setLocation(const VLocation &loc, VfsSession *session);
    void setEntries(const QVector<VEntry> &entries);
    VLocation location() const { return m_loc; }
    VfsSession *session() const { return m_session; }
    bool loading() const { return m_loading; }
    void setLoading(bool on) { m_loading = on; }

    const VEntry &entry(int row) const { return m_entries.at(row); }
    QString pathAt(int row) const; // полный адрес элемента
    QString innerPathAt(int row) const;
    int rowOfName(const QString &name) const;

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
    void renameRequested(int row, const QString &newName);

private:
    VLocation m_loc;
    QPointer<VfsSession> m_session;
    QVector<VEntry> m_entries;
    int m_sortColumn = 0;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;
    bool m_loading = false;
};
