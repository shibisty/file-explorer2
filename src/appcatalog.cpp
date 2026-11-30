#include "appcatalog.h"

#include "appsettings.h"
#include "i18n.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTextStream>
#include <QUrl>
#include <QVariantMap>

#ifdef Q_OS_WIN
#  include <windows.h>
#  include <shellapi.h>
#  include <shlobj.h>
#  include <shobjidl.h>
#  include <knownfolders.h>
#endif

namespace {

// ---------------------------------------------------------------- категории

struct Rule
{
    const char *category;
    QRegularExpression re;
};

QRegularExpression words(const QStringList &list)
{
    QStringList esc;
    for (const QString &w : list)
        esc << QRegularExpression::escape(w).replace(QStringLiteral("\\ "), QStringLiteral("[ _.-]?"));
    return QRegularExpression(QStringLiteral("(?<![a-z0-9])(") + esc.join(u'|') + QStringLiteral(")(?![a-z0-9])"),
                              QRegularExpression::CaseInsensitiveOption);
}

const QVector<Rule> &rules()
{
    // Порядок важен: сначала точные названия, общие слова — в конце
    static const QVector<Rule> r = {
        {"browsers", words({QStringLiteral("chrome"), QStringLiteral("google chrome"), QStringLiteral("firefox"), QStringLiteral("microsoft edge"), QStringLiteral("msedge"),
                            QStringLiteral("opera"), QStringLiteral("opera gx"), QStringLiteral("brave"), QStringLiteral("vivaldi"), QStringLiteral("yandex"), QStringLiteral("browser"),
                            QStringLiteral("tor browser"), QStringLiteral("waterfox"), QStringLiteral("librewolf"), QStringLiteral("chromium"), QStringLiteral("thorium"),
                            QStringLiteral("zen browser"), QStringLiteral("floorp"), QStringLiteral("epiphany"), QStringLiteral("falkon"), QStringLiteral("palemoon"),
                            QStringLiteral("браузер")})},
        {"games", words({QStringLiteral("steam"), QStringLiteral("epic games"), QStringLiteral("epicgameslauncher"), QStringLiteral("gog galaxy"), QStringLiteral("galaxyclient"),
                         QStringLiteral("ubisoft connect"), QStringLiteral("uplay"), QStringLiteral("ea app"), QStringLiteral("ea desktop"), QStringLiteral("origin"),
                         QStringLiteral("battle.net"), QStringLiteral("xbox"), QStringLiteral("minecraft"), QStringLiteral("roblox"), QStringLiteral("riot client"),
                         QStringLiteral("league of legends"), QStringLiteral("valorant"), QStringLiteral("playnite"), QStringLiteral("lutris"), QStringLiteral("heroic"),
                         QStringLiteral("game"), QStringLiteral("games"), QStringLiteral("rungameid"), QStringLiteral("solitaire"), QStringLiteral("mahjong"),
                         QStringLiteral("minesweeper"), QStringLiteral("itch"), QStringLiteral("rockstar games"), QStringLiteral("игра"), QStringLiteral("игры")})},
        {"3d", words({QStringLiteral("blender"), QStringLiteral("3ds max"), QStringLiteral("maya"), QStringLiteral("cinema 4d"), QStringLiteral("houdini"), QStringLiteral("zbrush"),
                      QStringLiteral("sketchup"), QStringLiteral("fusion 360"), QStringLiteral("autocad"), QStringLiteral("solidworks"), QStringLiteral("freecad"),
                      QStringLiteral("meshlab"), QStringLiteral("unity hub"), QStringLiteral("unity"), QStringLiteral("unreal engine"), QStringLiteral("godot"),
                      QStringLiteral("substance"), QStringLiteral("marmoset"), QStringLiteral("keyshot"), QStringLiteral("rhino"), QStringLiteral("ultimaker cura"),
                      QStringLiteral("cura"), QStringLiteral("prusaslicer"), QStringLiteral("bambu studio"), QStringLiteral("orcaslicer"), QStringLiteral("magicavoxel"),
                      QStringLiteral("daz studio"), QStringLiteral("3d builder"), QStringLiteral("3d viewer"), QStringLiteral("openscad"), QStringLiteral("kicad"),
                      QStringLiteral("compas-3d"), QStringLiteral("компас-3d"), QStringLiteral("revit"), QStringLiteral("inventor"), QStringLiteral("nomad")})},
        {"databases", words({QStringLiteral("mysql"), QStringLiteral("mariadb"), QStringLiteral("postgres"), QStringLiteral("postgresql"), QStringLiteral("pgadmin"),
                             QStringLiteral("heidisql"), QStringLiteral("dbeaver"), QStringLiteral("datagrip"), QStringLiteral("sql server"), QStringLiteral("ssms"),
                             QStringLiteral("sql server management studio"), QStringLiteral("mongodb"), QStringLiteral("mongodb compass"), QStringLiteral("redis"),
                             QStringLiteral("redisinsight"), QStringLiteral("sqlite"), QStringLiteral("db browser"), QStringLiteral("navicat"), QStringLiteral("toad"),
                             QStringLiteral("oracle"), QStringLiteral("sql developer"), QStringLiteral("dbforge"), QStringLiteral("tableplus"), QStringLiteral("beekeeper"),
                             QStringLiteral("clickhouse"), QStringLiteral("firebird"), QStringLiteral("access"), QStringLiteral("phpmyadmin"), QStringLiteral("adminer")})},
        {"development", words({QStringLiteral("visual studio"), QStringLiteral("vs code"), QStringLiteral("visual studio code"), QStringLiteral("vscode"),
                               QStringLiteral("code"), QStringLiteral("intellij"), QStringLiteral("idea"), QStringLiteral("pycharm"), QStringLiteral("webstorm"),
                               QStringLiteral("phpstorm"), QStringLiteral("clion"), QStringLiteral("rider"), QStringLiteral("goland"), QStringLiteral("rustrover"),
                               QStringLiteral("android studio"), QStringLiteral("qt creator"), QStringLiteral("qt designer"), QStringLiteral("git"), QStringLiteral("git bash"),
                               QStringLiteral("github desktop"), QStringLiteral("sourcetree"), QStringLiteral("gitkraken"), QStringLiteral("postman"), QStringLiteral("insomnia"),
                               QStringLiteral("docker"), QStringLiteral("wsl"), QStringLiteral("ubuntu"), QStringLiteral("terminal"), QStringLiteral("windows terminal"),
                               QStringLiteral("powershell"), QStringLiteral("command prompt"), QStringLiteral("python"), QStringLiteral("node.js"), QStringLiteral("notepad++"),
                               QStringLiteral("sublime text"), QStringLiteral("cursor"), QStringLiteral("windsurf"), QStringLiteral("zed"), QStringLiteral("putty"),
                               QStringLiteral("winscp"), QStringLiteral("filezilla"), QStringLiteral("ospanel"), QStringLiteral("open server"), QStringLiteral("xampp"),
                               QStringLiteral("wamp"), QStringLiteral("laragon"), QStringLiteral("arduino"), QStringLiteral("kate"), QStringLiteral("konsole"),
                               QStringLiteral("gnome terminal"), QStringLiteral("claude"), QStringLiteral("lm studio"), QStringLiteral("ollama")})},
        {"graphics", words({QStringLiteral("photoshop"), QStringLiteral("illustrator"), QStringLiteral("gimp"), QStringLiteral("krita"), QStringLiteral("inkscape"),
                            QStringLiteral("figma"), QStringLiteral("affinity"), QStringLiteral("paint.net"), QStringLiteral("paint"), QStringLiteral("coreldraw"),
                            QStringLiteral("lightroom"), QStringLiteral("xnview"), QStringLiteral("irfanview"), QStringLiteral("faststone"), QStringLiteral("canva"),
                            QStringLiteral("photos"), QStringLiteral("фотографии"), QStringLiteral("snipping tool"), QStringLiteral("sharex"), QStringLiteral("greenshot"),
                            QStringLiteral("darktable"), QStringLiteral("rawtherapee"), QStringLiteral("aseprite"), QStringLiteral("pixelorama"), QStringLiteral("gwenview"),
                            QStringLiteral("image viewer")})},
        {"media", words({QStringLiteral("vlc"), QStringLiteral("mpc-hc"), QStringLiteral("mpc-be"), QStringLiteral("potplayer"), QStringLiteral("spotify"), QStringLiteral("obs"),
                         QStringLiteral("obs studio"), QStringLiteral("premiere"), QStringLiteral("davinci resolve"), QStringLiteral("after effects"), QStringLiteral("audacity"),
                         QStringLiteral("foobar2000"), QStringLiteral("aimp"), QStringLiteral("handbrake"), QStringLiteral("kdenlive"), QStringLiteral("shotcut"),
                         QStringLiteral("winamp"), QStringLiteral("itunes"), QStringLiteral("media player"), QStringLiteral("movies & tv"), QStringLiteral("clipchamp"),
                         QStringLiteral("capcut"), QStringLiteral("reaper"), QStringLiteral("fl studio"), QStringLiteral("ableton"), QStringLiteral("mpv"),
                         QStringLiteral("kodi"), QStringLiteral("plex"), QStringLiteral("music"), QStringLiteral("видео"), QStringLiteral("музыка")})},
        {"office", words({QStringLiteral("word"), QStringLiteral("excel"), QStringLiteral("powerpoint"), QStringLiteral("outlook"), QStringLiteral("onenote"),
                          QStringLiteral("access"), QStringLiteral("publisher"), QStringLiteral("libreoffice"), QStringLiteral("onlyoffice"), QStringLiteral("wps office"),
                          QStringLiteral("acrobat"), QStringLiteral("adobe reader"), QStringLiteral("pdf"), QStringLiteral("foxit"), QStringLiteral("sumatrapdf"),
                          QStringLiteral("notion"), QStringLiteral("obsidian"), QStringLiteral("evernote"), QStringLiteral("calibre"), QStringLiteral("notepad"),
                          QStringLiteral("блокнот"), QStringLiteral("wordpad"), QStringLiteral("okular"), QStringLiteral("evince"), QStringLiteral("xmind"),
                          QStringLiteral("1c"), QStringLiteral("1с")})},
        {"communication", words({QStringLiteral("telegram"), QStringLiteral("discord"), QStringLiteral("slack"), QStringLiteral("teams"), QStringLiteral("zoom"),
                                 QStringLiteral("skype"), QStringLiteral("whatsapp"), QStringLiteral("viber"), QStringLiteral("signal"), QStringLiteral("thunderbird"),
                                 QStringLiteral("mail"), QStringLiteral("почта"), QStringLiteral("element"), QStringLiteral("mattermost"), QStringLiteral("ayugram"),
                                 QStringLiteral("vk messenger"), QStringLiteral("webex")})},
        {"system", words({QStringLiteral("7-zip"), QStringLiteral("winrar"), QStringLiteral("peazip"), QStringLiteral("bandizip"), QStringLiteral("ccleaner"),
                          QStringLiteral("everything"), QStringLiteral("powertoys"), QStringLiteral("control panel"), QStringLiteral("панель управления"),
                          QStringLiteral("settings"), QStringLiteral("параметры"), QStringLiteral("task manager"), QStringLiteral("диспетчер задач"),
                          QStringLiteral("cpu-z"), QStringLiteral("gpu-z"), QStringLiteral("hwinfo"), QStringLiteral("hwmonitor"), QStringLiteral("afterburner"),
                          QStringLiteral("crystaldiskinfo"), QStringLiteral("crystaldiskmark"), QStringLiteral("rufus"), QStringLiteral("balenaetcher"), QStringLiteral("ventoy"),
                          QStringLiteral("anydesk"), QStringLiteral("teamviewer"), QStringLiteral("rustdesk"), QStringLiteral("vpn"), QStringLiteral("nvidia"),
                          QStringLiteral("amd"), QStringLiteral("radeon"), QStringLiteral("realtek"), QStringLiteral("intel"), QStringLiteral("driver"),
                          QStringLiteral("windows tools"), QStringLiteral("registry editor"), QStringLiteral("regedit"), QStringLiteral("calculator"),
                          QStringLiteral("калькулятор"), QStringLiteral("virtualbox"), QStringLiteral("vmware"), QStringLiteral("hyper-v"), QStringLiteral("explorer"),
                          QStringLiteral("file explorer"), QStringLiteral("dolphin"), QStringLiteral("nautilus"), QStringLiteral("defender"), QStringLiteral("security"),
                          QStringLiteral("backup"), QStringLiteral("clock"), QStringLiteral("часы"), QStringLiteral("store"), QStringLiteral("microsoft store")})},
    };
    return r;
}

QString fromDesktopCategories(const QStringList &cats)
{
    const QSet<QString> c(cats.cbegin(), cats.cend());
    const auto any = [&c](std::initializer_list<const char *> l) {
        for (const char *x : l) {
            if (c.contains(QString::fromLatin1(x)))
                return true;
        }
        return false;
    };
    if (any({"Game"}))
        return QStringLiteral("games");
    if (any({"WebBrowser"}))
        return QStringLiteral("browsers");
    if (any({"3DGraphics"}))
        return QStringLiteral("3d");
    if (any({"Database"}))
        return QStringLiteral("databases");
    if (any({"Development", "IDE", "Building", "Debugger", "RevisionControl", "TerminalEmulator"}))
        return QStringLiteral("development");
    if (any({"Graphics", "RasterGraphics", "VectorGraphics", "Photography"}))
        return QStringLiteral("graphics");
    if (any({"AudioVideo", "Audio", "Video", "Player", "Music"}))
        return QStringLiteral("media");
    if (any({"Office", "WordProcessor", "Spreadsheet", "Presentation", "TextEditor"}))
        return QStringLiteral("office");
    if (any({"InstantMessaging", "Chat", "Email", "Telephony", "VideoConference"}))
        return QStringLiteral("communication");
    if (any({"System", "Settings", "Utility", "FileManager", "Monitor", "Archiving"}))
        return QStringLiteral("system");
    return QString();
}

// Не программы: удаление, справка, сайты, файлы «прочти меня»
bool isJunk(const QString &name, const QString &target)
{
    static const QRegularExpression bad(QStringLiteral(
        "(uninstall|удалить|деинсталл|удаление|read ?me|readme|прочти|release notes|changelog|license|лицензи|manual|"
        "руководств|documentation|документац|help\\b|справк|website|веб-сайт|web site|homepage|домашняя страница|"
        "what'?s new|getting started|faq\\b|support\\b|repair\\b|восстановить)"),
        QRegularExpression::CaseInsensitiveOption);
    if (bad.match(name).hasMatch())
        return true;
    const QString t = target.toLower();
    for (const char *ext : {".txt", ".pdf", ".chm", ".html", ".htm", ".rtf", ".url", ".hlp", ".md", ".log", ".ini"}) {
        if (t.endsWith(QLatin1String(ext)))
            return true;
    }
    return t.startsWith(QLatin1String("http:")) || t.startsWith(QLatin1String("https:")) || t.startsWith(QLatin1String("mailto:"));
}

// ---------------------------------------------------------------- Windows

#ifdef Q_OS_WIN
// Свои копии GUID: в libuuid разных версий MinGW их может не быть
const GUID kIID_IShellItem = {0x43826d1e, 0xe718, 0x42ee, {0xbc, 0x55, 0xa1, 0xe2, 0x61, 0xc3, 0x7b, 0xfe}};
const GUID kIID_IEnumShellItems = {0x70629033, 0xe363, 0x4a28, {0xa5, 0x67, 0x0d, 0xb7, 0x80, 0x06, 0xe6, 0xd7}};
const GUID kIID_IShellItemImageFactory = {0xbcc18b79, 0xba16, 0x442f, {0x80, 0xc4, 0x8a, 0x59, 0xc3, 0x0c, 0x46, 0x3b}};
const GUID kBHID_EnumItems = {0x94f60519, 0x2850, 0x4924, {0xaa, 0x5a, 0xd1, 0x5e, 0x84, 0x86, 0x80, 0x39}};

QString takeStr(LPWSTR s)
{
    const QString r = s ? QString::fromWCharArray(s) : QString();
    if (s)
        CoTaskMemFree(s);
    return r;
}

QImage itemImage(IShellItem *item, int size)
{
    QImage img;
    IShellItemImageFactory *f = nullptr;
    if (SUCCEEDED(item->QueryInterface(kIID_IShellItemImageFactory, reinterpret_cast<void **>(&f))) && f) {
        HBITMAP bmp = nullptr;
        if (SUCCEEDED(f->GetImage(SIZE{size, size}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &bmp)) && bmp) {
            img = QImage::fromHBITMAP(bmp);
            DeleteObject(bmp);
        }
        f->Release();
    }
    return img;
}

QImage fileImage(const QString &path, int size)
{
    if (path.isEmpty() || !QFileInfo::exists(path))
        return {};
    IShellItem *item = nullptr;
    if (FAILED(SHCreateItemFromParsingName(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()), nullptr, kIID_IShellItem,
                                           reinterpret_cast<void **>(&item))) || !item)
        return {};
    const QImage img = itemImage(item, size);
    item->Release();
    return img;
}

