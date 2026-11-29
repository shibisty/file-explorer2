#include "mcpserver.h"

#include "aitools.h"
#include "appsettings.h"
#include "http.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QProcess>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <cstdio>
#include <cstring>
#include <string>

#ifdef Q_OS_WIN
#  include <fcntl.h>
#  include <io.h>
#endif

namespace {

const char *const kModern = "2026-07-28";
const QStringList &legacyVersions()
{
    static const QStringList v = {QStringLiteral("2025-11-25"), QStringLiteral("2025-06-18"), QStringLiteral("2025-03-26"),
                                  QStringLiteral("2024-11-05")};
    return v;
}
QStringList supportedVersions() { return QStringList{QString::fromLatin1(kModern)} + legacyVersions(); }

const char *const kMetaVersion = "io.modelcontextprotocol/protocolVersion";
const char *const kMetaClient = "io.modelcontextprotocol/clientInfo";

QString serverVersion() { return QCoreApplication::applicationVersion().isEmpty() ? QStringLiteral("2.0") : QCoreApplication::applicationVersion(); }

QString instructions()
{
    return QStringLiteral(
        "Explorer 2 is the user's file manager. Use get_state to see which folder is open and what is selected; "
        "relative paths resolve against the active folder. Reading is always allowed; changes (write, copy, move, "
        "rename, delete, launch) may require the user's confirmation in Explorer 2 or may be disabled by its settings.");
}

QByteArray rpcError(const QJsonValue &id, int code, const QString &message, const QJsonValue &data = QJsonValue())
{
    QJsonObject err{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}};
    if (!data.isUndefined() && !data.isNull())
        err.insert(QStringLiteral("data"), data);
    QJsonObject o{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("error"), err}};
    if (!id.isUndefined())
        o.insert(QStringLiteral("id"), id);
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

QByteArray rpcResult(const QJsonValue &id, const QJsonObject &result)
{
    return QJsonDocument(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("result"), result}})
        .toJson(QJsonDocument::Compact);
}

// «=?base64?…?=» в заголовках Mcp-Name / Mcp-Param-*
QString decodeHeaderValue(const QByteArray &v)
{
    if (v.startsWith("=?base64?") && v.endsWith("?="))
        return QString::fromUtf8(QByteArray::fromBase64(v.mid(9, v.size() - 11)));
    return QString::fromLatin1(v);
}

QByteArray encodeHeaderValue(const QString &s)
{
    bool plain = !s.isEmpty() && s.trimmed() == s && !(s.startsWith(QLatin1String("=?base64?")) && s.endsWith(QLatin1String("?=")));
    for (QChar c : s) {
        if (c.unicode() < 0x20 || c.unicode() > 0x7e)
            plain = false;
    }
    return plain ? s.toLatin1() : QByteArray("=?base64?") + s.toUtf8().toBase64() + "?=";
}

QJsonArray toolList(AiTools::Policy policy)
{
    QJsonArray arr;
    for (const AiTools::Tool &t : AiTools::toolsFor(policy)) {
        const bool destructive = t.name == u"delete_items" || t.name == u"move_items" || t.name == u"write_text_file";
        arr.append(QJsonObject{
            {QStringLiteral("name"), t.name},
            {QStringLiteral("description"), t.description},
            {QStringLiteral("inputSchema"), t.schema},
            {QStringLiteral("annotations"),
             QJsonObject{{QStringLiteral("readOnlyHint"), t.kind == AiTools::Kind::Read},
                         {QStringLiteral("destructiveHint"), destructive},
                         {QStringLiteral("openWorldHint"), false}}}});
    }
    return arr;
}

} // namespace

McpServer *McpServer::instance()
{
    static McpServer *s = new McpServer(qApp);
    return s;
}

McpServer::McpServer(QObject *parent)
    : QObject(parent)
{
}

QString McpServer::token()
{
    AppSettings s;
    QString t = s.value(QStringLiteral("mcp/token")).toString();
    if (t.size() < 32) {
        QByteArray raw(32, Qt::Uninitialized);
        QRandomGenerator::system()->generate(reinterpret_cast<quint32 *>(raw.data()), reinterpret_cast<quint32 *>(raw.data() + raw.size()));
        t = QString::fromLatin1(raw.toHex());
        s.setValue(QStringLiteral("mcp/token"), t);
    }
    return t;
}

void McpServer::regenerateToken()
{
    AppSettings().remove(QStringLiteral("mcp/token"));
    token();
}

