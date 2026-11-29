// Облака с входом по OAuth: Dropbox, Google Drive, OneDrive, Box.
#include "providers.h"

#include "http.h"
#include "i18n.h"
#include "oauth.h"

#include <QBuffer>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrlQuery>

namespace {

qint64 isoTime(const QString &s)
{
    const QDateTime dt = QDateTime::fromString(s, Qt::ISODateWithMs);
    return dt.isValid() ? dt.toMSecsSinceEpoch() : 0;
}

QByteArray json(const QJsonObject &o)
{
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

// Dropbox-API-Arg: JSON только из ASCII (остальное — \uXXXX)
QByteArray asciiJson(const QJsonObject &o)
{
    const QString s = QString::fromUtf8(json(o));
    QByteArray out;
    for (QChar c : s) {
        if (c.unicode() < 0x80)
            out += char(c.unicode());
        else
            out += "\\u" + QByteArray::number(c.unicode(), 16).rightJustified(4, '0');
    }
    return out;
}

class CloudBase : public Provider
{
public:
    explicit CloudBase(const ConnectionProfile &p)
        : m_p(p) {}
    bool writable() const override { return true; }

protected:
    bool fail(QString *err, const QString &msg)
    {
        if (err)
            *err = msg;
        return false;
    }

    // Запрос с токеном; при 401 — обновление токена и повтор.
    HttpResponse call(const QByteArray &method, const QUrl &url, Http::Headers headers = {}, const QByteArray &body = {},
                      QIODevice *upload = nullptr, QIODevice *sink = nullptr, const Progress &progress = nullptr)
    {
        for (int attempt = 0; attempt < 2; ++attempt) {
            QString err;
            const QString token = OAuth::accessToken(m_http, m_p, &err, attempt > 0);
            if (token.isEmpty()) {
                HttpResponse r;
                r.error = err;
                return r;
            }
            Http::Headers h = headers;
            h.append(qMakePair(QByteArray("Authorization"), QByteArray("Bearer " + token.toUtf8())));
            if (upload)
                upload->seek(0);
            const HttpResponse r = m_http.request(method, url, h, body, upload, sink, progress, 120000);
            if (r.status != 401)
                return r;
            if (sink)
                sink->seek(0);
        }
        HttpResponse r;
        r.error = L("Доступ запрещён — войдите заново");
        return r;
    }

    bool toFile(const QByteArray &method, const QUrl &url, const QString &localFile, const Progress &progress, QString *err,
                Http::Headers headers = {}, const QByteArray &body = {})
    {
        QFile f(localFile);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return fail(err, L("Не удалось создать %1").arg(localFile));
        const HttpResponse r = call(method, url, headers, body, nullptr, &f, progress);
        f.close();
        if (!r.ok()) {
            QFile::remove(localFile);
            return fail(err, r.errorText());
        }
        return true;
    }

    ConnectionProfile m_p;
    Http m_http;
};

// ---------------------------------------------------------------- Dropbox

class DropboxProvider : public CloudBase
{
public:
    using CloudBase::CloudBase;

    bool open(QString *err) override
    {
        const HttpResponse r = api("users/get_current_account", QByteArray("null"));
        return r.ok() || fail(err, r.errorText());
    }

    bool list(const QString &path, QVector<VEntry> &out, QString *err) override
    {
        out.clear();
        QJsonObject arg{{QStringLiteral("path"), dbx(path)}, {QStringLiteral("limit"), 2000}};
        HttpResponse r = api("files/list_folder", json(arg));
        for (;;) {
            if (!r.ok())
                return fail(err, r.errorText());
            const QJsonObject o = QJsonDocument::fromJson(r.body).object();
            for (const QJsonValue &v : o.value(QStringLiteral("entries")).toArray()) {
                const QJsonObject e = v.toObject();
                VEntry ve;
                ve.name = e.value(QStringLiteral("name")).toString();
                ve.isDir = e.value(QStringLiteral(".tag")).toString() == u"folder";
                ve.size = qint64(e.value(QStringLiteral("size")).toDouble());
                ve.mtime = isoTime(e.value(QStringLiteral("server_modified")).toString());
                out << ve;
            }
            if (!o.value(QStringLiteral("has_more")).toBool())
                break;
            r = api("files/list_folder/continue", json({{QStringLiteral("cursor"), o.value(QStringLiteral("cursor"))}}));
        }
        return true;
    }

    bool download(const QString &path, const QString &localFile, const Progress &progress, QString *err) override
    {
        return toFile("POST", QUrl(QStringLiteral("https://content.dropboxapi.com/2/files/download")), localFile, progress, err,
                      {{"Dropbox-API-Arg", asciiJson({{QStringLiteral("path"), dbx(path)}})}});
    }

    bool upload(const QString &localFile, const QString &path, const Progress &progress, QString *err) override
    {
        QFile f(localFile);
        if (!f.open(QIODevice::ReadOnly))
            return fail(err, L("Не удалось прочитать %1").arg(localFile));
        if (f.size() > 140ll * 1024 * 1024)
            return uploadSession(f, path, progress, err);
        const QJsonObject arg{{QStringLiteral("path"), dbx(path)}, {QStringLiteral("mode"), QStringLiteral("overwrite")}, {QStringLiteral("mute"), true}};
        const HttpResponse r = call("POST", QUrl(QStringLiteral("https://content.dropboxapi.com/2/files/upload")),
                                    {{"Dropbox-API-Arg", asciiJson(arg)}, {"Content-Type", "application/octet-stream"}}, {}, &f, nullptr, progress);
        return r.ok() || fail(err, r.errorText());
    }

    bool mkdir(const QString &path, QString *err) override
    {
        const HttpResponse r = api("files/create_folder_v2", json({{QStringLiteral("path"), dbx(path)}}));
        return r.ok() || fail(err, r.errorText());
    }

    bool remove(const QString &path, bool, QString *err) override
    {
        const HttpResponse r = api("files/delete_v2", json({{QStringLiteral("path"), dbx(path)}}));
        return r.ok() || fail(err, r.errorText());
    }

    bool rename(const QString &from, const QString &to, QString *err) override
    {
        const HttpResponse r = api("files/move_v2", json({{QStringLiteral("from_path"), dbx(from)}, {QStringLiteral("to_path"), dbx(to)}}));
        return r.ok() || fail(err, r.errorText());
    }

private:
    static QString dbx(const QString &path) { return path == u"/" ? QString() : path; }

    HttpResponse api(const char *method, const QByteArray &body)
    {
        return call("POST", QUrl(QStringLiteral("https://api.dropboxapi.com/2/") + QString::fromLatin1(method)),
                    {{"Content-Type", "application/json"}}, body);
    }

    bool uploadSession(QFile &f, const QString &path, const Progress &progress, QString *err)
    {
        const qint64 chunk = 64ll * 1024 * 1024;
        const qint64 total = f.size();
        HttpResponse r = call("POST", QUrl(QStringLiteral("https://content.dropboxapi.com/2/files/upload_session/start")),
                              {{"Dropbox-API-Arg", "{\"close\":false}"}, {"Content-Type", "application/octet-stream"}});
        if (!r.ok())
            return fail(err, r.errorText());
        const QString session = QJsonDocument::fromJson(r.body).object().value(QStringLiteral("session_id")).toString();
        qint64 offset = 0;
        while (offset < total) {
            const QByteArray data = f.read(chunk);
            const bool last = offset + data.size() >= total;
            QJsonObject cursor{{QStringLiteral("session_id"), session}, {QStringLiteral("offset"), double(offset)}};
            QJsonObject arg;
            QString endpoint;
            if (last) {
                endpoint = QStringLiteral("finish");
                arg = {{QStringLiteral("cursor"), cursor},
                       {QStringLiteral("commit"), QJsonObject{{QStringLiteral("path"), dbx(path)}, {QStringLiteral("mode"), QStringLiteral("overwrite")}}}};
            } else {
                endpoint = QStringLiteral("append_v2");
                arg = {{QStringLiteral("cursor"), cursor}};
            }
            r = call("POST", QUrl(QStringLiteral("https://content.dropboxapi.com/2/files/upload_session/") + endpoint),
                     {{"Dropbox-API-Arg", asciiJson(arg)}, {"Content-Type", "application/octet-stream"}}, data);
            if (!r.ok())
                return fail(err, r.errorText());
            offset += data.size();
            if (progress && !progress(offset, total))
                return fail(err, L("Отменено"));
        }
        return true;
    }
};

// ---------------------------------------------------------------- Google Drive

class GDriveProvider : public CloudBase
{
public:
    using CloudBase::CloudBase;

    bool open(QString *err) override
    {
        m_ids.insert(QStringLiteral("/"), QStringLiteral("root"));
        const HttpResponse r = call("GET", QUrl(QStringLiteral("https://www.googleapis.com/drive/v3/about?fields=user")));
        return r.ok() || fail(err, r.errorText());
    }

    bool list(const QString &path, QVector<VEntry> &out, QString *err) override
    {
        out.clear();
        const QString id = idOf(path, err);
        if (id.isEmpty())
            return false;
        QString pageToken;
        do {
            QUrl url(QStringLiteral("https://www.googleapis.com/drive/v3/files"));
            QUrlQuery q;
            q.addQueryItem(QStringLiteral("q"), QStringLiteral("'%1' in parents and trashed=false").arg(id));
            q.addQueryItem(QStringLiteral("fields"), QStringLiteral("nextPageToken,files(id,name,mimeType,size,modifiedTime)"));
            q.addQueryItem(QStringLiteral("pageSize"), QStringLiteral("1000"));
            q.addQueryItem(QStringLiteral("supportsAllDrives"), QStringLiteral("true"));
            if (!pageToken.isEmpty())
                q.addQueryItem(QStringLiteral("pageToken"), pageToken);
            url.setQuery(q);
            const HttpResponse r = call("GET", url);
            if (!r.ok())
                return fail(err, r.errorText());
            const QJsonObject o = QJsonDocument::fromJson(r.body).object();
            for (const QJsonValue &v : o.value(QStringLiteral("files")).toArray()) {
                const QJsonObject f = v.toObject();
                const QString mime = f.value(QStringLiteral("mimeType")).toString();
                VEntry e;
                e.isDir = mime == u"application/vnd.google-apps.folder";
                if (!e.isDir && mime.startsWith(QStringLiteral("application/vnd.google-apps.")))
                    continue; // Документы Google — не файлы, скачать их нельзя без преобразования
                e.name = f.value(QStringLiteral("name")).toString();
                e.id = f.value(QStringLiteral("id")).toString();
                e.size = f.value(QStringLiteral("size")).toString().toLongLong();
                e.mtime = isoTime(f.value(QStringLiteral("modifiedTime")).toString());
                if (!m_ids.contains(vJoin(path, e.name)))
                    m_ids.insert(vJoin(path, e.name), e.id);
                out << e;
            }
            pageToken = o.value(QStringLiteral("nextPageToken")).toString();
        } while (!pageToken.isEmpty());
        return true;
    }

    bool download(const QString &path, const QString &localFile, const Progress &progress, QString *err) override
    {
        const QString id = idOf(path, err);
        if (id.isEmpty())
            return false;
        return toFile("GET", QUrl(QStringLiteral("https://www.googleapis.com/drive/v3/files/%1?alt=media").arg(id)), localFile, progress, err);
    }

    bool upload(const QString &localFile, const QString &path, const Progress &progress, QString *err) override
    {
        const QString parent = idOf(vParent(path), err);
        if (parent.isEmpty())
            return false;
        QFile f(localFile);
        if (!f.open(QIODevice::ReadOnly))
            return fail(err, L("Не удалось прочитать %1").arg(localFile));
        // Возобновляемая загрузка: сначала метаданные, потом содержимое
        const QJsonObject meta{{QStringLiteral("name"), vName(path)}, {QStringLiteral("parents"), QJsonArray{parent}}};
        HttpResponse r = call("POST", QUrl(QStringLiteral("https://www.googleapis.com/upload/drive/v3/files?uploadType=resumable&supportsAllDrives=true")),
                              {{"Content-Type", "application/json; charset=UTF-8"}, {"X-Upload-Content-Length", QByteArray::number(f.size())}},
                              json(meta));
        if (!r.ok())
            return fail(err, r.errorText());
        const QUrl session(QString::fromLatin1(r.header("Location")));
        r = m_http.request("PUT", session, {}, {}, &f, nullptr, progress, 120000);
        if (!r.ok())
            return fail(err, r.errorText());
        m_ids.insert(path, QJsonDocument::fromJson(r.body).object().value(QStringLiteral("id")).toString());
        return true;
    }

    bool mkdir(const QString &path, QString *err) override
    {
        const QString parent = idOf(vParent(path), err);
        if (parent.isEmpty())
            return false;
        const QJsonObject meta{{QStringLiteral("name"), vName(path)},
                               {QStringLiteral("mimeType"), QStringLiteral("application/vnd.google-apps.folder")},
                               {QStringLiteral("parents"), QJsonArray{parent}}};
        const HttpResponse r = call("POST", QUrl(QStringLiteral("https://www.googleapis.com/drive/v3/files?supportsAllDrives=true")),
                                    {{"Content-Type", "application/json; charset=UTF-8"}}, json(meta));
        if (!r.ok())
            return fail(err, r.errorText());
        m_ids.insert(path, QJsonDocument::fromJson(r.body).object().value(QStringLiteral("id")).toString());
        return true;
    }

    bool remove(const QString &path, bool, QString *err) override
    {
        const QString id = idOf(path, err);
        if (id.isEmpty())
            return false;
        // В корзину Google Drive — можно восстановить
        const HttpResponse r = call("PATCH", QUrl(QStringLiteral("https://www.googleapis.com/drive/v3/files/%1?supportsAllDrives=true").arg(id)),
                                    {{"Content-Type", "application/json"}}, json({{QStringLiteral("trashed"), true}}));
        if (r.ok())
            m_ids.remove(path);
        return r.ok() || fail(err, r.errorText());
    }

    bool rename(const QString &from, const QString &to, QString *err) override
    {
        const QString id = idOf(from, err);
        if (id.isEmpty())
            return false;
        QUrl url(QStringLiteral("https://www.googleapis.com/drive/v3/files/%1").arg(id));
        QUrlQuery q;
        q.addQueryItem(QStringLiteral("supportsAllDrives"), QStringLiteral("true"));
        if (vParent(from) != vParent(to)) {
            const QString oldP = idOf(vParent(from), err), newP = idOf(vParent(to), err);
            if (oldP.isEmpty() || newP.isEmpty())
                return false;
            q.addQueryItem(QStringLiteral("addParents"), newP);
            q.addQueryItem(QStringLiteral("removeParents"), oldP);
        }
        url.setQuery(q);
        const HttpResponse r = call("PATCH", url, {{"Content-Type", "application/json"}}, json({{QStringLiteral("name"), vName(to)}}));
        if (!r.ok())
            return fail(err, r.errorText());
        m_ids.remove(from);
        m_ids.insert(to, id);
        return true;
    }

private:
    // Путь → id: из кэша или по шагам от корня
    QString idOf(const QString &path, QString *err)
    {
        if (m_ids.contains(path))
            return m_ids.value(path);
        const QString parent = vParent(path);
        if (idOf(parent, err).isEmpty())
            return {};
        QVector<VEntry> tmp;
        if (!list(parent, tmp, err))
            return {};
        const QString id = m_ids.value(path);
        if (id.isEmpty() && err)
            *err = L("Не найдено: %1").arg(path);
        return id;
    }

    QHash<QString, QString> m_ids;
};

// ---------------------------------------------------------------- OneDrive

class OneDriveProvider : public CloudBase
{
public:
    using CloudBase::CloudBase;

    bool open(QString *err) override
    {
        const HttpResponse r = call("GET", QUrl(QStringLiteral("https://graph.microsoft.com/v1.0/me/drive")));
        return r.ok() || fail(err, r.errorText());
    }

    bool list(const QString &path, QVector<VEntry> &out, QString *err) override
    {
        out.clear();
        QUrl url(item(path, QStringLiteral("/children")));
        url.setQuery(QStringLiteral("$top=1000&$select=name,size,folder,file,lastModifiedDateTime"));
        while (url.isValid() && !url.isEmpty()) {
            const HttpResponse r = call("GET", url);
            if (!r.ok())
                return fail(err, r.errorText());
            const QJsonObject o = QJsonDocument::fromJson(r.body).object();
            for (const QJsonValue &v : o.value(QStringLiteral("value")).toArray()) {
                const QJsonObject f = v.toObject();
                VEntry e;
                e.name = f.value(QStringLiteral("name")).toString();
                e.isDir = f.contains(QStringLiteral("folder"));
                e.size = qint64(f.value(QStringLiteral("size")).toDouble());
                e.mtime = isoTime(f.value(QStringLiteral("lastModifiedDateTime")).toString());
                out << e;
            }
            url = QUrl(o.value(QStringLiteral("@odata.nextLink")).toString());
        }
        return true;
    }

    bool download(const QString &path, const QString &localFile, const Progress &progress, QString *err) override
    {
        return toFile("GET", QUrl(item(path, QStringLiteral("/content"))), localFile, progress, err);
    }

    bool upload(const QString &localFile, const QString &path, const Progress &progress, QString *err) override
    {
        QFile f(localFile);
        if (!f.open(QIODevice::ReadOnly))
            return fail(err, L("Не удалось прочитать %1").arg(localFile));
        if (f.size() <= 4ll * 1024 * 1024) {
            const HttpResponse r = call("PUT", QUrl(item(path, QStringLiteral("/content"))), {{"Content-Type", "application/octet-stream"}},
                                        {}, &f, nullptr, progress);
            return r.ok() || fail(err, r.errorText());
        }
        // Большие файлы — сессией загрузки частями по 10 МиБ (кратно 320 КиБ)
        HttpResponse r = call("POST", QUrl(item(path, QStringLiteral("/createUploadSession"))), {{"Content-Type", "application/json"}},
                              json({{QStringLiteral("item"), QJsonObject{{QStringLiteral("@microsoft.graph.conflictBehavior"), QStringLiteral("replace")}}}}));
        if (!r.ok())
            return fail(err, r.errorText());
        const QUrl session(QJsonDocument::fromJson(r.body).object().value(QStringLiteral("uploadUrl")).toString());
        const qint64 total = f.size();
        const qint64 chunk = 32ll * 320 * 1024;
        qint64 offset = 0;
        while (offset < total) {
            const QByteArray data = f.read(chunk);
            const QByteArray range = "bytes " + QByteArray::number(offset) + '-' + QByteArray::number(offset + data.size() - 1) + '/'
                                     + QByteArray::number(total);
            r = m_http.request("PUT", session, {{"Content-Range", range}}, data, nullptr, nullptr, nullptr, 120000);
            if (!r.ok())
                return fail(err, r.errorText());
            offset += data.size();
            if (progress && !progress(offset, total))
                return fail(err, L("Отменено"));
        }
        return true;
    }

    bool mkdir(const QString &path, QString *err) override
    {
        const HttpResponse r = call("POST", QUrl(item(vParent(path), QStringLiteral("/children"))), {{"Content-Type", "application/json"}},
                                    json({{QStringLiteral("name"), vName(path)},
                                          {QStringLiteral("folder"), QJsonObject()},
                                          {QStringLiteral("@microsoft.graph.conflictBehavior"), QStringLiteral("fail")}}));
        return r.ok() || fail(err, r.errorText());
    }

    bool remove(const QString &path, bool, QString *err) override
    {
        const HttpResponse r = call("DELETE", QUrl(item(path, QString())));
        return r.ok() || r.status == 404 || fail(err, r.errorText());
    }

    bool rename(const QString &from, const QString &to, QString *err) override
    {
        QJsonObject body{{QStringLiteral("name"), vName(to)}};
        if (vParent(from) != vParent(to))
            body.insert(QStringLiteral("parentReference"),
                        QJsonObject{{QStringLiteral("path"), QStringLiteral("/drive/root:") + (vParent(to) == u"/" ? QString() : vParent(to))}});
        const HttpResponse r = call("PATCH", QUrl(item(from, QString())), {{"Content-Type", "application/json"}}, json(body));
        return r.ok() || fail(err, r.errorText());
    }

private:
    static QString item(const QString &path, const QString &suffix)
    {
        if (path == u"/")
            return QStringLiteral("https://graph.microsoft.com/v1.0/me/drive/root") + suffix;
        QString enc;
        for (const QString &seg : path.split(u'/', Qt::SkipEmptyParts))
            enc += u'/' + QString::fromLatin1(QUrl::toPercentEncoding(seg));
        return QStringLiteral("https://graph.microsoft.com/v1.0/me/drive/root:") + enc + (suffix.isEmpty() ? QString() : u':' + suffix);
    }
};

// ---------------------------------------------------------------- Box

class BoxProvider : public CloudBase
{
public:
    using CloudBase::CloudBase;

    bool open(QString *err) override
    {
        m_ids.insert(QStringLiteral("/"), {QStringLiteral("0"), true});
        const HttpResponse r = call("GET", QUrl(QStringLiteral("https://api.box.com/2.0/users/me")));
        return r.ok() || fail(err, r.errorText());
    }

    bool list(const QString &path, QVector<VEntry> &out, QString *err) override
    {
        out.clear();
        const Ref ref = refOf(path, err);
        if (ref.id.isEmpty())
            return false;
        int offset = 0;
        for (;;) {
            const QUrl url(QStringLiteral("https://api.box.com/2.0/folders/%1/items?fields=id,type,name,size,modified_at&limit=1000&offset=%2")
                               .arg(ref.id)
                               .arg(offset));
            const HttpResponse r = call("GET", url);
            if (!r.ok())
                return fail(err, r.errorText());
            const QJsonObject o = QJsonDocument::fromJson(r.body).object();
            const QJsonArray entries = o.value(QStringLiteral("entries")).toArray();
            for (const QJsonValue &v : entries) {
                const QJsonObject f = v.toObject();
                const QString type = f.value(QStringLiteral("type")).toString();
                if (type == u"web_link")
                    continue;
                VEntry e;
                e.name = f.value(QStringLiteral("name")).toString();
                e.isDir = type == u"folder";
                e.id = f.value(QStringLiteral("id")).toString();
                e.size = qint64(f.value(QStringLiteral("size")).toDouble());
                e.mtime = isoTime(f.value(QStringLiteral("modified_at")).toString());
                m_ids.insert(vJoin(path, e.name), {e.id, e.isDir});
                out << e;
            }
            offset += entries.size();
            if (entries.isEmpty() || offset >= o.value(QStringLiteral("total_count")).toInt())
                break;
        }
        return true;
    }

    bool download(const QString &path, const QString &localFile, const Progress &progress, QString *err) override
    {
        const Ref ref = refOf(path, err);
        if (ref.id.isEmpty())
            return false;
        return toFile("GET", QUrl(QStringLiteral("https://api.box.com/2.0/files/%1/content").arg(ref.id)), localFile, progress, err);
    }

    bool upload(const QString &localFile, const QString &path, const Progress &progress, QString *err) override
    {
        const Ref parent = refOf(vParent(path), err);
        if (parent.id.isEmpty())
            return false;
        const Ref existing = m_ids.value(path);
        QFile file(localFile);
        if (!file.open(QIODevice::ReadOnly))
            return fail(err, L("Не удалось прочитать %1").arg(localFile));
        // Существующий файл — новая версия, иначе новый файл
        const QUrl url(existing.id.isEmpty() || existing.dir
                           ? QStringLiteral("https://upload.box.com/api/2.0/files/content")
                           : QStringLiteral("https://upload.box.com/api/2.0/files/%1/content").arg(existing.id));
        // multipart/form-data: attributes (JSON) + file. Box принимает до 50 МБ одним запросом.
        const QByteArray boundary = "explorer2-" + QByteArray::number(QDateTime::currentMSecsSinceEpoch(), 16);
        QBuffer body;
        body.open(QIODevice::ReadWrite);
        body.write("--" + boundary + "\r\nContent-Disposition: form-data; name=\"attributes\"\r\n\r\n"
                   + json({{QStringLiteral("name"), vName(path)}, {QStringLiteral("parent"), QJsonObject{{QStringLiteral("id"), parent.id}}}})
                   + "\r\n--" + boundary + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"upload\"\r\n"
                   "Content-Type: application/octet-stream\r\n\r\n");
        body.write(file.readAll());
        body.write("\r\n--" + boundary + "--\r\n");
        body.seek(0);
        const HttpResponse r = call("POST", url, {{"Content-Type", "multipart/form-data; boundary=" + boundary}}, {}, &body, nullptr, progress);
        if (!r.ok())
            return fail(err, r.errorText());
        const QJsonArray entries = QJsonDocument::fromJson(r.body).object().value(QStringLiteral("entries")).toArray();
        if (!entries.isEmpty())
            m_ids.insert(path, {entries.first().toObject().value(QStringLiteral("id")).toString(), false});
        return true;
    }

    bool mkdir(const QString &path, QString *err) override
    {
        const Ref parent = refOf(vParent(path), err);
        if (parent.id.isEmpty())
            return false;
        const HttpResponse r = call("POST", QUrl(QStringLiteral("https://api.box.com/2.0/folders")), {{"Content-Type", "application/json"}},
                                    json({{QStringLiteral("name"), vName(path)}, {QStringLiteral("parent"), QJsonObject{{QStringLiteral("id"), parent.id}}}}));
        if (!r.ok())
            return fail(err, r.errorText());
        m_ids.insert(path, {QJsonDocument::fromJson(r.body).object().value(QStringLiteral("id")).toString(), true});
        return true;
    }

    bool remove(const QString &path, bool isDir, QString *err) override
    {
        const Ref ref = refOf(path, err);
        if (ref.id.isEmpty())
            return false;
        const QUrl url(ref.dir || isDir ? QStringLiteral("https://api.box.com/2.0/folders/%1?recursive=true").arg(ref.id)
                                        : QStringLiteral("https://api.box.com/2.0/files/%1").arg(ref.id));
        const HttpResponse r = call("DELETE", url);
        if (r.ok())
            m_ids.remove(path);
        return r.ok() || fail(err, r.errorText());
    }

    bool rename(const QString &from, const QString &to, QString *err) override
    {
        const Ref ref = refOf(from, err);
        const Ref parent = refOf(vParent(to), err);
        if (ref.id.isEmpty() || parent.id.isEmpty())
            return false;
        const QUrl url(QStringLiteral("https://api.box.com/2.0/%1/%2").arg(ref.dir ? QStringLiteral("folders") : QStringLiteral("files"), ref.id));
        const HttpResponse r = call("PUT", url, {{"Content-Type", "application/json"}},
                                    json({{QStringLiteral("name"), vName(to)}, {QStringLiteral("parent"), QJsonObject{{QStringLiteral("id"), parent.id}}}}));
        if (!r.ok())
            return fail(err, r.errorText());
        m_ids.remove(from);
        m_ids.insert(to, ref);
        return true;
    }

    bool removeDirFast(const QString &path, QString *err) { return remove(path, true, err); }

private:
    struct Ref
    {
        QString id;
        bool dir = false;
    };
    Ref refOf(const QString &path, QString *err)
    {
        if (m_ids.contains(path))
            return m_ids.value(path);
        if (refOf(vParent(path), err).id.isEmpty())
            return {};
        QVector<VEntry> tmp;
        if (!list(vParent(path), tmp, err))
            return {};
        if (!m_ids.contains(path) && err)
            *err = L("Не найдено: %1").arg(path);
        return m_ids.value(path);
    }
    QHash<QString, Ref> m_ids;
};

} // namespace

Provider *createCloudProvider(const ConnectionProfile &p)
{
    if (p.type == u"dropbox")
        return new DropboxProvider(p);
    if (p.type == u"gdrive")
        return new GDriveProvider(p);
    if (p.type == u"onedrive")
        return new OneDriveProvider(p);
    if (p.type == u"box")
        return new BoxProvider(p);
    return nullptr;
}
