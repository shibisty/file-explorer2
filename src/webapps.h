#pragma once

#include <QIcon>
#include <QString>
#include <QStringList>
#include <QVector>

// Свои веб-приложения (просмотр 3D, редактор документов, переводчик, OCR…):
// папка со статикой открывается во встроенном браузере по адресу
// https://<host>/<entry>, а файл из проводника передаётся параметром ?file=<url>.
struct WebApp
{
    QString id;          // постоянный ключ (часть имени хоста)
    QString name;
    QString folder;      // локальная папка с index.html
    QString entry = QStringLiteral("index.html");
    QStringList types;   // расширения без точки: glb, gltf, stl…
    bool openByDefault = false; // двойной щелчок по таким файлам открывает приложение

    QString host() const { return id + QStringLiteral(".apps.explorer.example"); }
    QString startUrl() const;
    bool handles(const QString &fileName) const;
};

// Распакованное расширение браузера (Manifest V3/V2) из папки.
struct BrowserExtension
{
    QString path;        // папка с manifest.json
    bool enabled = true;
    QString id;          // выдаёт WebView2 после установки
    // из manifest.json:
    QString name, version, popup, options;
    QString iconFile;

    QIcon icon() const;
    bool readManifest(QString *err = nullptr);
};

namespace WebApps {
// Хост, на котором встроенный браузер отдаёт файлы проводника (только выданные явно).
inline QString filesHost() { return QStringLiteral("files.explorer.example"); }
inline QString startHost() { return QStringLiteral("start.explorer.example"); }

QVector<WebApp> apps();
void setApps(const QVector<WebApp> &apps);
QVector<WebApp> appsFor(const QString &fileName);
const WebApp *defaultFor(const QString &fileName, const QVector<WebApp> &list);
QString makeId(const QString &name, const QVector<WebApp> &existing);

QVector<BrowserExtension> extensions();
void setExtensions(const QVector<BrowserExtension> &list);

// Общие настройки браузера
QString homePage();          // пусто — стартовая страница проводника
QString searchUrl();         // шаблон с %1
QString downloadMode();      // "active" | "downloads" | "ask"
QString urlFromInput(const QString &text); // адрес или поисковый запрос

// Расширения, которые удобно смотреть прямо во вкладке браузера
bool isBrowserViewable(const QString &fileName);
// Двойной щелчок: открывать файл внутри программы, если она умеет (по умолчанию — да)
bool openInsideEnabled();
QStringList openOutsideSuffixes();   // исключения: эти типы всегда открывает система
bool shouldOpenInside(const QString &fileName); // включено, умеем показать и тип не в исключениях
} // namespace WebApps
