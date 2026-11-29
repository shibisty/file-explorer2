#include "aiclient.h"

#include "appsettings.h"
#include "connections.h"

#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

// ---------------------------------------------------------------- AiConfig

QString AiConfig::defaultBaseUrl(const QString &provider)
{
    return provider == u"openai" ? QStringLiteral("http://localhost:11434/v1") : QStringLiteral("https://api.anthropic.com");
}

QString AiConfig::defaultModel(const QString &provider)
{
    return provider == u"openai" ? QString() : QStringLiteral("claude-sonnet-5-5");
}

AiConfig AiConfig::load()
{
    AppSettings s;
    AiConfig c;
    c.provider = s.value(QStringLiteral("ai/provider"), QStringLiteral("anthropic")).toString();
    if (c.provider != u"openai")
        c.provider = QStringLiteral("anthropic");
    c.baseUrl = s.value(QStringLiteral("ai/%1/baseUrl").arg(c.provider)).toString();
    c.model = s.value(QStringLiteral("ai/%1/model").arg(c.provider)).toString();
    c.apiKey = unprotectSecret(s.value(QStringLiteral("ai/%1/key").arg(c.provider)).toByteArray());
    c.maxTokens = qBound(256, s.value(QStringLiteral("ai/maxTokens"), 8192).toInt(), 128000);
    return c;
}

void AiConfig::save() const
{
    AppSettings s;
    s.setValue(QStringLiteral("ai/provider"), provider);
    s.setValue(QStringLiteral("ai/%1/baseUrl").arg(provider), baseUrl);
    s.setValue(QStringLiteral("ai/%1/model").arg(provider), model);
    s.setValue(QStringLiteral("ai/%1/key").arg(provider), protectSecret(apiKey));
    s.setValue(QStringLiteral("ai/maxTokens"), maxTokens);
}

QString AiConfig::effectiveBaseUrl() const
{
    QString u = baseUrl.trimmed().isEmpty() ? defaultBaseUrl(provider) : baseUrl.trimmed();
    while (u.endsWith(u'/'))
        u.chop(1);
    return u;
}

QString AiConfig::effectiveModel() const { return model.trimmed().isEmpty() ? defaultModel(provider) : model.trimmed(); }

bool AiConfig::needsKey() const
{
    if (provider == u"anthropic")
        return true;
    const QString host = QUrl(effectiveBaseUrl()).host();
    return host != u"localhost" && host != u"127.0.0.1" && host != u"::1";
}

QString AiConfig::displayName() const
{
    QString who;
    if (provider == u"anthropic")
        who = QStringLiteral("Claude");
    else {
        const QString host = QUrl(effectiveBaseUrl()).host();
        who = host.contains(QLatin1String("openai.com")) ? QStringLiteral("OpenAI")
              : host.contains(QLatin1String("openrouter")) ? QStringLiteral("OpenRouter")
              : QUrl(effectiveBaseUrl()).port() == 11434   ? QStringLiteral("Ollama")
              : QUrl(effectiveBaseUrl()).port() == 1234    ? QStringLiteral("LM Studio")
                                                           : host;
    }
    const QString m = effectiveModel();
    return m.isEmpty() ? who : who + QStringLiteral(" · ") + m;
}

// ---------------------------------------------------------------- форматы

namespace AiFormat {

QJsonArray toolsAnthropic(const QJsonArray &tools)
{
    QJsonArray out;
    for (const QJsonValue &v : tools) {
        const QJsonObject t = v.toObject();
        out.append(QJsonObject{{QStringLiteral("name"), t.value(QStringLiteral("name"))},
                               {QStringLiteral("description"), t.value(QStringLiteral("description"))},
                               {QStringLiteral("input_schema"), t.value(QStringLiteral("schema"))}});
    }
    return out;
}

QJsonArray toolsOpenAi(const QJsonArray &tools)
{
    QJsonArray out;
    for (const QJsonValue &v : tools) {
        const QJsonObject t = v.toObject();
        out.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("function")},
                               {QStringLiteral("function"), QJsonObject{{QStringLiteral("name"), t.value(QStringLiteral("name"))},
                                                                        {QStringLiteral("description"), t.value(QStringLiteral("description"))},
                                                                        {QStringLiteral("parameters"), t.value(QStringLiteral("schema"))}}}});
    }
    return out;
}

