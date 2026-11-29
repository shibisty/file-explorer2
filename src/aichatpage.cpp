#include "aichatpage.h"

#include "appsettings.h"
#include "i18n.h"
#include "uiutil.h"

#include <QApplication>
#include <QBuffer>
#include <QDesktopServices>
#include <QLocale>
#include <QPointer>
#include <QSysInfo>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QImageReader>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QMimeDatabase>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

namespace {

const int kMaxSteps = 30;            // шагов с инструментами на один вопрос
const int kMaxToolResult = 60000;    // символов результата инструмента в диалоге
const qint64 kMaxInlineText = 200 * 1024;

QString esc(const QString &s) { return s.toHtmlEscaped(); }

QString shortArg(const QJsonObject &input)
{
    for (const char *k : {"path", "root", "folder", "destination", "name", "query", "id", "new_name"}) {
        const QString v = input.value(QLatin1String(k)).toString();
        if (!v.isEmpty())
            return v;
    }
    for (const char *k : {"sources", "paths"}) {
        const QJsonArray a = input.value(QLatin1String(k)).toArray();
        if (!a.isEmpty())
            return a.size() == 1 ? a.first().toString() : QStringLiteral("%1 (+%2)").arg(a.first().toString()).arg(a.size() - 1);
    }
    return QString();
}

QString toolTitle(const QString &name)
{
    static const QHash<QString, const char *> t = {
        {QStringLiteral("get_state"), "Смотрю, что открыто"},
        {QStringLiteral("list_directory"), "Содержимое папки"},
        {QStringLiteral("read_text_file"), "Читаю файл"},
        {QStringLiteral("file_info"), "Свойства"},
        {QStringLiteral("search_files"), "Поиск"},
        {QStringLiteral("who_uses_file"), "Кто использует"},
        {QStringLiteral("open_in_explorer"), "Открываю"},
        {QStringLiteral("list_programs"), "Программы"},
        {QStringLiteral("write_text_file"), "Запись файла"},
        {QStringLiteral("create_folder"), "Новая папка"},
        {QStringLiteral("copy_items"), "Копирование"},
        {QStringLiteral("move_items"), "Перемещение"},
        {QStringLiteral("rename_item"), "Переименование"},
        {QStringLiteral("delete_items"), "Удаление"},
        {QStringLiteral("open_with_system"), "Открыть программой"},
        {QStringLiteral("launch_program"), "Запуск программы"},
        {QStringLiteral("start_web_server"), "Веб-сервер"},
    };
    const char *s = t.value(name, nullptr);
    return s ? L(s) : name;
}

const char kAttachTag[] = "<attached-file path=\"";

QString systemPrompt()
{
    const bool en = I18n::language() == Lang::En;
    return QStringLiteral(
               "You are the AI assistant built into Explorer 2, a file manager for %1. You help the user with their files, folders "
               "and programs. Use the tools to look at the real file system instead of guessing, and give full paths when you mention files. "
               "Changes (writing, copying, moving, renaming, deleting, launching) may need the user's confirmation in the app; "
               "if one is declined, do not retry it — ask what to do instead. Answer in the user's language (the interface language is %2). "
               "Be concise and use Markdown.\n\nCurrent state of Explorer 2:\n%3")
        .arg(QSysInfo::prettyProductName(), en ? QStringLiteral("English") : QStringLiteral("Russian"), AiTools::contextSummary());
}

QJsonArray toolsJson()
{
    QJsonArray arr;
    for (const AiTools::Tool &t : AiTools::toolsFor(AiTools::policy(QStringLiteral("ai/permissions"))))
        arr.append(QJsonObject{{QStringLiteral("name"), t.name}, {QStringLiteral("description"), t.description}, {QStringLiteral("schema"), t.schema}});
    return arr;
}

// Картинка для модели: JPEG/PNG/GIF/WebP до ~1568 пикселей по большей стороне
bool imageBlock(const QString &path, QJsonObject *block)
{
    static const QStringList direct = {QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("gif"), QStringLiteral("webp")};
    static const QStringList convert = {QStringLiteral("bmp"), QStringLiteral("tif"), QStringLiteral("tiff"), QStringLiteral("ico")};
    const QString sfx = QFileInfo(path).suffix().toLower();
    if (!direct.contains(sfx) && !convert.contains(sfx))
        return false;
    QByteArray data;
    QString mime;
    QImageReader reader(path);
    const QSize sz = reader.size();
    const qint64 bytes = QFileInfo(path).size();
    if (direct.contains(sfx) && bytes < 3 * 1024 * 1024 && sz.isValid() && qMax(sz.width(), sz.height()) <= 1568) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            return false;
        data = f.readAll();
        mime = sfx == u"jpg" ? QStringLiteral("image/jpeg") : QStringLiteral("image/") + sfx;
    } else {
        QImage img = reader.read();
        if (img.isNull())
            return false;
        if (qMax(img.width(), img.height()) > 1568)
            img = img.scaled(1568, 1568, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QBuffer buf(&data);
        buf.open(QIODevice::WriteOnly);
        const bool alpha = img.hasAlphaChannel();
        img.save(&buf, alpha ? "PNG" : "JPEG", alpha ? -1 : 88);
        mime = alpha ? QStringLiteral("image/png") : QStringLiteral("image/jpeg");
    }
    *block = QJsonObject{{QStringLiteral("type"), QStringLiteral("image")},
                         {QStringLiteral("source"), QJsonObject{{QStringLiteral("type"), QStringLiteral("base64")},
                                                                {QStringLiteral("media_type"), mime},
                                                                {QStringLiteral("data"), QString::fromLatin1(data.toBase64())}}}};
    return true;
}

} // namespace

