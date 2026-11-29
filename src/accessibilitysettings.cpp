#include "accessibilitysettings.h"

#include "i18n.h"
#include "uiscale.h"

#include <QButtonGroup>
#include <QFormLayout>
#include <QLabel>
#include <QRadioButton>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

AccessibilitySettings::AccessibilitySettings(QWidget *parent)
    : QWidget(parent)
{
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(8);

    m_presets = new QButtonGroup(this);
    for (const QString &id : UiScale::presets() + QStringList{QStringLiteral("custom")}) {
        auto *rb = new QRadioButton(UiScale::presetTitle(id), this);
        rb->setProperty("preset", id);
        m_presets->addButton(rb);
        lay->addWidget(rb);
    }
    connect(m_presets, &QButtonGroup::buttonClicked, this, [this](QAbstractButton *b) {
        const QString id = b->property("preset").toString();
        if (id == u"custom")
            applyCustom();
        else
            UiScale::setPreset(id);
        fill();
    });

    auto *note = new QLabel(L("Размеры меняются сразу. «Как в Проводнике Windows» — просторные строки, вкладки и командная "
                              "панель, как в Windows 11; «Крупно» и «Очень крупно» — для больших мониторов и для тех, "
                              "кому мелко. Любое поле ниже переключает на «Свои размеры»."),
                            this);
    note->setWordWrap(true);
    note->setEnabled(false);
    lay->addWidget(note);

    auto *form = new QFormLayout;
    const auto spin = [this, form](const QString &label, int min, int max, int step, const QString &suffix) {
        auto *s = new QSpinBox(this);
        s->setRange(min, max);
        s->setSingleStep(step);
        s->setSuffix(suffix);
        s->setMaximumWidth(140);
        form->addRow(label, s);
        connect(s, &QSpinBox::valueChanged, this, [this] {
            if (!m_filling)
                m_apply->start();
        });
        return s;
    };
    m_font = spin(L("Размер шрифта:"), 70, 300, 5, QStringLiteral(" %"));
    m_toolbar = spin(L("Значки командной панели:"), 12, 64, 2, QStringLiteral(" px"));
    m_list = spin(L("Значки в списках и меню:"), 12, 48, 2, QStringLiteral(" px"));
    m_tab = spin(L("Высота вкладок:"), 0, 96, 2, QStringLiteral(" px"));
    m_row = spin(L("Высота строк в списках:"), 0, 96, 2, QStringLiteral(" px"));
    m_control = spin(L("Высота полей и кнопок:"), 0, 96, 2, QStringLiteral(" px"));
    m_tile = spin(L("Плитки рабочих областей:"), 28, 96, 2, QStringLiteral(" px"));
    m_tab->setSpecialValueText(L("как в стиле"));
    m_row->setSpecialValueText(L("как в стиле"));
    m_control->setSpecialValueText(L("как в стиле"));
    lay->addLayout(form);

    // Поля меняют стиль всего окна — применяем, когда пользователь перестал крутить
    m_apply = new QTimer(this);
    m_apply->setSingleShot(true);
    m_apply->setInterval(400);
    connect(m_apply, &QTimer::timeout, this, [this] {
        applyCustom();
        fill();
    });
    fill();
}

void AccessibilitySettings::fill()
{
    m_filling = true;
    const QString cur = UiScale::currentPreset();
    for (QAbstractButton *b : m_presets->buttons())
        b->setChecked(b->property("preset").toString() == cur);
    const UiScale::Metrics m = UiScale::current();
    m_font->setValue(m.fontPercent);
    m_toolbar->setValue(m.toolbarIcon);
    m_list->setValue(m.listIcon);
    m_tab->setValue(m.tabHeight);
    m_row->setValue(m.rowHeight);
    m_control->setValue(m.controlHeight);
    m_tile->setValue(m.tileSize);
    m_filling = false;
}

void AccessibilitySettings::applyCustom()
{
    UiScale::Metrics m = UiScale::current();
    m.fontPercent = m_font->value();
    m.toolbarIcon = m_toolbar->value();
    m.listIcon = m_list->value();
    m.tabHeight = m_tab->value();
    m.rowHeight = m_row->value();
    m.controlHeight = m_control->value();
    m.tileSize = m_tile->value();
    m.buttonPadding = qBound(2, m.toolbarIcon / 3 - 1, 12);
    UiScale::setCustom(m);
}
