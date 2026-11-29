#include "oauth.h"

#include "http.h"
#include "i18n.h"
#include "vfsmanager.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrlQuery>
#include <QVBoxLayout>

namespace {

struct Endpoints
{
    QString auth;
    QString token;
    QString scope;
    bool pkce = true;
    QList<QPair<QString, QString>> extra;
};

Endpoints endpoints(const QString &type)
{
    Endpoints e;
    if (type == u"dropbox") {
        e.auth = QStringLiteral("https://www.dropbox.com/oauth2/authorize");
        e.token = QStringLiteral("https://api.dropboxapi.com/oauth2/token");
        e.extra = {{QStringLiteral("token_access_type"), QStringLiteral("offline")}};
    } else if (type == u"gdrive") {
        e.auth = QStringLiteral("https://accounts.google.com/o/oauth2/v2/auth");
        e.token = QStringLiteral("https://oauth2.googleapis.com/token");
        e.scope = QStringLiteral("https://www.googleapis.com/auth/drive");
        e.extra = {{QStringLiteral("access_type"), QStringLiteral("offline")}, {QStringLiteral("prompt"), QStringLiteral("consent")}};
    } else if (type == u"onedrive") {
        e.auth = QStringLiteral("https://login.microsoftonline.com/common/oauth2/v2.0/authorize");
        e.token = QStringLiteral("https://login.microsoftonline.com/common/oauth2/v2.0/token");
        e.scope = QStringLiteral("Files.ReadWrite offline_access");
        e.extra = {{QStringLiteral("prompt"), QStringLiteral("select_account")}};
    } else if (type == u"box") {
        e.auth = QStringLiteral("https://account.box.com/api/oauth2/authorize");
        e.token = QStringLiteral("https://api.box.com/oauth2/token");
        e.pkce = false;
    }
    return e;
}

QByteArray randomToken(int bytes)
{
    QByteArray b(bytes, Qt::Uninitialized);
    for (int i = 0; i < bytes; ++i)
        b[i] = char(QRandomGenerator::system()->bounded(256));
    return b.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

bool applyTokenResponse(const HttpResponse &r, ConnectionProfile &p, QString *err)
{
    const QJsonObject o = QJsonDocument::fromJson(r.body).object();
    if (!r.ok() || !o.contains(QStringLiteral("access_token"))) {
        if (err)
            *err = L("Не удалось получить токен: %1").arg(r.errorText());
        return false;
    }
    p.accessToken = o.value(QStringLiteral("access_token")).toString();
    if (o.contains(QStringLiteral("refresh_token")))
        p.refreshToken = o.value(QStringLiteral("refresh_token")).toString();
    const int expires = o.value(QStringLiteral("expires_in")).toInt(3600);
    p.tokenExpiry = QDateTime::currentMSecsSinceEpoch() + qint64(qMax(60, expires - 60)) * 1000;
    return true;
}

} // namespace

namespace OAuth {

QString redirectUri(const QString &type)
{
    return type == u"onedrive" ? QStringLiteral("http://localhost:%1/").arg(kPort) : QStringLiteral("http://127.0.0.1:%1/").arg(kPort);
}

bool authorize(ConnectionProfile &p, QWidget *parent, QString *err)
{
    const Endpoints ep = endpoints(p.type);
    if (p.clientId.isEmpty()) {
        if (err)
            *err = L("В настройках подключения не указан Client ID (App key).");
        return false;
    }

    QTcpServer v4, v6;
    const bool l4 = v4.listen(QHostAddress::LocalHost, kPort);
    const bool l6 = v6.listen(QHostAddress::LocalHostIPv6, kPort);
    if (!l4 && !l6) {
        if (err)
            *err = L("Порт %1 занят — не удалось принять ответ от браузера.").arg(kPort);
        return false;
    }

    const QByteArray verifier = randomToken(48);
    const QByteArray challenge = QCryptographicHash::hash(verifier, QCryptographicHash::Sha256)
                                     .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    const QByteArray state = randomToken(16);
    const QString redirect = redirectUri(p.type);

    QUrl url(ep.auth);
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("client_id"), p.clientId);
    q.addQueryItem(QStringLiteral("response_type"), QStringLiteral("code"));
    q.addQueryItem(QStringLiteral("redirect_uri"), redirect);
    q.addQueryItem(QStringLiteral("state"), QString::fromLatin1(state));
    if (!ep.scope.isEmpty())
        q.addQueryItem(QStringLiteral("scope"), ep.scope);
    if (ep.pkce) {
        q.addQueryItem(QStringLiteral("code_challenge"), QString::fromLatin1(challenge));
        q.addQueryItem(QStringLiteral("code_challenge_method"), QStringLiteral("S256"));
    }
    for (const auto &kv : ep.extra)
        q.addQueryItem(kv.first, kv.second);
    url.setQuery(q);