bool McpServer::enabled() { return AppSettings().value(QStringLiteral("mcp/enabled"), true).toBool(); }
quint16 McpServer::preferredPort() { return quint16(AppSettings().value(QStringLiteral("mcp/port"), 39217).toUInt()); }

bool McpServer::start(QString *error)
{
    if (m_server)
        return true;
    token();
    auto *srv = new QTcpServer(this);
    const quint16 first = preferredPort();
    bool ok = false;
    for (int i = 0; i < 20 && !ok; ++i)
        ok = srv->listen(QHostAddress::LocalHost, quint16(first + i));
    if (!ok) {
        if (error)
            *error = srv->errorString();
        delete srv;
        return false;
    }
    m_server = srv;
    AppSettings().setValue(QStringLiteral("mcp/activePort"), srv->serverPort()); // для моста --mcp
    connect(srv, &QTcpServer::newConnection, this, &McpServer::onConnection);
    emit stateChanged();
    return true;
}

void McpServer::stop()
{
    if (!m_server)
        return;
    m_server->close();
    m_server->deleteLater();
    m_server = nullptr;
    AppSettings().remove(QStringLiteral("mcp/activePort"));
    emit stateChanged();
}

bool McpServer::isRunning() const { return m_server && m_server->isListening(); }
quint16 McpServer::port() const { return m_server ? m_server->serverPort() : 0; }
QString McpServer::endpoint() const { return QStringLiteral("http://127.0.0.1:%1/mcp").arg(port()); }

void McpServer::onConnection()
{
    while (QTcpSocket *s = m_server->nextPendingConnection()) {
        connect(s, &QTcpSocket::readyRead, this, [this, s] { onReadyRead(s); });
        connect(s, &QTcpSocket::disconnected, this, [this, s] {
            m_buffers.remove(s);
            m_pending.remove(s);
            m_closeAfter.remove(s);
            s->deleteLater();
        });
    }
}

void McpServer::onReadyRead(QTcpSocket *s)
{
    QByteArray &buf = m_buffers[s];
    buf += s->readAll();
    if (buf.size() > 16 * 1024 * 1024) {
        s->abort();
        return;
    }
    // Запросы по одному: следующий — после ответа на предыдущий (HTTP/1.1 keep-alive)
    while (m_pending.value(s) == 0) {
        const int headEnd = int(buf.indexOf("\r\n\r\n"));
        if (headEnd < 0)
            return;
        const QList<QByteArray> lines = buf.left(headEnd).split('\n');
        const QList<QByteArray> first = lines.value(0).trimmed().split(' ');
        if (first.size() < 3) {
            reply(s, 400, rpcError(QJsonValue(), -32600, QStringLiteral("Bad HTTP request")));
            s->disconnectFromHost();
            return;
        }
        QHash<QByteArray, QByteArray> headers;
        for (int i = 1; i < lines.size(); ++i) {
            const int c = int(lines[i].indexOf(':'));
            if (c > 0)
                headers.insert(lines[i].left(c).trimmed().toLower(), lines[i].mid(c + 1).trimmed());
        }
        const qsizetype len = headers.value("content-length", "0").toLongLong();
        if (buf.size() < headEnd + 4 + len)
            return;
        const QByteArray body = buf.mid(headEnd + 4, len);
        buf.remove(0, headEnd + 4 + len);
        m_closeAfter[s] = headers.value("connection").toLower() == "close" || first[2] == "HTTP/1.0";
        handleRequest(s, first[0], first[1], headers, body);
    }
}

void McpServer::reply(QTcpSocket *s, int status, const QByteArray &body, const QByteArray &type,
                      const QList<QPair<QByteArray, QByteArray>> &extra)
{
    static const QHash<int, QByteArray> reasons = {{200, "OK"}, {202, "Accepted"}, {400, "Bad Request"}, {401, "Unauthorized"},
                                                   {403, "Forbidden"}, {404, "Not Found"}, {405, "Method Not Allowed"}, {413, "Payload Too Large"}};
    QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reasons.value(status, "Error") + "\r\n";
    if (!body.isEmpty())
        head += "Content-Type: " + type + "\r\n";
    head += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    head += "Cache-Control: no-store\r\n";
    for (const auto &h : extra)
        head += h.first + ": " + h.second + "\r\n";
    const bool close = m_closeAfter.value(s);
    head += close ? "Connection: close\r\n\r\n" : "Connection: keep-alive\r\n\r\n";
    s->write(head + body);
    if (close)
        s->disconnectFromHost();
}

