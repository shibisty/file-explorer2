#include "vfsmanager.h"

#include "archive.h"
#include "i18n.h"
#include "oauth.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QInputDialog>
#include <QMessageBox>
#include <QWidget>

// ---------------------------------------------------------------- поток сессии

SessionThread::SessionThread(Provider *provider)
    : m_provider(provider)
{
}

SessionThread::~SessionThread()
{
    stop();
    wait();
}

void SessionThread::post(std::function<void(Provider *, bool, const QString &)> job)
{
    QMutexLocker lk(&m_mutex);
    m_jobs.push_back(std::move(job));
    m_cond.wakeOne();
}

void SessionThread::stop()
{
    QMutexLocker lk(&m_mutex);
    m_stop = true;
    m_cond.wakeOne();
}

bool SessionThread::shutdown(int waitMs)
{
    stop();
    return wait(QDeadlineTimer(waitMs));
}

void SessionThread::run()
{
    bool opened = false;
    QString openError;
    for (;;) {
        std::function<void(Provider *, bool, const QString &)> job;
        {
            QMutexLocker lk(&m_mutex);
            while (!m_stop && m_jobs.empty())
                m_cond.wait(&m_mutex);
            if (m_stop)
                break;
            job = std::move(m_jobs.front());
            m_jobs.pop_front();
        }
        if (!opened) {
            openError.clear();
            opened = m_provider->open(&openError);
            if (!opened && openError.isEmpty())
                openError = L("Не удалось подключиться");
        }
        job(m_provider, opened, openError);
    }
    if (opened)
        m_provider->close();
    delete m_provider; // в этом же потоке: сетевые объекты провайдера живут здесь
    m_provider = nullptr;
}

// ---------------------------------------------------------------- сессия

VfsSession::VfsSession(const QString &root, Provider *provider, bool writable, QObject *parent)
    : QObject(parent)
    , m_root(root)
    , m_writable(writable)
    , m_thread(new SessionThread(provider))
{
    m_thread->start();
}

VfsSession::~VfsSession()
{
    delete m_thread;
}

bool VfsSession::cached(const QString &path, QVector<VEntry> *out) const
{
    auto it = m_cache.constFind(path);
    if (it == m_cache.constEnd())
        return false;
    if (out)
        *out = *it;
    return true;
}

void VfsSession::invalidate(const QString &path)
{
    m_cache.remove(path);
    emit changed(path);
}

void VfsSession::list(const QString &path, QObject *ctx, const ListCallback &cb, bool useCache)
{
    if (useCache) {
        auto it = m_cache.constFind(path);
        if (it != m_cache.constEnd()) {
            cb(true, *it, QString());
            return;
        }
    }
    QPointer<QObject> guard(ctx);
    QPointer<VfsSession> self(this);
    m_thread->post([=](Provider *p, bool opened, const QString &openErr) {
        QVector<VEntry> entries;
        QString err = openErr;
        const bool ok = opened && p->list(path, entries, &err);
        QMetaObject::invokeMethod(qApp, [=] {
            if (self && ok)
                self->m_cache.insert(path, entries);
            if (guard)
                cb(ok, entries, err);
        }, Qt::QueuedConnection);
    });
}

void VfsSession::exec(QObject *ctx, const Job &job, const DoneCallback &done)
{
    QPointer<QObject> guard(ctx);
    m_thread->post([=](Provider *p, bool opened, const QString &openErr) {
        QString err = openErr;
        const bool ok = opened && job(p, &err);
        QMetaObject::invokeMethod(qApp, [=] {
            if (guard && done)
                done(ok, err);
        }, Qt::QueuedConnection);
    });
}

