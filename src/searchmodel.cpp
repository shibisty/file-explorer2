#include "searchmodel.h"

#include "i18n.h"
#include "iconcache.h"

#include <QCollator>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QLocale>
#include <QMimeData>
#include <QSet>
#include <QUrl>

#include <algorithm>

QString formatSizeKB(qint64 bytes)
{
    // Как в Проводнике: размер в КБ с округлением вверх.
    if (bytes <= 0)
        return L("0 КБ");
    return QLocale::system().toString((bytes + 1023) / 1024) + u' ' + L("КБ");
}

namespace {
QString extKey(const SearchHit &h)
{
    if (h.isDir)
        return QStringLiteral("<dir>");
    const int dot = h.name.lastIndexOf(u'.');
    if (dot <= 0)
        return QStringLiteral("<none>");
    return h.name.mid(dot + 1).toLower();
}

bool hasOwnIcon(const QString &ext)
{
    static const QSet<QString> s = {QStringLiteral("exe"), QStringLiteral("lnk"), QStringLiteral("ico"),
                                    QStringLiteral("url"), QStringLiteral("cur"), QStringLiteral("ani"),
                                    QStringLiteral("msc"), QStringLiteral("scr"), QStringLiteral("appref-ms")};
    return s.contains(ext);
}
} // namespace

SearchModel::SearchModel(QObject *parent)
    : QAbstractTableModel(parent)
    , m_fileIcons(4000)
{
    m_iconProvider.setOptions(QFileIconProvider::DontUseCustomDirectoryIcons);
    m_pullTimer.setInterval(120);
    connect(&m_pullTimer, &QTimer::timeout, this, [this] {
        pull();
        emit progress();
    });
    connect(&m_engine, &SearchEngine::finished, this, [this](bool cancelled, qint64 ms) {
        m_pullTimer.stop();
        pull();
        if (m_sortColumn >= 0)
            sort(m_sortColumn, m_sortOrder);
        emit searchFinished(cancelled, ms);
    });
}

void SearchModel::startSearch(const QStringList &roots, const SearchQuery &query, const SearchOptions &options)
{
    m_engine.cancel();
    clear();
    m_engine.start(roots, query, options);
    m_pullTimer.start();
}

void SearchModel::stop()
{
    if (m_external) {
        if (m_externalRunning && m_externalStop)
            m_externalStop();
        finishExternal(true);
        return;
    }
    if (!m_engine.isRunning())
        return;
    m_engine.cancel();
    m_pullTimer.stop();
    pull();
    emit searchFinished(true, 0);
}

void SearchModel::clear()
{
    if (m_external && m_externalRunning && m_externalStop)
        m_externalStop();
    m_external = false;
    m_externalRunning = false;
    m_externalStop = nullptr;
    m_engine.cancel();
    m_pullTimer.stop();
    m_engine.takeHits();
    beginResetModel();
    m_hits.clear();
    m_hits.squeeze();
    endResetModel();
}

void SearchModel::startExternal(const std::function<void()> &onStop)
{
    clear();
    m_external = true;
    m_externalRunning = true;
    m_externalStop = onStop;
    m_extScanned = m_extDirs = 0;
}

void SearchModel::addHits(const QVector<SearchHit> &hits)
{
    if (!m_external || hits.isEmpty())
        return;
    const int first = m_hits.size();
    beginInsertRows({}, first, first + hits.size() - 1);
    m_hits += hits;
    endInsertRows();
    emit progress();
}

void SearchModel::setExternalProgress(qint64 scanned, qint64 dirs)
{
    m_extScanned = scanned;
    m_extDirs = dirs;
    emit progress();
}

void SearchModel::finishExternal(bool cancelled)
{
    if (!m_external || !m_externalRunning)
        return;
    m_externalRunning = false;
    if (m_sortColumn >= 0)
        sort(m_sortColumn, m_sortOrder);
    emit searchFinished(cancelled, 0);
}

void SearchModel::pull()
{
    QVector<SearchHit> batch = m_engine.takeHits();
    if (batch.isEmpty())
        return;
    const int first = m_hits.size();
    beginInsertRows({}, first, first + batch.size() - 1);
    m_hits += batch;
    endInsertRows();
}

QString SearchModel::filePath(int row) const
{
    return QDir::fromNativeSeparators(m_hits.at(row).fullPath());
}

void SearchModel::removeMissing(const QStringList &paths)
{
    QSet<QString> set(paths.begin(), paths.end());
    for (int i = m_hits.size() - 1; i >= 0; --i) {
        const QString p = filePath(i);
        if (set.contains(p) && !QFileInfo::exists(p)) {
            beginRemoveRows({}, i, i);
            m_hits.removeAt(i);
            endRemoveRows();
        }
    }
}

void SearchModel::removePaths(const QStringList &paths)
{
    QSet<QString> set(paths.begin(), paths.end());
    for (int i = m_hits.size() - 1; i >= 0; --i) {
        if (set.contains(filePath(i))) {
            beginRemoveRows({}, i, i);
            m_hits.removeAt(i);
            endRemoveRows();
        }
    }
}

int SearchModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_hits.size();
}

int SearchModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QIcon SearchModel::iconFor(const SearchHit &h) const
{
    // Ярлыки, программы и т.п. — со своим значком (только для настоящих файлов на диске)
    if (!h.isDir && hasOwnIcon(extKey(h)) && !h.dir.contains(QStringLiteral("://"))) {
        const QString path = h.fullPath();
        if (QIcon *ic = m_fileIcons.object(path))
            return *ic;
        if (QFileInfo::exists(path)) {
            QIcon ic = m_iconProvider.icon(QFileInfo(path));
            m_fileIcons.insert(path, new QIcon(ic));
            return ic;
        }
    }
    return IconCache::icon(h.name, h.isDir);
}

