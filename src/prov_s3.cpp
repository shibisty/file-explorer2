// S3-совместимые хранилища (Amazon S3, MinIO, Cloudflare R2, Wasabi, DigitalOcean Spaces…), подпись AWS SigV4.
#include "providers.h"

#include "http.h"
#include "i18n.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QMessageAuthenticationCode>
#include <QTimeZone>
#include <QUrlQuery>
#include <QXmlStreamReader>

#include <map>

namespace {

QByteArray sha256Hex(const QByteArray &d)
{
    return QCryptographicHash::hash(d, QCryptographicHash::Sha256).toHex();
}

QByteArray hmac(const QByteArray &key, const QByteArray &data)
{
    return QMessageAuthenticationCode::hash(data, key, QCryptographicHash::Sha256);
}

// RFC 3986: всё, кроме A-Z a-z 0-9 - _ . ~ ; '/' по желанию
QByteArray uriEncode(const QString &s, bool keepSlash)
{
    return QUrl::toPercentEncoding(s, keepSlash ? QByteArray("/-_.~") : QByteArray("-_.~"));
}

class S3Provider : public Provider
{
public:
    explicit S3Provider(const ConnectionProfile &p)
        : m_p(p)
    {
        m_region = p.region.isEmpty() ? QStringLiteral("us-east-1") : p.region;
        QString ep = p.host.trimmed();
        if (!ep.isEmpty() && !ep.contains(QStringLiteral("://")))
            ep.prepend(QStringLiteral("https://"));
        m_endpoint = ep.isEmpty() ? QUrl(QStringLiteral("https://s3.%1.amazonaws.com").arg(m_region)) : QUrl(ep);
        m_pathStyle = p.pathStyle;
        m_bucket = p.remoteDir;
        while (m_bucket.startsWith(u'/'))
            m_bucket.remove(0, 1);
        while (m_bucket.endsWith(u'/'))
            m_bucket.chop(1);
    }

    bool writable() const override { return true; }

    bool open(QString *err) override
    {
        QVector<VEntry> tmp;
        return list(QStringLiteral("/"), tmp, err);
    }

    bool list(const QString &path, QVector<VEntry> &out, QString *err) override
    {
        out.clear();
        QString bucket, key;
        split(path, &bucket, &key);
        if (bucket.isEmpty()) {
            const HttpResponse r = send("GET", QString(), QString(), {});
            if (!r.ok())
                return fail(err, r.errorText());
            QXmlStreamReader x(r.body);
            VEntry e;
            while (!x.atEnd()) {
                x.readNext();
                if (x.isStartElement() && x.name() == u"Name")
                    e.name = x.readElementText();
                else if (x.isStartElement() && x.name() == u"CreationDate")
                    e.mtime = QDateTime::fromString(x.readElementText(), Qt::ISODateWithMs).toMSecsSinceEpoch();
                else if (x.isEndElement() && x.name() == u"Bucket") {
                    e.isDir = true;
                    out << e;
                    e = VEntry();
                }
            }
            return true;
        }
        const QString prefix = key.isEmpty() ? QString() : key + u'/';
        QString token;
        do {
            std::map<QString, QString> q{{QStringLiteral("list-type"), QStringLiteral("2")},
                                         {QStringLiteral("delimiter"), QStringLiteral("/")},
                                         {QStringLiteral("prefix"), prefix}};
            if (!token.isEmpty())
                q[QStringLiteral("continuation-token")] = token;
            const HttpResponse r = send("GET", bucket, QString(), q);
            if (!r.ok())
                return fail(err, r.errorText());
            token.clear();
            QXmlStreamReader x(r.body);
            VEntry e;
            bool inContents = false, inPrefix = false;
            while (!x.atEnd()) {
                x.readNext();
                if (x.isStartElement()) {
                    const auto n = x.name();
                    if (n == u"Contents") {
                        inContents = true;
                        e = VEntry();
                    } else if (n == u"CommonPrefixes") {
                        inPrefix = true;
                        e = VEntry();
                        e.isDir = true;
                    } else if (n == u"Key" && inContents) {
                        e.name = x.readElementText().mid(prefix.size());
                    } else if (n == u"Prefix" && inPrefix) {
                        QString pfx = x.readElementText().mid(prefix.size());
                        if (pfx.endsWith(u'/'))
                            pfx.chop(1);
                        e.name = pfx;
                    } else if (n == u"Size" && inContents) {
                        e.size = x.readElementText().toLongLong();
                    } else if (n == u"LastModified" && inContents) {
                        e.mtime = QDateTime::fromString(x.readElementText(), Qt::ISODateWithMs).toMSecsSinceEpoch();
                    } else if (n == u"NextContinuationToken") {
                        token = x.readElementText();
                    }
                } else if (x.isEndElement()) {
                    if (x.name() == u"Contents") {
                        inContents = false;
                        if (!e.name.isEmpty() && !e.name.contains(u'/')) // «папка-маркер» prefix/ не показываем
                            out << e;
                    } else if (x.name() == u"CommonPrefixes") {
                        inPrefix = false;
                        if (!e.name.isEmpty())
                            out << e;
                    }
                }
            }
        } while (!token.isEmpty());
        return true;
    }

