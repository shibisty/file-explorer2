#include "webserver.h"

#include <QDateTime>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QLocale>
#include <QMimeDatabase>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

#include <functional>
#include <memory>

namespace {

const char kReloadScript[] =
    "\n<script>/* Explorer 2.0: живая перезагрузка */(()=>{try{const s=new EventSource('/__livereload');"
    "s.onmessage=e=>{if(e.data==='reload')location.reload()};}catch(e){}})();</script>\n";

QByteArray mimeFor(const QString &path)
{
    static const QHash<QString, QByteArray> fixed = {
        {QStringLiteral("html"), "text/html"}, {QStringLiteral("htm"), "text/html"},
        {QStringLiteral("js"), "text/javascript"}, {QStringLiteral("mjs"), "text/javascript"},
        {QStringLiteral("css"), "text/css"}, {QStringLiteral("json"), "application/json"},
        {QStringLiteral("map"), "application/json"}, {QStringLiteral("wasm"), "application/wasm"},
        {QStringLiteral("svg"), "image/svg+xml"}, {QStringLiteral("txt"), "text/plain"},
        {QStringLiteral("md"), "text/markdown"}, {QStringLiteral("xml"), "application/xml"},
        {QStringLiteral("glb"), "model/gltf-binary"}, {QStringLiteral("gltf"), "model/gltf+json"},
        {QStringLiteral("webmanifest"), "application/manifest+json"}, {QStringLiteral("ico"), "image/x-icon"},
    };
    const QString ext = QFileInfo(path).suffix().toLower();
    QByteArray type = fixed.value(ext);
    if (type.isEmpty())
        type = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchExtension).name().toLatin1();
    if (type.startsWith("text/") || type == "application/json" || type == "application/xml")
        type += "; charset=utf-8";
    return type;
}

QByteArray httpDate(const QDateTime &dt)
{
    return QLocale::c().toString(dt.toUTC(), QStringLiteral("ddd, dd MMM yyyy hh:mm:ss")).toLatin1() + " GMT";
}

constexpr qint64 kChunk = 256 * 1024;

} // namespace

LocalWebServer::LocalWebServer(const QString &root, QObject *parent)
    : QObject(parent)
    , m_root(QDir(root).canonicalPath())
    , m_server(new QTcpServer(this))
    , m_watcher(new QFileSystemWatcher(this))
    , m_reloadTimer(new QTimer(this))
{
    connect(m_server, &QTcpServer::newConnection, this, &LocalWebServer::onConnection);
    m_reloadTimer->setSingleShot(true);
    m_reloadTimer->setInterval(250);
    connect(m_reloadTimer, &QTimer::timeout, this, &LocalWebServer::notifyReload);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] {
        watchTree(); // новые подпапки
        m_reloadTimer->start();
    });
    connect(m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString &f) {
        if (!m_watcher->files().contains(f) && QFileInfo::exists(f))
            m_watcher->addPath(f); // редакторы пересоздают файл при сохранении
        m_reloadTimer->start();
    });
}

LocalWebServer::~LocalWebServer()
{
    m_server->close();
}

bool LocalWebServer::start(quint16 preferredPort, QString *error)
{
    // Только этот компьютер: 127.0.0.1. Сначала привычные порты, затем любой свободный.
    QList<quint16> ports;
    for (quint16 p = preferredPort; p < preferredPort + 20; ++p)
        ports << p;
    ports << 0;
    for (quint16 p : ports) {
        if (m_server->listen(QHostAddress::LocalHost, p)) {
            watchTree();
            return true;
        }
    }
    if (error)
        *error = m_server->errorString();
    return false;
}

quint16 LocalWebServer::port() const
{
    return m_server->serverPort();
}

QString LocalWebServer::url() const
{
    return QStringLiteral("http://127.0.0.1:%1/").arg(port());
}

QString LocalWebServer::urlFor(const QString &localPath) const
{
    const QString abs = QFileInfo(localPath).canonicalFilePath();
    QString rel = QDir(m_root).relativeFilePath(abs);
    if (rel == QLatin1String("."))
        rel.clear();
    QStringList parts = rel.split(u'/', Qt::SkipEmptyParts);
    for (QString &p : parts)
        p = QString::fromLatin1(QUrl::toPercentEncoding(p));
    QString u = url() + parts.join(u'/');
    if (QFileInfo(abs).isDir() && !rel.isEmpty())
        u += u'/';
    return u;
}

