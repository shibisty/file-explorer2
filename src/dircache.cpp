#include "dircache.h"
#include "naturalsort.h"

#include <QCollator>
#include <QCoreApplication>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QRunnable>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>

namespace {

const quint32 kMagic = 0x45324443; // «E2DC»
const quint32 kVersion = 2;
const int kMaxEntries = 30000;

QString cacheFile()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    QDir().mkpath(dir);
    return dir + QStringLiteral("/dircache.bin");
}

qint64 dirMtime(const QString &path)
{
    const QFileInfo fi(path);
    if (!fi.exists())
        return -1;
    const QDateTime t = fi.lastModified();
    return t.isValid() ? t.toMSecsSinceEpoch() : 0;
}

// Чтение папки в фоне: подпапки, затем быстрая проверка «есть ли внутри подпапки»
class ScanTask : public QRunnable
{
public:
    ScanTask(const QString &path, qint64 knownMtime, bool force, QPointer<DirCache> owner,
             std::function<void(DirCache::Listing, bool changed, bool ok)> done)
        : m_path(path)
        , m_known(knownMtime)
        , m_force(force)
        , m_owner(owner)
        , m_done(std::move(done))
    {
        setAutoDelete(true);
    }

    void run() override
    {
        DirCache::Listing l;
        const qint64 mt = dirMtime(m_path);
        if (mt < 0) {
            deliver(l, false, false);
            return;
        }
        if (!m_force && m_known >= 0 && mt == m_known) {
            l.mtime = mt;
            deliver(l, false, true); // не менялась
            return;
        }
        l.mtime = mt;
        QDir d(m_path);
        const QFileInfoList list = d.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::NoSort);
        QVector<QPair<QString, char>> items;
        items.reserve(list.size());
        for (const QFileInfo &fi : list) {
            char f = 0;
            if (fi.isSymLink())
                f |= DirCache::Special;
            if (fi.isHidden())
                f |= DirCache::Hidden;
            items.append({fi.fileName(), f});
        }
        std::sort(items.begin(), items.end(), [](const auto &a, const auto &b) { return DirCache::compareNames(a.first, b.first) < 0; });
        // Есть ли у подпапок свои подпапки — чтобы не рисовать лишних стрелок.
        // Ограничено по времени: медленный диск не задерживает список.
        QElapsedTimer timer;
        timer.start();
        for (auto &it : items) {
            if (timer.elapsed() > 1500)
                break;
            const QString child = m_path + (m_path.endsWith(u'/') ? QString() : QStringLiteral("/")) + it.first;
#ifdef Q_OS_WIN
            if (QFileInfo::exists(child + QStringLiteral("/desktop.ini")))
                it.second |= DirCache::Special;
#endif
            if (it.second & DirCache::Special && QFileInfo(child).isSymLink()) {
                it.second |= DirCache::Probed | DirCache::HasChildren; // ссылку не открываем заранее
                continue;
            }
            QDirIterator sub(child, QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
            it.second |= DirCache::Probed;
            if (sub.hasNext())
                it.second |= DirCache::HasChildren;
        }
        for (const auto &it : items) {
            l.names << it.first;
            l.flags.append(it.second);
        }
        deliver(l, true, true);
    }

private:
    void deliver(const DirCache::Listing &l, bool changed, bool ok)
    {
        if (!m_owner)
            return;
        auto done = m_done;
        QMetaObject::invokeMethod(m_owner.data(), [done, l, changed, ok] { done(l, changed, ok); }, Qt::QueuedConnection);
    }

    QString m_path;
    qint64 m_known;
    bool m_force;
    QPointer<DirCache> m_owner;
    std::function<void(DirCache::Listing, bool, bool)> m_done;
};

} // namespace

DirCache *DirCache::instance()
{
    static DirCache *c = new DirCache(qApp);
    return c;
}

