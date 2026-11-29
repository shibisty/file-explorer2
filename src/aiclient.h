#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>

#include <QNetworkReply>

class QNetworkAccessManager;

// Подключение к модели. Два вида API:
//  • anthropic — Claude (Messages API, https://api.anthropic.com);
//  • openai    — всё, что говорит на OpenAI Chat Completions: OpenAI, OpenRouter,
//                локальные Ollama и LM Studio и т. п.
struct AiConfig
{
    QString provider = QStringLiteral("anthropic");
    QString baseUrl;     // пусто — адрес по умолчанию для провайдера
    QString apiKey;
    QString model;
    int maxTokens = 8192;

    static AiConfig load();
    void save() const;
    QString effectiveBaseUrl() const;
    QString effectiveModel() const;
    bool needsKey() const;        // облачный сервис без ключа не ответит
    QString displayName() const;  // «Claude · claude-sonnet-5-5»

    static QString defaultBaseUrl(const QString &provider);
    static QString defaultModel(const QString &provider);
};

// Сообщения диалога хранятся в формате Anthropic Messages:
//   {"role":"user"|"assistant","content":[{"type":"text",...},{"type":"image",...},
//    {"type":"tool_use","id","name","input"},{"type":"tool_result","tool_use_id","content","is_error"}]}
// Для OpenAI-совместимых API они переводятся при отправке.

// Один потоковый ответ модели
class AiStream : public QObject
{
    Q_OBJECT
public:
    explicit AiStream(QObject *parent = nullptr);
    ~AiStream() override;

    void start(const AiConfig &cfg, const QString &system, const QJsonArray &messages, const QJsonArray &tools);
    void abort();
    bool isRunning() const { return m_reply; }

    // Список моделей провайдера (GET /models)
    static void fetchModels(const AiConfig &cfg, QObject *context, std::function<void(QStringList, QString)> done);

signals:
    void textDelta(const QString &text);
    void toolStarted(const QString &name);
    // assistant — готовое сообщение ассистента; stopReason: end_turn, tool_use, max_tokens…
    void finished(const QJsonObject &assistant, const QString &stopReason);
    void failed(const QString &error);

private:
    void onData();
    void onFinished();
    void handleEvent(const QByteArray &data);
    void handleAnthropic(const QJsonObject &ev);
    void handleOpenAi(const QJsonObject &ev);
    QJsonObject assemble() const;

    QNetworkAccessManager *m_nam;
    QPointer<QNetworkReply> m_reply;
    AiConfig m_cfg;
    QByteArray m_buf;
    QByteArray m_raw;       // тело при ошибке HTTP
    QString m_stop;
    QString m_error;
    bool m_done = false;

    struct Block
    {
        QString type;       // text | tool_use
        QString text;
        QString id, name;
        QString json;       // input по частям
    };
    QList<Block> m_blocks;              // по индексу блока (Anthropic) или по порядку (OpenAI)
    QHash<int, int> m_toolIndex;        // OpenAI: index вызова → номер блока
};

namespace AiFormat {
// Сообщения в формате OpenAI Chat Completions
QJsonArray toOpenAi(const QString &system, const QJsonArray &messages);
QJsonArray toolsAnthropic(const QJsonArray &tools); // tools: [{name, description, schema}]
QJsonArray toolsOpenAi(const QJsonArray &tools);
}
