// GitHub, GitLab, Bitbucket — просмотр репозиториев только для чтения:
//   /                      — репозитории (owner∕repo)
//   /owner∕repo            — ветки
//   /owner∕repo/ветка/...  — файлы ветки
// Символ '/' в именах репозиториев и веток заменён на '∕' (U+2215).
#include "providers.h"

#include "http.h"
#include "i18n.h"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUrlQuery>

namespace {

const QChar kSlash(0x2215);

QString toName(QString s)
{
    return s.replace(u'/', kSlash);
}

QString fromName(QString s)
{
    return s.replace(kSlash, u'/');
}

QUrl nextLink(const HttpResponse &r)
{
    // Link: <https://...>; rel="next", ...
    const QString link = QString::fromLatin1(r.header("Link"));
    static const QRegularExpression re(QStringLiteral("<([^>]+)>;\\s*rel=\"next\""));
    const auto m = re.match(link);
    return m.hasMatch() ? QUrl(m.captured(1)) : QUrl();
}

class GitProvider : public Provider
{
public:
    explicit GitProvider(const ConnectionProfile &p)
        : m_p(p)
    {
        if (p.type == u"github") {
            m_api = QStringLiteral("https://api.github.com");
        } else if (p.type == u"gitlab") {
            QString host = p.host.isEmpty() ? QStringLiteral("gitlab.com") : p.host;
            if (!host.contains(QStringLiteral("://")))
                host.prepend(QStringLiteral("https://"));
            while (host.endsWith(u'/'))
                host.chop(1);
            m_api = host + QStringLiteral("/api/v4");
        } else {
            m_api = QStringLiteral("https://api.bitbucket.org/2.0");
        }
    }

    bool open(QString *err) override
    {
        if (m_p.password.isEmpty() && m_p.user.isEmpty())
            return fail(err, L("Укажите в подключении пользователя (его публичные репозитории) или токен доступа."));
        return true;
    }

    bool list(const QString &path, QVector<VEntry> &out, QString *err) override
    {
        out.clear();
        const QStringList parts = path.split(u'/', Qt::SkipEmptyParts);
        if (parts.isEmpty())
            return listRepos(out, err);
        const QString repo = fromName(parts[0]);
        if (parts.size() == 1)
            return listBranches(repo, out, err);
        const QString branch = fromName(parts[1]);
        const QString inner = QStringList(parts.mid(2)).join(u'/');
        return listTree(repo, branch, inner, out, err);
    }

    bool download(const QString &path, const QString &localFile, const Progress &progress, QString *err) override
    {
        const QStringList parts = path.split(u'/', Qt::SkipEmptyParts);
        if (parts.size() < 3)
            return fail(err, L("Это не файл"));
        const QString repo = fromName(parts[0]);
        const QString branch = fromName(parts[1]);
        const QString inner = QStringList(parts.mid(2)).join(u'/');
        QUrl url;
        Http::Headers extra;
        if (m_p.type == u"github") {
            url = QUrl(m_api + QStringLiteral("/repos/") + repo + QStringLiteral("/contents/") + encPath(inner));
            url.setQuery(QStringLiteral("ref=") + QString::fromLatin1(QUrl::toPercentEncoding(branch)));
            extra.append(qMakePair(QByteArray("Accept"), QByteArray("application/vnd.github.raw+json")));
        } else if (m_p.type == u"gitlab") {
            url = QUrl(m_api + QStringLiteral("/projects/") + projectId(repo) + QStringLiteral("/repository/files/")
                       + QString::fromLatin1(QUrl::toPercentEncoding(inner)) + QStringLiteral("/raw"));
            url.setQuery(QStringLiteral("ref=") + QString::fromLatin1(QUrl::toPercentEncoding(branch)));
        } else {
            const QString hash = commitOf(repo, branch, err);
            if (hash.isEmpty())
                return false;
            url = QUrl(m_api + QStringLiteral("/repositories/") + repo + QStringLiteral("/src/") + hash + u'/' + encPath(inner));
        }
        QFile f(localFile);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return fail(err, L("Не удалось создать %1").arg(localFile));
        const HttpResponse r = get(url, &f, progress, extra);
        f.close();
        if (!r.ok()) {
            QFile::remove(localFile);
            return fail(err, r.errorText());
        }
        return true;
    }

private:
    bool fail(QString *err, const QString &msg)
    {
        if (err)
            *err = msg;
        return false;
    }

    static QString encPath(const QString &p)
    {
        QStringList segs;
        for (const QString &s : p.split(u'/'))
            segs << QString::fromLatin1(QUrl::toPercentEncoding(s));
        return segs.join(u'/');
    }