QString AiChatPage::chatsDir()
{
    const QString d = QFileInfo(AppSettings::filePath()).absolutePath() + QStringLiteral("/chats");
    QDir().mkpath(d);
    return d;
}

AiChatPage::AiChatPage(const QString &chatId, QWidget *parent)
    : QWidget(parent)
    , m_stream(new AiStream(this))
{
    setAcceptDrops(true);
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(8, 6, 8, 8);
    lay->setSpacing(6);

    // ---- заголовок: модель, история, новый чат, настройки
    auto *head = new QHBoxLayout;
    m_model = new QLabel(this);
    m_model->setTextInteractionFlags(Qt::TextSelectableByMouse);
    head->addWidget(m_model, 1);
    m_history = new QToolButton(this);
    m_history->setIcon(glyphIcon(0xE81C, QStyle::SP_FileDialogContentsView));
    m_history->setToolTip(L("История чатов"));
    m_history->setAutoRaise(true);
    connect(m_history, &QToolButton::clicked, this, &AiChatPage::showHistoryMenu);
    head->addWidget(m_history);
    auto *fresh = new QToolButton(this);
    fresh->setIcon(glyphIcon(0xE710, QStyle::SP_FileIcon));
    fresh->setToolTip(L("Новый чат"));
    fresh->setAutoRaise(true);
    connect(fresh, &QToolButton::clicked, this, &AiChatPage::newChat);
    head->addWidget(fresh);
    auto *gear = new QToolButton(this);
    gear->setIcon(glyphIcon(0xE713, QStyle::SP_FileDialogDetailedView));
    gear->setToolTip(L("Настройки ИИ и MCP"));
    gear->setAutoRaise(true);
    connect(gear, &QToolButton::clicked, this, &AiChatPage::openSettingsRequested);
    head->addWidget(gear);
    lay->addLayout(head);

    // ---- переписка
    m_view = new QTextBrowser(this);
    m_view->setOpenLinks(false);
    m_view->setFrameShape(QFrame::NoFrame);
    m_view->document()->setDocumentMargin(10);
    connect(m_view, &QTextBrowser::anchorClicked, this, [this](const QUrl &u) {
        if (u.scheme() == u"explorer" && u.host() == u"settings")
            emit openSettingsRequested();
        else if (u.isLocalFile())
            emit openPathRequested(u.toLocalFile());
        else
            QDesktopServices::openUrl(u);
    });
    lay->addWidget(m_view, 1);

    // ---- подтверждение действия
    m_confirmBar = new QFrame(this);
    m_confirmBar->setFrameShape(QFrame::StyledPanel);
    auto *cl = new QVBoxLayout(m_confirmBar);
    m_confirmText = new QLabel(m_confirmBar);
    m_confirmText->setWordWrap(true);
    m_confirmText->setTextFormat(Qt::RichText);
    cl->addWidget(m_confirmText);
    auto *cb = new QHBoxLayout;
    auto *allow = new QPushButton(L("Разрешить"), m_confirmBar);
    auto *always = new QPushButton(L("Разрешать всё в этом чате"), m_confirmBar);
    auto *deny = new QPushButton(L("Отклонить"), m_confirmBar);
    connect(allow, &QPushButton::clicked, this, [this] { answerConfirm(true, false); });
    connect(always, &QPushButton::clicked, this, [this] { answerConfirm(true, true); });
    connect(deny, &QPushButton::clicked, this, [this] { answerConfirm(false, false); });
    cb->addWidget(allow);
    cb->addWidget(always);
    cb->addStretch(1);
    cb->addWidget(deny);
    cl->addLayout(cb);
    m_confirmBar->hide();
    lay->addWidget(m_confirmBar);

    // ---- вложения
    m_attachBar = new QFrame(this);
    auto *al = new QHBoxLayout(m_attachBar);
    al->setContentsMargins(0, 0, 0, 0);
    m_attachText = new QLabel(m_attachBar);
    m_attachText->setWordWrap(true);
    al->addWidget(m_attachText, 1);
    auto *clear = new QToolButton(m_attachBar);
    clear->setIcon(glyphIcon(0xE711, QStyle::SP_DialogCloseButton));
    clear->setToolTip(L("Убрать вложения"));
    clear->setAutoRaise(true);
    connect(clear, &QToolButton::clicked, this, [this] {
        m_attachments.clear();
        updateAttachments();
    });
    al->addWidget(clear);
    m_attachBar->hide();
    lay->addWidget(m_attachBar);

    // ---- ввод
    auto *in = new QHBoxLayout;
    m_input = new QPlainTextEdit(this);
    m_input->setPlaceholderText(L("Спросите о файлах в открытой папке… (Enter — отправить, Shift+Enter — новая строка)"));
    m_input->setMaximumHeight(110);
    m_input->setTabChangesFocus(true);
    m_input->installEventFilter(this);
    in->addWidget(m_input, 1);
    m_send = new QPushButton(L("Отправить"), this);
    m_send->setDefault(true);
    connect(m_send, &QPushButton::clicked, this, [this] { m_busy ? stop() : send(); });
    in->addWidget(m_send, 0, Qt::AlignBottom);
    lay->addLayout(in);

    m_renderTimer = new QTimer(this);
    m_renderTimer->setSingleShot(true);
    m_renderTimer->setInterval(60);
    connect(m_renderTimer, &QTimer::timeout, this, &AiChatPage::renderLive);

    connect(m_stream, &AiStream::textDelta, this, [this](const QString &t) {
        m_live += t;
        m_liveTool.clear();
        if (!m_renderTimer->isActive())
            m_renderTimer->start();
    });
    connect(m_stream, &AiStream::toolStarted, this, [this](const QString &name) {
        m_liveTool = toolTitle(name);
        renderLive();
    });
    connect(m_stream, &AiStream::finished, this, &AiChatPage::onFinished);
    connect(m_stream, &AiStream::failed, this, [this](const QString &err) {
        m_lastError = err;
        m_live.clear();
        m_liveTool.clear();
        setBusy(false);
        render();
        save();
    });

    if (!chatId.isEmpty() && QFileInfo::exists(chatsDir() + u'/' + chatId + QStringLiteral(".json")))
        load(chatId);
    else
        m_id = chatId.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : chatId;
    updateHeader();
    render();
}