    bool download(const QString &path, const QString &localFile, const Progress &progress, QString *err) override
    {
        QString bucket, key;
        split(path, &bucket, &key);
        QFile f(localFile);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return fail(err, L("Не удалось создать %1").arg(localFile));
        const HttpResponse r = send("GET", bucket, key, {}, nullptr, &f, progress);
        f.close();
        if (!r.ok()) {
            QFile::remove(localFile);
            return fail(err, r.errorText());
        }
        return true;
    }

    bool upload(const QString &localFile, const QString &path, const Progress &progress, QString *err) override
    {
        QString bucket, key;
        split(path, &bucket, &key);
        if (bucket.isEmpty() || key.isEmpty())
            return fail(err, L("Сначала откройте бакет"));
        QFile f(localFile);
        if (!f.open(QIODevice::ReadOnly))
            return fail(err, L("Не удалось прочитать %1").arg(localFile));
        const HttpResponse r = send("PUT", bucket, key, {}, &f, nullptr, progress);
        return r.ok() || fail(err, r.errorText());
    }

    bool mkdir(const QString &path, QString *err) override
    {
        QString bucket, key;
        split(path, &bucket, &key);
        if (key.isEmpty()) {
            // Новый бакет
            QByteArray body;
            if (m_region != u"us-east-1")
                body = "<CreateBucketConfiguration xmlns=\"http://s3.amazonaws.com/doc/2006-03-01/\"><LocationConstraint>"
                       + m_region.toUtf8() + "</LocationConstraint></CreateBucketConfiguration>";
            const HttpResponse r = send("PUT", bucket, QString(), {}, nullptr, nullptr, nullptr, body);
            return r.ok() || fail(err, r.errorText());
        }
        const HttpResponse r = send("PUT", bucket, key + u'/', {}, nullptr, nullptr, nullptr, QByteArray());
        return r.ok() || fail(err, r.errorText());
    }

    bool remove(const QString &path, bool isDir, QString *err) override
    {
        QString bucket, key;
        split(path, &bucket, &key);
        if (key.isEmpty()) {
            const HttpResponse r = send("DELETE", bucket, QString(), {});
            return r.ok() || fail(err, r.errorText());
        }
        const HttpResponse r = send("DELETE", bucket, isDir ? key + u'/' : key, {});
        return r.ok() || r.status == 404 || fail(err, r.errorText());
    }

    bool rename(const QString &from, const QString &to, QString *err) override
    {
        QString b1, k1, b2, k2;
        split(from, &b1, &k1);
        split(to, &b2, &k2);
        if (k1.isEmpty() || k2.isEmpty())
            return fail(err, L("Бакеты переименовать нельзя"));
        // Папка: копируем все объекты с префиксом
        QVector<QString> keys;
        QVector<VEntry> probe;
        QString e2;
        if (list(from, probe, &e2) && (!probe.isEmpty() || isPrefix(b1, k1))) {
            if (!collectKeys(b1, k1 + u'/', keys, err))
                return false;
            for (const QString &k : std::as_const(keys)) {
                if (!copyObject(b1, k, b2, k2 + u'/' + k.mid(k1.size() + 1), err))
                    return false;
            }
            for (const QString &k : std::as_const(keys))
                send("DELETE", b1, k, {});
            return true;
        }
        if (!copyObject(b1, k1, b2, k2, err))
            return false;
        send("DELETE", b1, k1, {});
        return true;
    }

private:
    bool fail(QString *err, const QString &msg)
    {
        if (err)
            *err = msg;
        return false;
    }

    void split(const QString &path, QString *bucket, QString *key) const
    {
        QString p = path.mid(1); // без ведущего '/'
        if (!m_bucket.isEmpty()) {
            *bucket = m_bucket;
            *key = p;
        } else {
            const int s = p.indexOf(u'/');
            *bucket = s < 0 ? p : p.left(s);
            *key = s < 0 ? QString() : p.mid(s + 1);
        }
        while (key->endsWith(u'/'))
            key->chop(1);
    }

    bool isPrefix(const QString &bucket, const QString &key)
    {
        QVector<QString> keys;
        QString e;
        return collectKeys(bucket, key + u'/', keys, &e, 1) && !keys.isEmpty();
    }

    bool collectKeys(const QString &bucket, const QString &prefix, QVector<QString> &keys, QString *err, int limit = 0)
    {
        QString token;
        do {
            std::map<QString, QString> q{{QStringLiteral("list-type"), QStringLiteral("2")}, {QStringLiteral("prefix"), prefix}};
            if (!token.isEmpty())
                q[QStringLiteral("continuation-token")] = token;
            const HttpResponse r = send("GET", bucket, QString(), q);
            if (!r.ok())
                return fail(err, r.errorText());
            token.clear();
            QXmlStreamReader x(r.body);
            while (!x.atEnd()) {
                x.readNext();
                if (x.isStartElement() && x.name() == u"Key")
                    keys << x.readElementText();
                else if (x.isStartElement() && x.name() == u"NextContinuationToken")
                    token = x.readElementText();
            }
            if (limit > 0 && keys.size() >= limit)
                break;
        } while (!token.isEmpty());
        return true;
    }

