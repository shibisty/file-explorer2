#include "iconcache.h"

#include "i18n.h"
#include "uiutil.h"

#include <QApplication>
#include <QFileIconProvider>
#include <QHash>
#include <QImage>
#include <QMimeDatabase>
#include <QPixmap>
#include <QStyle>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <shellapi.h>
#endif

namespace {
QString extKey(const QString &name, bool isDir)
{
    if (isDir)
        return QStringLiteral("<dir>");
    const int dot = name.lastIndexOf(u'.');
    return dot <= 0 ? QStringLiteral("<none>") : name.mid(dot).toLower();
}

struct Info
{
    QIcon icon;
    QString type;
};

Info lookup(const QString &name, bool isDir)
{
    const QString key = extKey(name, isDir);
    static QHash<QString, Info> cache;
    auto it = cache.constFind(key);
    if (it != cache.constEnd())
        return *it;

    Info info;
#ifdef Q_OS_WIN
    const std::wstring probe = isDir ? std::wstring(L"folder") : (L"file" + (key.startsWith(u'<') ? std::wstring() : key.toStdWString()));
    const DWORD attr = isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    for (UINT size : {UINT(SHGFI_SMALLICON), UINT(SHGFI_LARGEICON)}) {
        SHFILEINFOW sfi = {};
        if (SHGetFileInfoW(probe.c_str(), attr, &sfi, sizeof(sfi), SHGFI_USEFILEATTRIBUTES | SHGFI_ICON | size | SHGFI_TYPENAME)) {
            if (sfi.hIcon) {
                const QImage img = QImage::fromHICON(sfi.hIcon);
                if (!img.isNull())
                    info.icon.addPixmap(QPixmap::fromImage(img));
                DestroyIcon(sfi.hIcon);
            }
            if (info.type.isEmpty())
                info.type = QString::fromWCharArray(sfi.szTypeName);
        }
    }
#endif
    if (info.icon.isNull()) {
        if (isDir) {
            info.icon = QFileIconProvider().icon(QFileIconProvider::Folder);
        } else {
            const QMimeType mt = QMimeDatabase().mimeTypeForFile(name, QMimeDatabase::MatchExtension);
            info.icon = QIcon::fromTheme(mt.iconName(), QIcon::fromTheme(mt.genericIconName()));
            if (info.icon.isNull())
                info.icon = QFileIconProvider().icon(QFileIconProvider::File);
        }
    }
    if (info.type.isEmpty()) {
        if (isDir) {
            info.type = L("Папка с файлами");
        } else {
            const QMimeType mt = QMimeDatabase().mimeTypeForFile(name, QMimeDatabase::MatchExtension);
            info.type = mt.isDefault() ? (key.startsWith(u'<') ? L("Файл") : L("Файл «%1»").arg(key.mid(1).toUpper())) : mt.comment();
        }
    }
    cache.insert(key, info);
    return info;
}
} // namespace

namespace IconCache {
QIcon icon(const QString &name, bool isDir) { return lookup(name, isDir).icon; }
QString type(const QString &name, bool isDir) { return lookup(name, isDir).type; }
QIcon archiveIcon() { return icon(QStringLiteral("a.zip"), false); }
QIcon networkIcon()
{
    // Windows: значок сетевого диска оболочки — как у сетевых расположений в Проводнике (SIID_DRIVENET = 9)
    static const QIcon stock = shellStockIcon(9);
    return stock.isNull() ? glyphIcon(0xE968, QStyle::SP_DriveNetIcon) : stock;
}
QIcon cloudIcon() { return glyphIcon(0xE753, QStyle::SP_DriveNetIcon); }
QIcon gitIcon() { return glyphIcon(0xE943, QStyle::SP_DirLinkIcon); }
QIcon iconForScheme(const QString &scheme)
{
    if (scheme == u"github" || scheme == u"gitlab" || scheme == u"bitbucket")
        return gitIcon();
    if (scheme == u"sftp" || scheme == u"ftp" || scheme == u"ftps")
        return networkIcon();
    return cloudIcon();
}
} // namespace IconCache