QJsonArray toOpenAi(const QString &system, const QJsonArray &messages)
{
    QJsonArray out;
    if (!system.isEmpty())
        out.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("system")}, {QStringLiteral("content"), system}});
    for (const QJsonValue &mv : messages) {
        const QJsonObject m = mv.toObject();
        const QString role = m.value(QStringLiteral("role")).toString();
        const QJsonArray blocks = m.value(QStringLiteral("content")).toArray();
        if (role == u"assistant") {
            QString text;
            QJsonArray calls;
            for (const QJsonValue &bv : blocks) {
                const QJsonObject b = bv.toObject();
                const QString type = b.value(QStringLiteral("type")).toString();
                if (type == u"text")
                    text += b.value(QStringLiteral("text")).toString();
                else if (type == u"tool_use")
                    calls.append(QJsonObject{
                        {QStringLiteral("id"), b.value(QStringLiteral("id"))},
                        {QStringLiteral("type"), QStringLiteral("function")},
                        {QStringLiteral("function"),
                         QJsonObject{{QStringLiteral("name"), b.value(QStringLiteral("name"))},
                                     {QStringLiteral("arguments"),
                                      QString::fromUtf8(QJsonDocument(b.value(QStringLiteral("input")).toObject()).toJson(QJsonDocument::Compact))}}}});
            }
            QJsonObject o{{QStringLiteral("role"), QStringLiteral("assistant")}, {QStringLiteral("content"), text.isEmpty() ? QJsonValue() : QJsonValue(text)}};
            if (!calls.isEmpty())
                o.insert(QStringLiteral("tool_calls"), calls);
            out.append(o);
            continue;
        }
        // user: результаты инструментов — отдельными сообщениями role=tool
        QJsonArray parts;
        bool onlyText = true;
        QString plain;
        for (const QJsonValue &bv : blocks) {
            const QJsonObject b = bv.toObject();
            const QString type = b.value(QStringLiteral("type")).toString();
            if (type == u"tool_result") {
                QString content = b.value(QStringLiteral("content")).toString();
                if (b.value(QStringLiteral("is_error")).toBool())
                    content = QStringLiteral("ERROR: ") + content;
                out.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("tool")},
                                       {QStringLiteral("tool_call_id"), b.value(QStringLiteral("tool_use_id"))},
                                       {QStringLiteral("content"), content}});
            } else if (type == u"text") {
                plain += (plain.isEmpty() ? QString() : QStringLiteral("\n\n")) + b.value(QStringLiteral("text")).toString();
                parts.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), b.value(QStringLiteral("text"))}});
            } else if (type == u"image") {
                onlyText = false;
                const QJsonObject src = b.value(QStringLiteral("source")).toObject();
                parts.append(QJsonObject{
                    {QStringLiteral("type"), QStringLiteral("image_url")},
                    {QStringLiteral("image_url"),
                     QJsonObject{{QStringLiteral("url"), QStringLiteral("data:%1;base64,%2")
                                                             .arg(src.value(QStringLiteral("media_type")).toString(), src.value(QStringLiteral("data")).toString())}}}});
            }
        }
        if (!parts.isEmpty())
            out.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                                   {QStringLiteral("content"), onlyText ? QJsonValue(plain) : QJsonValue(parts)}});
    }
    return out;
}

} // namespace AiFormat

// ---------------------------------------------------------------- AiStream

AiStream::AiStream(QObject *parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this))
{
}

AiStream::~AiStream() { abort(); }

void AiStream::abort()
{
    if (m_reply) {
        QNetworkReply *r = m_reply;
        m_reply = nullptr;
        r->disconnect(this);
        r->abort();
        r->deleteLater();
    }
}

