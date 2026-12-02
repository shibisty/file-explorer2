#include "fsmodel.h"

#include "addressbar.h"
#include "git.h"
#include "i18n.h"
#include "searchmodel.h" // formatSizeKB
#include "naturalsort.h"

#include <QCollator>
#include <QCoreApplication>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QLocale>
#include <QMimeData>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

#include <algorithm>

namespace {

const int kPage = 400;              // строк за одну порцию
const int kMemDirs = 48;            // папок в памяти
const int kDiskDirs = 64;           // папок в файле кэша
const int kDiskMaxEntries = 30000;  // большие папки на диск не пишем

QString cacheKey(const QString &path)
{
    QString k = QDir::cleanPath(QDir::fromNativeSeparators(path));
#ifdef Q_OS_WIN
    k = k.toLower();
#endif
    return k;
}

int compareNames(const QString &a, const QString &b) { return naturalCompare(a, b); }

struct SortSpec
{
    int column = 0;
    Qt::SortOrder order = Qt::AscendingOrder;
};

// Папки — всегда сверху (как в Проводнике), дальше — по колонке
bool entryLess(const FsModel::Entry &a, const FsModel::Entry &b, const SortSpec &s, const std::function<QString(const FsModel::Entry &)> &type)
{
    const bool da = a.flags & FsModel::Dir, db = b.flags & FsModel::Dir;
    if (da != db)
        return da;
    int c = 0;
    switch (s.column) {
    case 1:
        c = a.size < b.size ? -1 : a.size > b.size ? 1 : 0;
        break;
    case 2:
        if (type)
            c = compareNames(type(a), type(b));
        else
            c = compareNames(QFileInfo(a.name).suffix(), QFileInfo(b.name).suffix());
        break;
    case 3:
        c = a.mtime < b.mtime ? -1 : a.mtime > b.mtime ? 1 : 0;
        break;
    default:
        break;
    }
    if (c == 0)
        c = compareNames(a.name, b.name);
    return s.order == Qt::AscendingOrder ? c < 0 : c > 0;
}

// ---------------------------------------------------------------- кэш списков

struct CachedDir
{
    qint64 dirMtime = -1;
    QVector<FsModel::Entry> entries;
    SortSpec sort;
    qint64 used = 0;
};

class ListCache
{
public:
    static ListCache &instance()
    {
        static ListCache c;
        return c;
    }

    bool get(const QString &path, CachedDir *out)
    {
        auto it = m_map.find(cacheKey(path));
        if (it == m_map.end())
            return false;
        it->used = ++m_clock;
        *out = *it;
        return true;
    }

    void put(const QString &path, const CachedDir &d)
    {
        CachedDir c = d;
        c.used = ++m_clock;
        m_map.insert(cacheKey(path), c);
        if (m_map.size() > kMemDirs) {
            auto oldest = m_map.begin();
            for (auto it = m_map.begin(); it != m_map.end(); ++it) {
                if (it->used < oldest->used)
                    oldest = it;
            }
            m_map.erase(oldest);
        }
        m_dirty = true;
        m_saveTimer.start();
    }

    void save()
    {
        if (!m_dirty)
            return;
        m_dirty = false;
        QVector<QPair<qint64, QString>> order;
        for (auto it = m_map.cbegin(); it != m_map.cend(); ++it) {
            if (it->entries.size() <= kDiskMaxEntries)
                order.append({it->used, it.key()});
        }
        std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
        if (order.size() > kDiskDirs)
            order.resize(kDiskDirs);
        QSaveFile f(file());
        if (!f.open(QIODevice::WriteOnly))
            return;
        QDataStream out(&f);
        out.setVersion(QDataStream::Qt_6_0);
        out << quint32(0x45324643) << quint32(2) << quint32(order.size());
        for (const auto &o : std::as_const(order)) {
            const CachedDir &d = m_map[o.second];
            out << o.second << d.dirMtime << qint32(d.sort.column) << qint32(d.sort.order) << quint32(d.entries.size());
            for (const FsModel::Entry &e : d.entries)
                out << e.name << e.size << e.mtime << e.flags;
        }
        f.commit();
    }

private:
    ListCache()
    {
        m_saveTimer.setSingleShot(true);
        m_saveTimer.setInterval(8000);
        QObject::connect(&m_saveTimer, &QTimer::timeout, [this] { save(); });
        QObject::connect(qApp, &QCoreApplication::aboutToQuit, [this] { save(); });
        load();
    }