AiChatPage::~AiChatPage()
{
    if (m_pendingConfirm) {
        auto cb = std::move(m_pendingConfirm);
        cb(false);
    }
}

QString AiChatPage::title() const
{
    for (const QJsonValue &v : m_messages) {
        const QJsonObject m = v.toObject();
        if (m.value(QStringLiteral("role")).toString() != u"user")
            continue;
        for (const QJsonValue &b : m.value(QStringLiteral("content")).toArray()) {
            const QJsonObject o = b.toObject();
            const QString t = o.value(QStringLiteral("text")).toString();
            if (o.value(QStringLiteral("type")).toString() == u"text" && !t.startsWith(QLatin1String(kAttachTag)) && !t.trimmed().isEmpty()) {
                QString s = t.simplified();
                if (s.size() > 40)
                    s = s.left(38) + QStringLiteral("…");
                return s;
            }
        }
    }
    return L("ИИ");
}

void AiChatPage::focusInput() { m_input->setFocus(); }

void AiChatPage::updateHeader()
{
    const AiConfig cfg = AiConfig::load();
    m_model->setText(QStringLiteral("<b>%1</b>").arg(esc(cfg.displayName())));
}

void AiChatPage::attach(const QStringList &paths)
{
    for (const QString &p : paths) {
        if (!p.isEmpty() && !m_attachments.contains(p))
            m_attachments << p;
    }
    updateAttachments();
    focusInput();
}

