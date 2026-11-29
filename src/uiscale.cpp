#include "uiscale.h"

#include "appsettings.h"
#include "i18n.h"
#include "uiutil.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QFont>
#include <QLineEdit>
#include <QListView>
#include <QProxyStyle>
#include <QStyleFactory>
#include <QStyleOption>
#include <QTabBar>
#include <QToolBar>
#include <QToolButton>
#include <QWidget>

namespace UiScale {

namespace {

Metrics g_metrics;
bool g_loaded = false;
QFont g_baseFont;
bool g_haveBaseFont = false;

class ScaleStyle : public QProxyStyle
{
public:
    explicit ScaleStyle(QStyle *base)
        : QProxyStyle(base)
    {
    }

    int pixelMetric(PixelMetric pm, const QStyleOption *opt, const QWidget *w) const override
    {
        switch (pm) {
        case PM_ToolBarIconSize:
            return g_metrics.toolbarIcon;
        case PM_SmallIconSize:
        case PM_TabBarIconSize:
        case PM_ListViewIconSize:
            return g_metrics.listIcon;
        default:
            return QProxyStyle::pixelMetric(pm, opt, w);
        }
    }

    int styleHint(StyleHint hint, const QStyleOption *opt, const QWidget *w, QStyleHintReturn *ret) const override
    {
        if (hint == SH_Menu_Scrollable)
            return 1; // длинные меню прокручиваются
        return QProxyStyle::styleHint(hint, opt, w, ret);
    }