DirCache::DirCache(QObject *parent)
    : QObject(parent)
    , m_pool(new QThreadPool(this))
    , m_saveTimer(new QTimer(this))
{
    qRegisterMetaType<DirCache::Listing>();
    m_pool->setMaxThreadCount(4);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(5000);
    connect(m_saveTimer, &QTimer::timeout, this, &DirCache::save);
    connect(qApp, &QCoreApplication::aboutToQuit, this, &DirCache::save);
    load();
}

int DirCache::compareNames(const QString &a, const QString &b) { return naturalCompare(a, b); }

QString DirCache::key(const QString &path)
{
    QString k = QDir::fromNativeSeparators(path);
    if (k.size() > 1 && k.endsWith(u'/') && !k.endsWith(QLatin1String(":/")))
        k.chop(1);
#ifdef Q_OS_WIN
    k = k.toLower();
#endif
    return k;
}

bool DirCache::lookup(const QString &path, Listing *out)
{
    auto it = m_map.find(key(path));
    if (it == m_map.end())
        return false;
    it->used = QDateTime::currentSecsSinceEpoch();
    if (out)
        *out = *it;
    return true;
}

void DirCache::request(const QString &path, bool force)
{
    const QString k = key(path);
    if (m_inFlight.contains(k) && !force)
        return;
    m_inFlight.insert(k);
    const qint64 known = m_map.contains(k) ? m_map.value(k).mtime : -1;
    QPointer<DirCache> self(this);
    m_pool->start(new ScanTask(path, known, force, self, [this, path](const Listing &l, bool changed, bool ok) { finished(path, l, changed, ok); }));
}

void DirCache::finished(const QString &path, const Listing &listing, bool changed, bool ok)
{
    const QString k = key(path);
    m_inFlight.remove(k);
    if (!ok) {
        if (m_map.remove(k))
            scheduleSave();
        emit failed(path);
        return;
    }
    if (!changed) {
        emit unchanged(path);
        return;
    }
    Listing l = listing;
    l.used = QDateTime::currentSecsSinceEpoch();
    const auto old = m_map.constFind(k);
    const bool same = old != m_map.constEnd() && old->names == l.names && old->flags == l.flags;
    m_map.insert(k, l);
    scheduleSave();
    if (same)
        emit unchanged(path);
    else
        emit updated(path, l);
}

void DirCache::scheduleSave()
{
    m_dirty = true;
    m_saveTimer->start();
}

void DirCache::load()
{
    QFile f(cacheFile());
    if (!f.open(QIODevice::ReadOnly))
        return;
    QDataStream in(&f);
    in.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0, version = 0, count = 0;
    in >> magic >> version >> count;
    if (magic != kMagic || version != kVersion || count > 1000000)
        return;
    m_map.reserve(int(count));
    for (quint32 i = 0; i < count && in.status() == QDataStream::Ok; ++i) {
        QString k;
        Listing l;
        in >> k >> l.mtime >> l.used >> l.names >> l.flags;
        if (in.status() == QDataStream::Ok && l.flags.size() == l.names.size())
            m_map.insert(k, l);
    }
}

void DirCache::save()
{
    if (!m_dirty)
        return;
    m_dirty = false;
    // Старые записи — прочь, чтобы файл не рос бесконечно
    if (m_map.size() > kMaxEntries) {
        QVector<QPair<qint64, QString>> order;
        order.reserve(m_map.size());
        for (auto it = m_map.cbegin(); it != m_map.cend(); ++it)
            order.append({it->used, it.key()});
        std::sort(order.begin(), order.end());
        for (int i = 0; i < order.size() - kMaxEntries; ++i)
            m_map.remove(order.at(i).second);
    }
    QSaveFile f(cacheFile());
    if (!f.open(QIODevice::WriteOnly))
        return;
    QDataStream out(&f);
    out.setVersion(QDataStream::Qt_6_0);
    out << kMagic << kVersion << quint32(m_map.size());
    for (auto it = m_map.cbegin(); it != m_map.cend(); ++it)
        out << it.key() << it->mtime << it->used << it->names << it->flags;
    f.commit();
}
