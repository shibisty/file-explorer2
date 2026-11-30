#pragma once

#include <QColor>
#include <QIcon>
#include <QStyle>

// Значок команды в стиле ОС:
//  • Windows 10/11 — глиф шрифта Segoe Fluent Icons / Segoe MDL2 Assets (как в Проводнике),
//    цвет из текущей палитры, поэтому перекрашивается при смене темы;
//  • Linux — значок из темы рабочего стола (Breeze, Adwaita, Papirus…);
//  • macOS (Qt 6.7+) — SF Symbols;
//  • иначе — стандартный значок стиля.
QIcon glyphIcon(ushort code, QStyle::StandardPixmap fallback, const QColor &accent = QColor());

QString humanCount(qint64 n);

// Акцентный цвет системы (Windows: цвет акцента из «Персонализации»; Qt < 6.6 — цвет выделения)
QColor accentColor();

// Меню с прокруткой, если не помещается на экран, — без таблицы стилей (сохраняется вид меню ОС)
class QMenu;
void makeMenuScrollable(QMenu *menu);

// Тема значков рабочего стола для Linux, если её не задала платформа
void setupIconTheme();

// Рамка окна как у системы: Windows 11 — подложка Mica в заголовке, тёмный заголовок в тёмной теме
class QWidget;
void applyNativeFrame(QWidget *window);
bool isDarkTheme();

// Стоковый значок оболочки Windows (SHGetStockIconInfo, SIID_*); вне Windows — пустой
QIcon shellStockIcon(int siid);

// Тема: "system", "light", "dark"
void applyTheme(const QString &theme);
QString baseStyleName();   // системный стиль под прокси-стилем размеров
void refreshBackground();  // заново выровнять фон после смены стиля
// Установлена из Microsoft Store (MSIX): папка программы только для чтения,
// а запускать снаружи (MCP-клиенты, терминал) надо через псевдоним explorer2.exe
bool isPackagedApp();
QString launchCommandPath(); // путь, по которому другие программы могут запустить Проводник 2
QString currentThemeSetting();
