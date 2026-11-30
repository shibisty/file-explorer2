#include "aisettings.h"

#include "aiclient.h"
#include "aitools.h"
#include "appsettings.h"
#include "i18n.h"
#include "mcpserver.h"
#include "uiutil.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

QComboBox *policyCombo(QWidget *parent, const QString &key)
{
    auto *c = new QComboBox(parent);
    c->addItem(L("Только чтение — ничего не менять"), QStringLiteral("read"));
    c->addItem(L("Спрашивать перед каждым изменением"), QStringLiteral("ask"));
    c->addItem(L("Разрешать всё без вопросов"), QStringLiteral("all"));
    c->setCurrentIndex(qMax(0, c->findData(AiTools::policyCode(AiTools::policy(key)))));
    QObject::connect(c, &QComboBox::currentIndexChanged, c, [c, key] { AppSettings().setValue(key, c->currentData().toString()); });
    return c;
}

QLabel *note(const QString &text, QWidget *parent)
{
    auto *l = new QLabel(text, parent);
    l->setWordWrap(true);
    l->setEnabled(false);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return l;
}

} // namespace

AiSettings::AiSettings(QWidget *parent)
    : QWidget(parent)
{
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(10);

    // ---- модель
    auto *form = new QFormLayout;
    m_provider = new QComboBox(this);
    m_provider->addItem(QStringLiteral("Claude (Anthropic)"), QStringLiteral("anthropic"));
    m_provider->addItem(L("OpenAI-совместимый: OpenAI, OpenRouter, Ollama, LM Studio…"), QStringLiteral("openai"));
    form->addRow(L("Сервис:"), m_provider);

    auto *urlRow = new QHBoxLayout;
    m_baseUrl = new QLineEdit(this);
    urlRow->addWidget(m_baseUrl, 1);
    auto *presets = new QToolButton(this);
    presets->setText(L("Шаблоны"));
    presets->setPopupMode(QToolButton::InstantPopup);
    auto *pm = new QMenu(presets);
    const struct { const char *name; const char *url; } list[] = {
        {"OpenAI", "https://api.openai.com/v1"},
        {"OpenRouter", "https://openrouter.ai/api/v1"},
        {"Ollama (этот компьютер)", "http://localhost:11434/v1"},
        {"LM Studio (этот компьютер)", "http://localhost:1234/v1"},
    };
    for (const auto &p : list) {
        pm->addAction(L(p.name), this, [this, url = QString::fromLatin1(p.url)] {
            m_provider->setCurrentIndex(1);
            m_baseUrl->setText(url);
            saveProvider();
            refreshModels();
        });
    }
    presets->setMenu(pm);
    urlRow->addWidget(presets);
    form->addRow(L("Адрес API:"), urlRow);

    m_key = new QLineEdit(this);
    m_key->setEchoMode(QLineEdit::Password);
#ifdef Q_OS_WIN
    m_key->setPlaceholderText(L("ключ хранится зашифрованным (Windows DPAPI)"));
#endif
    form->addRow(L("Ключ API:"), m_key);

    auto *modelRow = new QHBoxLayout;
    m_model = new QComboBox(this);
    m_model->setEditable(true);
    m_model->setMinimumWidth(260);
    modelRow->addWidget(m_model, 1);
    auto *reload = new QPushButton(L("Загрузить список"), this);
    connect(reload, &QPushButton::clicked, this, &AiSettings::refreshModels);
    modelRow->addWidget(reload);
    form->addRow(L("Модель:"), modelRow);
    m_modelStatus = note(QString(), this);
    form->addRow(QString(), m_modelStatus);

    auto *maxTok = new QSpinBox(this);
    maxTok->setRange(256, 128000);
    maxTok->setSingleStep(1024);
    maxTok->setValue(AiConfig::load().maxTokens);
    connect(maxTok, &QSpinBox::valueChanged, this, [](int v) { AppSettings().setValue(QStringLiteral("ai/maxTokens"), v); });
    form->addRow(L("Длина ответа, токенов:"), maxTok);
    form->addRow(L("Права ИИ в чате:"), policyCombo(this, QStringLiteral("ai/permissions")));
    lay->addLayout(form);

    connect(m_provider, &QComboBox::currentIndexChanged, this, [this] {
        if (m_loading)
            return;
        AppSettings().setValue(QStringLiteral("ai/provider"), m_provider->currentData().toString());
        loadProvider();
    });
    connect(m_baseUrl, &QLineEdit::editingFinished, this, &AiSettings::saveProvider);
    connect(m_key, &QLineEdit::editingFinished, this, &AiSettings::saveProvider);
    connect(m_model, &QComboBox::currentTextChanged, this, [this] {
        if (!m_loading)
            saveProvider();
    });
    loadProvider();

    // ---- MCP
    auto *mcpHead = new QLabel(QStringLiteral("<b>%1</b>").arg(L("MCP-сервер").toHtmlEscaped()), this);
    lay->addWidget(mcpHead);
    lay->addWidget(note(L("Даёт внешним ИИ-клиентам — Claude Desktop, Claude Code, Cursor и другим — те же инструменты, что и чату: "
                          "папки, файлы, поиск, «кто использует файл», открыть в окне, копировать, удалить… "
                          "Сервер слушает только этот компьютер (127.0.0.1) и требует ключ."),
                        this));
    auto *enable = new QCheckBox(L("Включить MCP-сервер"), this);
    enable->setChecked(McpServer::enabled());
    lay->addWidget(enable);
    m_mcpState = new QLabel(this);
    m_mcpState->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lay->addWidget(m_mcpState);

    auto *mform = new QFormLayout;
    auto *port = new QSpinBox(this);
    port->setRange(1024, 65000);
    port->setValue(McpServer::preferredPort());
    connect(port, &QSpinBox::editingFinished, this, [this, port] {
        AppSettings().setValue(QStringLiteral("mcp/port"), port->value());
        if (McpServer::instance()->isRunning() && McpServer::instance()->port() != port->value()) {
            McpServer::instance()->stop();
            McpServer::instance()->start();
        }
    });
    mform->addRow(L("Порт:"), port);
    auto *tokRow = new QHBoxLayout;
    m_token = new QLineEdit(McpServer::token(), this);
    m_token->setReadOnly(true);
    m_token->setEchoMode(QLineEdit::Password);
    tokRow->addWidget(m_token, 1);
    auto *showTok = new QToolButton(this);
    showTok->setText(L("Показать"));
    showTok->setCheckable(true);
    connect(showTok, &QToolButton::toggled, this, [this](bool on) { m_token->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password); });
    tokRow->addWidget(showTok);
    auto *newTok = new QToolButton(this);
    newTok->setText(L("Новый ключ"));
    newTok->setToolTip(L("Старый ключ перестанет работать — обновите настройки клиентов"));
    connect(newTok, &QToolButton::clicked, this, [this] {
        McpServer::regenerateToken();
        m_token->setText(McpServer::token());
    });
    tokRow->addWidget(newTok);
    mform->addRow(L("Ключ доступа:"), tokRow);
    mform->addRow(L("Права MCP-клиентов:"), policyCombo(this, QStringLiteral("mcp/permissions")));
    lay->addLayout(mform);

    // Готовые настройки для клиентов
    auto *copyRow = new QHBoxLayout;
    const QString exe = launchCommandPath(); // из Store — через псевдоним explorer2.exe
    const auto copied = [this](const QString &text, const QString &what) {
        QApplication::clipboard()->setText(text);
        m_mcpLog->setText(L("Скопировано: %1").arg(what));
    };
    auto *desk = new QPushButton(L("Для Claude Desktop"), this);
    desk->setToolTip(L("Фрагмент для claude_desktop_config.json: Claude Desktop сам запускает «explorer2 --mcp»"));
    connect(desk, &QPushButton::clicked, this, [copied, exe] {
        const QJsonObject cfg{{QStringLiteral("mcpServers"),
                               QJsonObject{{QStringLiteral("explorer2"), QJsonObject{{QStringLiteral("command"), exe},
                                                                                    {QStringLiteral("args"), QJsonArray{QStringLiteral("--mcp")}}}}}}};
        copied(QString::fromUtf8(QJsonDocument(cfg).toJson(QJsonDocument::Indented)), QStringLiteral("claude_desktop_config.json"));
    });
    copyRow->addWidget(desk);
    auto *code = new QPushButton(L("Для Claude Code"), this);
    code->setToolTip(L("Команда «claude mcp add» с адресом и ключом"));
    connect(code, &QPushButton::clicked, this, [copied] {
        copied(QStringLiteral("claude mcp add --transport http explorer2 http://127.0.0.1:%1/mcp --header \"Authorization: Bearer %2\"")
                   .arg(McpServer::instance()->isRunning() ? McpServer::instance()->port() : McpServer::preferredPort())
                   .arg(McpServer::token()),
               QStringLiteral("claude mcp add …"));
    });
    copyRow->addWidget(code);
    auto *http = new QPushButton(L("JSON (HTTP)"), this);
    http->setToolTip(L("Для клиентов с настройкой mcpServers по адресу: Cursor, .mcp.json и другие"));
    connect(http, &QPushButton::clicked, this, [copied] {
        const QJsonObject cfg{{QStringLiteral("mcpServers"),
                               QJsonObject{{QStringLiteral("explorer2"),
                                            QJsonObject{{QStringLiteral("type"), QStringLiteral("http")},
                                                        {QStringLiteral("url"), QStringLiteral("http://127.0.0.1:%1/mcp")
                                                                                    .arg(McpServer::instance()->isRunning() ? McpServer::instance()->port()
                                                                                                                            : McpServer::preferredPort())},
                                                        {QStringLiteral("headers"), QJsonObject{{QStringLiteral("Authorization"),
                                                                                                 QStringLiteral("Bearer ") + McpServer::token()}}}}}}}};
        copied(QString::fromUtf8(QJsonDocument(cfg).toJson(QJsonDocument::Indented)), QStringLiteral("mcpServers (HTTP)"));
    });
    copyRow->addWidget(http);
    copyRow->addStretch(1);
    lay->addLayout(copyRow);
    m_mcpLog = note(QString(), this);
    lay->addWidget(m_mcpLog);

    connect(enable, &QCheckBox::toggled, this, [](bool on) {
        AppSettings().setValue(QStringLiteral("mcp/enabled"), on);
        if (on)
            McpServer::instance()->start();
        else
            McpServer::instance()->stop();
    });
    connect(McpServer::instance(), &McpServer::stateChanged, this, &AiSettings::updateMcpState);
    connect(McpServer::instance(), &McpServer::requestHandled, this, [this](const QString &client, const QString &method, const QString &tool) {
        m_mcpLog->setText(L("Последний запрос: %1 — %2").arg(client, tool.isEmpty() ? method : method + QStringLiteral(" ") + tool));
    });
    updateMcpState();
}

