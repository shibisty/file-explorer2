#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>

class QTcpServer;
class QTcpSocket;
class QJsonObject;

// MCP-сервер Проводника 2 (Model Context Protocol): внешние ИИ-клиенты — Claude Desktop,
// Claude Code, Cursor и другие — получают те же инструменты, что и встроенный чат
// (папки, файлы, поиск, «кто использует файл», открыть в окне, копировать/удалить…).
//
//  • Streamable HTTP на http://127.0.0.1:<порт>/mcp, только с этого компьютера,
//    по ключу (Authorization: Bearer …), с проверкой Origin/Host против DNS rebinding;
//  • обе «эпохи» протокола: новая 2026-07-28 (без рукопожатия, server/discover)
//    и прежние 2025-03-26 … 2025-11-25 (initialize);
//  • stdio для клиентов, которые запускают сервер сами: `explorer2 --mcp` — мост к
//    запущенной программе (если она закрыта — запускает её).
class McpServer : public QObject
{
    Q_OBJECT
public:
    static McpServer *instance();

    bool start(QString *error = nullptr);
    void stop();
    bool isRunning() const;
    quint16 port() const;
    QString endpoint() const;          // http://127.0.0.1:порт/mcp
    static QString token();            // ключ доступа (создаётся при первом обращении)
    static void regenerateToken();
    static bool enabled();             // включён в настройках (по умолчанию — да)
    static quint16 preferredPort();

    // Режим `explorer2 --mcp`: JSON-RPC построчно из stdin → HTTP к запущенной программе → stdout
    static int runStdioBridge(int argc, char **argv);

signals:
    void stateChanged();
    void requestHandled(const QString &client, const QString &method, const QString &tool);

private:
    explicit McpServer(QObject *parent = nullptr);
    void onConnection();
    void onReadyRead(QTcpSocket *s);
    void handleRequest(QTcpSocket *s, const QByteArray &method, const QByteArray &path,
                       const QHash<QByteArray, QByteArray> &headers, const QByteArray &body);
    void reply(QTcpSocket *s, int status, const QByteArray &body, const QByteArray &type = "application/json",
               const QList<QPair<QByteArray, QByteArray>> &extra = {});

    QTcpServer *m_server = nullptr;
    QHash<QTcpSocket *, QByteArray> m_buffers;
    QHash<QTcpSocket *, int> m_pending;   // ответов в работе (tools/call ждёт подтверждения)
    QHash<QTcpSocket *, bool> m_closeAfter;
};
