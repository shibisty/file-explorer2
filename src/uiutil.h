#pragma once

#include <QColor>
#include <QIcon>
#include <QStyle>

// Значок из шрифта Segoe Fluent Icons / Segoe MDL2 Assets (Windows 10/11).
// Цвет берётся из текущей палитры при каждой отрисовке, поэтому значки
// сами перекрашиваются при смене светлой/тёмной темы. Если шрифта нет —
// стандартный значок стиля.
QIcon glyphIcon(ushort code, QStyle::StandardPixmap fallback, const QColor &accent = QColor());

QString humanCount(qint64 n);

// Тема: "system", "light", "dark"
void applyTheme(const QString &theme);
QString currentThemeSetting();