void LocalWebServer::watchTree()
{
    // Папка и подпапки (не больше 300) — для живой перезагрузки
    QStringList dirs{m_root};
    QDirIterator it(m_root, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext() && dirs.size() < 300) {
        const QString d = it.next();
        const QString name = QFileInfo(d).fileName();
        if (name == QLatin1String("node_modules") || name == QLatin1String(".git"))
            continue;
        if (d.contains(QLatin1String("/node_modules/")) || d.contains(QLatin1String("/.git/")))
            continue;
        dirs << d;
    }
    const QStringList have = m_watcher->directories();
    for (const QString &d : std::as_const(dirs)) {
        if (!have.contains(d))
            m_watcher->addPath(d);
    }
    // и сами файлы: правка файла не меняет папку (до 2000 файлов)
    QStringList files;
    const QSet<QString> haveFiles(m_watcher->files().cbegin(), m_watcher->files().cend());
    int count = int(haveFiles.size());
    for (const QString &d : std::as_const(dirs)) {
        const QFileInfoList list = QDir(d).entryInfoList(QDir::Files | QDir::Hidden);
        for (const QFileInfo &fi : list) {
            if (count >= 2000)
                break;
            const QString f = fi.absoluteFilePath();
            if (!haveFiles.contains(f)) {
                files << f;
                ++count;
            }
        }
    }
    if (!files.isEmpty())
        m_watcher->addPaths(files);
}

void LocalWebServer::notifyReload()
{
    for (QTcpSocket *s : std::as_const(m_reloadClients)) {
        if (s->state() == QAbstractSocket::ConnectedState)
            s->write("data: reload\n\n");
    }
}

void LocalWebServer::onConnection()
{
    while (QTcpSocket *s = m_server->nextPendingConnection()) {
        m_buffers.insert(s, QByteArray());
        connect(s, &QTcpSocket::readyRead, this, [this, s] { onReadyRead(s); });
        connect(s, &QTcpSocket::disconnected, this, [this, s] {
            m_buffers.remove(s);
            m_reloadClients.remove(s);
            s->deleteLater();
        });
    }
}

void LocalWebServer::onReadyRead(QTcpSocket *s)
{
    QByteArray &buf = m_buffers[s];
    buf += s->readAll();
    if (buf.size() > 64 * 1024) {
        sendSimple(s, 431, "Request Header Fields Too Large", "too large");
        s->disconnectFromHost();
        return;
    }
    // Запросы по одному (keep-alive): тело не нужно — только GET/HEAD
    for (;;) {
        const int end = buf.indexOf("\r\n\r\n");
        if (end < 0)
            return;
        const QByteArray head = buf.left(end);
        buf.remove(0, end + 4);
        const QList<QByteArray> lines = head.split('\n');
        const QList<QByteArray> req = lines.value(0).trimmed().split(' ');
        QHash<QByteArray, QByteArray> headers;
        for (int i = 1; i < lines.size(); ++i) {
            const int c = lines[i].indexOf(':');
            if (c > 0)
                headers.insert(lines[i].left(c).trimmed().toLower(), lines[i].mid(c + 1).trimmed());
        }
        if (req.size() < 2) {
            sendSimple(s, 400, "Bad Request", "bad request");
            s->disconnectFromHost();
            return;
        }
        handle(s, req[0], req[1], headers);
        if (m_reloadClients.contains(s))
            return;
    }
}

