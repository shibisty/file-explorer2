#include "uiutil.h"

#include <QApplication>
#include <QFontDatabase>
#include <QIconEngine>
#include <QLocale>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QSettings>
#include <QStyleFactory>
#include <QStyleHints>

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

QIcon glyphIcon(ushort code, QStyle::StandardPixmap fallback, const QColor &accent)
{
    const QString family = iconFontFamily();
    if (family.isEmpty())
        return qApp->style()->standardIcon(fallback);
    return QIcon(new GlyphIconEngine(family, code, accent));
}

QString humanCount(qint64 n)
{
    return QLocale::system().toString(n);
}

QString currentThemeSetting()
{
    return QSettings().value(QStringLiteral("theme"), QStringLiteral("system")).toString();
}

void applyTheme(const QString &theme)
{
    static const QString originalStyle = qApp->style()->name();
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
        QApplication::setStyle(QStyleFactory::create(dark ? QStringLiteral("Fusion") : originalStyle));
    }
    QGuiApplication::styleHints()->setColorScheme(scheme);
#else
    if (theme == QLatin1String("dark")) {
        QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
        QApplication::setPalette(darkPalette());
    } else {
        QApplication::setStyle(QStyleFactory::create(originalStyle));
        QApplication::setPalette(qApp->style()->standardPalette());
    }
#endif
    Q_UNUSED(darkPalette)
}
