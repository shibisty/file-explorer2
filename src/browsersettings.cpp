#include "browsersettings.h"

#include "browserview.h"
#include "i18n.h"
#include "uiutil.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include "appsettings.h"
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

BrowserSettings::BrowserSettings(QWidget *parent)
    : QWidget(parent)
{
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(10);

    const QString ver = Browser::runtimeVersion();
    QString state;
    if (!Browser::isSupported())
        state = L("Встроенный браузер доступен только в Windows (Microsoft Edge WebView2).");
    else if (ver.isEmpty())
        state = L("Среда WebView2 Runtime не найдена. <a href=\"https://go.microsoft.com/fwlink/p/?LinkId=2124703\">Скачать</a>");
    else
        state = L("Microsoft Edge WebView2 %1: H.264/AAC, PDF, WebAssembly, расширения Manifest V3.").arg(ver);
    auto *info = new QLabel(state, this);
    info->setOpenExternalLinks(true);
    info->setWordWrap(true);
    lay->addWidget(info);

    // ---- общие
    auto *form = new QFormLayout;
    auto *home = new QLineEdit(AppSettings().value(QStringLiteral("browser/home")).toString(), this);
    home->setPlaceholderText(L("стартовая страница проводника"));
    connect(home, &QLineEdit::editingFinished, this, [home] { AppSettings().setValue(QStringLiteral("browser/home"), home->text().trimmed()); });
    form->addRow(L("Домашняя страница:"), home);
    auto *search = new QLineEdit(AppSettings().value(QStringLiteral("browser/search")).toString(), this);
    search->setPlaceholderText(QStringLiteral("https://www.google.com/search?q=%1"));
    search->setToolTip(L("%1 заменяется поисковым запросом"));
    connect(search, &QLineEdit::editingFinished, this, [search] { AppSettings().setValue(QStringLiteral("browser/search"), search->text().trimmed()); });
    form->addRow(L("Поиск:"), search);

    auto *dl = new QWidget(this);
    auto *dll = new QVBoxLayout(dl);
    dll->setContentsMargins(0, 0, 0, 0);
    auto *group = new QButtonGroup(dl);
    const struct { const char *code; const char *text; } modes[] = {
        {"active", "В открытую папку активной панели"}, {"downloads", "В папку «Загрузки»"}, {"ask", "Спрашивать каждый раз"}};
    for (const auto &m : modes) {
        auto *rb = new QRadioButton(L(m.text), dl);
        rb->setProperty("code", QString::fromLatin1(m.code));
        rb->setChecked(WebApps::downloadMode() == QLatin1String(m.code));
        group->addButton(rb);
        dll->addWidget(rb);
    }
    connect(group, &QButtonGroup::buttonClicked, this,
            [](QAbstractButton *b) { AppSettings().setValue(QStringLiteral("browser/downloads"), b->property("code").toString()); });
    form->addRow(L("Загрузки:"), dl);

    // Двойной щелчок по файлу: своя вкладка или системная программа
    auto *inside = new QWidget(this);
    auto *insl = new QVBoxLayout(inside);
    insl->setContentsMargins(0, 0, 0, 0);
    auto *openInside = new QCheckBox(L("Открывать во вкладке программы, если она умеет показать файл"), inside);
    openInside->setToolTip(L("PDF, картинки, видео, звук, HTML, SVG, текст, JSON, CSV, Markdown. "
                             "Остальные файлы открывает программа, назначенная в системе."));
    openInside->setChecked(WebApps::openInsideEnabled());
    insl->addWidget(openInside);
    auto *outside = new QLineEdit(AppSettings().value(QStringLiteral("browser/openOutside")).toString(), inside);
    outside->setPlaceholderText(L("всегда системной программой, например: mp4, mkv, docx"));
    outside->setEnabled(openInside->isChecked());
    insl->addWidget(outside);
    connect(openInside, &QCheckBox::toggled, this, [outside](bool on) {
        AppSettings().setValue(QStringLiteral("browser/openInside"), on);
        outside->setEnabled(on);
    });
    connect(outside, &QLineEdit::editingFinished, this,
            [outside] { AppSettings().setValue(QStringLiteral("browser/openOutside"), outside->text().trimmed()); });
    form->addRow(L("Двойной щелчок:"), inside);
    lay->addLayout(form);

    const auto heading = [&](const QString &text) {
        auto *l = new QLabel(QStringLiteral("<b>%1</b>").arg(text.toHtmlEscaped()), this);
        lay->addWidget(l);
    };
    const auto buttons = [&](QList<QPair<QString, std::function<void()>>> items) {
        auto *row = new QHBoxLayout;
        for (auto &it : items) {
            auto *b = new QPushButton(it.first, this);
            connect(b, &QPushButton::clicked, this, it.second);
            row->addWidget(b);
        }
        row->addStretch(1);
        lay->addLayout(row);
    };

    // ---- расширения
    heading(L("Расширения"));
    auto *extNote = new QLabel(L("Распакованные расширения (папка с manifest.json, Manifest V3 или V2). Встроенного магазина нет: "
                                 "кнопки расширений — в меню «Расширения» (значок пазла) на панели браузера."), this);
    extNote->setWordWrap(true);
    extNote->setEnabled(false);
    lay->addWidget(extNote);
    m_exts = new QTreeWidget(this);
    m_exts->setHeaderLabels({L("Расширение"), L("Версия"), L("Папка")});
    m_exts->setRootIsDecorated(false);
    m_exts->setMinimumHeight(130);
    m_exts->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    lay->addWidget(m_exts);
    connect(m_exts, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int col) {
        if (m_filling || col != 0)
            return;
        QVector<BrowserExtension> list = WebApps::extensions();
        const int i = m_exts->indexOfTopLevelItem(item);
        if (i < 0 || i >= list.size())
            return;
        list[i].enabled = item->checkState(0) == Qt::Checked;
        WebApps::setExtensions(list);
        Browser::applySettings();
    });
    buttons({{L("Добавить папку…"), [this] { addExtension(); }},
             {L("Перезагрузить"), [this] { reloadSelectedExtension(); }},
             {L("Удалить"), [this] { removeExtension(); }}});
    m_extStatus = new QLabel(this);
    m_extStatus->setWordWrap(true);
    lay->addWidget(m_extStatus);
    connect(Browser::events(), &Browser::Events::extensionsChanged, this, &BrowserSettings::reloadExtensions);
    connect(Browser::events(), &Browser::Events::extensionError, this, [this](const QString &path, const QString &text) {
        m_extStatus->setText(path.isEmpty() ? text : QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(path), text));
    });

    // ---- веб-приложения
    heading(L("Веб-приложения"));
    auto *appNote = new QLabel(L("Свои HTML/JS/WASM-приложения из локальной папки: просмотр 3D-моделей, редактор документов, переводчик, OCR. "
                                 "Открываются из меню файла «Открыть в веб-приложении»; файл передаётся параметром ?file=, "
                                 "сохранение — через window.explorer (см. README)."), this);
    appNote->setWordWrap(true);
    appNote->setEnabled(false);
    lay->addWidget(appNote);
    m_apps = new QTreeWidget(this);
    m_apps->setHeaderLabels({L("Приложение"), L("Типы файлов"), L("Папка")});
    m_apps->setRootIsDecorated(false);
    m_apps->setMinimumHeight(110);
    m_apps->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    lay->addWidget(m_apps);
    connect(m_apps, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it) { editApp(m_apps->indexOfTopLevelItem(it)); });
    buttons({{L("Добавить…"), [this] { editApp(-1); }},
             {L("Изменить…"), [this] {
                  if (m_apps->currentItem())
                      editApp(m_apps->indexOfTopLevelItem(m_apps->currentItem()));
              }},
             {L("Удалить"), [this] { removeApp(); }}});

    reloadExtensions();
    reloadApps();
}

