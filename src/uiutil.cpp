#include "uiutil.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QMenu>
#include <QProxyStyle>
#include <QFontDatabase>
#include <QIconEngine>
#include <QLocale>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include "appsettings.h"
#include "uiscale.h"
#include <QWidget>
#include <QImage>
#ifdef Q_OS_WIN
#  include <windows.h>
#  include <dwmapi.h>
#  include <shellapi.h>
#endif
#include <QStyleFactory>
#include <QStyleHints>
#include <QTimer>

namespace {
QString iconFontFamily()
{
    static const QString family = [] {
        const QStringList fams = QFontDatabase::families();
        for (const char *f : {"Segoe Fluent Icons", "Segoe MDL2 Assets"}) {
            if (fams.contains(QString::fromLatin1(f)))
                return QString::fromLatin1(f);
        }
        return QString();
    }();
    return family;
}

class GlyphIconEngine : public QIconEngine
{
public:
    GlyphIconEngine(const QString &family, ushort code, const QColor &accent)
        : m_family(family), m_code(code), m_accent(accent) {}

    void paint(QPainter *p, const QRect &rect, QIcon::Mode mode, QIcon::State) override
    {
        const QPalette pal = QApplication::palette();
        QColor c = m_accent.isValid() ? m_accent : pal.color(QPalette::WindowText);
        if (mode == QIcon::Disabled)
            c = pal.color(QPalette::Disabled, QPalette::WindowText);
        else if (mode == QIcon::Selected && !m_accent.isValid())
            c = pal.color(QPalette::HighlightedText);
        p->save();
        p->setRenderHint(QPainter::TextAntialiasing);
        QFont f(m_family);
        f.setPixelSize(qMax(8, int(qMin(rect.width(), rect.height()) * 0.8)));
        p->setFont(f);
        p->setPen(c);
        p->drawText(rect, Qt::AlignCenter, QString(QChar(m_code)));
        p->restore();
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal scale) override
    {
        QPixmap pm(size * scale);
        pm.fill(Qt::transparent);
        {
            QPainter p(&pm);
            paint(&p, QRect(QPoint(0, 0), pm.size()), mode, state);
        }
        pm.setDevicePixelRatio(scale);
        return pm;
    }

    QIconEngine *clone() const override { return new GlyphIconEngine(m_family, m_code, m_accent); }
    QString key() const override { return QStringLiteral("glyph"); }

private:
    QString m_family;
    ushort m_code;
    QColor m_accent;
};

QPalette darkPalette()
{
    QPalette p;
    const QColor window(32, 32, 32), base(25, 25, 25), alt(40, 40, 40), text(235, 235, 235), dis(130, 130, 130);
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, alt);
    p.setColor(QPalette::ToolTipBase, alt);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, dis);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, QColor(45, 45, 45));
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, Qt::red);
    p.setColor(QPalette::Highlight, QColor(0, 120, 212));
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::Link, QColor(96, 165, 250));
    p.setColor(QPalette::Light, QColor(60, 60, 60));
    p.setColor(QPalette::Midlight, QColor(52, 52, 52));
    p.setColor(QPalette::Mid, QColor(40, 40, 40));
    p.setColor(QPalette::Dark, QColor(20, 20, 20));
    p.setColor(QPalette::Shadow, Qt::black);
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, dis);
    return p;
}
} // namespace

QPalette darkPaletteForUnify() { return darkPalette(); }

