#include "history.h"

#include "appsettings.h"
#include "connections.h"
#include "fastcdc.h"
#include "i18n.h"
#include "vfs.h"
#include "vfsmanager.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QPointer>
#include <QScopeGuard>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QUuid>

#include <memory>

namespace {

const quint32 kPackMagic = 0x45324850;    // «E2HP»
const quint32 kTrailerMagic = 0x45324854; // «E2HT»
const int kHashLen = 32;

QString key(const QString &path)
{
    QString k = QDir::cleanPath(QDir::fromNativeSeparators(path));
#ifdef Q_OS_WIN
    k = k.toLower();
#endif
    return k;
}

QByteArray blake(const QByteArray &data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Blake2b_256);
}

// ---------------------------------------------------------------- пачки версий

struct ChunkLoc
{
    int pack = 0;
    qint64 offset = 0;
    quint32 clen = 0;
    quint32 len = 0;
    quint8 method = 0; // 0 — как есть, 1 — zlib
};

using ChunkIndex = QHash<QByteArray, ChunkLoc>;

struct PackTrailer
{
    QVector<QPair<QByteArray, ChunkLoc>> fresh; // новые чанки этой пачки
    QVector<QByteArray> sequence;               // все чанки версии по порядку
    qint64 fileSize = 0;
    qint64 mtime = 0;
    QByteArray fileHash;
};

QString packPath(const QString &dir, int n) { return dir + QStringLiteral("/packs/%1.pack").arg(n); }

bool readTrailer(const QString &file, int n, PackTrailer *out, bool withSequence, QString *err)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        *err = f.errorString();
        return false;
    }
    if (f.size() < 16) {
        *err = QStringLiteral("pack too small");
        return false;
    }
    f.seek(f.size() - 8);
    QDataStream tail(&f);
    quint32 tlen = 0, magic = 0;
    tail >> tlen >> magic;
    if (magic != kTrailerMagic || qint64(tlen) > f.size() - 8) {
        *err = QStringLiteral("damaged pack %1").arg(n);
        return false;
    }
    f.seek(f.size() - 8 - tlen);
    QDataStream in(&f);
    quint32 freshCount = 0;
    in >> freshCount;
    out->fresh.reserve(int(freshCount));
    for (quint32 i = 0; i < freshCount && in.status() == QDataStream::Ok; ++i) {
        QByteArray h(kHashLen, Qt::Uninitialized);
        in.readRawData(h.data(), kHashLen);
        ChunkLoc l;
        l.pack = n;
        in >> l.offset >> l.clen >> l.len >> l.method;
        out->fresh.append({h, l});
    }
    if (!withSequence)
        return in.status() == QDataStream::Ok;
    quint32 seqCount = 0;
    in >> seqCount;
    out->sequence.reserve(int(seqCount));
    for (quint32 i = 0; i < seqCount && in.status() == QDataStream::Ok; ++i) {
        QByteArray h(kHashLen, Qt::Uninitialized);
        in.readRawData(h.data(), kHashLen);
        out->sequence.append(h);
    }
    out->fileHash = QByteArray(kHashLen, Qt::Uninitialized);
    in >> out->fileSize >> out->mtime;
    in.readRawData(out->fileHash.data(), kHashLen);
    if (in.status() != QDataStream::Ok) {
        *err = QStringLiteral("damaged pack %1").arg(n);
        return false;
    }
    return true;
}

// Индекс чанков файла — по «новым» частям всех пачек; держим в памяти
QMutex g_indexMutex;
QHash<QString, std::shared_ptr<ChunkIndex>> g_indexes;
QHash<QString, int> g_indexUpTo;

std::shared_ptr<ChunkIndex> indexFor(const QString &dir, int upTo, QString *err)
{
    QMutexLocker lock(&g_indexMutex);
    std::shared_ptr<ChunkIndex> idx = g_indexes.value(dir);
    int from = g_indexUpTo.value(dir, 0) + 1;
    if (!idx) {
        idx = std::make_shared<ChunkIndex>();
        from = 1;
    }
    for (int n = from; n <= upTo; ++n) {
        const QString p = packPath(dir, n);
        if (!QFileInfo::exists(p))
            continue; // версия удалена
        PackTrailer t;
        if (!readTrailer(p, n, &t, false, err))
            return nullptr;
        for (const auto &c : std::as_const(t.fresh))
            idx->insert(c.first, c.second);
    }
    g_indexes.insert(dir, idx);
    g_indexUpTo.insert(dir, qMax(upTo, g_indexUpTo.value(dir)));
    return idx;
}

