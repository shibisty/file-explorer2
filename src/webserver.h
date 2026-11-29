#pragma once

#include <QDir>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>

class QFileSystemWatcher;
class QTcpServer;
class QTcpSocket;
class QTimer;

// Локальный веб-сервер для папки: отдаёт файлы как есть (index.html, список файлов,
// Range для видео, правильные MIME для .js/.wasm/.mjs), только на 127.0.0.1.
// Живая перезагрузка: в HTML-страницы добавляется скрипт, который обновляет
// страницу, когда файлы в папке меняются.
class LocalWebServer : public QObject
{
    Q_OBJECT
public:
    explicit LocalWebServer(const QString &root, QObject *parent = nullptr);
    ~LocalWebServer() override;

    bool start(quint16 preferredPort, QString *error);
    QString root() const { return m_root; }
    quint16 port() const;
    QString url() const;                         // http://127.0.0.1:порт/
    QString urlFor(const QString &localPath) const; // адрес файла внутри папки

private:
    void onConnection();
    void onReadyRead(QTcpSocket *s);
    void handle(QTcpSocket *s, const QByteArray &method, const QByteArray &target, const QHash<QByteArray, QByteArray> &headers);
    void sendSimple(QTcpSocket *s, int code, const QByteArray &reason, const QByteArray &body, const QByteArray &type = "text/plain; charset=utf-8");
    void sendFile(QTcpSocket *s, const QString &path, bool head, const QByteArray &range);
    void sendListing(QTcpSocket *s, const QString &dir, const QString &urlPath, bool head);
    void watchTree();
    void notifyReload();

    QString m_root;
    QTcpServer *m_server;
    QHash<QTcpSocket *, QByteArray> m_buffers;
    QSet<QTcpSocket *> m_reloadClients; // EventSource /__livereload
    QFileSystemWatcher *m_watcher;
    QTimer *m_reloadTimer;
};

// Все запущенные серверы программы
class WebServers : public QObject
{
    Q_OBJECT
public:
    static WebServers *instance();
    LocalWebServer *start(const QString &folder, QString *error); // уже запущенный — вернёт его
    LocalWebServer *serverFor(const QString &folder) const;
    LocalWebServer *serverContaining(const QString &path) const;
    void stop(LocalWebServer *s);
    void stopAll();
    QList<LocalWebServer *> servers() const;

signals:
    void changed();

private:
    QList<QPointer<LocalWebServer>> m_servers;
};