// Глифы Segoe → имена значков freedesktop (их же Qt 6.7+ в macOS показывает через SF Symbols)
static const QHash<ushort, QStringList> &themeNames()
{
    static const QHash<ushort, QStringList> h = {
        {0xE710, {QStringLiteral("list-add")}},
        {0xE76B, {QStringLiteral("go-previous"), QStringLiteral("arrow-left")}},
        {0xE76C, {QStringLiteral("go-next"), QStringLiteral("arrow-right")}},
        {0xE99A, {QStringLiteral("im-user"), QStringLiteral("dialog-messages"), QStringLiteral("user-available"), QStringLiteral("help-about")}},
        {0xE81C, {QStringLiteral("document-open-recent"), QStringLiteral("appointment-new")}},
        {0xE8AB, {QStringLiteral("vcs-branch"), QStringLiteral("git"), QStringLiteral("view-refresh")}},
        {0xE8F4, {QStringLiteral("folder-new")}},
        {0xE713, {QStringLiteral("configure"), QStringLiteral("preferences-system"), QStringLiteral("document-properties")}},
        {0xE774, {QStringLiteral("internet-web-browser"), QStringLiteral("applications-internet"), QStringLiteral("web-browser")}},
        {0xE756, {QStringLiteral("utilities-terminal"), QStringLiteral("terminal"), QStringLiteral("system-run")}},
        {0xE72C, {QStringLiteral("view-refresh")}},
        {0xE968, {QStringLiteral("network-server"), QStringLiteral("network-workgroup"), QStringLiteral("network-wired")}},
        {0xE946, {QStringLiteral("help-about"), QStringLiteral("dialog-information")}},
        {0xE943, {QStringLiteral("text-x-script"), QStringLiteral("applications-development"), QStringLiteral("code-context")}},
        {0xE8C8, {QStringLiteral("edit-copy")}},
        {0xE8C6, {QStringLiteral("edit-cut")}},
        {0xE77F, {QStringLiteral("edit-paste")}},
        {0xE74D, {QStringLiteral("edit-delete"), QStringLiteral("user-trash")}},
        {0xE8AC, {QStringLiteral("edit-rename"), QStringLiteral("document-edit"), QStringLiteral("edit-entry")}},
        {0xE8A9, {QStringLiteral("view-split-left-right"), QStringLiteral("view-dual"), QStringLiteral("view-split")}},
        {0xE836, {QStringLiteral("network-connect"), QStringLiteral("network-workgroup"), QStringLiteral("network-server")}},
        {0xE80F, {QStringLiteral("go-home"), QStringLiteral("user-home")}},
        {0xE753, {QStringLiteral("folder-cloud"), QStringLiteral("cloud"), QStringLiteral("network-server")}},
        {0xE74A, {QStringLiteral("go-up")}},
        {0xE72B, {QStringLiteral("go-previous")}},
        {0xE72A, {QStringLiteral("go-next")}},
        {0xE721, {QStringLiteral("edit-find"), QStringLiteral("system-search")}},
        {0xE71D, {QStringLiteral("applications-other"), QStringLiteral("view-app-grid")}},
        {0xE711, {QStringLiteral("process-stop"), QStringLiteral("window-close")}},
        {0xEA86, {QStringLiteral("preferences-plugin"), QStringLiteral("application-x-addon"), QStringLiteral("plugins")}},
        {0xE712, {QStringLiteral("overflow-menu"), QStringLiteral("view-more-horizontal"), QStringLiteral("open-menu"), QStringLiteral("application-menu")}},
        {0xE8EF, {QStringLiteral("view-list-details"), QStringLiteral("view-list-text")}},
        {0xEA37, {QStringLiteral("view-list-text"), QStringLiteral("view-list"), QStringLiteral("view-list-compact")}},
        {0xE80A, {QStringLiteral("view-list-icons"), QStringLiteral("view-grid")}},
        {0xE739, {QStringLiteral("view-list-icons"), QStringLiteral("view-grid")}},
        {0xE72E, {QStringLiteral("object-locked"), QStringLiteral("system-lock-screen"), QStringLiteral("changes-prevent")}},
        {0xE7FC, {QStringLiteral("applications-games"), QStringLiteral("input-gaming")}},
        {0xF158, {QStringLiteral("applications-graphics"), QStringLiteral("blender"), QStringLiteral("draw-cuboid")}},
        {0xEE94, {QStringLiteral("server-database"), QStringLiteral("office-database"), QStringLiteral("database")}},
        {0xE790, {QStringLiteral("applications-graphics"), QStringLiteral("image-x-generic")}},
        {0xE8B2, {QStringLiteral("applications-multimedia"), QStringLiteral("video-x-generic")}},
        {0xE8A5, {QStringLiteral("applications-office"), QStringLiteral("x-office-document")}},
        {0xE8BD, {QStringLiteral("internet-chat"), QStringLiteral("applications-chat"), QStringLiteral("mail-message")}},
        {0xE912, {QStringLiteral("applications-system"), QStringLiteral("applications-utilities"), QStringLiteral("preferences-system")}},
        {0xE91B, {QStringLiteral("view-preview"), QStringLiteral("view-list-icons"), QStringLiteral("view-grid")}},
    };
    return h;
}

QIcon glyphIcon(ushort code, QStyle::StandardPixmap fallback, const QColor &accent)
{
#ifdef Q_OS_WIN
    // Windows: шрифт значков системы — те же глифы, что в Проводнике
    const QString family = iconFontFamily();
    if (!family.isEmpty())
        return QIcon(new GlyphIconEngine(family, code, accent));
#else
    Q_UNUSED(accent)
#endif
    for (const QString &name : themeNames().value(code)) {
        if (QIcon::hasThemeIcon(name))
            return QIcon::fromTheme(name);
    }
#ifndef Q_OS_WIN
    // Шрифт Segoe мог оказаться и здесь (например, перенесён вручную)
    const QString family = iconFontFamily();
    if (!family.isEmpty())
        return QIcon(new GlyphIconEngine(family, code, accent));
#endif
    return qApp->style()->standardIcon(fallback);
}

