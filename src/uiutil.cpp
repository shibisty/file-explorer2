#include "uiutil.h"

#include <QApplication>
#include <QFontDatabase>
#include <QLocale>
#include <QPainter>
#include <QPixmap>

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
} // namespace

QIcon glyphIcon(ushort code, QStyle::StandardPixmap fallback, const QColor &color, const QColor &accent)
{
    const QString family = iconFontFamily();
    if (family.isEmpty())
        return qApp->style()->standardIcon(fallback);
    QIcon icon;
    for (int s : {16, 20, 24, 32, 48}) {
        for (qreal dpr : {1.0, 1.5, 2.0}) {
            QPixmap pm(int(s * dpr), int(s * dpr));
            pm.fill(Qt::transparent);
            pm.setDevicePixelRatio(dpr);
            QPainter p(&pm);
            p.setRenderHint(QPainter::TextAntialiasing);
            QFont f(family);
            f.setPixelSize(int(s * 0.8));
            p.setFont(f);
            p.setPen(accent.isValid() ? accent : color);
            p.drawText(QRect(0, 0, s, s), Qt::AlignCenter, QString(QChar(code)));
            p.end();
            icon.addPixmap(pm);
        }
    }
    return icon;
}

QString humanCount(qint64 n)
{
    return QLocale::system().toString(n);
}