void forgetIndex(const QString &dir)
{
    QMutexLocker lock(&g_indexMutex);
    g_indexes.remove(dir);
    g_indexUpTo.remove(dir);
}

struct SnapshotResult
{
    bool ok = false;
    bool unchanged = false; // содержимое как в прошлой версии
    bool busy = false;      // файл меняется прямо сейчас
    QString error;
    History::Version v;
};

// Записать версию n файла: чанки FastCDC, новые — в пачку, затем список всех чанков
SnapshotResult writeVersion(const QString &dir, int n, const QString &file, const FastCdc::Params &params, const QString &lastHash)
{
    SnapshotResult r;
    const QFileInfo before(file);
    if (!before.exists()) {
        r.error = L("Файл не найден");
        return r;
    }
    QString err;
    std::shared_ptr<ChunkIndex> idx = indexFor(dir, n - 1, &err);
    if (!idx) {
        r.error = err;
        return r;
    }
    QFile in(file);
    if (!in.open(QIODevice::ReadOnly)) {
        r.error = in.errorString();
        r.busy = true; // занят другой программой — попробуем позже
        return r;
    }
    QDir().mkpath(dir + QStringLiteral("/packs"));
    const QString tmp = packPath(dir, n) + QStringLiteral(".tmp");
    QFile out(tmp);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        r.error = out.errorString();
        return r;
    }
    QDataStream os(&out);
    os << kPackMagic << quint32(1);

    QCryptographicHash whole(QCryptographicHash::Blake2b_256);
    QVector<QPair<QByteArray, ChunkLoc>> fresh;
    QVector<QByteArray> sequence;
    QSet<QByteArray> seenFresh;
    QByteArray buf;
    bool eof = false;
    const qint64 readSize = qint64(params.maxSize) * 4;
    while (true) {
        if (!eof && buf.size() < qint64(params.maxSize)) {
            const QByteArray more = in.read(readSize);
            if (more.isEmpty())
                eof = true;
            buf += more;
        }
        if (buf.isEmpty())
            break;
        const size_t len = FastCdc::cut(reinterpret_cast<const uint8_t *>(buf.constData()), size_t(buf.size()), params);
        const QByteArray chunk = buf.left(qsizetype(len));
        buf.remove(0, qsizetype(len));
        whole.addData(chunk);
        const QByteArray h = blake(chunk);
        sequence.append(h);
        r.v.chunks++;
        if (idx->contains(h) || seenFresh.contains(h))
            continue;
        seenFresh.insert(h);
        ChunkLoc loc;
        loc.pack = n;
        loc.offset = out.pos();
        loc.len = quint32(chunk.size());
        QByteArray stored = qCompress(chunk, 6);
        if (stored.size() < chunk.size()) {
            loc.method = 1;
        } else {
            stored = chunk;
            loc.method = 0;
        }
        loc.clen = quint32(stored.size());
        out.write(stored);
        fresh.append({h, loc});
        r.v.newChunks++;
        r.v.newBytes += chunk.size();
    }
    in.close();
    // Файл менялся, пока его читали, — версия была бы смесью; повторим позже
    const QFileInfo after(file);
    if (after.size() != before.size() || after.lastModified() != before.lastModified()) {
        out.close();
        QFile::remove(tmp);
        r.busy = true;
        return r;
    }
    const QByteArray fileHash = whole.result();
    r.v.hash = QString::fromLatin1(fileHash.toHex());
    if (!lastHash.isEmpty() && r.v.hash == lastHash) {
        out.close();
        QFile::remove(tmp);
        r.unchanged = true;
        r.ok = true;
        return r;
    }
    // Хвост пачки: новые чанки, затем вся последовательность версии
    const qint64 trailerStart = out.pos();
    os << quint32(fresh.size());
    for (const auto &c : std::as_const(fresh)) {
        os.writeRawData(c.first.constData(), kHashLen);
        os << c.second.offset << c.second.clen << c.second.len << c.second.method;
    }
    os << quint32(sequence.size());
    for (const QByteArray &h : std::as_const(sequence))
        os.writeRawData(h.constData(), kHashLen);
    os << qint64(before.size()) << qint64(before.lastModified().toMSecsSinceEpoch());
    os.writeRawData(fileHash.constData(), kHashLen);
    const quint32 tlen = quint32(out.pos() - trailerStart);
    os << tlen << kTrailerMagic;
    out.close();
    if (os.status() != QDataStream::Ok || out.error() != QFile::NoError) {
        QFile::remove(tmp);
        r.error = L("Не удалось записать версию (нет места на диске?)");
        return r;
    }
    QFile::remove(packPath(dir, n));
    if (!QFile::rename(tmp, packPath(dir, n))) {
        r.error = L("Не удалось записать версию");
        return r;
    }
    {
        QMutexLocker lock(&g_indexMutex);
        for (const auto &c : std::as_const(fresh))
            idx->insert(c.first, c.second);
        g_indexUpTo.insert(dir, n);
    }
    r.ok = true;
    r.v.n = n;
    r.v.time = QDateTime::currentDateTime();
    r.v.size = before.size();
    r.v.mtime = before.lastModified().toMSecsSinceEpoch();
    r.v.packBytes = QFileInfo(packPath(dir, n)).size();
    return r;
}

