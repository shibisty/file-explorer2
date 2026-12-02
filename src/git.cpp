#include "git.h"

#include "i18n.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QIcon>
#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>

#ifdef Q_OS_WIN
#  include <windows.h>
#endif

namespace Git {

QString executable()
{
    static const QString exe = [] {
        QString e = QStandardPaths::findExecutable(QStringLiteral("git"));
#ifdef Q_OS_WIN
        if (e.isEmpty()) {
            const QStringList guesses = {
                qEnvironmentVariable("ProgramFiles") + QStringLiteral("/Git/cmd/git.exe"),
                qEnvironmentVariable("ProgramFiles(x86)") + QStringLiteral("/Git/cmd/git.exe"),
                qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/Programs/Git/cmd/git.exe"),
                qEnvironmentVariable("USERPROFILE") + QStringLiteral("/scoop/shims/git.exe"),
            };
            for (const QString &g : guesses) {
                if (QFileInfo::exists(g)) {
                    e = QDir::fromNativeSeparators(g);
                    break;
                }
            }
        }
#endif
        return e;
    }();
    return exe;
}

bool available() { return !executable().isEmpty(); }

bool isRepoRoot(const QString &dir)
{
    if (dir.isEmpty())
        return false;
    return QFileInfo::exists(dir + QStringLiteral("/.git"));
}

QString repoRootOf(const QString &path)
{
    QString p = QDir::cleanPath(QDir::fromNativeSeparators(path));
    for (int guard = 0; guard < 64 && !p.isEmpty(); ++guard) {
        if (isRepoRoot(p))
            return p;
        const QString up = QFileInfo(p).absolutePath();
        if (up == p)
            break;
        p = up;
    }
    return QString();
}

void run(const QString &repo, const QStringList &args, QObject *context,
         std::function<void(const QByteArray &, const QByteArray &, int)> done)
{
    if (!available()) {
        done(QByteArray(), L("git не найден. Установите Git for Windows (git-scm.com).").toUtf8(), -1);
        return;
    }
    auto *p = new QProcess;
    p->setWorkingDirectory(repo);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("GIT_OPTIONAL_LOCKS"), QStringLiteral("0")); // не мешать IDE и другим git
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C.UTF-8"));
    p->setProcessEnvironment(env);
#ifdef Q_OS_WIN
    p->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) { a->flags |= CREATE_NO_WINDOW; });
#endif
    QStringList full = {QStringLiteral("-c"), QStringLiteral("core.quotepath=false"), QStringLiteral("-c"), QStringLiteral("color.ui=false"),
                        QStringLiteral("-c"), QStringLiteral("i18n.logOutputEncoding=UTF-8")};
    full += args;
    QPointer<QObject> ctx(context);
    QObject::connect(p, &QProcess::finished, p, [p, ctx, done](int code, QProcess::ExitStatus st) {
        const QByteArray out = p->readAllStandardOutput();
        const QByteArray err = p->readAllStandardError();
        p->deleteLater();
        if (ctx)
            done(out, err, st == QProcess::NormalExit ? code : -1);
    });
    QObject::connect(p, &QProcess::errorOccurred, p, [p, ctx, done](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        p->deleteLater();
        if (ctx)
            done(QByteArray(), p->errorString().toUtf8(), -1);
    });
    p->start(executable(), full);
}

Status::State Status::state() const
{
    if (!valid)
        return Unknown;
    if (conflicts > 0)
        return Conflict;
    if (!files.isEmpty())
        return Dirty;
    if (ahead > 0)
        return Unpushed;
    return Clean;
}

QString Status::summary() const
{
    if (!valid)
        return error.isEmpty() ? L("git: проверка…") : QStringLiteral("git: ") + error;
    QStringList parts;
    parts << (branch.isEmpty() ? L("HEAD %1 (без ветки)").arg(head) : branch);
    if (conflicts)
        parts << L("конфликтов: %1").arg(conflicts);
    const int changes = int(files.size()) - conflicts;
    if (changes > 0)
        parts << L("изменений: %1").arg(changes);
    else if (!conflicts)
        parts << L("всё закоммичено");
    if (ahead)
        parts << QStringLiteral("↑%1").arg(ahead);
    if (behind)
        parts << QStringLiteral("↓%1").arg(behind);
    return QStringLiteral("git: ") + parts.join(QStringLiteral(" · "));
}

Status parseStatus(const QByteArray &data)
{
    Status s;
    s.valid = true;
    s.when = QDateTime::currentDateTime();
    const QList<QByteArray> recs = data.split('\0');
    for (int i = 0; i < recs.size(); ++i) {
        const QByteArray &r = recs.at(i);
        if (r.isEmpty())
            continue;
        if (r.startsWith("# branch.head ")) {
            const QString h = QString::fromUtf8(r.mid(14));
            s.branch = h == u"(detached)" ? QString() : h;
        } else if (r.startsWith("# branch.oid ")) {
            s.head = QString::fromLatin1(r.mid(13, 8));
        } else if (r.startsWith("# branch.upstream ")) {
            s.upstream = QString::fromUtf8(r.mid(18));
        } else if (r.startsWith("# branch.ab ")) {
            const QList<QByteArray> ab = r.mid(12).split(' ');
            if (ab.size() == 2) {
                s.ahead = ab.at(0).mid(1).toInt();
                s.behind = ab.at(1).mid(1).toInt();
            }
        } else if (r.startsWith("1 ") || r.startsWith("2 ") || r.startsWith("u ")) {
            FileChange f;
            const char kind = r.at(0);
            f.index = QChar::fromLatin1(r.at(2));
            f.worktree = QChar::fromLatin1(r.at(3));
            // поля до пути: 1 — 8, 2 — 9, u — 10
            const int fields = kind == '1' ? 8 : kind == '2' ? 9 : 10;
            int pos = 0;
            for (int k = 0; k < fields && pos >= 0; ++k)
                pos = int(r.indexOf(' ', pos)) + 1;
            f.path = QString::fromUtf8(r.mid(pos));
            if (kind == '2' && i + 1 < recs.size())
                f.origPath = QString::fromUtf8(recs.at(++i));
            if (kind == 'u') {
                f.conflict = true;
                ++s.conflicts;
            } else {
                if (f.index != u'.')
                    ++s.staged;
                if (f.worktree != u'.')
                    ++s.modified;
            }
            s.files << f;
        } else if (r.startsWith("? ")) {
            FileChange f;
            f.path = QString::fromUtf8(r.mid(2));
            f.untracked = true;
            f.index = f.worktree = u'?';
            ++s.untracked;
            s.files << f;
        }
    }
    return s;
}