void AiChatPage::updateAttachments()
{
    if (m_attachments.isEmpty()) {
        m_attachBar->hide();
        return;
    }
    QStringList names;
    for (const QString &p : std::as_const(m_attachments))
        names << QFileInfo(p).fileName();
    QString text = names.mid(0, 8).join(QStringLiteral(", "));
    if (names.size() > 8)
        text += L(" и ещё %1").arg(names.size() - 8);
    m_attachText->setText(QStringLiteral("📎 ") + esc(text));
    m_attachText->setToolTip(QDir::toNativeSeparators(m_attachments.join(u'\n')));
    m_attachBar->show();
}

bool AiChatPage::eventFilter(QObject *obj, QEvent *e)
{
    if (obj == m_input && e->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(e);
        if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) && !(ke->modifiers() & Qt::ShiftModifier)) {
            if (!m_busy)
                send();
            return true;
        }
        if (ke->key() == Qt::Key_Escape && m_busy) {
            stop();
            return true;
        }
    }
    return QWidget::eventFilter(obj, e);
}

void AiChatPage::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void AiChatPage::dropEvent(QDropEvent *e)
{
    QStringList paths;
    for (const QUrl &u : e->mimeData()->urls()) {
        if (u.isLocalFile())
            paths << u.toLocalFile();
    }
    attach(paths);
    e->acceptProposedAction();
}

QJsonArray AiChatPage::buildUserContent(const QString &text, QStringList *notes)
{
    QJsonArray content;
    for (const QString &p : std::as_const(m_attachments)) {
        const QFileInfo fi(p);
        const QString nat = QDir::toNativeSeparators(fi.absoluteFilePath());
        QJsonObject img;
        if (fi.isFile() && imageBlock(p, &img)) {
            content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                       {QStringLiteral("text"), QString::fromLatin1(kAttachTag) + nat + QStringLiteral("\" kind=\"image\"/>")}});
            content.append(img);
            continue;
        }
        QString body;
        if (fi.isFile() && fi.size() <= kMaxInlineText) {
            QFile f(p);
            if (f.open(QIODevice::ReadOnly)) {
                const QByteArray data = f.readAll();
                if (!data.left(8192).contains('\0'))
                    body = QString::fromUtf8(data);
            }
        }
        if (!body.isNull())
            content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                       {QStringLiteral("text"), QString::fromLatin1(kAttachTag) + nat + QStringLiteral("\">\n") + body + QStringLiteral("\n</attached-file>")}});
        else
            content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                       {QStringLiteral("text"), QString::fromLatin1(kAttachTag) + nat + QStringLiteral("\" kind=\"%1\"/> (use the tools to inspect it)")
                                                                    .arg(fi.isDir() ? QStringLiteral("folder") : QStringLiteral("file"))}});
        if (notes)
            *notes << fi.fileName();
    }
    content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), text}});
    return content;
}

