#pragma once

#include <QSettings>

// Все настройки программы — в одном settings.ini:
//  • рядом с exe, если там уже лежит settings.ini (переносная версия);
//  • иначе %LOCALAPPDATA%\Explorer2\settings.ini (Linux: ~/.config/Explorer2/settings.ini).
// При первом запуске переносит настройки прежних версий (реестр Windows).
class AppSettings : public QSettings
{
public:
    AppSettings();
    static QString filePath();
    static void migrateLegacy();
};