void AiSettings::updateMcpState()
{
    McpServer *s = McpServer::instance();
    if (s->isRunning())
        m_mcpState->setText(L("Работает: %1").arg(s->endpoint()));
    else if (McpServer::enabled())
        m_mcpState->setText(L("Не запущен: порт %1 занят? Выберите другой.").arg(McpServer::preferredPort()));
    else
        m_mcpState->setText(L("Выключен"));
}

void AiSettings::loadProvider()
{
    m_loading = true;
    const AiConfig c = AiConfig::load();
    m_provider->setCurrentIndex(qMax(0, m_provider->findData(c.provider)));
    m_baseUrl->setText(c.baseUrl);
    m_baseUrl->setPlaceholderText(AiConfig::defaultBaseUrl(c.provider));
    m_key->setText(c.apiKey);
    m_model->clear();
    if (c.provider == u"anthropic")
        m_model->addItems({QStringLiteral("claude-sonnet-5-5"), QStringLiteral("claude-opus-5-5"), QStringLiteral("claude-haiku-5-5")});
    if (!c.model.isEmpty() && m_model->findText(c.model) < 0)
        m_model->insertItem(0, c.model);
    m_model->setCurrentText(c.effectiveModel());
    m_modelStatus->setText(c.provider == u"anthropic"
                               ? L("Ключ — в консоли Anthropic (раздел API Keys). «Загрузить список» покажет все доступные модели.")
                               : L("Для Ollama и LM Studio ключ не нужен. Модель должна поддерживать вызов инструментов (tools)."));
    m_loading = false;
}

void AiSettings::saveProvider()
{
    if (m_loading)
        return;
    AiConfig c = AiConfig::load();
    c.provider = m_provider->currentData().toString();
    c.baseUrl = m_baseUrl->text().trimmed();
    c.apiKey = m_key->text().trimmed();
    c.model = m_model->currentText().trimmed();
    c.save();
}

void AiSettings::refreshModels()
{
    saveProvider();
    const AiConfig c = AiConfig::load();
    m_modelStatus->setText(L("Загрузка списка моделей…"));
    AiStream::fetchModels(c, this, [this](const QStringList &ids, const QString &err) {
        if (ids.isEmpty()) {
            m_modelStatus->setText(L("Не удалось получить список: %1").arg(err.isEmpty() ? L("пустой ответ") : err));
            return;
        }
        m_loading = true;
        const QString cur = m_model->currentText();
        m_model->clear();
        m_model->addItems(ids);
        m_model->setCurrentText(cur.isEmpty() ? ids.first() : cur);
        m_loading = false;
        saveProvider();
        m_modelStatus->setText(L("Моделей: %1").arg(ids.size()));
    });
}
