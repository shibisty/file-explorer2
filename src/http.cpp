#include "http.h"

#include "i18n.h"

#include <QBuffer>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrlQuery>

QByteArray HttpResponse::header(const QByteArray &name) const
{
    for (const auto &h : headers) {
        if (h.first.compare(name, Qt::CaseInsensitive) == 0)
            return h.second;
    }
    return {};
}

QString HttpResponse::errorText() const
{
    if (status == 0)
        return error.isEmpty() ? L("Нет ответа от сервера") : error;
    QString msg;
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (doc.isObject()) {
        const QJsonObject o = doc.object();
        for (const char *k : {"message", "error_description", "error_summary", "error"}) {
            const QJsonValue v = o.value(QLatin1String(k));
            if (v.isString()) {
                msg = v.toString();
                break;
            }
            if (v.isObject() && v.toObject().value(QStringLiteral("message")).isString()) {
                msg = v.toObject().value(QStringLiteral("message")).toString();
                break;
            }
        }
    }
    if (msg.isEmpty()) {
        // S3 и другие XML-ответы
        const int a = body.indexOf("<Message>");
        const int b = body.indexOf("</Message>");
        if (a >= 0 && b > a)
            msg = QString::fromUtf8(body.mid(a + 9, b - a - 9));
    }
    if (msg.isEmpty())
        msg = QString::fromUtf8(body.left(300)).simplified();
    return QStringLiteral("HTTP %1: %2").arg(status).arg(msg);
}

Http::Http() = default;
Http::~Http() = default;

QByteArray Http::formEncode(const QList<QPair<QString, QString>> &fields)
{
    QByteArray out;
    for (const auto &f : fields) {
        if (!out.isEmpty())
            out += '&';
        out += QUrl::toPercentEncoding(f.first) + '=' + QUrl::toPercentEncoding(f.second);
    }
    return out;
}

HttpResponse Http::request(const QByteArray &method, const QUrl &url, const Headers &headers, const QByteArray &body,
                           QIODevice *upload, QIODevice *sink, const Progress &progress, int timeoutMs)
{
    if (!m_nam)
        m_nam = std::make_unique<QNetworkAccessManager>();

    QNetworkRequest req(url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QByteArray("Explorer2/2.0"));
    for (const auto &h : headers)
        req.setRawHeader(h.first, h.second);

    QBuffer bodyBuf;
    QIODevice *src = upload;
    if (!src && !body.isEmpty()) {
        bodyBuf.setData(body);
        bodyBuf.open(QIODevice::ReadOnly);
        src = &bodyBuf;
    }
    if (src && !req.hasRawHeader("Content-Length"))
        req.setHeader(QNetworkRequest::ContentLengthHeader, src->size());

    QNetworkReply *reply = src ? m_nam->sendCustomRequest(req, method, src) : m_nam->sendCustomRequest(req, method);

    QEventLoop loop;
    QTimer idle;
    idle.setSingleShot(true);
    idle.setInterval(timeoutMs);
    bool timedOut = false;
    bool cancelled = false;
    QObject::connect(&idle, &QTimer::timeout, &loop, [&] {
        timedOut = true;
        reply->abort();
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        idle.start();
        if (sink && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() / 100 == 2)
            sink->write(reply->readAll());
    });
    const auto onProgress = [&](qint64 done, qint64 total) {
        idle.start();
        if (progress && !progress(done, total)) {
            cancelled = true;
            reply->abort();
        }
    };
    QObject::connect(reply, &QNetworkReply::downloadProgress, &loop, [&](qint64 d, qint64 t) {
        if (sink)
            onProgress(d, t);
    });
    QObject::connect(reply, &QNetworkReply::uploadProgress, &loop, [&](qint64 d, qint64 t) {
        if (src && t > 0)
            onProgress(d, t);
    });
    idle.start();
    loop.exec(QEventLoop::ExcludeUserInputEvents);

    HttpResponse r;
    r.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    r.headers = reply->rawHeaderPairs();
    const QByteArray rest = reply->readAll();
    if (sink && r.status / 100 == 2)
        sink->write(rest);
    else
        r.body += rest;
    if (reply->error() != QNetworkReply::NoError && r.status == 0)
        r.error = reply->errorString();
    if (timedOut) {
        r.status = 0;
        r.error = L("Превышено время ожидания ответа");
    }
    if (cancelled) {
        r.status = 0;
        r.error = L("Отменено");
    }
    delete reply;
    return r;
}