// Собрать версию n в файл target (через временный файл — целиком или никак)
bool materialize(const QString &dir, int n, int latest, const QString &target, QString *err)
{
    PackTrailer t;
    if (!readTrailer(packPath(dir, n), n, &t, true, err))
        return false;
    std::shared_ptr<ChunkIndex> idx = indexFor(dir, latest, err);
    if (!idx)
        return false;
    QSaveFile out(target);
    if (!out.open(QIODevice::WriteOnly)) {
        *err = out.errorString();
        return false;
    }
    QHash<int, QFile *> packs;
    const auto cleanup = qScopeGuard([&packs] { qDeleteAll(packs); });
    QCryptographicHash whole(QCryptographicHash::Blake2b_256);
    for (const QByteArray &h : std::as_const(t.sequence)) {
        const auto it = idx->constFind(h);
        if (it == idx->constEnd()) {
            *err = L("В истории не хватает части данных (версия повреждена)");
            out.cancelWriting();
            return false;
        }
        QFile *pf = packs.value(it->pack);
        if (!pf) {
            pf = new QFile(packPath(dir, it->pack));
            if (!pf->open(QIODevice::ReadOnly)) {
                *err = pf->errorString();
                delete pf;
                out.cancelWriting();
                return false;
            }
            packs.insert(it->pack, pf);
        }
        pf->seek(it->offset);
        QByteArray data = pf->read(it->clen);
        if (it->method == 1)
            data = qUncompress(data);
        if (quint32(data.size()) != it->len || blake(data) != h) {
            *err = L("Часть данных версии повреждена");
            out.cancelWriting();
            return false;
        }
        whole.addData(data);
        out.write(data);
    }
    if (whole.result() != t.fileHash) {
        *err = L("Контрольная сумма версии не совпала");
        out.cancelWriting();
        return false;
    }
    if (!out.commit()) {
        *err = out.errorString();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- manifest.json

QJsonObject versionToJson(const History::Version &v)
{
    return QJsonObject{{QStringLiteral("n"), v.n},
                       {QStringLiteral("time"), v.time.toString(Qt::ISODateWithMs)},
                       {QStringLiteral("size"), double(v.size)},
                       {QStringLiteral("mtime"), double(v.mtime)},
                       {QStringLiteral("hash"), v.hash},
                       {QStringLiteral("newBytes"), double(v.newBytes)},
                       {QStringLiteral("packBytes"), double(v.packBytes)},
                       {QStringLiteral("chunks"), v.chunks},
                       {QStringLiteral("newChunks"), v.newChunks},
                       {QStringLiteral("note"), v.note}};
}

History::Version versionFromJson(const QJsonObject &o)
{
    History::Version v;
    v.n = o.value(QStringLiteral("n")).toInt();
    v.time = QDateTime::fromString(o.value(QStringLiteral("time")).toString(), Qt::ISODateWithMs);
    v.size = qint64(o.value(QStringLiteral("size")).toDouble());
    v.mtime = qint64(o.value(QStringLiteral("mtime")).toDouble());
    v.hash = o.value(QStringLiteral("hash")).toString();
    v.newBytes = qint64(o.value(QStringLiteral("newBytes")).toDouble());
    v.packBytes = qint64(o.value(QStringLiteral("packBytes")).toDouble());
    v.chunks = o.value(QStringLiteral("chunks")).toInt();
    v.newChunks = o.value(QStringLiteral("newChunks")).toInt();
    v.note = o.value(QStringLiteral("note")).toString();
    return v;
}

QJsonObject readManifest(const QString &dir)
{
    QFile f(dir + QStringLiteral("/manifest.json"));
    if (!f.open(QIODevice::ReadOnly))
        return QJsonObject();
    return QJsonDocument::fromJson(f.readAll()).object();
}

bool writeManifest(const QString &dir, const QJsonObject &m)
{
    QDir().mkpath(dir);
    QSaveFile f(dir + QStringLiteral("/manifest.json"));
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(m).toJson(QJsonDocument::Indented));
    return f.commit();
}

FastCdc::Params paramsFrom(const QJsonObject &m)
{
    const QJsonObject c = m.value(QStringLiteral("chunker")).toObject();
    FastCdc::Params p;
    p.minSize = quint32(c.value(QStringLiteral("min")).toInt(int(p.minSize)));
    p.avgSize = quint32(c.value(QStringLiteral("avg")).toInt(int(p.avgSize)));
    p.maxSize = quint32(c.value(QStringLiteral("max")).toInt(int(p.maxSize)));
    return p;
}

} // namespace

