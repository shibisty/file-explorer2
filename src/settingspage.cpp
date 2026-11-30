#include "settingspage.h"
#include "aisettings.h"
#include "historydialog.h"
#include "accessibilitysettings.h"

#include "archive.h"
#include "browsersettings.h"
#include "browserview.h"
#include "i18n.h"
#include "uiutil.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDir>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include "appsettings.h"
#include <QVBoxLayout>

SettingsPage::SettingsPage(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("SettingsPage"));
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    outer->addWidget(scroll);

    auto *page = new QWidget(scroll);
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(32, 24, 32, 24);
    lay->setSpacing(16);
    scroll->setWidget(page);

    auto *title = new QLabel(L("Настройки"), page);
    QFont tf = title->font();
    tf.setPointSizeF(tf.pointSizeF() * 1.8);
    tf.setBold(true);
    title->setFont(tf);
    lay->addWidget(title);

    const auto section = [&](const QString &name) {
        auto *l = new QLabel(name, page);
        QFont f = l->font();
        f.setPointSizeF(f.pointSizeF() * 1.2);
        f.setBold(true);
        l->setFont(f);
        lay->addWidget(l);
    };

    // ---- язык
    section(L("Язык"));
    auto *lang = new QComboBox(page);
    lang->addItem(QStringLiteral("Русский"), QStringLiteral("ru"));
    lang->addItem(QStringLiteral("English"), QStringLiteral("en"));
    lang->setCurrentIndex(I18n::language() == Lang::En ? 1 : 0);
    lang->setMaximumWidth(300);
    lay->addWidget(lang);
    auto *langNote = new QLabel(L("Язык меняется после перезапуска программы."), page);
    langNote->setEnabled(false);
    lay->addWidget(langNote);
    connect(lang, &QComboBox::currentIndexChanged, this, [this, lang] {
        const QString code = lang->currentData().toString();
        AppSettings().setValue(QStringLiteral("language"), code);
        // Вопрос — на выбранном языке
        const Lang old = I18n::language();
        I18n::setLanguage(I18n::fromCode(code));
        const QString q = L("Перезапустить программу сейчас, чтобы сменить язык?");
        const QString t = L("Язык");
        I18n::setLanguage(old);
        if (QMessageBox::question(this, t, q) == QMessageBox::Yes)
            emit restartRequested();
    });

    // ---- тема
    section(L("Тема"));
    auto *themes = new QButtonGroup(this);
    const struct { const char *code; const char *name; } items[] = {
        {"system", "Как в Windows"}, {"light", "Светлая"}, {"dark", "Тёмная"}};
    const QString current = currentThemeSetting();
    for (const auto &it : items) {
        auto *rb = new QRadioButton(L(it.name), page);
        rb->setProperty("code", QString::fromLatin1(it.code));
        rb->setChecked(current == QLatin1String(it.code));
        themes->addButton(rb);
        lay->addWidget(rb);
    }
    connect(themes, &QButtonGroup::buttonClicked, this, [](QAbstractButton *b) {
        const QString code = b->property("code").toString();
        AppSettings().setValue(QStringLiteral("theme"), code);
        applyTheme(code);
        Browser::applyColorScheme();
    });

    // ---- специальные возможности
    section(L("Специальные возможности"));
    lay->addWidget(new AccessibilitySettings(page));

    // ---- браузер
    section(L("Браузер"));
    lay->addWidget(new BrowserSettings(page));

    // ---- история версий файлов
    section(L("История версий"));
    lay->addWidget(new HistorySettings(page));

    // ---- ИИ и MCP
    section(L("ИИ"));
    lay->addWidget(new AiSettings(page));

    // ---- сведения
    section(L("О программе"));
    QString archiver;
    if (!ArchiveTool::sevenZip().isEmpty())
        archiver = L("7-Zip: %1").arg(QDir::toNativeSeparators(ArchiveTool::sevenZip()));
    else if (!ArchiveTool::tar().isEmpty())
        archiver = L("tar: %1 (для RAR и 7z лучше установить 7-Zip)").arg(QDir::toNativeSeparators(ArchiveTool::tar()));
    else
        archiver = L("не найден — установите 7-Zip, чтобы открывать архивы");
    auto *about = new QLabel(L("Проводник 2.0 · Qt %1").arg(QString::fromLatin1(qVersion())) + QStringLiteral("\n") + L("Архиватор: %1").arg(archiver), page);
    about->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lay->addWidget(about);
    lay->addStretch(1);
}