void VfsSession::search(const QString &path, const SearchQuery &query, const Cancel &cancel, QObject *ctx,
                        const std::function<void(const QVector<SearchHit> &)> &hits,
                        const std::function<void(qint64, qint64)> &progress, const DoneCallback &done)
{
    QPointer<QObject> guard(ctx);
    const QString root = m_root;
    const bool archive = !root.contains(QStringLiteral("://"));
    m_thread->post([=](Provider *p, bool opened, const QString &openErr) {
        QString err = openErr;
        qint64 scanned = 0, dirs = 0;
        QVector<SearchHit> batch;
        const auto location = [&](const QString &dir) {
            if (archive)
                return dir == u"/" ? root : root + dir;
            return root + dir;
        };
        const auto flush = [&](bool force) {
            if (batch.isEmpty() && !force)
                return;
            const QVector<SearchHit> b = batch;
            batch.clear();
            const qint64 s = scanned, d = dirs;
            QMetaObject::invokeMethod(qApp, [=] {
                if (!guard)
                    return;
                if (!b.isEmpty())
                    hits(b);
                if (progress)
                    progress(s, d);
            }, Qt::QueuedConnection);
        };
        const auto consider = [&](const QString &dir, const VEntry &e) {
            ++scanned;
            if (query.matches(e.name, e.isDir, e.size, e.mtime)) {
                SearchHit h;
                h.dir = location(dir);
                h.name = e.name;
                h.size = e.size;
                h.mtime = e.mtime;
                h.isDir = e.isDir;
                batch << h;
                if (batch.size() >= 200)
                    flush(false);
            }
        };

        bool ok = opened;
        if (ok) {
            QVector<QPair<QString, VEntry>> all;
            QString e2;
            if (p->listAll(all, &e2)) {
                const QString prefix = path == u"/" ? QStringLiteral("/") : path + u'/';
                for (const auto &pe : std::as_const(all)) {
                    if (cancel->load())
                        break;
                    const QString &dir = pe.first;
                    if (path != u"/" && dir != path && !dir.startsWith(prefix))
                        continue;
                    consider(dir, pe.second);
                }
            } else {
                std::deque<QString> queue{path};
                while (!queue.empty() && !cancel->load()) {
                    const QString dir = queue.front();
                    queue.pop_front();
                    ++dirs;
                    QVector<VEntry> entries;
                    QString le;
                    if (!p->list(dir, entries, &le))
                        continue;
                    for (const VEntry &e : std::as_const(entries)) {
                        consider(dir, e);
                        if (e.isDir)
                            queue.push_back(vJoin(dir, e.name));
                    }
                    flush(true);
                }
            }
        }
        flush(true);
        QMetaObject::invokeMethod(qApp, [=] {
            if (guard && done)
                done(ok, err);
        }, Qt::QueuedConnection);
    });
}

// ---------------------------------------------------------------- менеджер

VfsManager *VfsManager::instance()
{
    static VfsManager *m = new VfsManager;
    return m;
}

QString VfsManager::tempDirFor(const QString &root)
{
    const QByteArray h = QCryptographicHash::hash(root.toUtf8(), QCryptographicHash::Sha1).toHex().left(12);
    const QString dir = QDir::tempPath() + QStringLiteral("/Explorer2/") + QString::fromLatin1(h);
    QDir().mkpath(dir);
    return dir;
}