QColor accentColor()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    return QGuiApplication::palette().color(QPalette::Accent);
#else
    return QGuiApplication::palette().color(QPalette::Highlight);
#endif
}

namespace {
// Прокрутка длинного меню через подсказку стиля: вид меню остаётся системным
class ScrollableMenuStyle : public QProxyStyle
{
public:
    explicit ScrollableMenuStyle(const QString &key) : QProxyStyle(key) {}
    int styleHint(StyleHint hint, const QStyleOption *opt, const QWidget *w, QStyleHintReturn *ret) const override
    {
        if (hint == SH_Menu_Scrollable)
            return 1;
        return QProxyStyle::styleHint(hint, opt, w, ret);
    }
};
} // namespace

void makeMenuScrollable(QMenu *menu)
{
    if (qobject_cast<QProxyStyle *>(qApp->style()))
        return; // стиль размеров (UiScale) уже прокручивает длинные меню
    auto *st = new ScrollableMenuStyle(baseStyleName());
    st->setParent(menu);
    menu->setStyle(st);
}

static bool g_ownIconTheme = false; // тему значков выбрали мы, а не рабочий стол

// breeze ↔ breeze-dark по теме программы
static void syncIconThemeVariant()
{
    if (!g_ownIconTheme)
        return;
    QString name = QIcon::themeName();
    const bool dark = isDarkTheme();
    if (name.endsWith(QLatin1String("-dark")) && !dark)
        name.chop(5);
    else if (!name.endsWith(QLatin1String("-dark")) && dark)
        name += QStringLiteral("-dark");
    else
        return;
    for (const QString &d : QIcon::themeSearchPaths()) {
        if (QFileInfo::exists(d + u'/' + name + QStringLiteral("/index.theme"))) {
            QIcon::setThemeName(name);
            return;
        }
    }
}

void setupIconTheme()
{
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    // На рабочем столе тему задаёт платформа (GNOME, KDE…); без неё — первая найденная
    QIcon::setFallbackThemeName(QStringLiteral("hicolor"));
    const QString cur = QIcon::themeName();
    if (!cur.isEmpty() && cur != QLatin1String("hicolor"))
        return;
    QStringList dirs = QIcon::themeSearchPaths();
    dirs << QStringLiteral("/usr/share/icons") << QDir::homePath() + QStringLiteral("/.local/share/icons");
    for (const char *name : {"breeze", "Adwaita", "Papirus", "Yaru", "elementary", "gnome", "oxygen"}) {
        for (const QString &d : std::as_const(dirs)) {
            if (QFileInfo::exists(d + u'/' + QString::fromLatin1(name) + QStringLiteral("/index.theme"))) {
                QIcon::setThemeName(QString::fromLatin1(name));
                g_ownIconTheme = true;
                return;
            }
        }
    }
#endif
}

QString humanCount(qint64 n)
{
    return QLocale::system().toString(n);
}

QString currentThemeSetting()
{
    return AppSettings().value(QStringLiteral("theme"), QStringLiteral("system")).toString();
}

bool isDarkTheme()
{
    const QString t = currentThemeSetting();
    if (t == QLatin1String("dark"))
        return true;
    if (t == QLatin1String("light"))
        return false;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Unknown)
        return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#endif
    return QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
}

void applyNativeFrame(QWidget *window)
{
#ifdef Q_OS_WIN
    if (!window || !window->isWindow())
        return;
    const HWND hwnd = reinterpret_cast<HWND>(window->winId());
    // 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (Windows 10 20H1+), 38 = DWMWA_SYSTEMBACKDROP_TYPE (Windows 11 22H2+)
    const BOOL dark = isDarkTheme() ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
    const int mica = 2; // DWMSBT_MAINWINDOW — как у Проводника; на старых Windows вызов просто не сработает
    DwmSetWindowAttribute(hwnd, 38, &mica, sizeof(mica));
#else
    Q_UNUSED(window)
#endif
}

QIcon shellStockIcon(int siid)
{
#ifdef Q_OS_WIN
    QIcon icon;
    for (UINT size : {UINT(SHGSI_SMALLICON), UINT(SHGSI_LARGEICON)}) {
        SHSTOCKICONINFO sii = {};
        sii.cbSize = sizeof(sii);
        if (SUCCEEDED(SHGetStockIconInfo(SHSTOCKICONID(siid), SHGSI_ICON | size, &sii)) && sii.hIcon) {
            const QImage img = QImage::fromHICON(sii.hIcon);
            if (!img.isNull())
                icon.addPixmap(QPixmap::fromImage(img));
            DestroyIcon(sii.hIcon);
        }
    }
    return icon;
#else
    Q_UNUSED(siid)
    return QIcon();
#endif
}

