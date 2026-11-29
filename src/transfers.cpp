#include "transfers.h"

#include "fileops.h"
#include "i18n.h"
#include "vfsmanager.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QHash>
#include <QLocale>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QTimer>

namespace {

using Cancel = std::shared_ptr<std::atomic<bool>>;

// Окно прогресса; update() можно вызывать из любого потока.
class Progress : public QObject
{
public:
    Progress(QWidget *parent, const QString &label)
        : m_cancel(std::make_shared<std::atomic<bool>>(false))
    {
        m_dlg = new QProgressDialog(label, L("Отмена"), 0, 0, parent);
        m_dlg->setWindowTitle(L("Проводник"));
        m_dlg->setMinimumDuration(500);
        m_dlg->setWindowModality(Qt::NonModal);
        m_dlg->setAutoClose(false);
        m_dlg->setAutoReset(false);
        m_dlg->setMinimumWidth(420);
        Cancel c = m_cancel;
        QObject::connect(m_dlg, &QProgressDialog::canceled, m_dlg, [c] { c->store(true); });
    }
    ~Progress() override
    {
        if (m_dlg)
            m_dlg->deleteLater();
    }
    Cancel cancel() const { return m_cancel; }
    Provider::Progress callback(qint64 total)
    {
        QPointer<QProgressDialog> dlg = m_dlg;
        Cancel c = m_cancel;
        auto last = std::make_shared<qint64>(0);
        return [dlg, c, total, last](qint64 done, qint64 t) {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            if (now - *last > 100) {
                *last = now;
                const qint64 tot = total > 0 ? total : t;
                QMetaObject::invokeMethod(qApp, [dlg, done, tot] {
                    if (!dlg)
                        return;
                    if (tot > 0) {
                        dlg->setMaximum(1000);
                        dlg->setValue(int(qBound(qint64(0), done * 1000 / tot, qint64(1000))));
                        dlg->setLabelText(dlg->labelText().section(u'\n', 0, 0) + u'\n'
                                          + QStringLiteral("%1 / %2").arg(QLocale::system().formattedDataSize(qMin(done, tot)),
                                                                          QLocale::system().formattedDataSize(tot)));
                    } else {
                        dlg->setMaximum(0);
                    }
                }, Qt::QueuedConnection);
            }
            return !c->load();
        };
    }

private:
    QPointer<QProgressDialog> m_dlg;
    Cancel m_cancel;
};

qint64 localSize(const QString &path)
{
    const QFileInfo fi(path);
    if (!fi.isDir())
        return fi.size();
    qint64 total = 0;
    QDirIterator it(path, QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        total += it.fileInfo().size();
    }
    return total;
}

bool uploadTree(Provider *p, const QString &local, const QString &remote, bool replace, const Provider::Progress &progress,
                qint64 *done, QString *err)
{
    const QFileInfo fi(local);
    if (fi.isDir()) {
        QString e;
        p->mkdir(remote, &e); // папка может уже существовать — тогда объединяем
        QDir d(local);
        const auto entries = d.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
        for (const QFileInfo &c : entries) {
            if (!uploadTree(p, c.absoluteFilePath(), vJoin(remote, c.fileName()), true, progress, done, err))
                return false;
        }
        return true;
    }
    if (replace) {
        QString e;
        p->remove(remote, false, &e); // некоторые облака иначе создают второй файл с тем же именем
    }
    const qint64 base = *done;
    const bool ok = p->upload(local, remote, [&](qint64 n, qint64) { return !progress || progress(base + n, -1); }, err);
    *done += fi.size();
    return ok;
}

// Сведения об элементах (папка ли, размер) — из кэша сессии или запросом списка родительских папок.
void fetchEntries(VfsSession *s, const QStringList &inners, QObject *ctx,
                  const std::function<void(const QHash<QString, VEntry> &)> &cb)
{
    QStringList parents;
    for (const QString &i : inners) {
        const QString p = vParent(i);
        if (!parents.contains(p))
            parents << p;
    }
    auto result = std::make_shared<QHash<QString, VEntry>>();
    auto remaining = std::make_shared<int>(parents.size());
    for (const QString &parent : std::as_const(parents)) {
        s->list(parent, ctx, [=](bool ok, const QVector<VEntry> &entries, const QString &) {
            if (ok) {
                for (const VEntry &e : entries) {
                    const QString full = vJoin(parent, e.name);
                    if (inners.contains(full))
                        result->insert(full, e);
                }
            }
            if (--*remaining == 0)
                cb(*result);
        });
    }
}

void showError(QWidget *parent, const QString &err)
{
    if (!err.isEmpty() && err != L("Отменено"))
        QMessageBox::warning(parent, L("Проводник"), err);
}

struct Group
{
    QString root;
    VLocation loc; // для session()
    QStringList inners;
    QStringList fulls;
};

QVector<Group> groupVirtual(const QStringList &paths)
{
    QVector<Group> groups;
    for (const QString &p : paths) {
        const VLocation loc = parseLocation(p);
        int gi = -1;
        for (int i = 0; i < groups.size(); ++i) {
            if (groups[i].root == loc.root)
                gi = i;
        }
        if (gi < 0) {
            groups.append(Group{loc.root, loc, {}, {}});
            gi = groups.size() - 1;
        }
        groups[gi].inners << loc.inner;
        groups[gi].fulls << p;
    }
    return groups;
}

// ---- виртуальное → локальная папка
void downloadGroup(QWidget *parent, const Group &g, const QString &destDir, bool move,
                   const std::function<void(bool)> &next)
{
    QString err;
    VfsSession *s = VfsManager::instance()->session(g.loc, &err);
    if (!s) {
        showError(parent, err);
        next(false);
        return;
    }
    QPointer<QWidget> guard(parent);
    fetchEntries(s, g.inners, parent, [=](const QHash<QString, VEntry> &info) {
        if (!guard)
            return;
        QVector<FileOps::ConflictSource> srcs;
        for (const QString &i : g.inners) {
            const VEntry e = info.value(i);
            srcs << FileOps::ConflictSource{vName(i), e.isDir, e.isDir ? -1 : e.size, e.mtime};
        }
        QVector<FileOps::PlanItem> plan;
        if (!FileOps::resolveConflicts(guard, srcs, FileOps::localLookup(destDir), false, &plan)) {
            next(false);
            return;
        }
        QVector<Provider::DownloadItem> items;
        QStringList moved;
        qint64 total = 0;
        for (int k = 0; k < g.inners.size(); ++k) {
            if (plan[k].skip)
                continue;
            Provider::DownloadItem it;
            it.path = g.inners[k];
            it.isDir = info.value(g.inners[k]).isDir;
            it.localPath = destDir + u'/' + plan[k].destName;
            if (plan[k].replace && !it.isDir)
                QFile::remove(it.localPath);
            total += it.isDir ? 0 : info.value(g.inners[k]).size;
            items << it;
            moved << g.inners[k];
        }
        if (items.isEmpty()) {
            next(true);
            return;
        }
        const bool doDelete = move && s->writable();
        auto *prog = new Progress(guard, move ? L("Перемещение…") : L("Копирование…"));
        auto cb = prog->callback(total);
        s->exec(guard, [=](Provider *p, QString *e) {
            if (!p->downloadMany(items, cb, e))
                return false;
            if (doDelete) {
                for (const Provider::DownloadItem &it : items) {
                    const bool ok = it.isDir ? p->removeRecursive(it.path, e) : p->remove(it.path, false, e);
                    if (!ok)
                        return false;
                }
            }
            return true;
        }, [=](bool ok, const QString &e) {
            delete prog;
            if (!ok)
                showError(guard, e);
            if (doDelete) {
                QStringList parents;
                for (const QString &m : moved)
                    if (!parents.contains(vParent(m)))
                        parents << vParent(m);
                for (const QString &pd : parents)
                    s->invalidate(pd);
            }
            next(ok);
        });
    });
}

// ---- локальные пути → виртуальная папка
void uploadLocal(QWidget *parent, const QStringList &locals, const VLocation &dest, bool move,
                 const std::function<void(bool)> &next)
{
    QString err;
    VfsSession *s = VfsManager::instance()->session(dest, &err);
    if (!s) {
        showError(parent, err);
        next(false);
        return;
    }
    if (!s->writable()) {
        showError(parent, L("Сюда нельзя записывать: расположение доступно только для чтения."));
        next(false);
        return;
    }
    QPointer<QWidget> guard(parent);
    s->list(dest.inner, parent, [=](bool ok, const QVector<VEntry> &entries, const QString &e) {
        if (!guard)
            return;
        if (!ok) {
            showError(guard, e);
            next(false);
            return;
        }
        QHash<QString, VEntry> existing;
        for (const VEntry &v : entries)
            existing.insert(v.name, v);
        QVector<FileOps::ConflictSource> srcs;
        for (const QString &l : locals) {
            const QFileInfo fi(l);
            srcs << FileOps::ConflictSource{fi.fileName(), fi.isDir(), fi.size(), fi.lastModified().toMSecsSinceEpoch()};
        }
        QVector<FileOps::PlanItem> plan;
        const auto lookup = [existing](const QString &name) {
            FileOps::ConflictTarget t;
            auto it = existing.constFind(name);
            if (it != existing.constEnd()) {
                t.exists = true;
                t.isDir = it->isDir;
                t.size = it->size;
                t.mtime = it->mtime;
            }
            return t;
        };
        if (!FileOps::resolveConflicts(guard, srcs, lookup, false, &plan)) {
            next(false);
            return;
        }
        QStringList from, to;
        QVector<bool> replace;
        qint64 total = 0;
        for (int k = 0; k < locals.size(); ++k) {
            if (plan[k].skip)
                continue;
            from << locals[k];
            to << vJoin(dest.inner, plan[k].destName);
            replace << plan[k].replace;
            total += localSize(locals[k]);
        }
        if (from.isEmpty()) {
            next(true);
            return;
        }
        auto *prog = new Progress(guard, L("Отправка на сервер…"));
        auto cb = prog->callback(total);
        s->exec(guard, [=](Provider *p, QString *e) {
            qint64 done = 0;
            for (int k = 0; k < from.size(); ++k) {
                if (!uploadTree(p, from[k], to[k], replace[k], cb, &done, e))
                    return false;
            }
            return true;
        }, [=](bool ok2, const QString &e2) {
            delete prog;
            s->invalidate(dest.inner);
            if (!ok2)
                showError(guard, e2);
            else if (move) {
                for (const QString &l : from) {
                    const QFileInfo fi(l);
                    if (fi.isDir())
                        QDir(l).removeRecursively();
                    else
                        QFile::remove(l);
                }
            }
            next(ok2);
        });
    });
}

// ---- виртуальное → виртуальное (через временную папку)
void relay(QWidget *parent, const Group &g, const VLocation &dest, bool move, const std::function<void(bool)> &next)
{
    // Перемещение внутри одного сервера — переименованием
    if (move && g.root == dest.root) {
        QString err;
        VfsSession *s = VfsManager::instance()->session(dest, &err);
        if (s && s->writable()) {
            QPointer<QWidget> guard(parent);
            s->exec(guard, [=](Provider *p, QString *e) {
                for (const QString &i : g.inners) {
                    if (vParent(i) == dest.inner)
                        continue;
                    if (!p->rename(i, vJoin(dest.inner, vName(i)), e))
                        return false;
                }
                return true;
            }, [=](bool ok, const QString &e) {
                if (!ok)
                    showError(guard, e);
                s->invalidate(dest.inner);
                for (const QString &i : g.inners)
                    s->invalidate(vParent(i));
                next(ok);
            });
            return;
        }
    }
    const QString tmp = VfsManager::tempDirFor(QStringLiteral("relay")) + u'/' + QString::number(QDateTime::currentMSecsSinceEpoch());
    QDir().mkpath(tmp);
    QPointer<QWidget> guard(parent);
    downloadGroup(parent, g, tmp, false, [=](bool ok) {
        if (!ok || !guard) {
            QDir(tmp).removeRecursively();
            next(false);
            return;
        }
        QStringList locals;
        for (const QString &n : QDir(tmp).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
            locals << tmp + u'/' + n;
        uploadLocal(guard, locals, dest, true, [=](bool ok2) {
            QDir(tmp).removeRecursively();
            if (ok2 && move) {
                QString err;
                if (VfsSession *s = VfsManager::instance()->session(g.loc, &err); s && s->writable()) {
                    s->exec(guard, [=](Provider *p, QString *e) {
                        for (const QString &i : g.inners) {
                            if (!p->removeRecursive(i, e) && !p->remove(i, false, e))
                                return false;
                        }
                        return true;
                    }, [=](bool, const QString &) {
                        for (const QString &i : g.inners)
                            s->invalidate(vParent(i));
                        next(true);
                    });
                    return;
                }
            }
            next(ok2);
        });
    });
}

} // namespace

namespace Transfers {

void copyOrMove(QWidget *parent, const QStringList &sources, const QString &destFolder, bool move,
                const std::function<void(const QStringList &)> &done)
{
    QStringList locals, virtuals;
    for (const QString &s : sources) {
        if (isVirtualItem(s))
            virtuals << s;
        else
            locals << s;
    }
    const VLocation dest = parseLocation(destFolder);
    QPointer<QWidget> guard(parent);

    // Шаги выполняются по очереди: сначала локальные, потом группы по серверам.
    auto steps = std::make_shared<QVector<std::function<void(std::function<void(bool)>)>>>();
    if (!locals.isEmpty()) {
        steps->append([=](std::function<void(bool)> next) {
            if (!dest.isVirtual())
                next(FileOps::copyOrMove(guard, locals, destFolder, move));
            else
                uploadLocal(guard, locals, dest, move, next);
        });
    }
    for (const Group &g : groupVirtual(virtuals)) {
        steps->append([=](std::function<void(bool)> next) {
            if (!dest.isVirtual())
                downloadGroup(guard, g, destFolder, move, next);
            else
                relay(guard, g, dest, move, next);
        });
    }
    auto index = std::make_shared<int>(0);
    auto runNext = std::make_shared<std::function<void(bool)>>();
    *runNext = [=](bool) {
        if (*index >= steps->size() || !guard) {
            if (done)
                done(sources);
            if (dest.isVirtual()) {
                if (VfsSession *s = VfsManager::instance()->existing(dest.root))
                    s->invalidate(dest.inner);
            }
            // Разрываем цикл ссылок, но не изнутри выполняющейся функции
            QTimer::singleShot(0, qApp, [runNext] { *runNext = nullptr; });
            return;
        }
        auto step = (*steps)[(*index)++];
        auto self = *runNext;
        step(self);
    };
    (*runNext)(true);
}

void openVirtualFile(QWidget *parent, const QString &path)
{
    const VLocation loc = parseLocation(path);
    QString err;
    VfsSession *s = VfsManager::instance()->session(loc, &err);
    if (!s) {
        showError(parent, err);
        return;
    }
    const QString local = VfsManager::tempDirFor(loc.root) + QStringLiteral("/open") + loc.inner;
    QDir().mkpath(QFileInfo(local).absolutePath());
    QFile::remove(local);
    auto *prog = new Progress(parent, L("Открытие «%1»…").arg(vName(loc.inner)));
    auto cb = prog->callback(-1);
    QPointer<QWidget> guard(parent);
    s->exec(parent, [=](Provider *p, QString *e) { return p->download(loc.inner, local, cb, e); },
            [=](bool ok, const QString &e) {
                delete prog;
                if (ok)
                    FileOps::openPath(local);
                else
                    showError(guard, e);
            });
}

void removeVirtual(QWidget *parent, const QStringList &paths, const std::function<void()> &done)
{
    if (paths.isEmpty())
        return;
    const QString what = paths.size() == 1 ? QStringLiteral("«%1»").arg(vName(parseLocation(paths.first()).inner))
                                           : L("эти элементы (%1)").arg(paths.size());
    if (QMessageBox::question(parent, L("Удаление"), L("Удалить %1 с сервера без возможности восстановления?").arg(what))
        != QMessageBox::Yes)
        return;
    QPointer<QWidget> guard(parent);
    for (const Group &g : groupVirtual(paths)) {
        QString err;
        VfsSession *s = VfsManager::instance()->session(g.loc, &err);
        if (!s) {
            showError(parent, err);
            continue;
        }
        fetchEntries(s, g.inners, parent, [=](const QHash<QString, VEntry> &info) {
            s->exec(guard, [=](Provider *p, QString *e) {
                for (const QString &i : g.inners) {
                    const bool ok = info.value(i).isDir ? p->removeRecursive(i, e) : p->remove(i, false, e);
                    if (!ok)
                        return false;
                }
                return true;
            }, [=](bool ok, const QString &e) {
                if (!ok)
                    showError(guard, e);
                for (const QString &i : g.inners)
                    s->invalidate(vParent(i));
                if (done)
                    done();
            });
        });
    }
}

} // namespace Transfers
