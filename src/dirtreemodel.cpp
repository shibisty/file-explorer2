#include "git.h"
#include "dirtreemodel.h"

#include "addressbar.h"

#include <QDir>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QTimer>

DirTreeModel::DirTreeModel(QObject *parent)
    : QAbstractItemModel(parent)
    , m_root(new Node)
    , m_watcher(new QFileSystemWatcher(this))
{
    QFileIconProvider icons;
    m_folderIcon = icons.icon(QFileIconProvider::Folder);
    connect(Git::StatusCache::instance(), &Git::StatusCache::changed, this, [this](const QString &repo) {
        if (Node *n = findPath(repo)) {
            const QModelIndex i = indexOf(n);
            emit dataChanged(i, i, {Qt::DecorationRole, Qt::ToolTipRole});
        }
    });
    m_root->fetched = true;
    // Корни: диски (Windows) или «/»
#ifdef Q_OS_WIN
    for (const QFileInfo &d : QDir::drives()) {
        auto *n = new Node;
        n->path = QDir::fromNativeSeparators(d.absoluteFilePath());
        if (!n->path.endsWith(u'/'))
            n->path += u'/';
        n->name = AddressBar::displayName(n->path);
        n->parent = m_root;
        n->drive = true;
        n->flags = DirCache::Probed | DirCache::HasChildren;
        m_root->children << n;
        m_icons.insert(n->path, icons.icon(d));
    }
#else
    auto *n = new Node;
    n->path = QStringLiteral("/");
    n->name = QStringLiteral("/");
    n->parent = m_root;
    n->drive = true;
    n->flags = DirCache::Probed | DirCache::HasChildren;
    m_root->children << n;
    m_icons.insert(n->path, icons.icon(QFileIconProvider::Drive));
#endif
    connect(DirCache::instance(), &DirCache::updated, this, &DirTreeModel::onUpdated);
    connect(DirCache::instance(), &DirCache::unchanged, this, [this](const QString &p) {
        if (Node *n = findPath(p))
            n->verified = true;
        tryReveal();
    });
    connect(DirCache::instance(), &DirCache::failed, this, &DirTreeModel::onFailed);
    // Изменилось на диске — перечитать только эту папку
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, [](const QString &p) { DirCache::instance()->request(p, true); });
}

DirTreeModel::~DirTreeModel() { deleteNode(m_root); }

void DirTreeModel::deleteNode(Node *n)
{
    for (Node *c : std::as_const(n->children))
        deleteNode(c);
    if (!n->path.isEmpty()) {
        const QString k = key(n->path);
        if (m_byPath.value(k) == n)
            m_byPath.remove(k);
        if (m_pending.value(k) == n)
            m_pending.remove(k);
        if (n->fetched)
            m_watcher->removePath(n->path);
    }
    delete n;
}

QString DirTreeModel::key(const QString &path)
{
    QString k = QDir::fromNativeSeparators(path);
    if (k.size() > 1 && k.endsWith(u'/') && !k.endsWith(QLatin1String(":/")))
        k.chop(1);
#ifdef Q_OS_WIN
    k = k.toLower();
#endif
    return k;
}

QString DirTreeModel::childPath(const Node *parent, const QString &name)
{
    return parent->path.endsWith(u'/') ? parent->path + name : parent->path + u'/' + name;
}

DirTreeModel::Node *DirTreeModel::nodeOf(const QModelIndex &index) const
{
    return index.isValid() ? static_cast<Node *>(index.internalPointer()) : m_root;
}

QModelIndex DirTreeModel::indexOf(Node *n) const
{
    if (!n || n == m_root || !n->parent)
        return QModelIndex();
    const int row = int(n->parent->children.indexOf(n));
    return row < 0 ? QModelIndex() : createIndex(row, 0, n);
}

QModelIndex DirTreeModel::index(int row, int column, const QModelIndex &parent) const
{
    Node *p = nodeOf(parent);
    if (column != 0 || row < 0 || row >= p->children.size())
        return QModelIndex();
    return createIndex(row, 0, p->children.at(row));
}

QModelIndex DirTreeModel::parent(const QModelIndex &child) const
{
    if (!child.isValid())
        return QModelIndex();
    return indexOf(nodeOf(child)->parent);
}