void McpServer::handleRequest(QTcpSocket *s, const QByteArray &method, const QByteArray &path,
                              const QHash<QByteArray, QByteArray> &headers, const QByteArray &body)
{
    const QByteArray portStr = QByteArray::number(port());
    // DNS rebinding: Host — только наш адрес; Origin, если есть, — тоже локальный
    const QByteArray host = headers.value("host");
    if (!host.isEmpty() && host != "127.0.0.1:" + portStr && host != "localhost:" + portStr && host != "[::1]:" + portStr) {
        reply(s, 403, rpcError(QJsonValue(), -32600, QStringLiteral("Forbidden host")));
        return;
    }
    const QByteArray origin = headers.value("origin");
    if (!origin.isEmpty() && origin != "null") {
        const QUrl o(QString::fromLatin1(origin));
        if (!(o.host() == u"127.0.0.1" || o.host() == u"localhost" || o.host() == u"[::1]")) {
            reply(s, 403, rpcError(QJsonValue(), -32600, QStringLiteral("Forbidden origin")));
            return;
        }
    }
    const QByteArray p = path.split('?').value(0);
    if (p != "/mcp" && p != "/mcp/") {
        reply(s, 404, "Not found\n", "text/plain; charset=utf-8");
        return;
    }
    if (method != "POST") {
        reply(s, 405, rpcError(QJsonValue(), -32600, QStringLiteral("Use POST")), "application/json", {{"Allow", "POST"}});
        return;
    }
    if (headers.value("authorization") != "Bearer " + token().toLatin1()) {
        reply(s, 401, rpcError(QJsonValue(), -32001, QStringLiteral("Missing or wrong access key. Copy the connection settings from Explorer 2 → Settings → AI.")),
              "application/json", {{"WWW-Authenticate", "Bearer"}});
        return;
    }

    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        reply(s, 400, rpcError(QJsonValue(), -32700, QStringLiteral("Parse error: expected one JSON-RPC message")));
        return;
    }
    const QJsonObject msg = doc.object();
    const QString rpcMethod = msg.value(QStringLiteral("method")).toString();
    const bool isRequest = msg.contains(QStringLiteral("id"));
    const QJsonValue id = msg.value(QStringLiteral("id"));
    const QJsonObject params = msg.value(QStringLiteral("params")).toObject();
    const QJsonObject meta = params.value(QStringLiteral("_meta")).toObject();
    const QString metaVersion = meta.value(QString::fromLatin1(kMetaVersion)).toString();
    const bool modern = !metaVersion.isEmpty();
    const QString headerVersion = QString::fromLatin1(headers.value("mcp-protocol-version"));

    if (rpcMethod.isEmpty()) {
        // Ответы клиентов серверу не нужны (мы ничего не спрашиваем)
        reply(s, isRequest ? 400 : 202, isRequest ? rpcError(id, -32600, QStringLiteral("Invalid request")) : QByteArray());
        return;
    }
    if (!isRequest) {
        reply(s, 202, QByteArray()); // notifications/initialized, cancelled… — принято
        return;
    }

    QString client = meta.value(QString::fromLatin1(kMetaClient)).toObject().value(QStringLiteral("name")).toString();
    if (client.isEmpty())
        client = params.value(QStringLiteral("clientInfo")).toObject().value(QStringLiteral("name")).toString();
    if (client.isEmpty())
        client = QStringLiteral("MCP");

    if (modern) {
        if (headerVersion != metaVersion) {
            reply(s, 400, rpcError(id, -32020, QStringLiteral("Header mismatch: MCP-Protocol-Version '%1' does not match _meta '%2'").arg(headerVersion, metaVersion)));
            return;
        }
        if (metaVersion != QLatin1String(kModern)) {
            reply(s, 400, rpcError(id, -32022, QStringLiteral("Unsupported protocol version"),
                                   QJsonObject{{QStringLiteral("supported"), QJsonArray::fromStringList(supportedVersions())},
                                               {QStringLiteral("requested"), metaVersion}}));
            return;
        }
        const QString hm = decodeHeaderValue(headers.value("mcp-method"));
        if (hm != rpcMethod) {
            reply(s, 400, rpcError(id, -32020, QStringLiteral("Header mismatch: Mcp-Method '%1' does not match '%2'").arg(hm, rpcMethod)));
            return;
        }
        if (rpcMethod == u"tools/call") {
            const QString hn = decodeHeaderValue(headers.value("mcp-name"));
            if (hn != params.value(QStringLiteral("name")).toString()) {
                reply(s, 400, rpcError(id, -32020, QStringLiteral("Header mismatch: Mcp-Name does not match params.name")));
                return;
            }
        }
    } else if (!headerVersion.isEmpty() && !legacyVersions().contains(headerVersion)) {
        reply(s, 400, rpcError(id, -32022, QStringLiteral("Unsupported protocol version"),
                               QJsonObject{{QStringLiteral("supported"), QJsonArray::fromStringList(supportedVersions())},
                                           {QStringLiteral("requested"), headerVersion}}));
        return;
    }

    const auto complete = [modern](QJsonObject r) {
        if (modern)
            r.insert(QStringLiteral("resultType"), QStringLiteral("complete"));
        return r;
    };
    const AiTools::Policy policy = AiTools::policy(QStringLiteral("mcp/permissions"));
    const QJsonObject caps{{QStringLiteral("tools"), QJsonObject{{QStringLiteral("listChanged"), false}}}};
    const QJsonObject serverInfo{{QStringLiteral("name"), QStringLiteral("explorer2")}, {QStringLiteral("title"), QStringLiteral("Explorer 2")},
                                 {QStringLiteral("version"), serverVersion()}};

    emit requestHandled(client, rpcMethod, params.value(QStringLiteral("name")).toString());

    if (rpcMethod == u"initialize") {
        // Прежняя эпоха протокола: рукопожатие
        const QString wanted = params.value(QStringLiteral("protocolVersion")).toString();
        const QString chosen = legacyVersions().contains(wanted) ? wanted : legacyVersions().first();
        reply(s, 200, rpcResult(id, QJsonObject{{QStringLiteral("protocolVersion"), chosen},
                                                {QStringLiteral("capabilities"), caps},
                                                {QStringLiteral("serverInfo"), serverInfo},
                                                {QStringLiteral("instructions"), instructions()}}));
        return;
    }
    if (rpcMethod == u"server/discover") {
        QJsonObject r{{QStringLiteral("supportedVersions"), QJsonArray::fromStringList(supportedVersions())},
                      {QStringLiteral("capabilities"), caps},
                      {QStringLiteral("_meta"), QJsonObject{{QStringLiteral("io.modelcontextprotocol/serverInfo"), serverInfo}}},
                      {QStringLiteral("instructions"), instructions()}};
        reply(s, 200, rpcResult(id, complete(r)));
        return;
    }
    if (rpcMethod == u"ping") {
        reply(s, 200, rpcResult(id, complete(QJsonObject())));
        return;
    }
    if (rpcMethod == u"tools/list") {
        reply(s, 200, rpcResult(id, complete(QJsonObject{{QStringLiteral("tools"), toolList(policy)}})));
        return;
    }
    if (rpcMethod == u"tools/call") {
        const QString name = params.value(QStringLiteral("name")).toString();
        const QJsonObject args = params.value(QStringLiteral("arguments")).toObject();
        if (!AiTools::find(name)) {
            reply(s, 200, rpcError(id, -32602, QStringLiteral("Unknown tool: %1").arg(name)));
            return;
        }
        ++m_pending[s];
        QPointer<QTcpSocket> sock(s);
        AiTools::call(name, args, policy, client,
                      [client](const QString &title, const QString &details, std::function<void(bool)> done) {
                          AiTools::confirmWithDialog(client, title, details, std::move(done));
                      },
                      [this, sock, id, complete](const AiTools::Result &r) {
                          if (!sock || sock->state() != QAbstractSocket::ConnectedState)
                              return; // клиент ушёл — запрос отменён
                          m_pending[sock] = qMax(0, m_pending.value(sock) - 1);
                          QJsonObject result{{QStringLiteral("content"),
                                              QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), r.text}}}},
                                             {QStringLiteral("isError"), r.error}};
                          reply(sock, 200, rpcResult(id, complete(result)));
                          if (!m_buffers.value(sock).isEmpty())
                              QTimer::singleShot(0, this, [this, sock] {
                                  if (sock)
                                      onReadyRead(sock);
                              });
                      });
        return;
    }
    // Ресурсов и подсказок у нас нет
    reply(s, modern ? 404 : 200, rpcError(id, -32601, QStringLiteral("Method not found: %1").arg(rpcMethod)));
}

