#pragma once

#include <QColor>
#include <QIcon>
#include <QStyle>

// Значок из шрифта Segoe Fluent Icons / Segoe MDL2 Assets (Windows 10/11),
// если шрифта нет — стандартный значок стиля.
QIcon glyphIcon(ushort code, QStyle::StandardPixmap fallback, const QColor &color, const QColor &accent = QColor());

QString humanCount(qint64 n);