void AiChatPage::send()
{
    const QString text = m_input->toPlainText().trimmed();
    if (text.isEmpty() || m_busy)
        return;
    const AiConfig cfg = AiConfig::load();
    if (cfg.needsKey() && cfg.apiKey.isEmpty()) {
        m_lastError = L("Не задан ключ API. Откройте <a href=\"explorer://settings\">настройки ИИ</a>.");
        render();
        return;
    }
    if (cfg.effectiveModel().isEmpty()) {
        m_lastError = L("Не выбрана модель. Откройте <a href=\"explorer://settings\">настройки ИИ</a>.");
        render();
        return;
    }
    m_lastError.clear();
    m_messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), buildUserContent(text, nullptr)}});
    m_attachments.clear();
    updateAttachments();
    m_input->clear();
    m_steps = 0;
    m_stopped = false;
    emit titleChanged(title());
    startTurn();
}

void AiChatPage::startTurn()
{
    const AiConfig cfg = AiConfig::load();
    updateHeader();
    m_live.clear();
    m_liveTool.clear();
    setBusy(true);
    render();
    m_stream->start(cfg, systemPrompt(), m_messages, toolsJson());
}

void AiChatPage::stop()
{
    m_stopped = true;
    m_stream->abort();
    if (m_pendingConfirm)
        answerConfirm(false, false);
    // Начатый, но не законченный ответ — оставляем как есть
    if (!m_live.isEmpty())
        m_messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("assistant")},
                                      {QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                                                                         {QStringLiteral("text"), m_live + QStringLiteral(" …")}}}}});
    // Диалог должен оставаться правильным: на каждый tool_use нужен tool_result
    if (!m_messages.isEmpty()) {
        const QJsonObject last = m_messages.last().toObject();
        if (last.value(QStringLiteral("role")).toString() == u"assistant") {
            QJsonArray results;
            for (const QJsonValue &b : last.value(QStringLiteral("content")).toArray()) {
                if (b.toObject().value(QStringLiteral("type")).toString() == u"tool_use")
                    results.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("tool_result")},
                                               {QStringLiteral("tool_use_id"), b.toObject().value(QStringLiteral("id"))},
                                               {QStringLiteral("content"), QStringLiteral("Stopped by the user.")},
                                               {QStringLiteral("is_error"), true}});
            }
            if (!results.isEmpty())
                m_messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), results}});
        }
    }
    m_live.clear();
    m_liveTool.clear();
    setBusy(false);
    render();
    save();
}

void AiChatPage::onFinished(const QJsonObject &assistant, const QString &stopReason)
{
    m_live.clear();
    m_liveTool.clear();
    if (!assistant.value(QStringLiteral("content")).toArray().isEmpty())
        m_messages.append(assistant);
    if (stopReason == u"tool_use" && !m_stopped) {
        QJsonArray calls;
        for (const QJsonValue &b : assistant.value(QStringLiteral("content")).toArray()) {
            if (b.toObject().value(QStringLiteral("type")).toString() == u"tool_use")
                calls.append(b);
        }
        if (++m_steps > kMaxSteps) {
            m_lastError = L("Слишком много шагов подряд — остановлено. Напишите «продолжай», если нужно.");
            QJsonArray results;
            for (const QJsonValue &c : calls)
                results.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("tool_result")},
                                           {QStringLiteral("tool_use_id"), c.toObject().value(QStringLiteral("id"))},
                                           {QStringLiteral("content"), QStringLiteral("Step limit reached; stopped.")},
                                           {QStringLiteral("is_error"), true}});
            m_messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), results}});
            setBusy(false);
            render();
            save();
            return;
        }
        render();
        runTools(calls, 0, QJsonArray());
        return;
    }
    if (stopReason == u"max_tokens")
        m_lastError = L("Ответ обрезан: достигнут предел длины ответа (настройки ИИ).");
    setBusy(false);
    render();
    save();
}