static QNetworkRequest makeRequest(const AiConfig &cfg, const QString &path)
{
    QNetworkRequest req(QUrl(cfg.effectiveBaseUrl() + path));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QByteArray("application/json"));
    req.setTransferTimeout(180000);
    if (cfg.provider == u"anthropic") {
        req.setRawHeader("x-api-key", cfg.apiKey.toUtf8());
        req.setRawHeader("anthropic-version", "2026-10-21");
    } else if (!cfg.apiKey.isEmpty()) {
        req.setRawHeader("Authorization", "Bearer " + cfg.apiKey.toUtf8());
    }
    return req;
}

void AiStream::start(const AiConfig &cfg, const QString &system, const QJsonArray &messages, const QJsonArray &tools)
{
    abort();
    m_cfg = cfg;
    m_buf.clear();
    m_raw.clear();
    m_stop.clear();
    m_error.clear();
    m_blocks.clear();
    m_toolIndex.clear();
    m_done = false;

    QJsonObject body;
    QNetworkRequest req;
    if (cfg.provider == u"anthropic") {
        req = makeRequest(cfg, QStringLiteral("/v1/messages"));
        body = QJsonObject{{QStringLiteral("model"), cfg.effectiveModel()},
                           {QStringLiteral("max_tokens"), cfg.maxTokens},
                           {QStringLiteral("stream"), true},
                           {QStringLiteral("messages"), messages}};
        if (!system.isEmpty())
            body.insert(QStringLiteral("system"), system);
        if (!tools.isEmpty())
            body.insert(QStringLiteral("tools"), AiFormat::toolsAnthropic(tools));
    } else {
        req = makeRequest(cfg, QStringLiteral("/chat/completions"));
        body = QJsonObject{{QStringLiteral("model"), cfg.effectiveModel()},
                           {QStringLiteral("stream"), true},
                           {QStringLiteral("messages"), AiFormat::toOpenAi(system, messages)}};
        // Новые модели OpenAI понимают только max_completion_tokens, остальные — max_tokens
        const bool openAiCom = QUrl(cfg.effectiveBaseUrl()).host().endsWith(QLatin1String("openai.com"));
        body.insert(openAiCom ? QStringLiteral("max_completion_tokens") : QStringLiteral("max_tokens"), cfg.maxTokens);
        if (!tools.isEmpty())
            body.insert(QStringLiteral("tools"), AiFormat::toolsOpenAi(tools));
    }
    req.setRawHeader("Accept", "text/event-stream");
    m_reply = m_nam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(m_reply, &QNetworkReply::readyRead, this, &AiStream::onData);
    connect(m_reply, &QNetworkReply::finished, this, &AiStream::onFinished);
}

void AiStream::onData()
{
    if (!m_reply)
        return;
    const QByteArray chunk = m_reply->readAll();
    const int status = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status >= 400) {
        m_raw += chunk;
        return;
    }
    m_buf += chunk;
    // SSE: события разделены пустой строкой; нам важны строки data:
    for (;;) {
        const int nl = int(m_buf.indexOf('\n'));
        if (nl < 0)
            break;
        QByteArray line = m_buf.left(nl);
        m_buf.remove(0, nl + 1);
        if (line.endsWith('\r'))
            line.chop(1);
        if (line.startsWith("data:"))
            handleEvent(line.mid(5).trimmed());
        else if (line.startsWith('{')) // некоторые серверы шлют JSON построчно без data:
            handleEvent(line);
    }
}

void AiStream::handleEvent(const QByteArray &data)
{
    if (data.isEmpty() || data == "[DONE]")
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(data);
    if (!doc.isObject())
        return;
    if (m_cfg.provider == u"anthropic")
        handleAnthropic(doc.object());
    else
        handleOpenAi(doc.object());
}

