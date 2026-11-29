#include "appsettings.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

QString AppSettings::filePath()
{
    static const QString path = [] {
        const QString portable = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("settings.ini"));
        if (QFileInfo::exists(portable))
            return portable;
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/Explorer2");
        QDir().mkpath(dir);
        return dir + QStringLiteral("/settings.ini");
    }();
    return path;
}

AppSettings::AppSettings()
    : QSettings(filePath(), QSettings::IniFormat)
{
}

void AppSettings::migrateLegacy()
{
    if (QFileInfo::exists(filePath()))
        return;
    QSettings old(QSettings::NativeFormat, QSettings::UserScope, QCoreApplication::organizationName(), QCoreApplication::applicationName());
    const QStringList keys = old.allKeys();
    if (keys.isEmpty())
        return;
    AppSettings now;
    for (const QString &k : keys)
        now.setValue(k, old.value(k));
    now.sync();
}