void AiChatPage::runTools(const QJsonArray &calls, int index, QJsonArray results)
{
    if (m_stopped)
        return;
    if (index >= calls.size()) {
        m_messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), results}});
        save();
        startTurn();
        return;
    }
    const QJsonObject c = calls.at(index).toObject();
    const QString id = c.value(QStringLiteral("id")).toString();
    const QString name = c.value(QStringLiteral("name")).toString();
    m_liveTool = toolTitle(name) + QStringLiteral(": ") + shortArg(c.value(QStringLiteral("input")).toObject());
    renderLive();
    QPointer<AiChatPage> self(this);
    AiTools::call(name, c.value(QStringLiteral("input")).toObject(), AiTools::policy(QStringLiteral("ai/permissions")), L("Чат"),
                  [self](const QString &title, const QString &details, std::function<void(bool)> done) {
                      if (!self) {
                          done(false);
                          return;
                      }
                      self->askConfirm(title, details, std::move(done));
                  },
                  [self, calls, index, results, id](const AiTools::Result &r) mutable {
                      if (!self || self->m_stopped)
                          return;
                      QString text = r.text;
                      if (text.size() > kMaxToolResult)
                          text = text.left(kMaxToolResult) + QStringLiteral("\n[… result truncated]");
                      results.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("tool_result")},
                                                 {QStringLiteral("tool_use_id"), id},
                                                 {QStringLiteral("content"), text},
                                                 {QStringLiteral("is_error"), r.error}});
                      self->runTools(calls, index + 1, results);
                  });
}

void AiChatPage::askConfirm(const QString &title, const QString &details, std::function<void(bool)> done)
{
    if (m_allowAll) {
        done(true);
        return;
    }
    m_pendingConfirm = std::move(done);
    m_liveTool = L("ждёт вашего разрешения");
    renderLive();
    QStringList lines = details.split(u'\n');
    QString shown = lines.mid(0, 8).join(u'\n');
    if (lines.size() > 8)
        shown += QStringLiteral("\n…");
    m_confirmText->setText(QStringLiteral("<b>%1</b>%2").arg(esc(title), shown.isEmpty() ? QString() : QStringLiteral("<pre>%1</pre>").arg(esc(shown))));
    m_confirmText->setToolTip(details.left(4000));
    m_confirmBar->show();
    QApplication::alert(window());
}

void AiChatPage::answerConfirm(bool allow, bool always)
{
    if (always)
        m_allowAll = true;
    m_confirmBar->hide();
    if (auto cb = std::move(m_pendingConfirm)) {
        m_pendingConfirm = nullptr;
        cb(allow);
    }
}

void AiChatPage::setBusy(bool busy)
{
    m_busy = busy;
    m_send->setText(busy ? L("Стоп") : L("Отправить"));
    m_send->setToolTip(busy ? L("Остановить ответ (Esc)") : QString());
}

// ---------------------------------------------------------------- отображение

void AiChatPage::appendNotice(const QString &html)
{
    QTextCursor c(m_view->document());
    c.movePosition(QTextCursor::End);
    c.insertBlock();
    c.insertHtml(html);
}