void LocalWebServer::handle(QTcpSocket *s, const QByteArray &method, const QByteArray &target,
                            const QHash<QByteArray, QByteArray> &headers)
{
    const bool head = method == "HEAD";
    if (method != "GET" && !head) {
        sendSimple(s, 405, "Method Not Allowed", "only GET and HEAD");
        return;
    }
    QByteArray pathPart = target;
    const int q = pathPart.indexOf('?');
    if (q >= 0)
        pathPart.truncate(q);
    const int h = pathPart.indexOf('#');
    if (h >= 0)
        pathPart.truncate(h);
    const QString urlPath = QUrl::fromPercentEncoding(pathPart);

    if (urlPath == QLatin1String("/__livereload")) {
        s->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\nConnection: keep-alive\r\n\r\n: ok\n\n");
        m_reloadClients.insert(s);
        return;
    }

    // Путь внутри папки: «..» и ссылки наружу не пускаем
    const QString rel = QDir::cleanPath(QStringLiteral("/") + urlPath).mid(1);
    const QString local = QDir(m_root).filePath(rel);
    const QFileInfo fi(local);
    const QString canon = fi.canonicalFilePath();
    if (!fi.exists() || canon.isEmpty() || !(canon == m_root || canon.startsWith(m_root + u'/'))) {
        sendSimple(s, 404, "Not Found", QByteArray("404 — ") + rel.toUtf8());
        return;
    }
    if (fi.isDir()) {
        if (!urlPath.endsWith(u'/')) {
            const QByteArray loc = pathPart + '/';
            s->write("HTTP/1.1 301 Moved Permanently\r\nLocation: " + loc + "\r\nContent-Length: 0\r\n\r\n");
            return;
        }
        for (const char *idx : {"index.html", "index.htm"}) {
            const QString f = QDir(canon).filePath(QString::fromLatin1(idx));
            if (QFileInfo(f).isFile()) {
                sendFile(s, f, head, headers.value("range"));
                return;
            }
        }
        sendListing(s, canon, urlPath, head);
        return;
    }
    sendFile(s, canon, head, headers.value("range"));
}

void LocalWebServer::sendSimple(QTcpSocket *s, int code, const QByteArray &reason, const QByteArray &body, const QByteArray &type)
{
    QByteArray r = "HTTP/1.1 " + QByteArray::number(code) + ' ' + reason + "\r\nContent-Type: " + type
                   + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nCache-Control: no-store\r\n\r\n";
    s->write(r + body);
}

void LocalWebServer::sendFile(QTcpSocket *s, const QString &path, bool head, const QByteArray &range)
{
    auto *f = new QFile(path, s);
    if (!f->open(QIODevice::ReadOnly)) {
        delete f;
        sendSimple(s, 403, "Forbidden", "cannot read file");
        return;
    }
    const QByteArray type = mimeFor(path);
    const qint64 size = f->size();
    const bool html = type.startsWith("text/html");

    // HTML — целиком, со скриптом живой перезагрузки перед </body>
    if (html && size < 16 * 1024 * 1024) {
        QByteArray body = f->readAll();
        delete f;
        const int at = body.lastIndexOf("</body>");
        if (at >= 0)
            body.insert(at, kReloadScript);
        else
            body += kReloadScript;
        QByteArray r = "HTTP/1.1 200 OK\r\nContent-Type: " + type + "\r\nContent-Length: " + QByteArray::number(body.size())
                       + "\r\nCache-Control: no-store\r\n\r\n";
        s->write(head ? r : r + body);
        return;
    }

    qint64 from = 0, to = size - 1;
    bool partial = false;
    if (range.startsWith("bytes=") && size > 0) {
        const QByteArray spec = range.mid(6).split(',').first().trimmed();
        const int dash = spec.indexOf('-');
        bool ok1 = true, ok2 = true;
        if (dash == 0) { // последние N байт
            const qint64 n = spec.mid(1).toLongLong(&ok2);
            from = qMax<qint64>(0, size - n);
        } else if (dash > 0) {
            from = spec.left(dash).toLongLong(&ok1);
            if (dash + 1 < spec.size())
                to = qMin(size - 1, spec.mid(dash + 1).toLongLong(&ok2));
        }
        if (!ok1 || !ok2 || from > to || from >= size) {
            delete f;
            s->write("HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */" + QByteArray::number(size) + "\r\nContent-Length: 0\r\n\r\n");
            return;
        }
        partial = true;
    }
    const qint64 len = size == 0 ? 0 : to - from + 1;
    QByteArray r = QByteArray("HTTP/1.1 ") + (partial ? "206 Partial Content" : "200 OK") + "\r\nContent-Type: " + type
                   + "\r\nContent-Length: " + QByteArray::number(len) + "\r\nAccept-Ranges: bytes\r\nCache-Control: no-store"
                   + "\r\nLast-Modified: " + httpDate(QFileInfo(path).lastModified());
    if (partial)
        r += "\r\nContent-Range: bytes " + QByteArray::number(from) + '-' + QByteArray::number(to) + '/' + QByteArray::number(size);
    s->write(r + "\r\n\r\n");
    if (head || len == 0) {
        delete f;
        return;
    }
    // Большие файлы — частями, по мере отправки
    f->seek(from);
    auto remaining = std::make_shared<qint64>(len);
    auto pump = std::make_shared<std::function<void()>>();
    QPointer<QFile> file(f);
    *pump = [s, file, remaining] {
        if (!file)
            return;
        while (*remaining > 0 && s->bytesToWrite() < 4 * kChunk) {
            const QByteArray chunk = file->read(qMin(kChunk, *remaining));
            if (chunk.isEmpty()) {
                *remaining = 0;
                break;
            }
            *remaining -= chunk.size();
            s->write(chunk);
        }
        if (*remaining <= 0) {
            QObject::disconnect(s, &QTcpSocket::bytesWritten, file, nullptr);
            file->deleteLater();
        }
    };
    connect(s, &QTcpSocket::bytesWritten, f, [pump] { (*pump)(); });
    (*pump)();
}