QString SearchModel::typeFor(const SearchHit &h) const
{
    return IconCache::type(h.name, h.isDir);
}

QVariant SearchModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_hits.size())
        return {};
    const SearchHit &h = m_hits.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
        switch (index.column()) {
        case Name: return h.name;
        case Folder:
            if (h.dir.contains(QStringLiteral("://")))
                return m_displayDir ? m_displayDir(h.dir) : h.dir;
            return QDir::toNativeSeparators(h.dir);
        case Modified: return QLocale::system().toString(QDateTime::fromMSecsSinceEpoch(h.mtime), QLocale::ShortFormat);
        case Type: return typeFor(h);
        case Size: return h.isDir ? QString() : formatSizeKB(h.size);
        }
        break;
    case Qt::EditRole:
        if (index.column() == Name)
            return h.name;
        break;
    case Qt::DecorationRole:
        if (index.column() == Name)
            return iconFor(h);
        break;
    case Qt::ToolTipRole:
        if (h.dir.contains(QStringLiteral("://")))
            return m_displayDir ? m_displayDir(h.dir) + u'/' + h.name : h.dir + u'/' + h.name;
        return QDir::toNativeSeparators(h.fullPath());
    case Qt::TextAlignmentRole:
        if (index.column() == Size)
            return QVariant(Qt::AlignRight | Qt::AlignVCenter);
        break;
    case QFileSystemModel::FilePathRole:
        return filePath(index.row());
    }
    return {};
}

bool SearchModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (role != Qt::EditRole || index.column() != Name)
        return false;
    SearchHit &h = m_hits[index.row()];
    const QString newName = value.toString().trimmed();
    if (newName.isEmpty() || newName == h.name || newName.contains(u'/') || newName.contains(u'\\'))
        return false;
    QDir dir(QDir::fromNativeSeparators(h.dir));
    if (!dir.rename(h.name, newName))
        return false;
    h.name = newName;
    emit dataChanged(index.siblingAtColumn(0), index.siblingAtColumn(ColumnCount - 1));
    return true;
}

QVariant SearchModel::headerData(int section, Qt::Orientation o, int role) const
{
    if (o != Qt::Horizontal)
        return {};
    if (role == Qt::DisplayRole) {
        switch (section) {
        case Name: return L("Имя");
        case Folder: return L("Папка");
        case Modified: return L("Дата изменения");
        case Type: return L("Тип");
        case Size: return L("Размер");
        }
    }
    if (role == Qt::TextAlignmentRole && section == Size)
        return QVariant(Qt::AlignRight | Qt::AlignVCenter);
    return {};
}

Qt::ItemFlags SearchModel::flags(const QModelIndex &index) const
{
    if (!index.isValid())
        return Qt::NoItemFlags;
    Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled | Qt::ItemNeverHasChildren;
    if (index.column() == Name)
        f |= Qt::ItemIsEditable;
    return f;
}

void SearchModel::sort(int column, Qt::SortOrder order)
{
    m_sortColumn = column;
    m_sortOrder = order;
    if (m_hits.size() < 2)
        return;

    emit layoutAboutToBeChanged({}, QAbstractItemModel::VerticalSortHint);
    QCollator col;
    col.setNumericMode(true);
    col.setCaseSensitivity(Qt::CaseInsensitive);

    // Тип вычисляем заранее, по одному разу на расширение.
    QHash<QString, QString> types;
    if (column == Type) {
        for (const SearchHit &h : std::as_const(m_hits)) {
            const QString k = extKey(h);
            if (!types.contains(k))
                types.insert(k, typeFor(h));
        }
    }

    const auto less = [&](const SearchHit &a, const SearchHit &b) -> bool {
        if (a.isDir != b.isDir)
            return a.isDir; // папки всегда выше
        int c = 0;
        switch (column) {
        case Name: c = col.compare(a.name, b.name); break;
        case Folder:
            c = col.compare(a.dir, b.dir);
            if (!c)
                c = col.compare(a.name, b.name);
            break;
        case Modified: c = a.mtime < b.mtime ? -1 : (a.mtime > b.mtime ? 1 : 0); break;
        case Type:
            c = col.compare(types.value(extKey(a)), types.value(extKey(b)));
            if (!c)
                c = col.compare(a.name, b.name);
            break;
        case Size: c = a.size < b.size ? -1 : (a.size > b.size ? 1 : 0); break;
        }
        return order == Qt::AscendingOrder ? c < 0 : c > 0;
    };
    std::stable_sort(m_hits.begin(), m_hits.end(), less);

    // Сохранённые индексы (выделение) после сортировки теряют смысл — сбрасываем.
    const QModelIndexList old = persistentIndexList();
    changePersistentIndexList(old, QModelIndexList(old.size()));
    emit layoutChanged({}, QAbstractItemModel::VerticalSortHint);
}

QStringList SearchModel::mimeTypes() const
{
    return {QStringLiteral("text/uri-list")};
}

QMimeData *SearchModel::mimeData(const QModelIndexList &indexes) const
{
    QList<QUrl> urls;
    QSet<int> rows;
    for (const QModelIndex &i : indexes) {
        if (!rows.contains(i.row())) {
            rows.insert(i.row());
            urls << QUrl::fromLocalFile(filePath(i.row()));
        }
    }
    auto *m = new QMimeData;
    m->setUrls(urls);
    return m;
}

Qt::DropActions SearchModel::supportedDragActions() const
{
    return Qt::CopyAction | Qt::MoveAction | Qt::LinkAction;
}