    HttpResponse get(const QUrl &url, QIODevice *sink = nullptr, const Progress &progress = nullptr, const Http::Headers &extra = {})
    {
        Http::Headers h = extra;
        if (m_p.type == u"github") {
            h.append(qMakePair(QByteArray("X-GitHub-Api-Version"), QByteArray("2022-11-28")));
            if (!m_p.password.isEmpty())
                h.append(qMakePair(QByteArray("Authorization"), QByteArray("Bearer " + m_p.password.toUtf8())));
        } else if (m_p.type == u"gitlab") {
            if (!m_p.password.isEmpty())
                h.append(qMakePair(QByteArray("PRIVATE-TOKEN"), QByteArray(m_p.password.toUtf8())));
        } else if (!m_p.password.isEmpty()) {
            h.append(qMakePair(QByteArray("Authorization"), QByteArray("Basic " + (m_p.user + u':' + m_p.password).toUtf8().toBase64())));
        }
        return m_http.request("GET", url, h, {}, nullptr, sink, progress, 60000);
    }

    // Все страницы списка (GitHub/GitLab: заголовок Link, Bitbucket: поле next)
    bool getAll(QUrl url, QJsonArray *out, QString *err, const QString &field = QString())
    {
        while (url.isValid() && !url.isEmpty()) {
            const HttpResponse r = get(url);
            if (!r.ok())
                return fail(err, r.status == 404 ? L("Не найдено (или нет доступа)") : r.errorText());
            const QJsonDocument doc = QJsonDocument::fromJson(r.body);
            if (field.isEmpty()) {
                for (const QJsonValue &v : doc.array())
                    out->append(v);
                url = nextLink(r);
            } else {
                for (const QJsonValue &v : doc.object().value(field).toArray())
                    out->append(v);
                url = QUrl(doc.object().value(QStringLiteral("next")).toString());
            }
        }
        return true;
    }

    bool listRepos(QVector<VEntry> &out, QString *err)
    {
        QJsonArray arr;
        if (m_p.type == u"github") {
            const QUrl url(m_p.password.isEmpty() ? m_api + QStringLiteral("/users/%1/repos?per_page=100&sort=updated").arg(m_p.user)
                                                  : m_api + QStringLiteral("/user/repos?per_page=100&sort=updated"));
            if (!getAll(url, &arr, err))
                return false;
            for (const QJsonValue &v : arr) {
                const QJsonObject o = v.toObject();
                VEntry e;
                e.isDir = true;
                e.name = toName(o.value(QStringLiteral("full_name")).toString());
                e.mtime = QDateTime::fromString(o.value(QStringLiteral("pushed_at")).toString(), Qt::ISODate).toMSecsSinceEpoch();
                out << e;
            }
        } else if (m_p.type == u"gitlab") {
            const QUrl url(m_p.password.isEmpty() ? m_api + QStringLiteral("/users/%1/projects?per_page=100&simple=true").arg(m_p.user)
                                                  : m_api + QStringLiteral("/projects?membership=true&per_page=100&simple=true&order_by=last_activity_at"));
            if (!getAll(url, &arr, err))
                return false;
            for (const QJsonValue &v : arr) {
                const QJsonObject o = v.toObject();
                VEntry e;
                e.isDir = true;
                const QString full = o.value(QStringLiteral("path_with_namespace")).toString();
                e.name = toName(full);
                e.mtime = QDateTime::fromString(o.value(QStringLiteral("last_activity_at")).toString(), Qt::ISODateWithMs).toMSecsSinceEpoch();
                m_projectIds.insert(full, QString::number(o.value(QStringLiteral("id")).toInteger()));
                out << e;
            }
        } else {
            const QUrl url(m_p.password.isEmpty() ? m_api + QStringLiteral("/repositories/%1?pagelen=100").arg(m_p.user)
                                                  : m_api + QStringLiteral("/repositories?role=member&pagelen=100"));
            if (!getAll(url, &arr, err, QStringLiteral("values")))
                return false;
            for (const QJsonValue &v : arr) {
                const QJsonObject o = v.toObject();
                VEntry e;
                e.isDir = true;
                e.name = toName(o.value(QStringLiteral("full_name")).toString());
                e.mtime = QDateTime::fromString(o.value(QStringLiteral("updated_on")).toString(), Qt::ISODateWithMs).toMSecsSinceEpoch();
                out << e;
            }
        }
        return true;
    }

    bool listBranches(const QString &repo, QVector<VEntry> &out, QString *err)
    {
        QJsonArray arr;
        if (m_p.type == u"github") {
            if (!getAll(QUrl(m_api + QStringLiteral("/repos/") + repo + QStringLiteral("/branches?per_page=100")), &arr, err))
                return false;
        } else if (m_p.type == u"gitlab") {
            if (!getAll(QUrl(m_api + QStringLiteral("/projects/") + projectId(repo) + QStringLiteral("/repository/branches?per_page=100")), &arr, err))
                return false;
        } else {
            if (!getAll(QUrl(m_api + QStringLiteral("/repositories/") + repo + QStringLiteral("/refs/branches?pagelen=100")), &arr, err,
                        QStringLiteral("values")))
                return false;
        }
        for (const QJsonValue &v : arr) {
            const QJsonObject o = v.toObject();
            const QString name = o.value(QStringLiteral("name")).toString();
            if (m_p.type == u"bitbucket")
                m_commits.insert(repo + u'|' + name, o.value(QStringLiteral("target")).toObject().value(QStringLiteral("hash")).toString());
            VEntry e;
            e.isDir = true;
            e.name = toName(name);
            out << e;
        }
        return true;
    }