void AiChatPage::render()
{
    QScrollBar *sb = m_view->verticalScrollBar();
    const bool atEnd = sb->value() >= sb->maximum() - 8;
    QTextDocument *doc = m_view->document();
    doc->clear();
    QTextCursor c(doc);
    const QString muted = palette().color(QPalette::Disabled, QPalette::Text).name();
    const QString accent = accentColor().name();

    if (m_messages.isEmpty() && !m_busy) {
        const AiConfig cfg = AiConfig::load();
        c.insertHtml(QStringLiteral("<p style=\"color:%1\">%2</p>").arg(muted, esc(L("Спросите что-нибудь о файлах: «что занимает место в этой папке?», "
                                                                                  "«найди договоры за 2025 год», «переименуй фото по дате», "
                                                                                  "«почему не удаляется этот файл?». ИИ видит открытую папку и выделенные файлы."))));
        if (cfg.needsKey() && cfg.apiKey.isEmpty())
            c.insertHtml(QStringLiteral("<p>%1</p>").arg(L("Сначала укажите ключ API в <a href=\"explorer://settings\">настройках ИИ</a>.")));
    }

    QString lastHeader; // подряд идущие ответы ИИ (между ними — результаты инструментов) — под одним заголовком
    const auto plainBlock = [&c] {
        c.insertBlock(QTextBlockFormat(), QTextCharFormat());
    };
    for (const QJsonValue &mv : std::as_const(m_messages)) {
        const QJsonObject m = mv.toObject();
        const bool user = m.value(QStringLiteral("role")).toString() == u"user";
        const QJsonArray blocks = m.value(QStringLiteral("content")).toArray();
        bool onlyResults = user;
        for (const QJsonValue &b : blocks)
            onlyResults &= b.toObject().value(QStringLiteral("type")).toString() == u"tool_result";
        if (onlyResults && !blocks.isEmpty()) {
            for (const QJsonValue &b : blocks) {
                const QJsonObject o = b.toObject();
                if (o.value(QStringLiteral("is_error")).toBool()) {
                    c.insertBlock();
                    c.insertHtml(QStringLiteral("<span style=\"color:#d13438\">&nbsp;&nbsp;✗ %1</span>")
                                     .arg(esc(o.value(QStringLiteral("content")).toString().left(300))));
                }
            }
            continue;
        }
        const QString role = user ? QStringLiteral("user") : QStringLiteral("assistant");
        if (role != lastHeader) {
            plainBlock();
            c.insertHtml(QStringLiteral("<p style=\"margin-top:12px\"><b style=\"color:%1\">%2</b></p>").arg(user ? muted : accent, user ? L("Вы") : L("ИИ")));
            lastHeader = role;
        }
        for (const QJsonValue &b : blocks) {
            const QJsonObject o = b.toObject();
            const QString type = o.value(QStringLiteral("type")).toString();
            if (type == u"text") {
                const QString t = o.value(QStringLiteral("text")).toString();
                if (t.startsWith(QLatin1String(kAttachTag))) {
                    const int s = int(qstrlen(kAttachTag));
                    const QString path = t.mid(s, t.indexOf(u'"', s) - s);
                    c.insertBlock();
                    c.insertHtml(QStringLiteral("<span style=\"color:%1\">📎 <a href=\"%2\">%3</a></span>")
                                     .arg(muted, QUrl::fromLocalFile(QDir::fromNativeSeparators(path)).toString().toHtmlEscaped(), esc(path)));
                    continue;
                }
                plainBlock();
                if (user)
                    c.insertText(t, QTextCharFormat());
                else
                    c.insertMarkdown(t);
            } else if (type == u"tool_use") {
                c.insertBlock();
                c.insertHtml(QStringLiteral("<span style=\"color:%1\">⚙ %2 <i>%3</i></span>")
                                 .arg(muted, esc(toolTitle(o.value(QStringLiteral("name")).toString())),
                                      esc(shortArg(o.value(QStringLiteral("input")).toObject()))));
            } else if (type == u"image") {
                // картинка показана строкой 📎 выше
            }
        }
    }
    if (!m_lastError.isEmpty()) {
        c.insertBlock();
        c.insertHtml(QStringLiteral("<p style=\"color:#d13438\">%1</p>").arg(m_lastError.contains(u'<') ? m_lastError : esc(m_lastError)));
    }
    m_liveStart = -1;
    m_liveContinues = lastHeader == u"assistant";
    if (m_busy) {
        c.movePosition(QTextCursor::End);
        m_liveStart = c.position();
        renderLive();
    }
    if (atEnd || m_busy)
        sb->setValue(sb->maximum());
}