    QSize sizeFromContents(ContentsType type, const QStyleOption *opt, const QSize &size, const QWidget *w) const override
    {
        QSize s = QProxyStyle::sizeFromContents(type, opt, size, w);
        switch (type) {
        case CT_TabBarTab:
            if (g_metrics.tabHeight > 0) {
                const auto *bar = qobject_cast<const QTabBar *>(w);
                const bool vertical = bar && (bar->shape() == QTabBar::RoundedWest || bar->shape() == QTabBar::RoundedEast
                                              || bar->shape() == QTabBar::TriangularWest || bar->shape() == QTabBar::TriangularEast);
                if (vertical)
                    s.setWidth(qMax(s.width(), g_metrics.tabHeight));
                else {
                    s.setHeight(qMax(s.height(), g_metrics.tabHeight));
                    s.rwidth() += g_metrics.buttonPadding * 2;
                }
            }
            break;
        case CT_ItemViewItem:
            if (g_metrics.rowHeight > 0) {
                const auto *lv = qobject_cast<const QListView *>(w);
                if (!(lv && lv->viewMode() == QListView::IconMode))
                    s.setHeight(qMax(s.height(), g_metrics.rowHeight));
            }
            break;
        case CT_ToolButton:
            if (w && qobject_cast<const QToolBar *>(w->parentWidget())) {
                s.setHeight(qMax(s.height(), g_metrics.toolbarIcon + g_metrics.buttonPadding * 2 + 4));
                s.rwidth() += g_metrics.buttonPadding;
            }
            break;
        case CT_HeaderSection:
            if (g_metrics.rowHeight > 0)
                s.setHeight(qMax(s.height(), g_metrics.rowHeight - 2));
            break;
        case CT_MenuItem:
            if (g_metrics.rowHeight > 0) {
                const auto *mi = qstyleoption_cast<const QStyleOptionMenuItem *>(opt);
                if (mi && mi->menuItemType != QStyleOptionMenuItem::Separator)
                    s.setHeight(qMax(s.height(), g_metrics.rowHeight - 2));
            }
            break;
        case CT_LineEdit:
        case CT_ComboBox:
        case CT_PushButton:
            if (g_metrics.controlHeight > 0)
                s.setHeight(qMax(s.height(), g_metrics.controlHeight));
            break;
        default:
            break;
        }
        return s;
    }
};

void ensureLoaded()
{
    if (g_loaded)
        return;
    g_loaded = true;
    AppSettings s;
    const QString preset = s.value(QStringLiteral("accessibility/preset"), QStringLiteral("explorer")).toString();
    if (preset == u"custom") {
        Metrics d = presetMetrics(QStringLiteral("explorer"));
        Metrics m;
        m.fontPercent = s.value(QStringLiteral("accessibility/fontPercent"), d.fontPercent).toInt();
        m.toolbarIcon = s.value(QStringLiteral("accessibility/toolbarIcon"), d.toolbarIcon).toInt();
        m.listIcon = s.value(QStringLiteral("accessibility/listIcon"), d.listIcon).toInt();
        m.tabHeight = s.value(QStringLiteral("accessibility/tabHeight"), d.tabHeight).toInt();
        m.rowHeight = s.value(QStringLiteral("accessibility/rowHeight"), d.rowHeight).toInt();
        m.controlHeight = s.value(QStringLiteral("accessibility/controlHeight"), d.controlHeight).toInt();
        m.buttonPadding = s.value(QStringLiteral("accessibility/buttonPadding"), d.buttonPadding).toInt();
        m.tileSize = s.value(QStringLiteral("accessibility/tileSize"), d.tileSize).toInt();
        // разумные пределы — чтобы ошибка в settings.ini не сломала окно
        m.fontPercent = qBound(70, m.fontPercent, 300);
        m.toolbarIcon = qBound(12, m.toolbarIcon, 64);
        m.listIcon = qBound(12, m.listIcon, 48);
        m.tabHeight = qBound(0, m.tabHeight, 96);
        m.rowHeight = qBound(0, m.rowHeight, 96);
        m.controlHeight = qBound(0, m.controlHeight, 96);
        m.buttonPadding = qBound(0, m.buttonPadding, 24);
        m.tileSize = qBound(28, m.tileSize, 96);
        g_metrics = m;
    } else {
        g_metrics = presetMetrics(preset);
    }
}

} // namespace

QStringList presets()
{
    return {QStringLiteral("compact"), QStringLiteral("explorer"), QStringLiteral("large"), QStringLiteral("xlarge")};
}

QString presetTitle(const QString &id)
{
    if (id == u"compact")
        return L("Компактно");
    if (id == u"large")
        return L("Крупно");
    if (id == u"xlarge")
        return L("Очень крупно");
    if (id == u"custom")
        return L("Свои размеры");
    return L("Как в Проводнике Windows");
}

Metrics presetMetrics(const QString &id)
{
    Metrics m;
    if (id == u"compact") {
        m.fontPercent = 100;
        m.toolbarIcon = 16;
        m.listIcon = 16;
        m.tabHeight = 0;
        m.rowHeight = 22;
        m.controlHeight = 0;
        m.buttonPadding = 2;
        m.tileSize = 34;
    } else if (id == u"large") {
        m.fontPercent = 125;
        m.toolbarIcon = 24;
        m.listIcon = 20;
        m.tabHeight = 44;
        m.rowHeight = 38;
        m.controlHeight = 40;
        m.buttonPadding = 8;
        m.tileSize = 48;
    } else if (id == u"xlarge") {
        m.fontPercent = 150;
        m.toolbarIcon = 32;
        m.listIcon = 24;
        m.tabHeight = 52;
        m.rowHeight = 46;
        m.controlHeight = 48;
        m.buttonPadding = 10;
        m.tileSize = 58;
    } else { // explorer
        m.fontPercent = 110;
        m.toolbarIcon = 20;
        m.listIcon = 16;
        m.tabHeight = 38;
        m.rowHeight = 30;
        m.controlHeight = 34;
        m.buttonPadding = 6;
        m.tileSize = 40;
    }
    return m;
}

QString currentPreset()
{
    return AppSettings().value(QStringLiteral("accessibility/preset"), QStringLiteral("explorer")).toString();
}

Metrics current()
{
    ensureLoaded();
    return g_metrics;
}

void setPreset(const QString &id)
{
    AppSettings().setValue(QStringLiteral("accessibility/preset"), id);
    g_metrics = presetMetrics(id);
    g_loaded = true;
    apply();
}

void setCustom(const Metrics &m)
{
    AppSettings s;
    s.setValue(QStringLiteral("accessibility/preset"), QStringLiteral("custom"));
    s.setValue(QStringLiteral("accessibility/fontPercent"), m.fontPercent);
    s.setValue(QStringLiteral("accessibility/toolbarIcon"), m.toolbarIcon);
    s.setValue(QStringLiteral("accessibility/listIcon"), m.listIcon);
    s.setValue(QStringLiteral("accessibility/tabHeight"), m.tabHeight);
    s.setValue(QStringLiteral("accessibility/rowHeight"), m.rowHeight);
    s.setValue(QStringLiteral("accessibility/controlHeight"), m.controlHeight);
    s.setValue(QStringLiteral("accessibility/buttonPadding"), m.buttonPadding);
    s.setValue(QStringLiteral("accessibility/tileSize"), m.tileSize);
    g_metrics = m;
    g_loaded = true;
    apply();
}

QStyle *makeStyle(const QString &baseStyleName)
{
    ensureLoaded();
    QStyle *base = QStyleFactory::create(baseStyleName);
    if (!base)
        base = QStyleFactory::create(QStringLiteral("Fusion"));
    return new ScaleStyle(base);
}

void apply()
{
    ensureLoaded();
    if (!g_haveBaseFont) {
        g_baseFont = QApplication::font();
        g_haveBaseFont = true;
    }
    QFont f = g_baseFont;
    if (f.pointSizeF() > 0)
        f.setPointSizeF(g_baseFont.pointSizeF() * g_metrics.fontPercent / 100.0);
    else if (f.pixelSize() > 0)
        f.setPixelSize(qRound(g_baseFont.pixelSize() * g_metrics.fontPercent / 100.0));
    QApplication::setFont(f);
    // Новый стиль с теми же размерами: Qt заново измерит все виджеты
    QApplication::setStyle(makeStyle(baseStyleName()));
    refreshBackground();
    emit notifier()->changed();
}

Notifier *notifier()
{
    static Notifier *n = new Notifier;
    return n;
}

} // namespace UiScale