    QString projectId(const QString &repo)
    {
        if (m_projectIds.contains(repo))
            return m_projectIds.value(repo);
        return QString::fromLatin1(QUrl::toPercentEncoding(repo)); // GitLab понимает и «namespace%2Fproject»
    }

    QString commitOf(const QString &repo, const QString &branch, QString *err)
    {
        const QString key = repo + u'|' + branch;
        if (!m_commits.contains(key)) {
            QVector<VEntry> tmp;
            if (!listBranches(repo, tmp, err))
                return {};
        }
        const QString c = m_commits.value(key);
        if (c.isEmpty())
            fail(err, L("Ветка не найдена: %1").arg(branch));
        return c;
    }

    // Дерево ветки: GitHub и GitLab — целиком одним (постраничным) запросом, Bitbucket — по папкам.
    bool listTree(const QString &repo, const QString &branch, const QString &inner, QVector<VEntry> &out, QString *err)
    {
        const QString key = repo + u'|' + branch;
        if (m_p.type == u"bitbucket") {
            const QString hash = commitOf(repo, branch, err);
            if (hash.isEmpty())
                return false;
            QJsonArray arr;
            const QUrl url(m_api + QStringLiteral("/repositories/") + repo + QStringLiteral("/src/") + hash + u'/'
                           + (inner.isEmpty() ? QString() : encPath(inner) + u'/') + QStringLiteral("?pagelen=100"));
            if (!getAll(url, &arr, err, QStringLiteral("values")))
                return false;
            for (const QJsonValue &v : arr) {
                const QJsonObject o = v.toObject();
                VEntry e;
                e.isDir = o.value(QStringLiteral("type")).toString() == u"commit_directory";
                e.name = o.value(QStringLiteral("path")).toString().section(u'/', -1);
                e.size = qint64(o.value(QStringLiteral("size")).toDouble());
                out << e;
            }
            return true;
        }
        if (!m_trees.contains(key) && !loadTree(repo, branch, key, err))
            return false;
        const auto &tree = m_trees[key];
        auto it = tree.constFind(inner);
        if (it == tree.constEnd())
            return fail(err, L("Папка не найдена"));
        out = *it;
        return true;
    }

    bool loadTree(const QString &repo, const QString &branch, const QString &key, QString *err)
    {
        QHash<QString, QVector<VEntry>> tree;
        tree.insert(QString(), {});
        const auto add = [&](const QString &path, bool isDir, qint64 size) {
            const int slash = path.lastIndexOf(u'/');
            const QString dir = slash < 0 ? QString() : path.left(slash);
            VEntry e;
            e.name = path.mid(slash + 1);
            e.isDir = isDir;
            e.size = size;
            tree[dir] << e;
            if (isDir && !tree.contains(path))
                tree.insert(path, {});
        };
        if (m_p.type == u"github") {
            const HttpResponse r = get(QUrl(m_api + QStringLiteral("/repos/") + repo + QStringLiteral("/git/trees/")
                                            + QString::fromLatin1(QUrl::toPercentEncoding(branch)) + QStringLiteral("?recursive=1")));
            if (!r.ok())
                return fail(err, r.errorText());
            const QJsonObject o = QJsonDocument::fromJson(r.body).object();
            for (const QJsonValue &v : o.value(QStringLiteral("tree")).toArray()) {
                const QJsonObject t = v.toObject();
                const QString type = t.value(QStringLiteral("type")).toString();
                if (type == u"commit")
                    continue; // подмодули
                add(t.value(QStringLiteral("path")).toString(), type == u"tree", qint64(t.value(QStringLiteral("size")).toDouble()));
            }
        } else {
            QJsonArray arr;
            QUrl url(m_api + QStringLiteral("/projects/") + projectId(repo) + QStringLiteral("/repository/tree"));
            QUrlQuery q;
            q.addQueryItem(QStringLiteral("ref"), branch);
            q.addQueryItem(QStringLiteral("recursive"), QStringLiteral("true"));
            q.addQueryItem(QStringLiteral("per_page"), QStringLiteral("100"));
            q.addQueryItem(QStringLiteral("pagination"), QStringLiteral("keyset"));
            url.setQuery(q);
            if (!getAll(url, &arr, err))
                return false;
            for (const QJsonValue &v : arr) {
                const QJsonObject t = v.toObject();
                add(t.value(QStringLiteral("path")).toString(), t.value(QStringLiteral("type")).toString() == u"tree", 0);
            }
        }
        m_trees.insert(key, tree);
        return true;
    }

    ConnectionProfile m_p;
    QString m_api;
    Http m_http;
    QHash<QString, QString> m_projectIds;
    QHash<QString, QString> m_commits;
    QHash<QString, QHash<QString, QVector<VEntry>>> m_trees;
};

} // namespace

Provider *createGitProvider(const ConnectionProfile &p)
{
    return new GitProvider(p);
}