// Папка-репозиторий: цвет по состоянию + метка в углу.
//  зелёная — всё закоммичено, оранжевая — есть изменения, красная — конфликты,
//  синяя — коммиты не отправлены; пока статус не известен — серая метка.
QIcon decorateIcon(const QIcon &base, int state)
{
    QColor c;
    switch (state) {
    case Status::Clean: c = QColor(0x2e, 0xa0, 0x43); break;
    case Status::Dirty: c = QColor(0xf0, 0x6a, 0x2b); break;
    case Status::Conflict: c = QColor(0xd1, 0x34, 0x38); break;
    case Status::Unpushed: c = QColor(0x2f, 0x7f, 0xe0); break;
    default: c = QColor(0x8a, 0x8a, 0x8a); break;
    }
    const bool tint = state != Status::Unknown;
    QIcon out;
    for (int sz : {16, 20, 24, 32, 40, 48, 64, 96, 128, 256}) {
        QPixmap pm = base.pixmap(sz, sz);
        if (pm.isNull())
            continue;
        QImage img = pm.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal w = img.width(), h = img.height();
        if (tint) {
            p.setCompositionMode(QPainter::CompositionMode_SourceAtop);
            QColor f = c;
            f.setAlphaF(0.55);
            p.fillRect(img.rect(), f);
            p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        }
        // метка — кружок в правом нижнем углу
        const qreal d = qMax<qreal>(6, w * 0.38);
        const QRectF r(w - d - 0.5, h - d - 0.5, d, d);
        p.setPen(QPen(Qt::white, qMax<qreal>(1, d / 7)));
        p.setBrush(c);
        p.drawEllipse(r);
        if (d >= 12) {
            // «ветка»: две точки и линия
            p.setPen(QPen(Qt::white, qMax<qreal>(1, d / 9), Qt::SolidLine, Qt::RoundCap));
            const QPointF a(r.left() + d * 0.38, r.top() + d * 0.28), b(r.left() + d * 0.38, r.top() + d * 0.72), cc(r.left() + d * 0.68, r.top() + d * 0.42);
            p.drawLine(a, b);
            p.drawLine(cc, QPointF(a.x(), r.top() + d * 0.6));
        }
        p.end();
        QPixmap res = QPixmap::fromImage(img);
        res.setDevicePixelRatio(pm.devicePixelRatio());
        out.addPixmap(res);
    }
    return out.isNull() ? base : out;
}

// ---------------------------------------------------------------- кэш статусов

StatusCache *StatusCache::instance()
{
    static StatusCache *c = new StatusCache(qApp);
    return c;
}

StatusCache::StatusCache(QObject *parent)
    : QObject(parent)
{
}

static QString cacheKey(const QString &repo)
{
    QString k = QDir::cleanPath(QDir::fromNativeSeparators(repo));
#ifdef Q_OS_WIN
    k = k.toLower();
#endif
    return k;
}

Status StatusCache::get(const QString &repo, bool refreshIfOld)
{
    const QString k = cacheKey(repo);
    const auto it = m_cache.constFind(k);
    const bool have = it != m_cache.constEnd();
    if (refreshIfOld && available() && (!have || it->when.secsTo(QDateTime::currentDateTime()) > 15))
        refresh(repo);
    return have ? *it : Status();
}

void StatusCache::refresh(const QString &repo)
{
    const QString k = cacheKey(repo);
    if (m_running.contains(k) || m_queue.contains(repo))
        return;
    m_queue.prepend(repo); // свежие запросы (то, что на экране) — первыми
    pump();
}

void StatusCache::pump()
{
    while (m_running.size() < 3 && !m_queue.isEmpty()) {
        const QString repo = m_queue.takeFirst();
        const QString k = cacheKey(repo);
        m_running.insert(k);
        run(repo, {QStringLiteral("status"), QStringLiteral("--porcelain=v2"), QStringLiteral("--branch"), QStringLiteral("-z"),
                   QStringLiteral("--untracked-files=normal")},
            this, [this, repo, k](const QByteArray &out, const QByteArray &err, int code) {
                m_running.remove(k);
                Status s;
                if (code == 0) {
                    s = parseStatus(out);
                } else {
                    s.error = QString::fromUtf8(err).trimmed().section(u'\n', 0, 0);
                    s.when = QDateTime::currentDateTime();
                }
                m_cache.insert(k, s);
                emit changed(repo);
                pump();
            });
    }
}

} // namespace Git