void LocalWebServer::sendListing(QTcpSocket *s, const QString &dir, const QString &urlPath, bool head)
{
    QString rows;
    if (urlPath != QLatin1String("/"))
        rows += QStringLiteral("<tr><td><a href=\"../\">..</a></td><td></td><td></td></tr>");
    const QFileInfoList list = QDir(dir).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden,
                                                       QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
    const QLocale loc;
    for (const QFileInfo &fi : list) {
        const QString name = fi.fileName() + (fi.isDir() ? QStringLiteral("/") : QString());
        rows += QStringLiteral("<tr><td><a href=\"%1\">%2</a></td><td class=n>%3</td><td>%4</td></tr>")
                    .arg(QString::fromLatin1(QUrl::toPercentEncoding(fi.fileName())) + (fi.isDir() ? QStringLiteral("/") : QString()),
                         name.toHtmlEscaped(), fi.isDir() ? QString() : loc.formattedDataSize(fi.size()),
                         loc.toString(fi.lastModified(), QLocale::ShortFormat));
    }
    const QString html = QStringLiteral(
                             "<!doctype html><meta charset=utf-8><meta name=color-scheme content=\"light dark\"><title>%1</title>"
                             "<style>body{font:14px system-ui,'Segoe UI',sans-serif;margin:24px}td{padding:3px 14px 3px 0}"
                             ".n{text-align:right;opacity:.7}a{text-decoration:none}</style><h3>%1</h3><table>%2</table>")
                             .arg(urlPath.toHtmlEscaped(), rows);
    QByteArray body = html.toUtf8() + kReloadScript;
    QByteArray r = "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " + QByteArray::number(body.size())
                   + "\r\nCache-Control: no-store\r\n\r\n";
    s->write(head ? r : r + body);
}

// ---------------------------------------------------------------- все серверы

WebServers *WebServers::instance()
{
    static WebServers *w = new WebServers;
    return w;
}

LocalWebServer *WebServers::serverFor(const QString &folder) const
{
    const QString canon = QDir(folder).canonicalPath();
    for (const auto &s : m_servers) {
        if (s && s->root() == canon)
            return s;
    }
    return nullptr;
}

LocalWebServer *WebServers::serverContaining(const QString &path) const
{
    const QString canon = QFileInfo(path).canonicalFilePath();
    LocalWebServer *best = nullptr;
    for (const auto &s : m_servers) {
        if (s && (canon == s->root() || canon.startsWith(s->root() + u'/')) && (!best || s->root().size() > best->root().size()))
            best = s;
    }
    return best;
}

LocalWebServer *WebServers::start(const QString &folder, QString *error)
{
    if (LocalWebServer *s = serverFor(folder))
        return s;
    auto *s = new LocalWebServer(folder, this);
    if (!s->start(8080, error)) {
        delete s;
        return nullptr;
    }
    m_servers << s;
    emit changed();
    return s;
}

void WebServers::stop(LocalWebServer *s)
{
    m_servers.removeAll(QPointer<LocalWebServer>(s));
    if (s)
        s->deleteLater();
    emit changed();
}

void WebServers::stopAll()
{
    for (const auto &s : std::as_const(m_servers)) {
        if (s)
            s->deleteLater();
    }
    m_servers.clear();
    emit changed();
}

QList<LocalWebServer *> WebServers::servers() const
{
    QList<LocalWebServer *> out;
    for (const auto &s : m_servers) {
        if (s)
            out << s.data();
    }
    return out;
}