// ================================================================ History

History *History::instance()
{
    static History *h = new History(qApp);
    return h;
}

QString History::defaultStoreDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/history");
}

History::History(QObject *parent)
    : QObject(parent)
    , m_watcher(new QFileSystemWatcher(this))
    , m_pool(new QThreadPool(this))
    , m_poll(new QTimer(this))
{
    m_pool->setMaxThreadCount(2);
    m_root = AppSettings().value(QStringLiteral("history/storeDir")).toString();
    if (m_root.isEmpty())
        m_root = defaultStoreDir();
    connect(m_watcher, &QFileSystemWatcher::fileChanged, this, &History::onChanged);
    // Подстраховка: часть программ сохраняет файл заменой, и наблюдение теряется
    m_poll->setInterval(60000);
    connect(m_poll, &QTimer::timeout, this, &History::checkAll);
    m_poll->start();
    load();
    QTimer::singleShot(3000, this, &History::checkAll); // изменения, пока программа была закрыта
}

void History::load()
{
    m_tracked.clear();
    QFile f(m_root + QStringLiteral("/tracked.json"));
    if (f.open(QIODevice::ReadOnly)) {
        for (const QJsonValue &v : QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("files")).toArray()) {
            const QJsonObject o = v.toObject();
            Tracked t;
            t.id = o.value(QStringLiteral("id")).toString();
            t.path = o.value(QStringLiteral("path")).toString();
            t.budgetSec = o.value(QStringLiteral("budget")).toInt(300);
            t.lastSnapshotMs = qint64(o.value(QStringLiteral("last")).toDouble());
            for (const QJsonValue &d : o.value(QStringLiteral("destinations")).toArray())
                t.destinations << d.toString();
            const QJsonObject rep = o.value(QStringLiteral("replicated")).toObject();
            for (auto it = rep.begin(); it != rep.end(); ++it)
                t.replicated.insert(it.key(), it.value().toInt());
            if (!t.id.isEmpty() && !t.path.isEmpty())
                m_tracked.append(t);
        }
    }
    if (!m_watcher->files().isEmpty())
        m_watcher->removePaths(m_watcher->files());
    for (const Tracked &t : std::as_const(m_tracked))
        watch(t);
}

void History::saveTracked()
{
    QJsonArray arr;
    for (const Tracked &t : std::as_const(m_tracked)) {
        QJsonObject rep;
        for (auto it = t.replicated.cbegin(); it != t.replicated.cend(); ++it)
            rep.insert(it.key(), it.value());
        arr.append(QJsonObject{{QStringLiteral("id"), t.id},
                               {QStringLiteral("path"), t.path},
                               {QStringLiteral("budget"), t.budgetSec},
                               {QStringLiteral("last"), double(t.lastSnapshotMs)},
                               {QStringLiteral("destinations"), QJsonArray::fromStringList(t.destinations)},
                               {QStringLiteral("replicated"), rep}});
    }
    QDir().mkpath(m_root);
    QSaveFile f(m_root + QStringLiteral("/tracked.json"));
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(QJsonObject{{QStringLiteral("format"), QStringLiteral("explorer2-history")},
                                          {QStringLiteral("version"), 1},
                                          {QStringLiteral("files"), arr}})
                    .toJson(QJsonDocument::Indented));
        f.commit();
    }
    emit trackedChanged();
}

void History::setStoreDir(const QString &dir)
{
    const QString d = dir.isEmpty() ? defaultStoreDir() : QDir::fromNativeSeparators(dir);
    if (d == m_root)
        return;
    // Переносим существующую историю на новое место
    QDir().mkpath(d);
    QDir old(m_root);
    if (old.exists() && QDir(d).isEmpty()) {
        const QString from = m_root;
        bool ok = QDir().rename(from, d); // тот же диск — мгновенно
        if (!ok) {
            emit message(L("Историю не удалось перенести: скопируйте папку %1 в %2 вручную").arg(QDir::toNativeSeparators(from), QDir::toNativeSeparators(d)));
        }
    }
    {
        QMutexLocker lock(&g_indexMutex);
        g_indexes.clear();
        g_indexUpTo.clear();
    }
    m_root = d;
    AppSettings().setValue(QStringLiteral("history/storeDir"), d == defaultStoreDir() ? QString() : d);
    load();
    emit trackedChanged();
}

