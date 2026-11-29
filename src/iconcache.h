#pragma once

#include <QIcon>
#include <QString>

// Значки и названия типов по имени файла (без обращения к самому файлу):
// на Windows — из оболочки (SHGetFileInfo с SHGFI_USEFILEATTRIBUTES), иначе — по MIME-типу.
namespace IconCache {
QIcon icon(const QString &name, bool isDir);
QString type(const QString &name, bool isDir);
QIcon archiveIcon();
QIcon networkIcon();
QIcon cloudIcon();
QIcon gitIcon();
QIcon iconForScheme(const QString &scheme);
} // namespace IconCache