int DirTreeModel::rowCount(const QModelIndex &parent) const
{
    return parent.column() > 0 ? 0 : int(nodeOf(parent)->children.size());
}

int DirTreeModel::columnCount(const QModelIndex &) const { return 1; }

bool DirTreeModel::hasChildren(const QModelIndex &parent) const
{
    const Node *n = nodeOf(parent);
    if (n == m_root || n->fetched)
        return !n->children.isEmpty();
    // Ещё не читали: что известно из кэша о самой папке или из проверки родителя
    DirCache::Listing l;
    if (DirCache::instance()->lookup(n->path, &l))
        return !l.names.isEmpty();
    if (n->flags & DirCache::Probed)
        return n->flags & DirCache::HasChildren;
    return true; // неизвестно — показываем стрелку, как Проводник
}

bool DirTreeModel::canFetchMore(const QModelIndex &parent) const
{
    const Node *n = nodeOf(parent);
    return n != m_root && !n->fetched && !n->requested;
}

void DirTreeModel::fetchMore(const QModelIndex &parent)
{
    Node *n = nodeOf(parent);
    if (n == m_root || n->fetched || n->requested)
        return;
    n->requested = true;
    DirCache::Listing l;
    if (DirCache::instance()->lookup(n->path, &l)) {
        apply(n, l);                                  // мгновенно из кэша…
        DirCache::instance()->request(n->path, false); // …и в фоне сверить дату
    } else {
        m_pending.insert(key(n->path), n);
        DirCache::instance()->request(n->path, false); // новая ветка — читаем сейчас
    }
}

void DirTreeModel::setWatched(const QModelIndex &index, bool on)
{
    Node *n = nodeOf(index);
    if (n == m_root || n->path.isEmpty())
        return;
    if (on) {
        if (!m_watcher->directories().contains(n->path) && m_watcher->directories().size() < 512)
            m_watcher->addPath(n->path);
    } else {
        m_watcher->removePath(n->path);
    }
}

DirTreeModel::Node *DirTreeModel::findPath(const QString &path) const
{
    return m_byPath.value(key(path), nullptr);
}

void DirTreeModel::onUpdated(const QString &path, const DirCache::Listing &l)
{
    Node *n = findPath(path);
    if (!n)
        n = m_pending.value(key(path), nullptr); // первое чтение ветки
    if (n) {
        apply(n, l);
        n->verified = true;
    }
    tryReveal();
}

void DirTreeModel::onFailed(const QString &path)
{
    // Папки больше нет — убираем её из родителя
    Node *n = findPath(path);
    if (!n)
        n = m_pending.value(key(path), nullptr);
    if (!n || !n->parent || n->drive)
        return;
    Node *p = n->parent;
    const int row = int(p->children.indexOf(n));
    if (row < 0)
        return;
    beginRemoveRows(indexOf(p), row, row);
    p->children.removeAt(row);
    deleteNode(n);
    endRemoveRows();
}

// Слияние нового списка с уже показанным: раскрытые ветки остаются на месте
void DirTreeModel::apply(Node *n, const DirCache::Listing &l)
{
    const QModelIndex pidx = indexOf(n);
    const bool first = !n->fetched;
    n->fetched = true;
    n->requested = true;
    m_pending.remove(key(n->path));
    m_byPath.insert(key(n->path), n);
    if (first && n->children.isEmpty()) {
        if (!l.names.isEmpty()) {
            beginInsertRows(pidx, 0, int(l.names.size()) - 1);
            for (int i = 0; i < l.names.size(); ++i) {
                auto *c = new Node;
                c->name = l.names.at(i);
                c->path = childPath(n, c->name);
                c->parent = n;
                c->flags = l.flags.at(i);
                n->children << c;
            }
            endInsertRows();
        } else {
            // пусто — стрелка у папки должна исчезнуть
            emit dataChanged(pidx, pidx);
        }
        return;
    }
    int i = 0, j = 0;
    while (i < n->children.size() || j < l.names.size()) {
        const int cmp = i >= n->children.size() ? 1 : j >= l.names.size() ? -1 : DirCache::compareNames(n->children.at(i)->name, l.names.at(j));
        if (cmp == 0) {
            Node *c = n->children.at(i);
            if (c->flags != l.flags.at(j)) {
                c->flags = l.flags.at(j);
                const QModelIndex ci = createIndex(i, 0, c);
                emit dataChanged(ci, ci);
            }
            ++i;
            ++j;
        } else if (cmp < 0) {
            beginRemoveRows(pidx, i, i);
            Node *gone = n->children.takeAt(i);
            deleteNode(gone);
            endRemoveRows();
        } else {
            beginInsertRows(pidx, i, i);
            auto *c = new Node;
            c->name = l.names.at(j);
            c->path = childPath(n, c->name);
            c->parent = n;
            c->flags = l.flags.at(j);
            n->children.insert(i, c);
            endInsertRows();
            ++i;
            ++j;
        }
    }
    emit dataChanged(pidx, pidx);
}