void AiStream::handleAnthropic(const QJsonObject &ev)
{
    const QString type = ev.value(QStringLiteral("type")).toString();
    if (type == u"content_block_start") {
        const int index = ev.value(QStringLiteral("index")).toInt();
        const QJsonObject cb = ev.value(QStringLiteral("content_block")).toObject();
        while (m_blocks.size() <= index)
            m_blocks.append(Block());
        Block &b = m_blocks[index];
        b.type = cb.value(QStringLiteral("type")).toString();
        if (b.type == u"text") {
            b.text = cb.value(QStringLiteral("text")).toString();
            if (!b.text.isEmpty())
                emit textDelta(b.text);
        } else if (b.type == u"tool_use") {
            b.id = cb.value(QStringLiteral("id")).toString();
            b.name = cb.value(QStringLiteral("name")).toString();
            emit toolStarted(b.name);
        }
    } else if (type == u"content_block_delta") {
        const int index = ev.value(QStringLiteral("index")).toInt();
        if (index < 0 || index >= m_blocks.size())
            return;
        const QJsonObject d = ev.value(QStringLiteral("delta")).toObject();
        const QString dt = d.value(QStringLiteral("type")).toString();
        if (dt == u"text_delta") {
            const QString t = d.value(QStringLiteral("text")).toString();
            m_blocks[index].text += t;
            emit textDelta(t);
        } else if (dt == u"input_json_delta") {
            m_blocks[index].json += d.value(QStringLiteral("partial_json")).toString();
        }
    } else if (type == u"message_delta") {
        const QString sr = ev.value(QStringLiteral("delta")).toObject().value(QStringLiteral("stop_reason")).toString();
        if (!sr.isEmpty())
            m_stop = sr;
    } else if (type == u"error") {
        m_error = ev.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
    }
}

void AiStream::handleOpenAi(const QJsonObject &ev)
{
    if (ev.contains(QStringLiteral("error"))) {
        const QJsonValue e = ev.value(QStringLiteral("error"));
        m_error = e.isObject() ? e.toObject().value(QStringLiteral("message")).toString() : e.toString();
        return;
    }
    const QJsonArray choices = ev.value(QStringLiteral("choices")).toArray();
    if (choices.isEmpty())
        return;
    const QJsonObject ch = choices.first().toObject();
    const QJsonObject d = ch.value(QStringLiteral("delta")).toObject().isEmpty() ? ch.value(QStringLiteral("message")).toObject()
                                                                                  : ch.value(QStringLiteral("delta")).toObject();
    const QString text = d.value(QStringLiteral("content")).toString();
    if (!text.isEmpty()) {
        if (m_blocks.isEmpty() || m_blocks.last().type != u"text") {
            Block b;
            b.type = QStringLiteral("text");
            m_blocks.append(b);
        }
        m_blocks.last().text += text;
        emit textDelta(text);
    }
    const QJsonArray calls = d.value(QStringLiteral("tool_calls")).toArray();
    for (int k = 0; k < calls.size(); ++k) {
        const QJsonObject c = calls.at(k).toObject();
        const int idx = c.contains(QStringLiteral("index")) ? c.value(QStringLiteral("index")).toInt() : k;
        int bi = m_toolIndex.value(idx, -1);
        if (bi < 0) {
            Block b;
            b.type = QStringLiteral("tool_use");
            m_blocks.append(b);
            bi = int(m_blocks.size()) - 1;
            m_toolIndex.insert(idx, bi);
        }
        Block &b = m_blocks[bi];
        if (!c.value(QStringLiteral("id")).toString().isEmpty())
            b.id = c.value(QStringLiteral("id")).toString();
        const QJsonObject f = c.value(QStringLiteral("function")).toObject();
        if (!f.value(QStringLiteral("name")).toString().isEmpty() && b.name.isEmpty()) {
            b.name = f.value(QStringLiteral("name")).toString();
            emit toolStarted(b.name);
        }
        const QJsonValue args = f.value(QStringLiteral("arguments"));
        if (args.isString())
            b.json += args.toString();
        else if (args.isObject()) // Ollama иногда отдаёт объект
            b.json = QString::fromUtf8(QJsonDocument(args.toObject()).toJson(QJsonDocument::Compact));
    }
    const QString fr = ch.value(QStringLiteral("finish_reason")).toString();
    if (!fr.isEmpty())
        m_stop = fr == u"tool_calls" ? QStringLiteral("tool_use") : fr == u"length" ? QStringLiteral("max_tokens") : QStringLiteral("end_turn");
}