    static QString file()
    {
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        QDir().mkpath(dir);
        return dir + QStringLiteral("/filelists.bin");
    }

    void load()
    {
        QFile f(file());
        if (!f.open(QIODevice::ReadOnly))
            return;
        QDataStream in(&f);
        in.setVersion(QDataStream::Qt_6_0);
        quint32 magic = 0, ver = 0, count = 0;
        in >> magic >> ver >> count;
        if (magic != 0x45324643 || ver != 2 || count > 10000)
            return;
        for (quint32 i = 0; i < count && in.status() == QDataStream::Ok; ++i) {
            QString key;
            CachedDir d;
            qint32 col = 0, ord = 0;
            quint32 n = 0;
            in >> key >> d.dirMtime >> col >> ord >> n;
            if (n > quint32(kDiskMaxEntries))
                return;
            d.sort.column = col;
            d.sort.order = Qt::SortOrder(ord);
            d.entries.resize(int(n));
            for (FsModel::Entry &e : d.entries)
                in >> e.name >> e.size >> e.mtime >> e.flags;
            d.used = qint64(count - i); // порядок в файле — от свежих к старым
            if (in.status() == QDataStream::Ok)
                m_map.insert(key, d);
        }
        m_clock = count + 1;
    }

    QHash<QString, CachedDir> m_map;
    qint64 m_clock = 0;
    bool m_dirty = false;
    QTimer m_saveTimer;
};

qint64 mtimeOf(const QString &path)
{
    const QFileInfo fi(path);
    return fi.exists() ? fi.lastModified().toMSecsSinceEpoch() : -1;
}

} // namespace

FsModel::FsModel(QObject *parent)
    : QAbstractTableModel(parent)
    , m_watcher(new QFileSystemWatcher(this))
    , m_rescan(new QTimer(this))
{
    m_rescan->setSingleShot(true);
    m_rescan->setInterval(250);
    connect(m_rescan, &QTimer::timeout, this, [this] { startScan(false); });
    // Папка изменилась на диске — перечитать (с паузой: копирование тысяч файлов — один раз)
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString &p) {
        if (cacheKey(p) == cacheKey(m_path))
            m_rescan->start();
    });
    // git: цвет папок-репозиториев приходит из фона; на экране — обновлять раз в ~20 с
    connect(Git::StatusCache::instance(), &Git::StatusCache::changed, this, &FsModel::onGitChanged);
    m_gitTimer = new QTimer(this);
    m_gitTimer->setInterval(20000);
    connect(m_gitTimer, &QTimer::timeout, this, [this] {
        if (!m_active || !Git::available())
            return;
        for (int i = 0; i < m_shown && i < m_entries.size(); ++i)
            if (m_entries.at(i).flags & GitRepo)
                Git::StatusCache::instance()->get(pathOf(m_entries.at(i)));
    });
    m_gitTimer->start();
}

FsModel::~FsModel() = default;

void FsModel::setRootPath(const QString &path, bool active)
{
    const QString p = path.isEmpty() ? QString() : QDir::fromNativeSeparators(path);
    if (!m_watcher->directories().isEmpty())
        m_watcher->removePaths(m_watcher->directories());
    ++m_generation;
    m_path = p;
    m_active = active;
    m_scanned = false;
    m_loading = false;
    m_drives = p.isEmpty();
    beginResetModel();
    m_entries.clear();
    m_shown = 0;
    if (m_drives) {
        loadDrives();
    } else {
        // Открывали раньше — показываем сразу, свежий список придёт в фоне
        CachedDir c;
        if (ListCache::instance().get(p, &c)) {
            m_entries = c.entries;
            if (c.sort.column != m_sortColumn || c.sort.order != m_sortOrder)
                sortEntries(m_entries);
            m_shown = qMin(kPage, int(m_entries.size()));
        }
    }
    endResetModel();
    if (m_drives) {
        m_scanned = true;
        emit directoryLoaded(m_path);
        return;
    }
    if (m_active)
        activate();
}

void FsModel::activate()
{
    m_active = true;
    if (m_drives || m_scanned || m_loading)
        return;
    if (!m_path.isEmpty() && m_watcher->directories().isEmpty())
        m_watcher->addPath(m_path);
    // Из кэша уже что-то показано — свежее чтение не спешит (окна не грузятся все разом)
    startScan(!m_entries.isEmpty());
}

void FsModel::refresh()
{
    if (m_drives) {
        setRootPath(QString());
        return;
    }
    m_scanned = false;
    m_active = true;
    startScan(false);
}

