#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

class QStyle;

// Размеры интерфейса («Специальные возможности»): шрифт, значки панели, вкладки,
// высота строк в списках и полей ввода. Пресет «Как в Проводнике» — по умолчанию:
// просторные строки и вкладки, значки 20 px на командной панели, как в Windows 11.
// Всё делается через прокси-стиль поверх системного: вид остаётся родным.
namespace UiScale {

struct Metrics
{
    int fontPercent = 100;   // размер шрифта от системного
    int toolbarIcon = 20;    // значки командной панели
    int listIcon = 16;       // значки в списках, дереве и меню
    int tabHeight = 36;      // высота вкладки (0 — как в стиле)
    int rowHeight = 30;      // высота строки в списках (0 — как в стиле)
    int controlHeight = 32;  // высота полей ввода, списков выбора, кнопок
    int buttonPadding = 6;   // поля вокруг значков кнопок панели
    int tileSize = 40;       // плитки рабочих областей
};

QStringList presets();               // compact, explorer, large, xlarge
QString presetTitle(const QString &id);
Metrics presetMetrics(const QString &id);
QString currentPreset();             // id или "custom"
Metrics current();
void setPreset(const QString &id);
void setCustom(const Metrics &m);    // свои значения (пресет «свой»)

void apply();                        // шрифт + стиль; вызывается при запуске и при смене
QStyle *makeStyle(const QString &baseStyleName); // прокси-стиль с этими размерами

class Notifier : public QObject
{
    Q_OBJECT
signals:
    void changed();
};
Notifier *notifier();

} // namespace UiScale
