#include "virtualmodel.h"

#include "i18n.h"
#include "iconcache.h"
#include "searchmodel.h"
#include "vfsmanager.h"

#include <QCollator>
#include <QDateTime>
#include <QFileSystemModel>
#include <QLocale>
#include <QMimeData>
#include <QSet>

#include <algorithm>

const char *VirtualModel::kMime = "application/x-explorer2-vfs";

VirtualModel::VirtualModel(QObject *parent)
    : QAbstractTableModel(parent)
{
}

void VirtualModel::setLocation(const VLocation &loc, VfsSession *session)
{
    beginResetModel();
    m_loc = loc;
    m_session = session;
    m_entries.clear();
    endResetModel();
}

void VirtualModel::setEntries(const QVector<VEntry> &entries)
{
    beginResetModel();
    m_entries = entries;
    endResetModel();
    sort(m_sortColumn, m_sortOrder);
}

QString VirtualModel::innerPathAt(int row) const
{
    return vJoin(m_loc.inner, m_entries.at(row).name);
}

QString VirtualModel::pathAt(int row) const
{
    VLocation l = m_loc;
    l.inner = innerPathAt(row);
    return l.full();
}

int VirtualModel::rowOfName(const QString &name) const
{
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries[i].name == name)
            return i;
    }
    return -1;
}

int VirtualModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_entries.size();
}

int VirtualModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant VirtualModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_entries.size())
        return {};
    const VEntry &e = m_entries.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
        switch (index.column()) {
        case Name: return e.name;
        case Size: return e.isDir ? QString() : formatSizeKB(e.size);
        case Type: return IconCache::type(e.name, e.isDir);
        case Modified:
            return e.mtime > 0 ? QLocale::system().toString(QDateTime::fromMSecsSinceEpoch(e.mtime), QLocale::ShortFormat) : QString();
        }
        break;
    case Qt::EditRole:
        if (index.column() == Name)
            return e.name;
        break;
    case Qt::DecorationRole:
        if (index.column() == Name)
            return IconCache::icon(e.name, e.isDir);
        break;
    case Qt::TextAlignmentRole:
        if (index.column() == Size)
            return QVariant(Qt::AlignRight | Qt::AlignVCenter);
        break;
    case Qt::ToolTipRole:
        return VfsManager::instance()->displayPath(pathAt(index.row()));
    case QFileSystemModel::FilePathRole:
        return pathAt(index.row());
    }
    return {};
}

bool VirtualModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (role != Qt::EditRole || index.column() != Name)
        return false;
    const QString n = value.toString().trimmed();
    if (n.isEmpty() || n == m_entries.at(index.row()).name || n.contains(u'/'))
        return false;
    emit renameRequested(index.row(), n);
    return false; // имя обновится после ответа сервера
}

QVariant VirtualModel::headerData(int section, Qt::Orientation o, int role) const
{
    if (o != Qt::Horizontal)
        return {};
    if (role == Qt::DisplayRole) {
        switch (section) {
        case Name: return L("Имя");
        case Size: return L("Размер");
        case Type: return L("Тип");
        case Modified: return L("Дата изменения");
        }
    }
    if (role == Qt::TextAlignmentRole && section == Size)
        return QVariant(Qt::AlignRight | Qt::AlignVCenter);
    return {};
}

Qt::ItemFlags VirtualModel::flags(const QModelIndex &index) const
{
    if (!index.isValid())
        return Qt::NoItemFlags;
    Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled | Qt::ItemNeverHasChildren;
    if (index.column() == Name && m_session && m_session->writable())
        f |= Qt::ItemIsEditable;
    return f;
}

void VirtualModel::sort(int column, Qt::SortOrder order)
{
    m_sortColumn = column;
    m_sortOrder = order;
    emit layoutAboutToBeChanged({}, QAbstractItemModel::VerticalSortHint);
    QCollator col;
    col.setNumericMode(true);
    col.setCaseSensitivity(Qt::CaseInsensitive);
    std::stable_sort(m_entries.begin(), m_entries.end(), [&](const VEntry &a, const VEntry &b) {
        if (a.isDir != b.isDir)
            return a.isDir;
        int c = 0;
        switch (column) {
        case Size: c = a.size < b.size ? -1 : a.size > b.size ? 1 : 0; break;
        case Type: c = col.compare(IconCache::type(a.name, a.isDir), IconCache::type(b.name, b.isDir)); break;
        case Modified: c = a.mtime < b.mtime ? -1 : a.mtime > b.mtime ? 1 : 0; break;
        default: break;
        }
        if (c == 0)
            c = col.compare(a.name, b.name);
        return order == Qt::AscendingOrder ? c < 0 : c > 0;
    });
    const QModelIndexList old = persistentIndexList();
    changePersistentIndexList(old, QModelIndexList(old.size()));
    emit layoutChanged({}, QAbstractItemModel::VerticalSortHint);
}

QStringList VirtualModel::mimeTypes() const
{
    return {QString::fromLatin1(kMime)};
}

QMimeData *VirtualModel::mimeData(const QModelIndexList &indexes) const
{
    QStringList paths;
    QSet<int> rows;
    for (const QModelIndex &i : indexes) {
        if (!rows.contains(i.row())) {
            rows.insert(i.row());
            paths << pathAt(i.row());
        }
    }
    auto *m = new QMimeData;
    m->setData(QString::fromLatin1(kMime), paths.join(u'\n').toUtf8());
    m->setText(paths.join(u'\n'));
    return m;
}

Qt::DropActions VirtualModel::supportedDragActions() const
{
    return Qt::CopyAction | Qt::MoveAction;
}
