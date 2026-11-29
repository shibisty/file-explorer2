#include "searchengine.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QMetaObject>

#include <algorithm>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  ifndef FIND_FIRST_EX_LARGE_FETCH
#    define FIND_FIRST_EX_LARGE_FETCH 2
#  endif
#else
#  include <dirent.h>
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

namespace {
ArchiveLister g_archiveLister;

// Быстрая проверка расширения без выделения памяти (список совпадает с isArchiveFileName в vfs.cpp)
bool looksLikeArchive(QStringView name)
{
    const qsizetype dot = name.lastIndexOf(u'.');
    if (dot <= 0)
        return false;
    const QStringView ext = name.mid(dot + 1);
    static const char16_t *const exts[] = {u"zip", u"7z", u"rar", u"tar", u"gz", u"tgz", u"bz2", u"tbz", u"tbz2", u"xz",
                                           u"txz", u"zst", u"cab", u"iso", u"jar", u"war", u"apk", u"nupkg", u"vsix", u"whl",
                                           u"arj", u"lzh", u"cpio", u"rpm", u"deb", u"wim", u"xpi", u"lz", u"lzma"};
    for (const char16_t *e : exts) {
        if (ext.compare(QStringView(e), Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}
}

void setArchiveLister(const ArchiveLister &lister)
{
    g_archiveLister = lister;
}

QString SearchHit::fullPath() const
{
    if (dir.endsWith(QDir::separator()) || dir.endsWith(u'/'))
        return dir + name;
    return dir + QDir::separator() + name;
}

namespace {

inline QString joinPath(const QString &dir, QStringView name)
{
    QString r;
    const bool sep = dir.endsWith(QDir::separator()) || dir.endsWith(u'/');
    r.reserve(dir.size() + name.size() + 1);
    r += dir;
    if (!sep)
        r += QDir::separator();
    r += name;
    return r;
}

#ifdef Q_OS_WIN
inline QString longPathPattern(const QString &dir)
{
    QString p;
    if (dir.startsWith(QStringLiteral("\\\\?\\")))
        p = dir;
    else if (dir.startsWith(QStringLiteral("\\\\")))
        p = QStringLiteral("\\\\?\\UNC\\") + dir.mid(2);
    else
        p = QStringLiteral("\\\\?\\") + dir;
    if (!p.endsWith(u'\\'))
        p += u'\\';
    p += u'*';
    return p;
}

inline qint64 fileTimeToMSecs(const FILETIME &ft)
{
    const qint64 t = (qint64(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    return (t - 116444736000000000LL) / 10000;
}
#endif

} // namespace

SearchEngine::SearchEngine(QObject *parent)
    : QObject(parent)
{
}

SearchEngine::~SearchEngine()
{
    cancel();
}

void SearchEngine::start(const QStringList &roots, const SearchQuery &query, const SearchOptions &options,
                         qint64 maxHits)
{
    cancel();

    m_opt = options;
    m_maxHits = maxHits;
    m_cancel = false;
    m_limitReached = false;
    m_scanned = 0;
    m_dirs = 0;
    m_hits = 0;
    m_active = 0;
    m_queue.clear();
    {
        std::lock_guard<std::mutex> lk(m_rMutex);
        m_pending.clear();
    }
    for (const QString &r : roots)
        m_queue.push_back(QDir::toNativeSeparators(r));

    const quint64 gen = ++m_generation;
    m_running = true;

    unsigned n = std::thread::hardware_concurrency();
    n = std::clamp(n, 2u, 12u);
    if (!options.recursive)
        n = 1;

    m_workers.clear();
    for (unsigned i = 0; i < n; ++i)
        m_workers.emplace_back(&SearchEngine::worker, this, query.cloneForThread());

    m_coordinator = std::thread([this, gen] {
        QElapsedTimer t;
        t.start();
        for (std::thread &w : m_workers)
            w.join();
        const qint64 ms = t.elapsed();
        const bool cancelled = m_cancel.load() && !m_limitReached.load();
        QMetaObject::invokeMethod(this, [this, gen, cancelled, ms] {
            if (gen != m_generation)
                return;
            if (m_coordinator.joinable())
                m_coordinator.join();
            m_running = false;
            emit finished(cancelled, ms);
        }, Qt::QueuedConnection);
    });
}

void SearchEngine::cancel()
{
    m_cancel = true;
    m_cv.notify_all();
    if (m_coordinator.joinable())
        m_coordinator.join();
    m_workers.clear();
    ++m_generation; // отложенный finished от прошлого поиска будет проигнорирован
    m_running = false;
}

QVector<SearchHit> SearchEngine::takeHits()
{
    QVector<SearchHit> out;
    std::lock_guard<std::mutex> lk(m_rMutex);
    out.swap(m_pending);
    return out;
}

void SearchEngine::flush(QVector<SearchHit> &local)
{
    if (local.isEmpty())
        return;
    std::lock_guard<std::mutex> lk(m_rMutex);
    if (m_pending.isEmpty())
        m_pending.swap(local);
    else
        m_pending += local;
    local.clear();
}

void SearchEngine::worker(SearchQuery query)
{
    std::vector<QString> subdirs;
    QVector<SearchHit> local;
    local.reserve(512);

    for (;;) {
        QString dir;
        {
            std::unique_lock<std::mutex> lk(m_qMutex);
            m_cv.wait(lk, [this] { return m_cancel.load() || !m_queue.empty() || m_active == 0; });
            if (m_cancel.load() || (m_queue.empty() && m_active == 0))
                break;
            dir = std::move(m_queue.back()); // обход в глубину: очередь не разрастается
            m_queue.pop_back();
            ++m_active;
        }

        subdirs.clear();
        scanDir(dir, query, subdirs, local);
        if (local.size() >= 256)
            flush(local);

        {
            std::lock_guard<std::mutex> lk(m_qMutex);
            --m_active;
            if (m_opt.recursive && !m_cancel.load()) {
                // В обратном порядке, чтобы первая по алфавиту папка обрабатывалась первой.
                for (auto it = subdirs.rbegin(); it != subdirs.rend(); ++it)
                    m_queue.push_back(std::move(*it));
            }
        }
        m_cv.notify_all();
    }
    flush(local);
    m_cv.notify_all();
}

void SearchEngine::scanDir(const QString &dir, const SearchQuery &q, std::vector<QString> &subdirs,
                           QVector<SearchHit> &local)
{
    m_dirs.fetch_add(1, std::memory_order_relaxed);
    qint64 scanned = 0;
    std::vector<QString> archives; // файлы, внутри которых тоже ищем
    const bool lookInArchives = m_opt.searchArchives && bool(g_archiveLister);

    const auto addHit = [&](QStringView name, bool isDir, qint64 size, qint64 mtime) {
        SearchHit h;
        h.dir = dir; // неявное разделение — копия не выделяет память
        h.name = name.toString();
        h.size = size;
        h.mtime = mtime;
        h.isDir = isDir;
        local.push_back(std::move(h));
        if (m_hits.fetch_add(1, std::memory_order_relaxed) + 1 >= m_maxHits) {
            m_limitReached = true;
            m_cancel = true;
        }
    };

#ifdef Q_OS_WIN
    const QString pattern = longPathPattern(dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(reinterpret_cast<LPCWSTR>(pattern.utf16()), FindExInfoBasic, &fd,
                                FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        const wchar_t *n = fd.cFileName;
        if (n[0] == L'.' && (n[1] == 0 || (n[1] == L'.' && n[2] == 0)))
            continue;
        ++scanned;
        const DWORD a = fd.dwFileAttributes;
        if (!m_opt.includeHidden && (a & FILE_ATTRIBUTE_HIDDEN))
            continue;
        const bool isDir = a & FILE_ATTRIBUTE_DIRECTORY;
        const QStringView name(reinterpret_cast<const char16_t *>(n), qsizetype(wcslen(n)));
        const qint64 size = (qint64(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        const qint64 mtime = fileTimeToMSecs(fd.ftLastWriteTime);
        if (q.matches(name, isDir, size, mtime))
            addHit(name, isDir, isDir ? 0 : size, mtime);
        if (!isDir && lookInArchives && looksLikeArchive(name))
            archives.push_back(joinPath(dir, name));
        // Точки повторной обработки (junction, symlink) не обходим — иначе возможны петли.
        if (isDir && m_opt.recursive && !(a & FILE_ATTRIBUTE_REPARSE_POINT))
            subdirs.push_back(joinPath(dir, name));
        if ((scanned & 1023) == 0 && m_cancel.load(std::memory_order_relaxed))
            break;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#else
    const QByteArray enc = QFile::encodeName(dir);
    const int dfd = ::open(enc.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd < 0)
        return;
    DIR *d = ::fdopendir(dfd);
    if (!d) {
        ::close(dfd);
        return;
    }
    const bool needStatForFilter = q.needsSize() || q.needsTime();
    while (dirent *e = ::readdir(d)) {
        const char *n = e->d_name;
        if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0)))
            continue;
        ++scanned;
        if (!m_opt.includeHidden && n[0] == '.')
            continue;
        bool isDir = e->d_type == DT_DIR;
        const bool isLink = e->d_type == DT_LNK;
        struct stat st;
        bool haveStat = false;
        if (e->d_type == DT_UNKNOWN) {
            if (::fstatat(dfd, n, &st, AT_SYMLINK_NOFOLLOW) == 0) {
                haveStat = true;
                isDir = S_ISDIR(st.st_mode);
            }
        }
        const QString name = QFile::decodeName(n);
        qint64 size = 0, mtime = 0;
        if (needStatForFilter && !haveStat)
            haveStat = ::fstatat(dfd, n, &st, 0) == 0;
        if (haveStat) {
            size = st.st_size;
            mtime = qint64(st.st_mtime) * 1000;
        }
        if (q.matches(name, isDir, size, mtime)) {
            if (!haveStat && ::fstatat(dfd, n, &st, 0) == 0) {
                size = st.st_size;
                mtime = qint64(st.st_mtime) * 1000;
            }
            addHit(name, isDir, isDir ? 0 : size, mtime);
        }
        if (!isDir && lookInArchives && looksLikeArchive(name))
            archives.push_back(joinPath(dir, name));
        if (isDir && !isLink && m_opt.recursive)
            subdirs.push_back(joinPath(dir, name));
        if ((scanned & 1023) == 0 && m_cancel.load(std::memory_order_relaxed))
            break;
    }
    ::closedir(d);
#endif
    // Содержимое архивов — как обычные папки (адрес: путь_к_архиву\\папка\\файл)
    for (const QString &arc : archives) {
        if (m_cancel.load(std::memory_order_relaxed))
            break;
        g_archiveLister(arc, [&](const QString &innerDir, const QString &name, bool isDir, qint64 size, qint64 mtime) {
            ++scanned;
            if (!q.matches(name, isDir, size, mtime))
                return;
            SearchHit h;
            h.dir = innerDir == QStringLiteral("/") ? arc : arc + QDir::toNativeSeparators(innerDir);
            h.name = name;
            h.size = size;
            h.mtime = mtime;
            h.isDir = isDir;
            local.push_back(std::move(h));
            if (m_hits.fetch_add(1, std::memory_order_relaxed) + 1 >= m_maxHits) {
                m_limitReached = true;
                m_cancel = true;
            }
        });
    }
    m_scanned.fetch_add(scanned, std::memory_order_relaxed);
}