void FsModel::loadDrives()
{
    for (const QFileInfo &d : QDir::drives()) {
        Entry e;
        e.name = QDir::fromNativeSeparators(d.absoluteFilePath()); // «C:/» — путь целиком
        e.flags = Dir | Special;
        m_entries.append(e);
    }
    m_shown = int(m_entries.size());
}

void FsModel::startScan(bool delayed)
{
    if (m_path.isEmpty())
        return;
    if (delayed) {
        // Очередь: сначала дать окну отрисоваться и показать кэш
        QTimer::singleShot(400, this, [this, g = m_generation] {
            if (g == m_generation)
                startScan(false);
        });
        return;
    }
    m_loading = true;
    const quint64 gen = ++m_generation;
    const QString path = m_path;
    const SortSpec spec{m_sortColumn, m_sortOrder};
    QPointer<FsModel> self(this);
    QThreadPool::globalInstance()->start([self, gen, path, spec] {
        QVector<Entry> list;
        const qint64 dm = mtimeOf(path);
        bool ok = dm >= 0;
        if (ok) {
            QDirIterator it(path, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
            while (it.hasNext()) {
                it.next();
                const QFileInfo fi = it.fileInfo();
                Entry e;
                e.name = fi.fileName();
                const bool dir = fi.isDir();
                e.size = dir ? 0 : fi.size();
                e.mtime = fi.lastModified().toMSecsSinceEpoch();
                e.flags = (dir ? Dir : 0) | (fi.isSymLink() ? Link : 0) | (fi.isHidden() ? Hidden : 0);
                if (dir && Git::isRepoRoot(fi.filePath()))
                    e.flags |= GitRepo; // .git внутри — цвет папки покажет состояние репозитория
#ifdef Q_OS_WIN
                if (fi.isSymLink() || e.name.endsWith(QLatin1String(".lnk"), Qt::CaseInsensitive))
                    e.flags |= Special;
#endif
                list.append(e);
            }
            // Сортировка по имени — здесь; по типу пересортирует модель (типы знает только она)
            std::sort(list.begin(), list.end(), [&spec](const Entry &a, const Entry &b) { return entryLess(a, b, spec, nullptr); });
        }
        if (!self)
            return;
        QMetaObject::invokeMethod(self.data(), [self, gen, path, dm, list, ok] {
            if (self)
                self->onScanned(gen, path, dm, list, ok);
        }, Qt::QueuedConnection);
    });
}

void FsModel::onScanned(quint64 generation, const QString &path, qint64 dirMtime, QVector<Entry> entries, bool ok)
{
    if (generation != m_generation || path != m_path)
        return; // уже ушли в другую папку
    m_loading = false;
    m_scanned = true;
    if (!ok) {
        beginResetModel();
        m_entries.clear();
        m_shown = 0;
        endResetModel();
        emit directoryLoaded(path);
        return;
    }
    if (m_sortColumn == 2)
        sortEntries(entries);
    ListCache::instance().put(path, CachedDir{dirMtime, entries, SortSpec{m_sortColumn, m_sortOrder}, 0});
    applyDiff(std::move(entries));
    emit directoryLoaded(path);
}

// Новый список поверх показанного: удалённые строки уходят, новые встают на место,
// изменившиеся обновляются — прокрутка и выделение не сбрасываются
void FsModel::applyDiff(QVector<Entry> fresh)
{
    if (m_entries.isEmpty()) {
        beginResetModel();
        m_entries = std::move(fresh);
        m_shown = qMin(kPage, int(m_entries.size()));
        endResetModel();
        return;
    }
    QHash<QString, int> freshIndex;
    freshIndex.reserve(fresh.size());
    for (int i = 0; i < fresh.size(); ++i)
        freshIndex.insert(fresh.at(i).name, i);
    // слишком много перемен — проще заменить целиком
    int removed = 0;
    for (const Entry &e : std::as_const(m_entries))
        removed += freshIndex.contains(e.name) ? 0 : 1;
    const int added = int(fresh.size()) - (int(m_entries.size()) - removed);
    if (removed + added > 2000) {
        beginResetModel();
        const int keep = m_shown;
        m_entries = std::move(fresh);
        m_shown = qMin(qMax(keep, kPage), int(m_entries.size()));
        endResetModel();
        return;
    }
    // 1. удалённые
    for (int i = int(m_entries.size()) - 1; i >= 0; --i) {
        if (freshIndex.contains(m_entries.at(i).name))
            continue;
        if (i < m_shown) {
            beginRemoveRows(QModelIndex(), i, i);
            m_entries.removeAt(i);
            --m_shown;
            endRemoveRows();
        } else {
            m_entries.removeAt(i);
        }
    }
    // 2. изменившиеся
    QHash<QString, int> have;
    have.reserve(m_entries.size());
    for (int i = 0; i < m_entries.size(); ++i) {
        Entry &e = m_entries[i];
        have.insert(e.name, i);
        const Entry &n = fresh.at(freshIndex.value(e.name));
        if (n.size != e.size || n.mtime != e.mtime || n.flags != e.flags) {
            const bool iconChanged = (n.flags ^ e.flags) & GitRepo;
            e = n;
            if (iconChanged && i < m_shown) // git init / удалили .git — значок (роль, не текст)
                emit dataChanged(index(i, 0), index(i, 0), {Qt::DecorationRole, Qt::ToolTipRole});
            // колонка имени не трогается: иначе сбросилось бы открытое переименование
            if (i < m_shown)
                emit dataChanged(index(i, 1), index(i, 3));
        }
    }
    // 3. новые — на своё место по сортировке
    for (const Entry &n : std::as_const(fresh)) {
        if (have.contains(n.name))
            continue;
        const auto pos = std::lower_bound(m_entries.begin(), m_entries.end(), n, [this](const Entry &a, const Entry &b) { return lessThan(a, b); });
        const int row = int(pos - m_entries.begin());
        if (row <= m_shown) {
            beginInsertRows(QModelIndex(), row, row);
            m_entries.insert(row, n);
            ++m_shown;
            endInsertRows();
        } else {
            m_entries.insert(row, n);
        }
    }
}

bool FsModel::lessThan(const Entry &a, const Entry &b) const
{
    return entryLess(a, b, SortSpec{m_sortColumn, m_sortOrder}, [this](const Entry &e) { return typeFor(e); });
}

void FsModel::sortEntries(QVector<Entry> &v) const
{
    if (m_sortColumn == 2) {
        // по типу: имя типа считаем один раз на расширение
        std::stable_sort(v.begin(), v.end(), [this](const Entry &a, const Entry &b) { return lessThan(a, b); });
    } else {
        const SortSpec s{m_sortColumn, m_sortOrder};
        std::sort(v.begin(), v.end(), [&s](const Entry &a, const Entry &b) { return entryLess(a, b, s, nullptr); });
    }
}

void FsModel::sort(int column, Qt::SortOrder order)
{
    if (column == m_sortColumn && order == m_sortOrder)
        return;
    m_sortColumn = qBound(0, column, 3);
    m_sortOrder = order;
    if (m_drives || m_entries.isEmpty())
        return;
    emit layoutAboutToBeChanged();
    // выделение и текущая строка — по именам: запомним старые индексы
    const QModelIndexList old = persistentIndexList();
    QVector<QString> oldNames;
    oldNames.reserve(old.size());
    for (const QModelIndex &i : old)
        oldNames << (i.row() < m_entries.size() ? m_entries.at(i.row()).name : QString());
    sortEntries(m_entries);
    QHash<QString, int> pos;
    pos.reserve(m_entries.size());
    for (int i = 0; i < m_entries.size(); ++i)
        pos.insert(m_entries.at(i).name, i);
    QModelIndexList now;
    now.reserve(old.size());
    for (int k = 0; k < old.size(); ++k) {
        const int row = pos.value(oldNames.at(k), -1);
        // ушла за показанную порцию — выделение с неё снимается
        now << (row < 0 || row >= m_shown ? QModelIndex() : createIndex(row, old.at(k).column()));
    }
    changePersistentIndexList(old, now);
    emit layoutChanged();
}

QString FsModel::pathOf(const Entry &e) const
{
    if (m_drives)
        return e.name;
    return m_path.endsWith(u'/') ? m_path + e.name : m_path + u'/' + e.name;
}

QModelIndex FsModel::index(int row, int column, const QModelIndex &parent) const
{
    if (parent.isValid() || row < 0 || row >= m_shown || column < 0 || column > 3)
        return QModelIndex();
    return createIndex(row, column);
}

QModelIndex FsModel::index(const QString &path)
{
    const QString p = QDir::fromNativeSeparators(path);
    const QString k = cacheKey(p);
    for (int i = 0; i < m_entries.size(); ++i) {
        if (cacheKey(pathOf(m_entries.at(i))) != k)
            continue;
        if (i >= m_shown) {
            beginInsertRows(QModelIndex(), m_shown, i);
            m_shown = i + 1;
            endInsertRows();
        }
        return createIndex(i, 0);
    }
    return QModelIndex();
}

QString FsModel::filePath(const QModelIndex &index) const
{
    if (!index.isValid() || index.row() >= m_entries.size())
        return QString();
    return pathOf(m_entries.at(index.row()));
}

bool FsModel::isDir(const QModelIndex &index) const
{
    return index.isValid() && index.row() < m_entries.size() && (m_entries.at(index.row()).flags & Dir);
}

qint64 FsModel::size(const QModelIndex &index) const
{
    return index.isValid() && index.row() < m_entries.size() ? m_entries.at(index.row()).size : 0;
}

QModelIndex FsModel::mkdir(const QString &name)
{
    if (m_drives || !QDir(m_path).mkdir(name))
        return QModelIndex();
    Entry e;
    e.name = name;
    e.flags = Dir;
    e.mtime = QDateTime::currentMSecsSinceEpoch();
    const auto pos = std::lower_bound(m_entries.begin(), m_entries.end(), e, [this](const Entry &a, const Entry &b) { return lessThan(a, b); });
    const int row = int(pos - m_entries.begin());
    if (row > m_shown) {
        beginInsertRows(QModelIndex(), m_shown, row - 1);
        m_shown = row;
        endInsertRows();
    }
    beginInsertRows(QModelIndex(), row, row);
    m_entries.insert(row, e);
    ++m_shown;
    endInsertRows();
    return createIndex(row, 0);
}

int FsModel::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_shown; }
int FsModel::columnCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : 4; }