QJsonObject AiStream::assemble() const
{
    QJsonArray content;
    int n = 0;
    for (const Block &b : m_blocks) {
        if (b.type == u"text" && !b.text.isEmpty()) {
            content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), b.text}});
        } else if (b.type == u"tool_use" && !b.name.isEmpty()) {
            QJsonObject input = QJsonDocument::fromJson(b.json.toUtf8()).object();
            const QString id = b.id.isEmpty() ? QStringLiteral("call_%1").arg(++n) : b.id;
            content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("tool_use")},
                                       {QStringLiteral("id"), id},
                                       {QStringLiteral("name"), b.name},
                                       {QStringLiteral("input"), input}});
        }
    }
    return QJsonObject{{QStringLiteral("role"), QStringLiteral("assistant")}, {QStringLiteral("content"), content}};
}

void AiStream::onFinished()
{
    QNetworkReply *r = m_reply;
    if (!r)
        return;
    m_reply = nullptr;
    r->deleteLater();
    const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    m_raw += status >= 400 ? r->readAll() : QByteArray();
    if (status < 400) {
        m_buf += r->readAll();
        if (!m_buf.isEmpty() && !m_buf.endsWith('\n'))
            m_buf += '\n';
        for (;;) {
            const int nl = int(m_buf.indexOf('\n'));
            if (nl < 0)
                break;
            QByteArray line = m_buf.left(nl).trimmed();
            m_buf.remove(0, nl + 1);
            if (line.startsWith("data:"))
                handleEvent(line.mid(5).trimmed());
            else if (line.startsWith('{'))
                handleEvent(line);
        }
    }
    if (status >= 400 || (status == 0 && r->error() != QNetworkReply::NoError)) {
        QString msg;
        const QJsonObject o = QJsonDocument::fromJson(m_raw).object();
        const QJsonValue e = o.value(QStringLiteral("error"));
        if (e.isObject())
            msg = e.toObject().value(QStringLiteral("message")).toString();
        else if (e.isString())
            msg = e.toString();
        if (msg.isEmpty())
            msg = status ? QStringLiteral("HTTP %1: %2").arg(status).arg(QString::fromUtf8(m_raw.left(400))) : r->errorString();
        else if (status)
            msg = QStringLiteral("HTTP %1: %2").arg(status).arg(msg);
        emit failed(msg);
        return;
    }
    if (!m_error.isEmpty()) {
        emit failed(m_error);
        return;
    }
    const QJsonObject assistant = assemble();
    QString stop = m_stop;
    bool hasTools = false;
    for (const QJsonValue &v : assistant.value(QStringLiteral("content")).toArray())
        hasTools |= v.toObject().value(QStringLiteral("type")).toString() == u"tool_use";
    if (hasTools)
        stop = QStringLiteral("tool_use");
    emit finished(assistant, stop.isEmpty() ? QStringLiteral("end_turn") : stop);
}

void AiStream::fetchModels(const AiConfig &cfg, QObject *context, std::function<void(QStringList, QString)> done)
{
    auto *nam = new QNetworkAccessManager(context);
    QNetworkRequest req = makeRequest(cfg, cfg.provider == u"anthropic" ? QStringLiteral("/v1/models?limit=100") : QStringLiteral("/models"));
    QNetworkReply *r = nam->get(req);
    QObject::connect(r, &QNetworkReply::finished, context, [r, nam, done] {
        r->deleteLater();
        nam->deleteLater();
        const QJsonObject o = QJsonDocument::fromJson(r->readAll()).object();
        QStringList ids;
        for (const QJsonValue &v : o.value(QStringLiteral("data")).toArray())
            ids << v.toObject().value(QStringLiteral("id")).toString();
        for (const QJsonValue &v : o.value(QStringLiteral("models")).toArray()) // Ollama /api/tags-подобные ответы
            ids << v.toObject().value(QStringLiteral("name")).toString();
        ids.removeAll(QString());
        ids.removeDuplicates();
        QString err;
        if (ids.isEmpty()) {
            const QJsonValue e = o.value(QStringLiteral("error"));
            err = e.isObject() ? e.toObject().value(QStringLiteral("message")).toString() : r->errorString();
        }
        done(ids, err);
    });
}