// «{GUID известной папки}\путь\к\программе.exe» → настоящий путь
QString resolveKnownFolder(const QString &parsing)
{
    if (!parsing.startsWith(u'{'))
        return parsing.size() > 2 && parsing[1] == u':' ? parsing : QString();
    const int close = parsing.indexOf(u'}');
    if (close < 0)
        return {};
    GUID g;
    if (FAILED(CLSIDFromString(reinterpret_cast<LPCOLESTR>(parsing.left(close + 1).utf16()), &g)))
        return {};
    PWSTR base = nullptr;
    if (FAILED(SHGetKnownFolderPath(g, 0, nullptr, &base)))
        return {};
    const QString root = takeStr(base);
    return QDir::fromNativeSeparators(root + parsing.mid(close + 1));
}

QVector<AppEntry> scanWindowsApps()
{
    QVector<AppEntry> out;
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IShellItem *folder = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(L"shell:AppsFolder", nullptr, kIID_IShellItem, reinterpret_cast<void **>(&folder))) && folder) {
        IEnumShellItems *en = nullptr;
        if (SUCCEEDED(folder->BindToHandler(nullptr, kBHID_EnumItems, kIID_IEnumShellItems, reinterpret_cast<void **>(&en))) && en) {
            IShellItem *item = nullptr;
            while (en->Next(1, &item, nullptr) == S_OK && item) {
                LPWSTR n = nullptr, pn = nullptr;
                item->GetDisplayName(SIGDN_NORMALDISPLAY, &n);
                item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &pn);
                AppEntry a;
                a.name = takeStr(n);
                a.id = takeStr(pn);
                a.launch = QStringLiteral("shell:AppsFolder\\") + a.id;
                a.path = resolveKnownFolder(a.id);
                a.store = a.id.contains(u'!') && !a.id.contains(u'\\'); // AUMID пакета Store
                if (!a.name.isEmpty() && !isJunk(a.name, a.path.isEmpty() ? a.id : a.path)) {
                    a.icon = itemImage(item, 64);
                    out << a;
                }
                item->Release();
                item = nullptr;
            }
            en->Release();
        }
        folder->Release();
    }
    if (SUCCEEDED(init))
        CoUninitialize();
    return out;
}