QVector<History::Destination> History::destinations() const
{
    QVector<Destination> out;
    for (const QJsonValue &v : QJsonDocument::fromJson(AppSettings().value(QStringLiteral("history/destinations")).toByteArray()).array()) {
        const QJsonObject o = v.toObject();
        Destination d;
        d.id = o.value(QStringLiteral("id")).toString();
        d.type = o.value(QStringLiteral("type")).toString();
        d.name = o.value(QStringLiteral("name")).toString();
        d.path = o.value(QStringLiteral("path")).toString();
        d.connectionId = o.value(QStringLiteral("connection")).toString();
        if (!d.id.isEmpty())
            out << d;
    }
    return out;
}

void History::setDestinations(const QVector<Destination> &list)
{
    QJsonArray arr;
    for (const Destination &d : list)
        arr.append(QJsonObject{{QStringLiteral("id"), d.id},
                               {QStringLiteral("type"), d.type},
                               {QStringLiteral("name"), d.name},
                               {QStringLiteral("path"), d.path},
                               {QStringLiteral("connection"), d.connectionId}});
    AppSettings().setValue(QStringLiteral("history/destinations"), QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

int History::defaultBudget() { return AppSettings().value(QStringLiteral("history/budget"), 300).toInt(); }
void History::setDefaultBudget(int sec) { AppSettings().setValue(QStringLiteral("history/budget"), sec); }

QVector<QPair<int, QString>> History::budgetChoices()
{
    return {{10, L("после каждого изменения (не чаще раза в 10 с)")},
            {60, L("не чаще раза в минуту")},
            {300, L("не чаще раза в 5 минут")},
            {900, L("не чаще раза в 15 минут")},
            {3600, L("не чаще раза в час")},
            {6 * 3600, L("не чаще раза в 6 часов")},
            {86400, L("не чаще раза в день")}};
}

QString History::fileDir(const QString &id) const { return m_root + QStringLiteral("/files/") + id; }

History::Tracked *History::find(const QString &path)
{
    const QString k = key(path);
    for (Tracked &t : m_tracked) {
        if (key(t.path) == k)
            return &t;
    }
    return nullptr;
}

const History::Tracked *History::find(const QString &path) const { return const_cast<History *>(this)->find(path); }

bool History::isTracked(const QString &path) const { return find(path); }
QVector<History::Tracked> History::tracked() const { return m_tracked; }
History::Tracked History::trackedInfo(const QString &path) const
{
    const Tracked *t = find(path);
    return t ? *t : Tracked();
}

void History::watch(const Tracked &t)
{
    if (QFileInfo::exists(t.path) && !m_watcher->files().contains(t.path))
        m_watcher->addPath(t.path);
}

void History::track(const QString &path, int budgetSec, const QStringList &destinations)
{
    const QString p = QDir::cleanPath(QDir::fromNativeSeparators(path));
    if (find(p) || !QFileInfo(p).isFile())
        return;
    Tracked t;
    t.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    t.path = p;
    t.budgetSec = budgetSec;
    t.destinations = destinations;
    const FastCdc::Params params = FastCdc::paramsForFileSize(QFileInfo(p).size());
    writeManifest(fileDir(t.id), QJsonObject{{QStringLiteral("format"), QStringLiteral("explorer2-history")},
                                             {QStringLiteral("id"), t.id},
                                             {QStringLiteral("path"), p},
                                             {QStringLiteral("name"), QFileInfo(p).fileName()},
                                             {QStringLiteral("created"), QDateTime::currentDateTime().toString(Qt::ISODate)},
                                             {QStringLiteral("chunker"), QJsonObject{{QStringLiteral("algo"), QStringLiteral("fastcdc-2020")},
                                                                                    {QStringLiteral("min"), int(params.minSize)},
                                                                                    {QStringLiteral("avg"), int(params.avgSize)},
                                                                                    {QStringLiteral("max"), int(params.maxSize)}}},
                                             {QStringLiteral("hash"), QStringLiteral("blake2b-256")},
                                             {QStringLiteral("versions"), QJsonArray()}});
    m_tracked.append(t);
    watch(t);
    saveTracked();
    runSnapshot(p, L("Оригинал"), true); // версия 1 — копия файла целиком
}

void History::setBudget(const QString &path, int budgetSec)
{
    if (Tracked *t = find(path)) {
        t->budgetSec = budgetSec;
        saveTracked();
    }
}

void History::untrack(const QString &path, bool deleteHistory)
{
    Tracked *t = find(path);
    if (!t)
        return;
    const Tracked copy = *t;
    m_watcher->removePath(copy.path);
    if (QTimer *tm = m_timers.take(copy.id))
        tm->deleteLater();
    m_tracked.removeIf([&](const Tracked &x) { return x.id == copy.id; });
    if (deleteHistory) {
        forgetIndex(fileDir(copy.id));
        QDir(fileDir(copy.id)).removeRecursively();
    }
    saveTracked();
}

QVector<History::Version> History::versions(const QString &path) const
{
    QVector<Version> out;
    const Tracked *t = find(path);
    if (!t)
        return out;
    for (const QJsonValue &v : readManifest(fileDir(t->id)).value(QStringLiteral("versions")).toArray())
        out << versionFromJson(v.toObject());
    return out;
}

qint64 History::storedBytes(const QString &path) const
{
    qint64 total = 0;
    for (const Version &v : versions(path))
        total += v.packBytes;
    return total;
}

void History::onChanged(const QString &path)
{
    // Сохранение заменой: файл на миг исчезает — наблюдение надо вернуть
    QTimer::singleShot(200, this, [this, path] {
        if (QFileInfo::exists(path) && !m_watcher->files().contains(path))
            m_watcher->addPath(path);
    });
    schedule(path, false);
}

// Бюджет: версия не раньше, чем через budget после прошлой, и не раньше, чем файл
// пару секунд постоит без изменений
void History::schedule(const QString &path, bool immediate)
{
    Tracked *t = find(path);
    if (!t)
        return;
    QTimer *tm = m_timers.value(t->id);
    if (!tm) {
        tm = new QTimer(this);
        tm->setSingleShot(true);
        const QString p = t->path;
        connect(tm, &QTimer::timeout, this, [this, p] { runSnapshot(p, QString(), false); });
        m_timers.insert(t->id, tm);
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 settle = immediate ? 0 : 2000;
    const qint64 due = qMax(now + settle, t->lastSnapshotMs + qint64(t->budgetSec) * 1000);
    const int wait = int(qBound<qint64>(0, due - now, qint64(24) * 3600 * 1000));
    // уже ждёт более раннего момента — оставляем (изменения соберутся в одну версию)
    if (tm->isActive() && tm->remainingTime() <= wait && !immediate)
        return;
    tm->start(wait);
}

void History::snapshotNow(const QString &path, const QString &note) { runSnapshot(path, note, true); }

void History::runSnapshot(const QString &path, const QString &note, bool force)
{
    Tracked *t = find(path);
    if (!t)
        return;
    if (m_running.contains(t->id)) {
        m_again.insert(t->id);
        return;
    }
    const QString dir = fileDir(t->id);
    const QJsonObject manifest = readManifest(dir);
    const QJsonArray vs = manifest.value(QStringLiteral("versions")).toArray();
    const int n = vs.isEmpty() ? 1 : vs.last().toObject().value(QStringLiteral("n")).toInt() + 1;
    const QString lastHash = vs.isEmpty() ? QString() : vs.last().toObject().value(QStringLiteral("hash")).toString();
    const FastCdc::Params params = paramsFrom(manifest);
    const QString id = t->id, file = t->path;
    m_running.insert(id);
    Q_UNUSED(force)
    QPointer<History> self(this);
    m_pool->start([self, id, dir, n, file, params, lastHash, note] {
        SnapshotResult r = writeVersion(dir, n, file, params, lastHash);
        QMetaObject::invokeMethod(qApp, [self, id, dir, file, r, note]() mutable {
            if (!self)
                return;
            self->m_running.remove(id);
            Tracked *t = nullptr;
            for (Tracked &x : self->m_tracked) {
                if (x.id == id)
                    t = &x;
            }
            if (!t)
                return;
            if (r.busy) {
                // файл пишется прямо сейчас — ещё раз через несколько секунд
                QTimer::singleShot(5000, self, [self, file] {
                    if (self)
                        self->runSnapshot(file, QString(), true);
                });
                return;
            }
            if (!r.ok) {
                t->missing = !QFileInfo::exists(file);
                emit self->message(L("История «%1»: %2").arg(QFileInfo(file).fileName(), r.error));
                return;
            }
            t->missing = false;
            t->lastSnapshotMs = QDateTime::currentMSecsSinceEpoch();
            if (!r.unchanged) {
                r.v.note = note;
                QJsonObject m = readManifest(dir);
                QJsonArray vs = m.value(QStringLiteral("versions")).toArray();
                vs.append(versionToJson(r.v));
                m.insert(QStringLiteral("versions"), vs);
                m.insert(QStringLiteral("path"), file);
                writeManifest(dir, m);
            }
            self->saveTracked();
            if (!r.unchanged) {
                emit self->versionAdded(file, r.v.n);
                self->replicate(id);
            }
            if (self->m_again.remove(id))
                self->schedule(file, false);
        });
    });
}

void History::checkAll()
{
    for (const Tracked &t : std::as_const(m_tracked)) {
        const QFileInfo fi(t.path);
        if (!fi.exists())
            continue;
        watch(t);
        const QVector<Version> vs = versions(t.path);
        if (vs.isEmpty() || vs.last().mtime != fi.lastModified().toMSecsSinceEpoch() || vs.last().size != fi.size())
            schedule(t.path, false);
    }
}

// ---------------------------------------------------------------- восстановление

void History::restore(const QString &path, int n, std::function<void(bool, const QString &)> done)
{
    Tracked *t = find(path);
    if (!t) {
        done(false, L("Файл не под наблюдением"));
        return;
    }
    const QString dir = fileDir(t->id);
    const QString file = t->path;
    const QJsonObject manifest = readManifest(dir);
    const QJsonArray vs = manifest.value(QStringLiteral("versions")).toArray();
    const int latest = vs.isEmpty() ? 0 : vs.last().toObject().value(QStringLiteral("n")).toInt();
    const QString lastHash = vs.isEmpty() ? QString() : vs.last().toObject().value(QStringLiteral("hash")).toString();
    const FastCdc::Params params = paramsFrom(manifest);
    m_running.insert(t->id);
    const QString id = t->id;
    QPointer<History> self(this);
    m_pool->start([self, id, dir, file, n, latest, lastHash, params, done] {
        // 1. Текущее состояние — сначала в историю, чтобы можно было вернуться «вперёд»
        SnapshotResult before;
        if (QFileInfo::exists(file))
            before = writeVersion(dir, latest + 1, file, params, lastHash);
        // 2. Нужная версия — в файл (через временный файл и замену)
        QString err;
        const int upTo = before.ok && !before.unchanged ? latest + 1 : latest;
        const bool ok = materialize(dir, n, upTo, file, &err);
        QMetaObject::invokeMethod(qApp, [self, id, dir, file, n, before, ok, err, done]() mutable {
            if (!self)
                return;
            self->m_running.remove(id);
            if (before.ok && !before.unchanged) {
                before.v.note = L("Перед восстановлением версии %1").arg(n);
                QJsonObject m = readManifest(dir);
                QJsonArray vs = m.value(QStringLiteral("versions")).toArray();
                vs.append(versionToJson(before.v));
                m.insert(QStringLiteral("versions"), vs);
                writeManifest(dir, m);
                emit self->versionAdded(file, before.v.n);
            }
            done(ok, err);
            if (ok) {
                // Восстановленное состояние — тоже версия (с пометкой), без ожидания бюджета
                self->runSnapshot(file, L("Восстановлена версия %1").arg(n), true);
            }
        });
    });
}

void History::exportVersion(const QString &path, int n, const QString &target, std::function<void(bool, const QString &)> done)
{
    const Tracked *t = find(path);
    if (!t) {
        done(false, L("Файл не под наблюдением"));
        return;
    }
    const QString dir = fileDir(t->id);
    const QJsonArray vs = readManifest(dir).value(QStringLiteral("versions")).toArray();
    const int latest = vs.isEmpty() ? 0 : vs.last().toObject().value(QStringLiteral("n")).toInt();
    m_pool->start([dir, n, latest, target, done] {
        QString err;
        const bool ok = materialize(dir, n, latest, target, &err);
        QMetaObject::invokeMethod(qApp, [ok, err, done] { done(ok, err); });
    });
}

QPair<int, int> History::sharedChunks(const QString &path, int a, int b) const
{
    const Tracked *t = find(path);
    if (!t)
        return {0, 0};
    const QString dir = fileDir(t->id);
    PackTrailer ta, tb;
    QString err;
    if (!readTrailer(packPath(dir, a), a, &ta, true, &err) || !readTrailer(packPath(dir, b), b, &tb, true, &err))
        return {0, 0};
    const QSet<QByteArray> sa(ta.sequence.cbegin(), ta.sequence.cend());
    int same = 0;
    for (const QByteArray &h : std::as_const(tb.sequence))
        same += sa.contains(h) ? 1 : 0;
    return {same, int(tb.sequence.size())};
}

// ---------------------------------------------------------------- копии в другие места

void History::replicate(const QString &id)
{
    Tracked *t = nullptr;
    for (Tracked &x : m_tracked) {
        if (x.id == id)
            t = &x;
    }
    if (!t || t->destinations.isEmpty() || m_replicating.contains(id))
        return;
    const QString dir = fileDir(id);
    const QJsonArray vs = readManifest(dir).value(QStringLiteral("versions")).toArray();
    if (vs.isEmpty())
        return;
    const int latest = vs.last().toObject().value(QStringLiteral("n")).toInt();
    QVector<QPair<Destination, int>> jobs;
    for (const Destination &d : destinations()) {
        if (t->destinations.contains(d.id) && t->replicated.value(d.id) < latest)
            jobs.append({d, t->replicated.value(d.id)});
    }
    if (jobs.isEmpty())
        return;
    QVector<ConnectionProfile> profiles;
    for (const auto &j : jobs) {
        if (j.first.type == u"connection")
            profiles << ConnectionStore::instance()->get(j.first.connectionId);
    }
    m_replicating.insert(id);
    QPointer<History> self(this);
    m_pool->start([self, id, dir, latest, jobs, profiles] {
        QHash<QString, int> done;
        QStringList errors;
        int profileIdx = 0;
        for (const auto &j : jobs) {
            const Destination &d = j.first;
            int from = j.second + 1;
            QString err;
            if (d.type == u"folder") {
                const QString target = QDir::fromNativeSeparators(d.path) + QStringLiteral("/Explorer2-history/") + id;
                QDir().mkpath(target + QStringLiteral("/packs"));
                bool ok = true;
                for (int n = from; n <= latest && ok; ++n) {
                    const QString src = packPath(dir, n);
                    if (!QFileInfo::exists(src))
                        continue;
                    const QString dst = target + QStringLiteral("/packs/%1.pack").arg(n);
                    QFile::remove(dst);
                    ok = QFile::copy(src, dst);
                }
                QFile::remove(target + QStringLiteral("/manifest.json"));
                ok = ok && QFile::copy(dir + QStringLiteral("/manifest.json"), target + QStringLiteral("/manifest.json"));
                if (ok)
                    done.insert(d.id, latest);
                else
                    errors << d.name;
            } else {
                const ConnectionProfile prof = profiles.value(profileIdx++);
                std::unique_ptr<Provider> p(createProvider(prof, &err));
                if (!p || !p->open(&err)) {
                    errors << d.name + QStringLiteral(": ") + err;
                    continue;
                }
                QString base = d.path.isEmpty() ? QStringLiteral("/") : d.path;
                if (!base.endsWith(u'/'))
                    base += u'/';
                base += QStringLiteral("Explorer2-history/") + id;
                // папки по уровням (ошибка «уже есть» — не ошибка)
                QString acc;
                for (const QString &part : base.split(u'/', Qt::SkipEmptyParts)) {
                    acc += u'/' + part;
                    QString ignore;
                    p->mkdir(acc, &ignore);
                }
                QString ignore;
                p->mkdir(base + QStringLiteral("/packs"), &ignore);
                bool ok = true;
                for (int n = from; n <= latest && ok; ++n) {
                    const QString src = packPath(dir, n);
                    if (QFileInfo::exists(src))
                        ok = p->upload(src, base + QStringLiteral("/packs/%1.pack").arg(n), {}, &err);
                }
                ok = ok && p->upload(dir + QStringLiteral("/manifest.json"), base + QStringLiteral("/manifest.json"), {}, &err);
                p->close();
                if (ok)
                    done.insert(d.id, latest);
                else
                    errors << d.name + QStringLiteral(": ") + err;
            }
        }
        QMetaObject::invokeMethod(qApp, [self, id, done, errors] {
            if (!self)
                return;
            self->m_replicating.remove(id);
            for (Tracked &x : self->m_tracked) {
                if (x.id != id)
                    continue;
                for (auto it = done.cbegin(); it != done.cend(); ++it)
                    x.replicated.insert(it.key(), it.value());
            }
            self->saveTracked();
            if (!errors.isEmpty())
                emit self->message(L("История не скопирована: %1 — попробую при следующей версии").arg(errors.join(QStringLiteral("; "))));
        });
    });
}