bool FsModel::canFetchMore(const QModelIndex &parent) const { return !parent.isValid() && m_shown < m_entries.size(); }

void FsModel::fetchMore(const QModelIndex &parent)
{
    if (parent.isValid() || m_shown >= m_entries.size())
        return;
    const int next = qMin(int(m_entries.size()), m_shown + kPage);
    beginInsertRows(QModelIndex(), m_shown, next - 1);
    m_shown = next;
    endInsertRows();
}

void FsModel::fetchAll()
{
    if (m_shown >= m_entries.size())
        return;
    beginInsertRows(QModelIndex(), m_shown, int(m_entries.size()) - 1);
    m_shown = int(m_entries.size());
    endInsertRows();
}

QIcon FsModel::iconFor(const Entry &e) const
{
    if (!m_icons)
        return QIcon();
    const QString path = pathOf(e);
    // Своё лицо у дисков, ссылок, программ и значков; у остальных — по типу
    QString key;
    if (e.flags & Dir)
        key = (e.flags & (Special | Link)) ? path : QStringLiteral("<dir>");
    else {
        const QString sfx = QFileInfo(e.name).suffix().toLower();
        static const QStringList own = {QStringLiteral("exe"), QStringLiteral("lnk"), QStringLiteral("ico"), QStringLiteral("url"),
                                        QStringLiteral("cur"), QStringLiteral("ani"), QStringLiteral("scr"), QStringLiteral("appref-ms"),
                                        QStringLiteral("msc"), QStringLiteral("cpl"), QStringLiteral("website")};
        key = (sfx.isEmpty() || own.contains(sfx) || (e.flags & Link)) ? path : QStringLiteral("*.") + sfx;
    }
    int gitState = -1;
    if ((e.flags & GitRepo) && Git::available()) {
        gitState = Git::StatusCache::instance()->get(path).state();
        key += QStringLiteral("#git%1").arg(gitState);
    }
    auto it = m_iconCache.constFind(key);
    if (it != m_iconCache.constEnd())
        return *it;
    if (m_iconCache.size() > 6000)
        m_iconCache.clear();
    QIcon ic = m_icons->icon(QFileInfo(path));
    if (gitState >= 0)
        ic = Git::decorateIcon(ic, gitState);
    m_iconCache.insert(key, ic);
    return ic;
}