QString regStr(QSettings &s, const QString &key)
{
    return s.value(key).toString().trimmed();
}

// Строки «Установка и удаление программ» (64- и 32-битный разделы, машина и пользователь)
struct UninstallInfo
{
    QString key, name, publisher, location, icon;
};
QVector<UninstallInfo> uninstallEntries()
{
    QVector<UninstallInfo> out;
    const struct { const char *path; QSettings::Format fmt; } roots[] = {
        {"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall", QSettings::Registry64Format},
        {"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall", QSettings::Registry32Format},
        {"HKEY_CURRENT_USER\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall", QSettings::Registry64Format},
    };
    for (const auto &r : roots) {
        QSettings s(QString::fromLatin1(r.path), r.fmt);
        for (const QString &k : s.childGroups()) {
            s.beginGroup(k);
            UninstallInfo u;
            u.key = k;
            u.name = regStr(s, QStringLiteral("DisplayName"));
            u.publisher = regStr(s, QStringLiteral("Publisher"));
            u.location = QDir::fromNativeSeparators(regStr(s, QStringLiteral("InstallLocation")));
            u.icon = regStr(s, QStringLiteral("DisplayIcon"));
            s.endGroup();
            if (!u.name.isEmpty())
                out << u;
        }
    }
    return out;
}