void AiChatPage::renderLive()
{
    if (m_liveStart < 0)
        return;
    QScrollBar *sb = m_view->verticalScrollBar();
    const bool atEnd = sb->value() >= sb->maximum() - 8;
    QTextCursor c(m_view->document());
    c.setPosition(qMin(m_liveStart, m_view->document()->characterCount() - 1));
    c.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
    c.removeSelectedText();
    const QString muted = palette().color(QPalette::Disabled, QPalette::Text).name();
    c.insertBlock(QTextBlockFormat(), QTextCharFormat());
    if (!m_live.isEmpty()) {
        if (!m_liveContinues) {
            c.insertHtml(QStringLiteral("<p style=\"margin-top:12px\"><b style=\"color:%1\">%2</b></p>").arg(accentColor().name(), L("ИИ")));
            c.insertBlock(QTextBlockFormat(), QTextCharFormat());
        }
        c.insertMarkdown(m_live);
        c.insertBlock(QTextBlockFormat(), QTextCharFormat());
    }
    c.insertHtml(QStringLiteral("<span style=\"color:%1\">%2</span>")
                     .arg(muted, esc(m_liveTool.isEmpty() ? (m_live.isEmpty() ? L("Думаю…") : QStringLiteral("▍")) : QStringLiteral("⚙ ") + m_liveTool + QStringLiteral("…"))));
    if (atEnd)
        sb->setValue(sb->maximum());
}

// ---------------------------------------------------------------- история

void AiChatPage::newChat()
{
    if (m_busy)
        stop();
    m_messages = QJsonArray();
    m_lastError.clear();
    m_allowAll = false;
    m_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    render();
    emit titleChanged(title());
    focusInput();
}

void AiChatPage::save()
{
    if (m_messages.isEmpty())
        return;
    QFile f(chatsDir() + u'/' + m_id + QStringLiteral(".json"));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return;
    f.write(QJsonDocument(QJsonObject{{QStringLiteral("id"), m_id},
                                      {QStringLiteral("title"), title()},
                                      {QStringLiteral("updated"), QDateTime::currentDateTime().toString(Qt::ISODate)},
                                      {QStringLiteral("messages"), m_messages}})
                .toJson(QJsonDocument::Compact));
}

void AiChatPage::load(const QString &id)
{
    QFile f(chatsDir() + u'/' + id + QStringLiteral(".json"));
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    m_id = id;
    m_messages = o.value(QStringLiteral("messages")).toArray();
    m_lastError.clear();
    m_allowAll = false;
    render();
    emit titleChanged(title());
}

void AiChatPage::showHistoryMenu()
{
    QMenu menu(this);
    QDir d(chatsDir());
    const QFileInfoList files = d.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Time);
    int n = 0;
    for (const QFileInfo &fi : files) {
        if (++n > 30)
            break;
        QFile f(fi.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(f.read(4096).left(4096)).object();
        // заголовок в начале файла; если JSON не уместился — берём имя
        QString title = o.value(QStringLiteral("title")).toString();
        if (title.isEmpty()) {
            f.seek(0);
            title = QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("title")).toString();
        }
        const QString id = fi.completeBaseName();
        QAction *a = menu.addAction(QStringLiteral("%1  ·  %2").arg(title.isEmpty() ? id : title, QLocale().toString(fi.lastModified(), QLocale::ShortFormat)));
        a->setCheckable(true);
        a->setChecked(id == m_id);
        connect(a, &QAction::triggered, this, [this, id] {
            if (m_busy)
                stop();
            load(id);
        });
    }
    if (n == 0)
        menu.addAction(L("История пуста"))->setEnabled(false);
    menu.addSeparator();
    QAction *del = menu.addAction(L("Удалить этот чат"));
    del->setEnabled(QFileInfo::exists(chatsDir() + u'/' + m_id + QStringLiteral(".json")));
    connect(del, &QAction::triggered, this, [this] {
        QFile::remove(chatsDir() + u'/' + m_id + QStringLiteral(".json"));
        newChat();
    });
    makeMenuScrollable(&menu);
    menu.exec(m_history->mapToGlobal(QPoint(0, m_history->height())));
}