void FsModel::onGitChanged(const QString &repo)
{
    const QString dir = QFileInfo(repo).absolutePath();
    if (QDir::cleanPath(dir).compare(QDir::cleanPath(m_path), Qt::CaseInsensitive) != 0)
        return;
    const QString name = QFileInfo(repo).fileName();
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries.at(i).name.compare(name, Qt::CaseInsensitive) == 0) {
            if (i < m_shown)
                emit dataChanged(index(i, 0), index(i, 0), {Qt::DecorationRole, Qt::ToolTipRole});
            break;
        }
    }
}

QString FsModel::typeFor(const Entry &e) const
{
    QString key;
    if (m_drives)
        key = QStringLiteral("<drive>");
    else if (e.flags & Dir)
        key = QStringLiteral("<dir>");
    else
        key = QStringLiteral("*.") + QFileInfo(e.name).suffix().toLower();
    auto it = m_typeCache.constFind(key);
    if (it != m_typeCache.constEnd())
        return *it;
    const QString t = m_icons ? m_icons->type(QFileInfo(pathOf(e))) : QString();
    m_typeCache.insert(key, t);
    return t;
}

QVariant FsModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_entries.size())
        return QVariant();
    const Entry &e = m_entries.at(index.row());
    const int col = index.column();
    switch (role) {
    case Qt::DisplayRole:
        switch (col) {
        case 0:
            return m_drives ? AddressBar::displayName(e.name) : e.name;
        case 1:
            return (e.flags & Dir) ? QString() : formatSizeKB(e.size);
        case 2:
            return typeFor(e);
        case 3:
            return m_drives ? QString() : QLocale::system().toString(QDateTime::fromMSecsSinceEpoch(e.mtime), QLocale::ShortFormat);
        }
        break;
    case Qt::EditRole:
        return col == 0 ? QVariant(e.name) : QVariant();
    case Qt::DecorationRole:
        return col == 0 ? QVariant(iconFor(e)) : QVariant();
    case Qt::ToolTipRole:
        if ((e.flags & GitRepo) && Git::available())
            return Git::StatusCache::instance()->get(pathOf(e), false).summary();
        break;
    case Qt::TextAlignmentRole:
        return col == 1 ? QVariant(int(Qt::AlignRight | Qt::AlignVCenter)) : QVariant();
    case FilePathRole:
        return pathOf(e);
    case FileNameRole:
        return e.name;
    default:
        break;
    }
    return QVariant();
}