QString exeFromIcon(QString icon)
{
    icon = icon.trimmed();
    if (icon.startsWith(u'"')) {
        const int e = icon.indexOf(u'"', 1);
        icon = icon.mid(1, e > 0 ? e - 1 : -1);
    }
    const int comma = icon.lastIndexOf(u',');
    if (comma > 2 && !QFileInfo::exists(icon))
        icon.truncate(comma);
    icon = QDir::fromNativeSeparators(icon);
    return icon.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive) && QFileInfo::exists(icon) ? icon : QString();
}

QString biggestExe(const QString &dir)
{
    QString best;
    qint64 size = 0;
    const QFileInfoList list = QDir(dir).entryInfoList({QStringLiteral("*.exe")}, QDir::Files);
    for (const QFileInfo &fi : list) {
        const QString n = fi.fileName().toLower();
        if (n.contains(QLatin1String("unins")) || n.contains(QLatin1String("crash")) || n.contains(QLatin1String("setup"))
            || n.contains(QLatin1String("redist")) || n.contains(QLatin1String("launcher")))
            continue;
        if (fi.size() > size) {
            size = fi.size();
            best = fi.absoluteFilePath();
        }
    }
    return best;
}
#endif

// ---------------------------------------------------------------- Linux

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
QStringList splitExec(const QString &exec)
{
    QStringList out;
    QString cur;
    bool quoted = false, any = false;
    for (int i = 0; i < exec.size(); ++i) {
        const QChar c = exec[i];
        if (c == u'\\' && i + 1 < exec.size()) {
            cur += exec[++i];
            any = true;
        } else if (c == u'"') {
            quoted = !quoted;
            any = true;
        } else if (c.isSpace() && !quoted) {
            if (any)
                out << cur;
            cur.clear();
            any = false;
        } else {
            cur += c;
            any = true;
        }
    }
    if (any)
        out << cur;
    // %f %u %F %U %i %c %k — убираем
    QStringList clean;
    for (const QString &a : std::as_const(out)) {
        if (a.size() == 2 && a[0] == u'%')
            continue;
        clean << QString(a).replace(QLatin1String("%%"), QLatin1String("%"));
    }
    return clean;
}