QString DirTreeModel::filePath(const QModelIndex &index) const
{
    const Node *n = nodeOf(index);
    return n == m_root ? QString() : n->path;
}

QVariant DirTreeModel::data(const QModelIndex &index, int role) const
{
    const Node *n = nodeOf(index);
    if (n == m_root)
        return QVariant();
    switch (role) {
    case Qt::DisplayRole:
        return n->name;
    case Qt::ToolTipRole:
        if (m_isRepo.value(n->path) && Git::available())
            return QDir::toNativeSeparators(n->path) + u'\n' + Git::StatusCache::instance()->get(n->path, false).summary();
        return QDir::toNativeSeparators(n->path);
    case Qt::DecorationRole: {
        if (!n->drive && !(n->flags & DirCache::Special)) {
            // git-репозиторий — цветная папка (как в списке)
            auto r = m_isRepo.constFind(n->path);
            if (r == m_isRepo.constEnd())
                r = m_isRepo.insert(n->path, Git::isRepoRoot(n->path));
            if (*r && Git::available()) {
                const int st = Git::StatusCache::instance()->get(n->path).state();
                auto gi = m_gitIcons.constFind(st);
                if (gi == m_gitIcons.constEnd())
                    gi = m_gitIcons.insert(st, Git::decorateIcon(m_folderIcon, st));
                return *gi;
            }
            return m_folderIcon;
        }
        auto it = m_icons.constFind(n->path);
        if (it != m_icons.constEnd())
            return *it;
        // Особая папка (Рабочий стол, Загрузки, ссылка…) — значок системы, один раз
        const QIcon ic = QFileIconProvider().icon(QFileInfo(n->path));
        m_icons.insert(n->path, ic.isNull() ? m_folderIcon : ic);
        return m_icons.value(n->path);
    }
    case Qt::UserRole + 1:
        return n->path;
    default:
        return QVariant();
    }
}

void DirTreeModel::reveal(const QString &path, std::function<void(const QModelIndex &)> done)
{
    m_reveals.clear(); // важен только последний переход
    m_reveals.append({QDir::fromNativeSeparators(path), std::move(done)});
    tryReveal();
}

// Идём от корня к папке: прочитанные уровни — сразу, остальные — запросом
void DirTreeModel::tryReveal()
{
    if (m_reveals.isEmpty())
        return;
    const Reveal r = m_reveals.first();
    const QString target = key(r.path);
    Node *cur = nullptr;
    for (Node *c : std::as_const(m_root->children)) {
        const QString k = key(c->path);
        if (target == k || target.startsWith(k.endsWith(u'/') ? k : k + u'/')) {
            cur = c;
            break;
        }
    }
    while (cur) {
        const QString k = key(cur->path);
        if (k == target) {
            m_reveals.clear();
            r.done(indexOf(cur));
            return;
        }
        if (!cur->fetched) {
            fetchMore(indexOf(cur));
            if (!cur->fetched)
                return; // ждём чтения с диска — вернёмся из onUpdated
        }
        Node *next = nullptr;
        for (Node *c : std::as_const(cur->children)) {
            const QString ck = key(c->path);
            if (target == ck || target.startsWith(ck + u'/')) {
                next = c;
                break;
            }
        }
        if (!next && !cur->verified)
            return; // список из кэша — дождёмся свежего, папка могла появиться недавно
        if (!next) {
            // такой папки в списке нет — показываем ближайшую
            m_reveals.clear();
            r.done(indexOf(cur));
            return;
        }
        cur = next;
    }
    m_reveals.clear();
}