    bool copyObject(const QString &b1, const QString &k1, const QString &b2, const QString &k2, QString *err)
    {
        const QByteArray src = '/' + uriEncode(b1, false) + '/' + uriEncode(k1, true);
        const HttpResponse r = send("PUT", b2, k2, {}, nullptr, nullptr, nullptr, QByteArray(), {{"x-amz-copy-source", src}});
        return (r.ok() && !r.body.contains("<Error>")) || fail(err, r.errorText());
    }

    HttpResponse send(const QByteArray &method, const QString &bucket, const QString &key, const std::map<QString, QString> &query,
                      QIODevice *upload = nullptr, QIODevice *sink = nullptr, const Progress &progress = nullptr,
                      const QByteArray &body = QByteArray(), const QList<QPair<QByteArray, QByteArray>> &extra = {})
    {
        QUrl url = m_endpoint;
        QString host = m_endpoint.host();
        QString path = m_endpoint.path();
        if (path.endsWith(u'/'))
            path.chop(1);
        if (!bucket.isEmpty()) {
            if (m_pathStyle || bucket.contains(u'.')) {
                path += u'/' + bucket;
            } else {
                host = bucket + u'.' + host;
                url.setHost(host);
            }
        }
        if (!key.isEmpty())
            path += u'/' + key;
        if (path.isEmpty())
            path = QStringLiteral("/");
        const QByteArray canonUri = uriEncode(path, true);
        url.setPath(QString::fromLatin1(canonUri), QUrl::StrictMode);

        QByteArray canonQuery;
        for (const auto &kv : query) {
            if (!canonQuery.isEmpty())
                canonQuery += '&';
            canonQuery += uriEncode(kv.first, false) + '=' + uriEncode(kv.second, false);
        }
        url.setQuery(QString::fromLatin1(canonQuery), QUrl::StrictMode);

        const QDateTime now = QDateTime::currentDateTimeUtc();
        const QByteArray amzDate = now.toString(QStringLiteral("yyyyMMddTHHmmssZ")).toLatin1();
        const QByteArray date = amzDate.left(8);
        const QByteArray payloadHash = upload ? QByteArray("UNSIGNED-PAYLOAD") : sha256Hex(body);
        QByteArray hostHeader = host.toLatin1();
        if (m_endpoint.port() > 0)
            hostHeader += ':' + QByteArray::number(m_endpoint.port());

        std::map<QByteArray, QByteArray> headers{{"host", hostHeader},
                                                 {"x-amz-content-sha256", payloadHash},
                                                 {"x-amz-date", amzDate}};
        for (const auto &h : extra)
            headers[h.first.toLower()] = h.second;
        QByteArray canonHeaders, signedHeaders;
        for (const auto &h : headers) {
            canonHeaders += h.first + ':' + h.second.trimmed() + '\n';
            if (!signedHeaders.isEmpty())
                signedHeaders += ';';
            signedHeaders += h.first;
        }
        const QByteArray canonical = method + '\n' + canonUri + '\n' + canonQuery + '\n' + canonHeaders + '\n' + signedHeaders + '\n' + payloadHash;
        const QByteArray scope = date + '/' + m_region.toLatin1() + "/s3/aws4_request";
        const QByteArray toSign = "AWS4-HMAC-SHA256\n" + amzDate + '\n' + scope + '\n' + sha256Hex(canonical);
        QByteArray k = hmac("AWS4" + m_p.password.toUtf8(), date);
        k = hmac(k, m_region.toLatin1());
        k = hmac(k, "s3");
        k = hmac(k, "aws4_request");
        const QByteArray signature = hmac(k, toSign).toHex();
        const QByteArray auth = "AWS4-HMAC-SHA256 Credential=" + m_p.user.toUtf8() + '/' + scope + ", SignedHeaders=" + signedHeaders
                                + ", Signature=" + signature;

        Http::Headers hdrs;
        for (const auto &h : headers) {
            if (h.first != "host")
                hdrs.append({h.first, h.second});
        }
        hdrs.append(qMakePair(QByteArray("Authorization"), QByteArray(auth)));
        if (method == "PUT" && !upload)
            hdrs.append(qMakePair(QByteArray("Content-Length"), QByteArray(QByteArray::number(body.size()))));
        return m_http.request(method, url, hdrs, body, upload, sink, progress, 120000);
    }

    ConnectionProfile m_p;
    QString m_region;
    QUrl m_endpoint;
    bool m_pathStyle = false;
    QString m_bucket;
    Http m_http;
};

} // namespace

Provider *createS3Provider(const ConnectionProfile &p)
{
    return new S3Provider(p);
}
