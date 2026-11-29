#pragma once

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QString>
#include <QUrl>

#include <functional>
#include <memory>

class QIODevice;
class QNetworkAccessManager;

// Блокирующий HTTP-клиент для потоков сессий (там своя очередь задач, а не цикл событий).
struct HttpResponse
{
    int status = 0;
    QByteArray body;
    QList<QPair<QByteArray, QByteArray>> headers;
    QString error; // сетевая ошибка (status == 0)

    bool ok() const { return status >= 200 && status < 300; }
    QByteArray header(const QByteArray &name) const;
    QString errorText() const; // ошибка для показа пользователю
};

class Http
{
public:
    using Headers = QList<QPair<QByteArray, QByteArray>>;
    using Progress = std::function<bool(qint64 done, qint64 total)>;

    Http();
    ~Http();

    // body — тело запроса; upload — поток для больших тел (тогда body игнорируется);
    // sink — куда писать ответ (иначе в HttpResponse::body).
    HttpResponse request(const QByteArray &method, const QUrl &url, const Headers &headers = {},
                         const QByteArray &body = {}, QIODevice *upload = nullptr, QIODevice *sink = nullptr,
                         const Progress &progress = nullptr, int timeoutMs = 60000);

    static QByteArray formEncode(const QList<QPair<QString, QString>> &fields);

private:
    std::unique_ptr<QNetworkAccessManager> m_nam;
};