QVector<AppEntry> scanDesktopFiles()
{
    QVector<AppEntry> out;
    QStringList dataDirs = qEnvironmentVariable("XDG_DATA_DIRS", QStringLiteral("/usr/local/share:/usr/share")).split(u':', Qt::SkipEmptyParts);
    dataDirs.prepend(qEnvironmentVariable("XDG_DATA_HOME", QDir::homePath() + QStringLiteral("/.local/share")));
    dataDirs << QStringLiteral("/var/lib/flatpak/exports/share") << QDir::homePath() + QStringLiteral("/.local/share/flatpak/exports/share")
             << QStringLiteral("/var/lib/snapd/desktop");
    const QString lang = QLocale().name();          // ru_RU
    const QString shortLang = lang.section(u'_', 0, 0); // ru
    QSet<QString> seen;
    for (const QString &d : std::as_const(dataDirs)) {
        QDirIterator it(d + QStringLiteral("/applications"), {QStringLiteral("*.desktop")}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString file = it.next();
            const QString id = QFileInfo(file).fileName();
            if (seen.contains(id))
                continue; // первый найденный перекрывает остальные
            seen.insert(id);
            QFile f(file);
            if (!f.open(QIODevice::ReadOnly))
                continue;
            QHash<QString, QString> kv;
            bool inEntry = false;
            QTextStream ts(&f);
            while (!ts.atEnd()) {
                const QString line = ts.readLine().trimmed();
                if (line.startsWith(u'[')) {
                    inEntry = line == QLatin1String("[Desktop Entry]");
                    continue;
                }
                if (!inEntry || line.startsWith(u'#'))
                    continue;
                const int eq = line.indexOf(u'=');
                if (eq > 0)
                    kv.insert(line.left(eq).trimmed(), line.mid(eq + 1).trimmed());
            }
            if (kv.value(QStringLiteral("Type")) != QLatin1String("Application") || kv.value(QStringLiteral("NoDisplay")) == QLatin1String("true")
                || kv.value(QStringLiteral("Hidden")) == QLatin1String("true") || kv.value(QStringLiteral("Exec")).isEmpty())
                continue;
            AppEntry a;
            a.id = id;
            a.name = kv.value(QStringLiteral("Name[%1]").arg(lang), kv.value(QStringLiteral("Name[%1]").arg(shortLang), kv.value(QStringLiteral("Name"))));
            const QStringList cmd = splitExec(kv.value(QStringLiteral("Exec")));
            if (a.name.isEmpty() || cmd.isEmpty() || isJunk(a.name, QString()))
                continue;
            a.launch = cmd.first();
            a.args = cmd.mid(1);
            a.path = file;
            a.iconName = kv.value(QStringLiteral("Icon"));
            if (a.iconName.startsWith(u'/'))
                a.icon = QImage(a.iconName);
            const QStringList cats = kv.value(QStringLiteral("Categories")).split(u';', Qt::SkipEmptyParts);
            a.category = AppCatalog::classify(a.name, a.launch + u' ' + kv.value(QStringLiteral("GenericName")), cats);
            out << a;
        }
    }
    return out;
}
#endif

// ---------------------------------------------------------------- Steam (VDF)

struct Vdf
{
    QString text;
    int pos = 0;
    void ws()
    {
        while (pos < text.size()) {
            if (text[pos].isSpace())
                ++pos;
            else if (text.mid(pos, 2) == QLatin1String("//")) {
                while (pos < text.size() && text[pos] != u'\n')
                    ++pos;
            } else
                break;
        }
    }
    bool token(QString &out)
    {
        ws();
        if (pos >= text.size())
            return false;
        if (text[pos] == u'{' || text[pos] == u'}') {
            out = text[pos++];
            return true;
        }
        if (text[pos] == u'"') {
            ++pos;
            out.clear();
            while (pos < text.size() && text[pos] != u'"') {
                if (text[pos] == u'\\' && pos + 1 < text.size()) {
                    ++pos;
                    out += text[pos] == u'n' ? u'\n' : text[pos];
                } else
                    out += text[pos];
                ++pos;
            }
            ++pos;
            return true;
        }
        const int start = pos;
        while (pos < text.size() && !text[pos].isSpace() && text[pos] != u'{' && text[pos] != u'}')
            ++pos;
        out = text.mid(start, pos - start);
        return true;
    }
    QVariantMap object()
    {
        QVariantMap m;
        QString key, val;
        while (token(key)) {
            if (key == QLatin1String("}"))
                break;
            if (!token(val))
                break;
            if (val == QLatin1String("{"))
                m.insert(key.toLower(), object());
            else
                m.insert(key.toLower(), val);
        }
        return m;
    }
    static QVariantMap parseFile(const QString &file)
    {
        QFile f(file);
        if (!f.open(QIODevice::ReadOnly))
            return {};
        Vdf v;
        v.text = QString::fromUtf8(f.readAll());
        return v.object();
    }
};