void BrowserSettings::reloadExtensions()
{
    m_filling = true;
    const int cur = m_exts->currentItem() ? m_exts->indexOfTopLevelItem(m_exts->currentItem()) : -1;
    m_exts->clear();
    for (const BrowserExtension &e : WebApps::extensions()) {
        auto *it = new QTreeWidgetItem(m_exts, {e.name, e.version, QDir::toNativeSeparators(e.path)});
        it->setIcon(0, e.icon());
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(0, e.enabled ? Qt::Checked : Qt::Unchecked);
        it->setToolTip(0, e.id.isEmpty() ? L("Будет установлено при открытии браузера") : QStringLiteral("ID: ") + e.id);
    }
    if (cur >= 0 && cur < m_exts->topLevelItemCount())
        m_exts->setCurrentItem(m_exts->topLevelItem(cur));
    m_filling = false;
}

void BrowserSettings::reloadApps()
{
    m_apps->clear();
    for (const WebApp &a : WebApps::apps()) {
        auto *it = new QTreeWidgetItem(m_apps, {a.name, a.types.join(QStringLiteral(", ")), QDir::toNativeSeparators(a.folder)});
        if (a.openByDefault)
            it->setToolTip(1, L("Открывается двойным щелчком"));
    }
}

void BrowserSettings::addExtension()
{
    const QString dir = QFileDialog::getExistingDirectory(this, L("Папка распакованного расширения"));
    if (dir.isEmpty())
        return;
    BrowserExtension e;
    e.path = QDir::cleanPath(dir);
    QString err;
    if (!e.readManifest(&err)) {
        QMessageBox::warning(this, L("Расширения"), L("В папке нет manifest.json."));
        return;
    }
    QVector<BrowserExtension> list = WebApps::extensions();
    for (const BrowserExtension &x : list) {
        if (QDir::cleanPath(x.path).compare(e.path, Qt::CaseInsensitive) == 0) {
            QMessageBox::information(this, L("Расширения"), L("Это расширение уже добавлено."));
            return;
        }
    }
    list << e;
    WebApps::setExtensions(list);
    m_extStatus->setText(L("Расширение «%1» будет установлено в открытые вкладки браузера (или при следующем открытии).").arg(e.name));
    reloadExtensions();
    Browser::applySettings();
}