    QDialog dlg(parent);
    dlg.setWindowTitle(p.displayName());
    auto *lay = new QVBoxLayout(&dlg);
    auto *text = new QLabel(L("Войдите в учётную запись в открывшемся окне браузера и разрешите доступ.<br>"
                              "Если браузер не открылся, <a href='%1'>откройте ссылку вручную</a>.").arg(url.toString().toHtmlEscaped()), &dlg);
    text->setOpenExternalLinks(true);
    text->setWordWrap(true);
    lay->addWidget(text);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Cancel, &dlg);
    bb->button(QDialogButtonBox::Cancel)->setText(L("Отмена"));
    QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(bb);

    QString code;
    QString failure;
    const auto onConnection = [&](QTcpServer *srv) {
        QTcpSocket *sock = srv->nextPendingConnection();
        if (!sock)
            return;
        QObject::connect(sock, &QTcpSocket::readyRead, &dlg, [&, sock] {
            const QByteArray req = sock->readAll();
            const QByteArray line = req.left(req.indexOf('\r'));
            const QList<QByteArray> parts = line.split(' ');
            if (parts.size() < 2)
                return;
            const QUrl u(QString::fromLatin1(parts[1]));
            const QUrlQuery uq(u);
            QString page;
            if (uq.queryItemValue(QStringLiteral("state")).toLatin1() != state) {
                page = L("Неверный ответ (state). Попробуйте ещё раз.");
            } else if (uq.hasQueryItem(QStringLiteral("code"))) {
                code = uq.queryItemValue(QStringLiteral("code"), QUrl::FullyDecoded);
                page = L("Вход выполнен. Можно закрыть эту вкладку и вернуться в Проводник.");
            } else {
                failure = uq.queryItemValue(QStringLiteral("error_description"), QUrl::FullyDecoded);
                if (failure.isEmpty())
                    failure = uq.queryItemValue(QStringLiteral("error"));
                page = L("Вход не выполнен: %1").arg(failure.toHtmlEscaped());
            }
            const QByteArray html = "<!doctype html><meta charset=utf-8><title>Explorer</title>"
                                    "<body style='font-family:Segoe UI,sans-serif;padding:40px'><h2>"
                                    + page.toUtf8() + "</h2></body>";
            sock->write("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\nContent-Length: "
                        + QByteArray::number(html.size()) + "\r\n\r\n" + html);
            sock->flush();
            sock->disconnectFromHost();
            if (!code.isEmpty() || !failure.isEmpty())
                dlg.accept();
        });
    };
    QObject::connect(&v4, &QTcpServer::newConnection, &dlg, [&] { onConnection(&v4); });
    QObject::connect(&v6, &QTcpServer::newConnection, &dlg, [&] { onConnection(&v6); });

    QDesktopServices::openUrl(url);
    dlg.exec();
    if (code.isEmpty()) {
        if (err)
            *err = failure.isEmpty() ? L("Вход отменён") : L("Вход не выполнен: %1").arg(failure);
        return false;
    }

    QList<QPair<QString, QString>> form = {
        {QStringLiteral("grant_type"), QStringLiteral("authorization_code")},
        {QStringLiteral("code"), code},
        {QStringLiteral("client_id"), p.clientId},
        {QStringLiteral("redirect_uri"), redirect},
    };
    if (ep.pkce)
        form.append({QStringLiteral("code_verifier"), QString::fromLatin1(verifier)});
    if (!p.clientSecret.isEmpty())
        form.append({QStringLiteral("client_secret"), p.clientSecret});
    Http http;
    const HttpResponse r = http.request("POST", QUrl(ep.token),
                                        {{"Content-Type", "application/x-www-form-urlencoded"}}, Http::formEncode(form));
    return applyTokenResponse(r, p, err);
}

QString accessToken(Http &http, ConnectionProfile &p, QString *err, bool forceRefresh)
{
    if (!forceRefresh && !p.accessToken.isEmpty() && QDateTime::currentMSecsSinceEpoch() < p.tokenExpiry)
        return p.accessToken;
    if (p.refreshToken.isEmpty()) {
        if (!p.accessToken.isEmpty() && !forceRefresh)
            return p.accessToken; // токен без срока (например, старые ключи Dropbox)
        if (err)
            *err = L("Требуется повторный вход: откройте свойства подключения и сохраните его заново.");
        return {};
    }
    const Endpoints ep = endpoints(p.type);
    QList<QPair<QString, QString>> form = {
        {QStringLiteral("grant_type"), QStringLiteral("refresh_token")},
        {QStringLiteral("refresh_token"), p.refreshToken},
        {QStringLiteral("client_id"), p.clientId},
    };
    if (!p.clientSecret.isEmpty())
        form.append({QStringLiteral("client_secret"), p.clientSecret});
    if (p.type == u"onedrive")
        form.append({QStringLiteral("scope"), ep.scope});
    const HttpResponse r = http.request("POST", QUrl(ep.token), {{"Content-Type", "application/x-www-form-urlencoded"}},
                                        Http::formEncode(form));
    if (!applyTokenResponse(r, p, err)) {
        // refresh token отозван — при следующем открытии понадобится новый вход
        if (r.status == 400 || r.status == 401) {
            p.refreshToken.clear();
            p.accessToken.clear();
            VfsManager::instance()->saveProfile(p);
        }
        return {};
    }
    VfsManager::instance()->saveProfile(p);
    return p.accessToken;
}

} // namespace OAuth