// Один тон фона, как в Проводнике Windows: панель навигации, панели инструментов, строка
// состояния и сами списки — одного цвета (у системного стиля «окно» и «поле» разные).
// Палитру темы берём заново при каждой смене светлой/тёмной схемы и меняем только фон.
static bool g_ownDarkPalette = false; // Qt < 6.8: тёмная палитра наша, а не системная
QPalette darkPaletteForUnify();

static void unifyBackground()
{
    static bool busy = false;
    if (busy)
        return;
    busy = true;
    // сбросить наши правки — снова чистая палитра темы
    QApplication::setPalette(g_ownDarkPalette ? darkPaletteForUnify() : QPalette());
    QPalette p = QApplication::palette();
    const bool dark = p.color(QPalette::Window).lightness() < 128;
    QColor tone = p.color(QPalette::Base);
#ifdef Q_OS_WIN
    if (dark)
        tone = QColor(0x19, 0x19, 0x19); // фон Проводника Windows 11 в тёмной теме
#endif
    const QColor alt = dark ? tone.lighter(118) : tone.darker(104);
    for (QPalette::ColorGroup g : {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
        p.setColor(g, QPalette::Window, tone);
        p.setColor(g, QPalette::Base, tone);
        p.setColor(g, QPalette::AlternateBase, alt);
    }
    QApplication::setPalette(p);
    busy = false;
}

static QString g_baseStyle; // системный стиль под прокси-стилем размеров

QString baseStyleName()
{
    if (g_baseStyle.isEmpty())
        g_baseStyle = qApp->style()->name();
    return g_baseStyle;
}

void refreshBackground() { unifyBackground(); }

static void setBaseStyle(const QString &name)
{
    g_baseStyle = name;
    QApplication::setStyle(UiScale::makeStyle(name)); // размеры из «Специальных возможностей»
}

void applyTheme(const QString &theme)
{
    static bool watching = false;
    if (!watching) {
        watching = true;
        // Системная тема сменилась (при настройке «как в системе») — пересчитать фон
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, qApp,
                         [] { QTimer::singleShot(0, qApp, unifyBackground); });
#endif
    }
    static const QString originalStyle = baseStyleName();
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    Qt::ColorScheme scheme = Qt::ColorScheme::Unknown;
    if (theme == QLatin1String("dark"))
        scheme = Qt::ColorScheme::Dark;
    else if (theme == QLatin1String("light"))
        scheme = Qt::ColorScheme::Light;
    // Классический стиль Windows 10 не умеет тёмную тему — для неё берём Fusion.
    if (originalStyle.compare(QLatin1String("windowsvista"), Qt::CaseInsensitive) == 0) {
        const bool dark = scheme == Qt::ColorScheme::Dark
                          || (scheme == Qt::ColorScheme::Unknown && QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark);
        setBaseStyle(dark ? QStringLiteral("Fusion") : originalStyle);
    } else {
        setBaseStyle(originalStyle);
    }
    QGuiApplication::styleHints()->setColorScheme(scheme);
#else
    if (theme == QLatin1String("dark")) {
        setBaseStyle(QStringLiteral("Fusion"));
        g_ownDarkPalette = true;
    } else {
        g_ownDarkPalette = false;
        setBaseStyle(originalStyle);
    }
#endif
    Q_UNUSED(darkPalette)
    unifyBackground();
    QTimer::singleShot(0, qApp, unifyBackground); // смена схемы может дойти до палитры не сразу
    syncIconThemeVariant();
    for (QWidget *w : QApplication::topLevelWidgets()) {
        if (w->isWindow() && w->testAttribute(Qt::WA_WState_Created))
            applyNativeFrame(w);
    }
}

bool isPackagedApp()
{
#ifdef Q_OS_WIN
    using Fn = LONG(WINAPI *)(UINT32 *, PWSTR);
    static const Fn fn = reinterpret_cast<Fn>(reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetCurrentPackageFullName")));
    if (!fn)
        return false;
    UINT32 len = 0;
    const LONG rc = fn(&len, nullptr);
    return rc != 15700L; // APPMODEL_ERROR_NO_PACKAGE
#else
    return false;
#endif
}

QString launchCommandPath()
{
#ifdef Q_OS_WIN
    if (isPackagedApp()) {
        // Псевдоним из манифеста: %LOCALAPPDATA%\Microsoft\WindowsApps\explorer2.exe
        const QString alias = QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")) + QStringLiteral("/Microsoft/WindowsApps/explorer2.exe");
        return QDir::toNativeSeparators(alias);
    }
#endif
    return QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
}