QStringList steamRoots()
{
    QStringList roots;
#ifdef Q_OS_WIN
    QSettings reg(QStringLiteral("HKEY_CURRENT_USER\\Software\\Valve\\Steam"), QSettings::NativeFormat);
    roots << QDir::fromNativeSeparators(reg.value(QStringLiteral("SteamPath")).toString());
    QSettings reg2(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\Valve\\Steam"), QSettings::NativeFormat);
    roots << QDir::fromNativeSeparators(reg2.value(QStringLiteral("InstallPath")).toString());
    roots << QStringLiteral("C:/Program Files (x86)/Steam");
#else
    roots << QDir::homePath() + QStringLiteral("/.steam/steam") << QDir::homePath() + QStringLiteral("/.local/share/Steam")
          << QDir::homePath() + QStringLiteral("/.var/app/com.valvesoftware.Steam/.local/share/Steam");
#endif
    QStringList out;
    for (const QString &r : std::as_const(roots)) {
        const QString c = QFileInfo(r).canonicalFilePath();
        if (!c.isEmpty() && QFileInfo(c + QStringLiteral("/steamapps")).isDir() && !out.contains(c))
            out << c;
    }
    return out;
}

QString steamCover(const QString &root, const QString &appid)
{
    const QString lc = root + QStringLiteral("/appcache/librarycache/");
    for (const QString &f : {appid + QStringLiteral("_library_600x900.jpg"), appid + QStringLiteral("/library_600x900.jpg"),
                             appid + QStringLiteral("_library_600x900_2x.jpg"), appid + QStringLiteral("/library_600x900_2x.jpg")}) {
        if (QFileInfo::exists(lc + f))
            return lc + f;
    }
    // новый кэш: <appid>/<хэш>/library_600x900.jpg
    QDirIterator it(lc + appid, {QStringLiteral("library_600x900*.jpg")}, QDir::Files, QDirIterator::Subdirectories);
    if (it.hasNext())
        return it.next();
    for (const QString &f : {appid + QStringLiteral("_header.jpg"), appid + QStringLiteral("/header.jpg")}) {
        if (QFileInfo::exists(lc + f))
            return lc + f;
    }
    return {};
}

void scanSteam(QVector<GameEntry> &out)
{
    static const QRegularExpression notGame(QStringLiteral("(redistributable|^proton|steam linux runtime|steamworks|steamvr|dedicated server|sdk$)"),
                                            QRegularExpression::CaseInsensitiveOption);
    QSet<QString> seen;
    for (const QString &root : steamRoots()) {
        QStringList libs{root};
        QVariantMap lf = Vdf::parseFile(root + QStringLiteral("/steamapps/libraryfolders.vdf"));
        if (lf.isEmpty())
            lf = Vdf::parseFile(root + QStringLiteral("/config/libraryfolders.vdf"));
        const QVariantMap folders = lf.value(QStringLiteral("libraryfolders")).toMap();
        for (auto it = folders.begin(); it != folders.end(); ++it) {
            const QString p = it.value().typeId() == QMetaType::QVariantMap ? it.value().toMap().value(QStringLiteral("path")).toString()
                                                                             : it.value().toString();
            if (!p.isEmpty() && it.key().toInt() >= 0 && QFileInfo(p + QStringLiteral("/steamapps")).isDir())
                libs << QDir::fromNativeSeparators(p);
        }
        libs.removeDuplicates();
        for (const QString &lib : std::as_const(libs)) {
            const QFileInfoList manifests = QDir(lib + QStringLiteral("/steamapps")).entryInfoList({QStringLiteral("appmanifest_*.acf")}, QDir::Files);
            for (const QFileInfo &mf : manifests) {
                const QVariantMap st = Vdf::parseFile(mf.absoluteFilePath()).value(QStringLiteral("appstate")).toMap();
                const QString appid = st.value(QStringLiteral("appid")).toString();
                const QString name = st.value(QStringLiteral("name")).toString();
                if (appid.isEmpty() || name.isEmpty() || appid == QLatin1String("228980") || notGame.match(name).hasMatch() || seen.contains(appid))
                    continue;
                seen.insert(appid);
                GameEntry g;
                g.launcher = QStringLiteral("steam");
                g.id = QStringLiteral("steam:") + appid;
                g.name = name;
                g.launch = QStringLiteral("steam://rungameid/") + appid;
                g.storeUri = QStringLiteral("steam://nav/games/details/") + appid;
                g.installDir = lib + QStringLiteral("/steamapps/common/") + st.value(QStringLiteral("installdir")).toString();
                g.coverPath = steamCover(root, appid);
                out << g;
            }
        }
    }
}

#ifdef Q_OS_WIN
void scanGog(QVector<GameEntry> &out)
{
    QSet<QString> seen;
    for (const char *path : {"HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\GOG.com\\Games", "HKEY_LOCAL_MACHINE\\SOFTWARE\\GOG.com\\Games"}) {
        QSettings s(QString::fromLatin1(path), QSettings::NativeFormat);
        for (const QString &k : s.childGroups()) {
            s.beginGroup(k);
            GameEntry g;
            g.launcher = QStringLiteral("gog");
            const QString gid = regStr(s, QStringLiteral("gameID")).isEmpty() ? k : regStr(s, QStringLiteral("gameID"));
            g.id = QStringLiteral("gog:") + gid;
            g.name = regStr(s, QStringLiteral("gameName"));
            g.installDir = QDir::fromNativeSeparators(regStr(s, QStringLiteral("path")));
            const QString exe = QDir::fromNativeSeparators(regStr(s, QStringLiteral("exe")));
            g.workDir = QDir::fromNativeSeparators(regStr(s, QStringLiteral("workingDir")));
            s.endGroup();
            if (g.name.isEmpty() || seen.contains(gid) || !QFileInfo::exists(exe))
                continue;
            seen.insert(gid);
            g.launch = exe;
            if (g.workDir.isEmpty())
                g.workDir = QFileInfo(exe).absolutePath();
            g.storeUri = QStringLiteral("goggalaxy://openGameView/") + gid;
            g.icon = fileImage(exe, 128);
            out << g;
        }
    }
}

void scanEpic(QVector<GameEntry> &out)
{
    const QString dir = qEnvironmentVariable("PROGRAMDATA", QStringLiteral("C:/ProgramData")) + QStringLiteral("/Epic/EpicGamesLauncher/Data/Manifests");
    const QFileInfoList items = QDir(dir).entryInfoList({QStringLiteral("*.item")}, QDir::Files);
    for (const QFileInfo &fi : items) {
        QFile f(fi.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        if (o.value(QStringLiteral("bIsIncompleteInstall")).toBool())
            continue;
        const QString app = o.value(QStringLiteral("AppName")).toString();
        const QString main = o.value(QStringLiteral("MainGameAppName")).toString();
        if (!main.isEmpty() && main != app)
            continue; // дополнение
        const QJsonArray cats = o.value(QStringLiteral("AppCategories")).toArray();
        bool game = cats.isEmpty();
        for (const QJsonValue &c : cats)
            game = game || c.toString() == QLatin1String("games");
        if (!game)
            continue; // Unreal Engine и прочие не-игры
        GameEntry g;
        g.launcher = QStringLiteral("epic");
        g.id = QStringLiteral("epic:") + app;
        g.name = o.value(QStringLiteral("DisplayName")).toString();
        g.installDir = QDir::fromNativeSeparators(o.value(QStringLiteral("InstallLocation")).toString());
        const QString exe = g.installDir + u'/' + QDir::fromNativeSeparators(o.value(QStringLiteral("LaunchExecutable")).toString());
        g.launch = QStringLiteral("com.epicgames.launcher://apps/%1%3A%2%3A%3?action=launch&silent=true")
                       .arg(o.value(QStringLiteral("CatalogNamespace")).toString(), o.value(QStringLiteral("CatalogItemId")).toString(), app);
        g.storeUri = QStringLiteral("com.epicgames.launcher://library");
        g.icon = fileImage(exe, 128);
        if (!g.name.isEmpty())
            out << g;
    }
}

void scanUbisoft(QVector<GameEntry> &out, const QVector<UninstallInfo> &un)
{
    QSettings s(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\Ubisoft\\Launcher\\Installs"), QSettings::NativeFormat);
    for (const QString &id : s.childGroups()) {
        const QString dir = QDir::fromNativeSeparators(s.value(id + QStringLiteral("/InstallDir")).toString());
        if (dir.isEmpty() || !QFileInfo(dir).isDir())
            continue;
        GameEntry g;
        g.launcher = QStringLiteral("ubisoft");
        g.id = QStringLiteral("ubisoft:") + id;
        g.installDir = QDir::cleanPath(dir);
        QString exe;
        for (const UninstallInfo &u : un) {
            if (u.key == QStringLiteral("Uplay Install ") + id) {
                g.name = u.name;
                exe = exeFromIcon(u.icon);
            }
        }
        if (g.name.isEmpty())
            g.name = QFileInfo(g.installDir).fileName();
        if (exe.isEmpty())
            exe = biggestExe(g.installDir);
        g.launch = QStringLiteral("uplay://launch/%1/0").arg(id);
        g.icon = fileImage(exe, 128);
        out << g;
    }
}

void scanEa(QVector<GameEntry> &out, const QVector<UninstallInfo> &un)
{
    static const QRegularExpression launcherApp(QStringLiteral("^(ea app|ea desktop|origin|ea)$"), QRegularExpression::CaseInsensitiveOption);
    QSet<QString> seen;
    for (const UninstallInfo &u : un) {
        if (!u.publisher.contains(QLatin1String("Electronic Arts"), Qt::CaseInsensitive) || launcherApp.match(u.name).hasMatch()
            || seen.contains(u.name))
            continue;
        QString exe = exeFromIcon(u.icon);
        if (exe.isEmpty() && !u.location.isEmpty())
            exe = biggestExe(u.location);
        if (exe.isEmpty())
            continue;
        seen.insert(u.name);
        GameEntry g;
        g.launcher = QStringLiteral("ea");
        g.id = QStringLiteral("ea:") + u.key;
        g.name = u.name;
        g.installDir = u.location.isEmpty() ? QFileInfo(exe).absolutePath() : u.location;
        g.launch = exe; // EA app перехватывает запуск сам
        g.workDir = QFileInfo(exe).absolutePath();
        g.icon = fileImage(exe, 128);
        out << g;
    }
}
#endif

} // namespace

// ================================================================ API

namespace AppCatalog {

const QVector<Category> &categories()
{
    static const QVector<Category> c = {
        {QStringLiteral("games"), QStringLiteral("Игры"), 0xE7FC},
        {QStringLiteral("browsers"), QStringLiteral("Браузеры"), 0xE774},
        {QStringLiteral("3d"), QStringLiteral("3D и CAD"), 0xF158},
        {QStringLiteral("databases"), QStringLiteral("Базы данных"), 0xEE94},
        {QStringLiteral("development"), QStringLiteral("Разработка"), 0xE943},
        {QStringLiteral("graphics"), QStringLiteral("Графика и фото"), 0xE790},
        {QStringLiteral("media"), QStringLiteral("Видео и музыка"), 0xE8B2},
        {QStringLiteral("office"), QStringLiteral("Документы"), 0xE8A5},
        {QStringLiteral("communication"), QStringLiteral("Общение"), 0xE8BD},
        {QStringLiteral("system"), QStringLiteral("Система и утилиты"), 0xE912},
        {QStringLiteral("other"), QStringLiteral("Прочее"), 0xE71D},
    };
    return c;
}

QString categoryTitle(const QString &key)
{
    for (const Category &c : categories()) {
        if (c.key == key)
            return L(c.title.toUtf8().constData());
    }
    return L("Прочее");
}

QString classify(const QString &name, const QString &path, const QStringList &desktopCategories)
{
    // Сначала по названию (оно надёжнее), затем по пути и категориям .desktop
    for (const Rule &r : rules()) {
        if (r.re.match(name).hasMatch())
            return QString::fromLatin1(r.category);
    }
    const QString byDesktop = fromDesktopCategories(desktopCategories);
    if (!byDesktop.isEmpty())
        return byDesktop;
    for (const Rule &r : rules()) {
        if (r.re.match(QFileInfo(path).fileName()).hasMatch() || r.re.match(path).hasMatch())
            return QString::fromLatin1(r.category);
    }
    return QStringLiteral("other");
}

QVector<AppEntry> scanApps()
{
    QVector<AppEntry> out;
#ifdef Q_OS_WIN
    out = scanWindowsApps();
    for (AppEntry &a : out)
        a.category = classify(a.name, a.path.isEmpty() ? a.id : a.path);
#elif defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    out = scanDesktopFiles();
#else
    // macOS: /Applications
    const QFileInfoList apps = QDir(QStringLiteral("/Applications")).entryInfoList({QStringLiteral("*.app")}, QDir::Dirs);
    for (const QFileInfo &fi : apps) {
        AppEntry a;
        a.id = fi.absoluteFilePath();
        a.name = fi.completeBaseName();
        a.launch = fi.absoluteFilePath();
        a.path = fi.absoluteFilePath();
        a.category = classify(a.name, a.path);
        out << a;
    }
#endif
    std::sort(out.begin(), out.end(), [](const AppEntry &a, const AppEntry &b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
    return out;
}

QVector<GameEntry> scanGames()
{
    QVector<GameEntry> out;
    scanSteam(out);
#ifdef Q_OS_WIN
    const QVector<UninstallInfo> un = uninstallEntries();
    scanGog(out);
    scanEpic(out);
    scanUbisoft(out, un);
    scanEa(out, un);
#endif
    std::sort(out.begin(), out.end(), [](const GameEntry &a, const GameEntry &b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
    return out;
}

// В settings.ini — читаемо: [appCategories] <закодированный id>=games
static QString settingsKey(const QString &id)
{
    return QString::fromLatin1(QUrl::toPercentEncoding(id));
}

QString categoryOverride(const QString &id)
{
    AppSettings s;
    s.beginGroup(QStringLiteral("appCategories"));
    return s.value(settingsKey(id)).toString();
}

void setCategoryOverride(const QString &id, const QString &category)
{
    AppSettings s;
    s.beginGroup(QStringLiteral("appCategories"));
    if (category.isEmpty())
        s.remove(settingsKey(id));
    else
        s.setValue(settingsKey(id), category);
}

bool isHidden(const QString &id)
{
    return AppSettings().value(QStringLiteral("apps/hidden")).toStringList().contains(id);
}

void setHidden(const QString &id, bool hidden)
{
    AppSettings s;
    QStringList l = s.value(QStringLiteral("apps/hidden")).toStringList();
    l.removeAll(id);
    if (hidden)
        l << id;
    s.setValue(QStringLiteral("apps/hidden"), l);
}

bool launchApp(const AppEntry &app, bool elevated, QString *error)
{
#ifdef Q_OS_WIN
    const QString target = elevated && !app.path.isEmpty() ? QDir::toNativeSeparators(app.path) : app.launch;
    const auto r = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, elevated ? L"runas" : L"open", reinterpret_cast<LPCWSTR>(target.utf16()),
                                                            nullptr, nullptr, SW_SHOWNORMAL));
    if (r <= 32 && error)
        *error = L("Не удалось запустить «%1» (код %2)").arg(app.name).arg(qint64(r));
    return r > 32;
#else
    Q_UNUSED(elevated)
#  ifdef Q_OS_MACOS
    const bool ok = QProcess::startDetached(QStringLiteral("open"), {app.launch});
#  else
    const bool ok = QProcess::startDetached(app.launch, app.args, QDir::homePath());
#  endif
    if (!ok && error)
        *error = L("Не удалось запустить «%1»").arg(app.name);
    return ok;
#endif
}

bool launchGame(const GameEntry &g, QString *error)
{
    const bool uri = g.launch.contains(QLatin1String("://"));
#ifdef Q_OS_WIN
    const QString target = uri ? g.launch : QDir::toNativeSeparators(g.launch);
    const QString dir = QDir::toNativeSeparators(g.workDir);
    const auto r = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", reinterpret_cast<LPCWSTR>(target.utf16()), nullptr,
                                                            dir.isEmpty() ? nullptr : reinterpret_cast<LPCWSTR>(dir.utf16()), SW_SHOWNORMAL));
    const bool ok = r > 32;
#else
    const bool ok = uri ? QDesktopServices::openUrl(QUrl(g.launch)) : QProcess::startDetached(g.launch, {}, g.workDir);
#endif
    if (!ok && error)
        *error = L("Не удалось запустить «%1»").arg(g.name);
    return ok;
}

QString launcherTitle(const QString &launcher)
{
    if (launcher == u"steam")
        return QStringLiteral("Steam");
    if (launcher == u"gog")
        return QStringLiteral("GOG");
    if (launcher == u"epic")
        return QStringLiteral("Epic Games");
    if (launcher == u"ubisoft")
        return QStringLiteral("Ubisoft Connect");
    if (launcher == u"ea")
        return QStringLiteral("EA app");
    return launcher;
}

} // namespace AppCatalog