void BrowserSettings::removeExtension()
{
    QTreeWidgetItem *it = m_exts->currentItem();
    if (!it)
        return;
    QVector<BrowserExtension> list = WebApps::extensions();
    const int i = m_exts->indexOfTopLevelItem(it);
    if (i < 0 || i >= list.size())
        return;
    list.remove(i);
    WebApps::setExtensions(list);
    reloadExtensions();
    Browser::applySettings();
}

void BrowserSettings::reloadSelectedExtension()
{
    QTreeWidgetItem *it = m_exts->currentItem();
    if (!it)
        return;
    const QVector<BrowserExtension> list = WebApps::extensions();
    const int i = m_exts->indexOfTopLevelItem(it);
    if (i < 0 || i >= list.size())
        return;
    m_extStatus->setText(L("Перезагрузка «%1»…").arg(list[i].name));
    Browser::reloadExtension(list[i].path);
}

void BrowserSettings::editApp(int index)
{
    QVector<WebApp> list = WebApps::apps();
    WebApp a = index >= 0 && index < list.size() ? list[index] : WebApp();
    WebAppDialog dlg(a, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    WebApp edited = dlg.app();
    if (edited.id.isEmpty())
        edited.id = WebApps::makeId(edited.name, list);
    if (index >= 0 && index < list.size())
        list[index] = edited;
    else
        list << edited;
    WebApps::setApps(list);
    reloadApps();
    Browser::applySettings();
}

void BrowserSettings::removeApp()
{
    QTreeWidgetItem *it = m_apps->currentItem();
    if (!it)
        return;
    QVector<WebApp> list = WebApps::apps();
    const int i = m_apps->indexOfTopLevelItem(it);
    if (i < 0 || i >= list.size())
        return;
    list.remove(i);
    WebApps::setApps(list);
    reloadApps();
    Browser::applySettings();
}

// ---------------------------------------------------------------- диалог веб-приложения

WebAppDialog::WebAppDialog(const WebApp &app, QWidget *parent)
    : QDialog(parent)
    , m_app(app)
{
    setWindowTitle(app.id.isEmpty() ? L("Новое веб-приложение") : L("Веб-приложение"));
    auto *form = new QFormLayout(this);
    m_name = new QLineEdit(app.name, this);
    m_name->setPlaceholderText(L("Просмотр 3D"));
    form->addRow(L("Название:"), m_name);

    auto *folderRow = new QHBoxLayout;
    m_folder = new QLineEdit(QDir::toNativeSeparators(app.folder), this);
    auto *browse = new QToolButton(this);
    browse->setText(QStringLiteral("…"));
    connect(browse, &QToolButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, L("Папка приложения"), m_folder->text());
        if (!d.isEmpty()) {
            m_folder->setText(QDir::toNativeSeparators(d));
            if (m_name->text().isEmpty())
                m_name->setText(QFileInfo(d).fileName());
        }
    });
    folderRow->addWidget(m_folder, 1);
    folderRow->addWidget(browse);
    form->addRow(L("Папка:"), folderRow);

    m_entry = new QLineEdit(app.entry, this);
    form->addRow(L("Стартовая страница:"), m_entry);
    m_types = new QLineEdit(app.types.join(QStringLiteral(", ")), this);
    m_types->setPlaceholderText(QStringLiteral("glb, gltf, stl, obj"));
    form->addRow(L("Типы файлов:"), m_types);
    m_default = new QCheckBox(L("Открывать такие файлы двойным щелчком"), this);
    m_default->setChecked(app.openByDefault);
    form->addRow(QString(), m_default);

    auto *hint = new QLabel(L("Адрес приложения: https://<имя>.apps.explorer.example/. Файл придёт в параметре ?file= "
                              "(обычный URL, читается через fetch)."), this);
    hint->setWordWrap(true);
    hint->setEnabled(false);
    form->addRow(hint);

    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(bb, &QDialogButtonBox::accepted, this, &WebAppDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    form->addRow(bb);
    resize(560, sizeHint().height());
}

void WebAppDialog::accept()
{
    const QString folder = QDir::fromNativeSeparators(m_folder->text().trimmed());
    if (m_name->text().trimmed().isEmpty() || !QFileInfo(folder).isDir()) {
        QMessageBox::warning(this, windowTitle(), L("Укажите название и существующую папку."));
        return;
    }
    QString entry = m_entry->text().trimmed();
    if (entry.isEmpty())
        entry = QStringLiteral("index.html");
    if (!QFileInfo::exists(QDir(folder).filePath(entry.section(u'?', 0, 0)))) {
        if (QMessageBox::question(this, windowTitle(), L("Файл %1 не найден в папке. Всё равно сохранить?").arg(entry)) != QMessageBox::Yes)
            return;
    }
    m_app.name = m_name->text().trimmed();
    m_app.folder = folder;
    m_app.entry = entry;
    m_app.types.clear();
    for (QString t : m_types->text().split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts)) {
        while (t.startsWith(u'.') || t.startsWith(u'*'))
            t.remove(0, 1);
        if (!t.isEmpty())
            m_app.types << t.toLower();
    }
    m_app.openByDefault = m_default->isChecked();
    QDialog::accept();
}

WebApp WebAppDialog::app() const
{
    return m_app;
}
