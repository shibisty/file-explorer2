#pragma once

#include <QImage>
#include <QString>
#include <QStringList>
#include <QVector>

// Установленные программы и игры из лаунчеров.
//  Программы: Windows — все приложения меню «Пуск» (shell:AppsFolder: обычные и из Microsoft Store),
//             Linux — ярлыки .desktop (система, пользователь, Flatpak, Snap).
//  Игры: Steam, GOG, Epic Games, Ubisoft Connect, EA app (Linux — Steam).
// Сканирование блокирующее — вызывать в рабочем потоке; значки приходят как QImage.

struct AppEntry
{
    QString id;        // постоянный ключ (для своих категорий и скрытия)
    QString name;
    QString launch;    // что запускать: путь, URI или shell:AppsFolder\...
    QStringList args;  // Linux: аргументы Exec
    QString path;      // файл программы/ярлыка, если известен (папка, «от имени администратора»)
    QString category;  // ключ категории
    QImage icon;
    QString iconName;  // Linux: значок из темы (загружается в потоке интерфейса)
    bool store = false; // приложение Microsoft Store
};

struct GameEntry
{
    QString id;        // launcher:идентификатор
    QString launcher;  // steam, gog, epic, ubisoft, ea
    QString name;
    QString launch;    // URI лаунчера или путь к exe
    QString workDir;
    QString installDir;
    QString storeUri;  // открыть страницу игры в лаунчере
    QString coverPath; // обложка (Steam)
    QImage icon;       // значок exe
};

namespace AppCatalog {
struct Category
{
    QString key;
    QString title; // по-русски, переводится L()
    ushort glyph;
};
const QVector<Category> &categories();
QString categoryTitle(const QString &key);

QVector<AppEntry> scanApps();
QVector<GameEntry> scanGames();
QString classify(const QString &name, const QString &path, const QStringList &desktopCategories = {});

// Свои категории и скрытые (settings.ini)
QString categoryOverride(const QString &id);
void setCategoryOverride(const QString &id, const QString &category);
bool isHidden(const QString &id);
void setHidden(const QString &id, bool hidden);

bool launchApp(const AppEntry &app, bool elevated, QString *error);
bool launchGame(const GameEntry &game, QString *error);
QString launcherTitle(const QString &launcher);
} // namespace AppCatalog