bool FsModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (role != Qt::EditRole || !index.isValid() || index.column() != 0 || m_drives)
        return false;
    const QString newName = value.toString().trimmed();
    Entry &e = m_entries[index.row()];
    if (newName.isEmpty() || newName == e.name || newName.contains(u'/') || newName.contains(u'\\'))
        return false;
    if (!QDir(m_path).rename(e.name, newName))
        return false;
    e.name = newName;
    emit dataChanged(index, this->index(index.row(), 3));
    m_rescan->start(); // место по сортировке и тип — со свежим списком
    return true;
}

QVariant FsModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation == Qt::Horizontal && role == Qt::DisplayRole) {
        switch (section) {
        case 0: return L("Имя");
        case 1: return L("Размер");
        case 2: return L("Тип");
        case 3: return L("Дата изменения");
        }
    }
    if (orientation == Qt::Horizontal && role == Qt::TextAlignmentRole)
        return int(section == 1 ? Qt::AlignRight | Qt::AlignVCenter : Qt::AlignLeft | Qt::AlignVCenter);
    return QAbstractTableModel::headerData(section, orientation, role);
}

Qt::ItemFlags FsModel::flags(const QModelIndex &index) const
{
    if (!index.isValid())
        return Qt::ItemIsDropEnabled;
    Qt::ItemFlags f = Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsDragEnabled | Qt::ItemNeverHasChildren;
    if (index.column() == 0 && !m_drives)
        f |= Qt::ItemIsEditable;
    if (index.row() < m_entries.size() && (m_entries.at(index.row()).flags & Dir))
        f |= Qt::ItemIsDropEnabled;
    return f;
}

QStringList FsModel::mimeTypes() const { return {QStringLiteral("text/uri-list")}; }

QMimeData *FsModel::mimeData(const QModelIndexList &indexes) const
{
    QList<QUrl> urls;
    QSet<int> rows;
    for (const QModelIndex &i : indexes) {
        if (i.isValid() && !rows.contains(i.row())) {
            rows.insert(i.row());
            urls << QUrl::fromLocalFile(filePath(i));
        }
    }
    auto *md = new QMimeData;
    md->setUrls(urls);
    return md;
}

Qt::DropActions FsModel::supportedDragActions() const { return Qt::CopyAction | Qt::MoveAction | Qt::LinkAction; }
Qt::DropActions FsModel::supportedDropActions() const { return Qt::CopyAction | Qt::MoveAction | Qt::LinkAction; }