VfsSession *VfsManager::session(const VLocation &loc, QString *error)
{
    if (VfsSession *s = m_sessions.value(loc.root))
        return s;

    Provider *provider = nullptr;
    bool writable = false;
    if (loc.kind == VLocation::Archive) {
        QString err;
        if (!ArchiveTool::available(&err)) {
            if (error)
                *error = err;
            return nullptr;
        }
        provider = new ArchiveProvider(loc.root);
    } else if (loc.kind == VLocation::Remote) {
        const QString id = loc.root.mid(loc.root.indexOf(QStringLiteral("://")) + 3);
        ConnectionStore *store = ConnectionStore::instance();
        if (!store->contains(id)) {
            if (error)
                *error = L("Подключение не найдено. Возможно, оно удалено.");
            return nullptr;
        }
        ConnectionProfile prof = store->get(id);
        if (prof.isOAuth() && prof.refreshToken.isEmpty() && prof.accessToken.isEmpty()) {
            QString err;
            if (!OAuth::authorize(prof, m_ui, &err)) {
                if (error)
                    *error = err.isEmpty() ? L("Вход не выполнен") : err;
                return nullptr;
            }
            store->put(prof);
        }
        if ((prof.type == u"sftp" && prof.password.isEmpty() && prof.keyPath.isEmpty())
            || ((prof.type == u"ftp" || prof.type == u"ftps") && !prof.user.isEmpty() && prof.password.isEmpty())) {
            bool ok = false;
            const QString pw = askSecret(prof.displayName(), L("Пароль для %1@%2:").arg(prof.user, prof.host), &ok);
            if (!ok) {
                if (error)
                    *error = L("Подключение отменено");
                return nullptr;
            }
            prof.password = pw; // только на эту сессию, не сохраняем
        }
        QString err;
        provider = createProvider(prof, &err);
        if (!provider) {
            if (error)
                *error = err;
            return nullptr;
        }
        writable = provider->writable();
    } else {
        return nullptr;
    }
    auto *s = new VfsSession(loc.root, provider, writable, this);
    m_sessions.insert(loc.root, s);
    return s;
}

void VfsManager::close(const QString &root)
{
    if (VfsSession *s = m_sessions.take(root)) {
        emit sessionClosed(root);
        s->deleteLater();
    }
}

void VfsManager::closeAll()
{
    // При выходе: даём потокам закончить текущую операцию; зависший на сети поток просто оставляем
    const auto sessions = m_sessions.values();
    m_sessions.clear();
    for (VfsSession *s : sessions) {
        if (s->shutdown(2000))
            delete s;
    }
}

QString VfsManager::rootTitle(const VLocation &loc) const
{
    if (loc.kind == VLocation::Archive)
        return QFileInfo(loc.root).fileName();
    if (loc.kind == VLocation::Remote) {
        const QString id = loc.root.mid(loc.root.indexOf(QStringLiteral("://")) + 3);
        const ConnectionProfile p = ConnectionStore::instance()->get(id);
        return p.id.isEmpty() ? loc.root : p.displayName();
    }
    return QDir::toNativeSeparators(loc.root);
}

QString VfsManager::displayPath(const QString &path) const
{
    const VLocation loc = parseLocation(path);
    if (loc.kind == VLocation::Remote)
        return rootTitle(loc) + (loc.inner == u"/" ? QString() : loc.inner);
    return QDir::toNativeSeparators(path);
}

bool VfsManager::askYesNo(const QString &title, const QString &text)
{
    bool result = false;
    const auto ask = [&] {
        result = QMessageBox::question(m_ui, title, text, QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes;
    };
    if (QThread::currentThread() == qApp->thread())
        ask();
    else
        QMetaObject::invokeMethod(qApp, ask, Qt::BlockingQueuedConnection);
    return result;
}

QString VfsManager::askSecret(const QString &title, const QString &label, bool *ok)
{
    QString result;
    bool accepted = false;
    const auto ask = [&] {
        result = QInputDialog::getText(m_ui, title, label, QLineEdit::Password, QString(), &accepted);
    };
    if (QThread::currentThread() == qApp->thread())
        ask();
    else
        QMetaObject::invokeMethod(qApp, ask, Qt::BlockingQueuedConnection);
    if (ok)
        *ok = accepted;
    return result;
}

void VfsManager::saveProfile(const ConnectionProfile &p)
{
    QMetaObject::invokeMethod(qApp, [p] {
        ConnectionProfile cur = ConnectionStore::instance()->get(p.id);
        if (cur.id.isEmpty())
            return;
        // Сохраняем только служебные поля — пароль, введённый на сессию, не пишем.
        cur.refreshToken = p.refreshToken;
        cur.accessToken = p.accessToken;
        cur.tokenExpiry = p.tokenExpiry;
        cur.hostKey = p.hostKey;
        ConnectionStore::instance()->put(cur);
    }, Qt::QueuedConnection);
}