// ---------------------------------------------------------------- explorer2 --mcp

int McpServer::runStdioBridge(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("Explorer2"));
    QCoreApplication::setApplicationName(QStringLiteral("Explorer2"));
#ifdef Q_OS_WIN
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    const auto log = [](const QString &text) {
        const QByteArray b = ("explorer2 --mcp: " + text + u'\n').toUtf8();
        std::fwrite(b.constData(), 1, size_t(b.size()), stderr);
        std::fflush(stderr);
    };
    const auto write = [](const QByteArray &line) {
        std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
        std::fwrite("\n", 1, 1, stdout);
        std::fflush(stdout);
    };

    QNetworkProxyFactory::setUseSystemConfiguration(false);
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
    Http http;
    QString legacyVersion; // после initialize — версия для заголовка
    bool launched = false;

    std::string line;
    char chunk[65536];
    while (std::fgets(chunk, sizeof(chunk), stdin)) {
        line += chunk;
        if (line.empty() || line.back() != '\n')
            continue; // длинная строка — дочитываем
        const QByteArray raw = QByteArray::fromStdString(line).trimmed();
        line.clear();
        if (raw.isEmpty())
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(raw);
        if (!doc.isObject()) {
            write(rpcError(QJsonValue(), -32700, QStringLiteral("Parse error")));
            continue;
        }
        const QJsonObject msg = doc.object();
        const bool isRequest = msg.contains(QStringLiteral("id"));
        const QString method = msg.value(QStringLiteral("method")).toString();
        const QJsonObject params = msg.value(QStringLiteral("params")).toObject();
        const QString metaVersion = params.value(QStringLiteral("_meta")).toObject().value(QString::fromLatin1(kMetaVersion)).toString();

        Http::Headers h{{"Content-Type", "application/json"}, {"Accept", "application/json, text/event-stream"}};
        if (!metaVersion.isEmpty()) {
            h.append({"MCP-Protocol-Version", metaVersion.toLatin1()});
            h.append({"Mcp-Method", encodeHeaderValue(method)});
            if (method == u"tools/call")
                h.append({"Mcp-Name", encodeHeaderValue(params.value(QStringLiteral("name")).toString())});
        } else if (!legacyVersion.isEmpty()) {
            h.append({"MCP-Protocol-Version", legacyVersion.toLatin1()});
        }

        HttpResponse r;
        QElapsedTimer waited;
        waited.start();
        for (;;) {
            AppSettings s;
            s.sync();
            const quint16 port = quint16(s.value(QStringLiteral("mcp/activePort")).toUInt());
            const QString tok = s.value(QStringLiteral("mcp/token")).toString();
            if (port && !tok.isEmpty()) {
                Http::Headers hh = h;
                hh.append({"Authorization", "Bearer " + tok.toLatin1()});
                // ответ может ждать подтверждения пользователя — без короткого тайм-аута
                r = http.request("POST", QUrl(QStringLiteral("http://127.0.0.1:%1/mcp").arg(port)), hh, raw, nullptr, nullptr, nullptr, 600000);
                if (r.status != 0)
                    break;
            }
            // Программа не запущена (или MCP выключен) — запускаем и ждём
            if (!launched) {
                launched = true;
                log(QStringLiteral("Explorer 2 is not running, starting it…"));
                // без наших stdin/stdout: иначе клиент ждал бы, пока программа закроет канал
                QProcess proc;
                proc.setProgram(QCoreApplication::applicationFilePath());
                proc.setArguments({QStringLiteral("--minimized")});
                proc.setStandardInputFile(QProcess::nullDevice());
                proc.setStandardOutputFile(QProcess::nullDevice());
                proc.setStandardErrorFile(QProcess::nullDevice());
                proc.startDetached();
            }
            if (waited.elapsed() > 30000)
                break;
            QThread::msleep(500);
        }

        if (r.status == 0) {
            log(QStringLiteral("cannot reach Explorer 2: %1. Is the MCP server enabled in Settings → AI?").arg(r.error));
            if (isRequest)
                write(rpcError(msg.value(QStringLiteral("id")), -32603,
                               QStringLiteral("Explorer 2 is not reachable. Start it and enable the MCP server in Settings → AI.")));
            continue;
        }
        if (r.status == 202 || !isRequest)
            continue;
        QByteArray body = r.body.trimmed();
        if (r.header("content-type").startsWith("text/event-stream")) {
            // На всякий случай: берём последнее событие data:
            QByteArray last;
            for (const QByteArray &l : body.split('\n')) {
                if (l.startsWith("data:"))
                    last = l.mid(5).trimmed();
            }
            body = last;
        }
        const QJsonDocument rd = QJsonDocument::fromJson(body);
        if (!rd.isObject()) {
            write(rpcError(msg.value(QStringLiteral("id")), -32603, QStringLiteral("HTTP %1 from Explorer 2").arg(r.status)));
            continue;
        }
        if (method == u"initialize")
            legacyVersion = rd.object().value(QStringLiteral("result")).toObject().value(QStringLiteral("protocolVersion")).toString();
        write(QJsonDocument(rd.object()).toJson(QJsonDocument::Compact));
    }
    return 0;
}
