#include "webapps.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include "appsettings.h"
#include <QUrl>

QString WebApp::startUrl() const
{
    QString e = entry.trimmed();
    while (e.startsWith(u'/'))
        e.remove(0, 1);
    return QStringLiteral("https://") + host() + u'/' + e;
}

bool WebApp::handles(const QString &fileName) const
{
    const QString suffix = QFileInfo(fileName).suffix().toLower();
    if (suffix.isEmpty())
        return false;
    for (const QString &t : types) {
        if (t.compare(suffix, Qt::CaseInsensitive) == 0 || t == QLatin1String("*"))
            return true;
    }
    return false;
}

// ---------------------------------------------------------------- расширения

static QJsonObject readJson(const QString &file)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QByteArray data = f.readAll();
    if (data.startsWith("\xEF\xBB\xBF"))
        data.remove(0, 3);
    return QJsonDocument::fromJson(data).object();
}

bool BrowserExtension::readManifest(QString *err)
{
    const QJsonObject m = readJson(QDir(path).filePath(QStringLiteral("manifest.json")));
    if (m.isEmpty()) {
        if (err)
            *err = QStringLiteral("manifest.json");
        return false;
    }
    const QString defLocale = m.value(QStringLiteral("default_locale")).toString();
    QJsonObject messages;
    if (!defLocale.isEmpty())
        messages = readJson(QDir(path).filePath(QStringLiteral("_locales/%1/messages.json").arg(defLocale)));
    const auto msg = [&](QString s) {
        static const QRegularExpression re(QStringLiteral("^__MSG_(\\w+)__$"));
        const auto mm = re.match(s);
        if (!mm.hasMatch())
            return s;
        const QString key = mm.captured(1);
        for (auto it = messages.begin(); it != messages.end(); ++it) {
            if (it.key().compare(key, Qt::CaseInsensitive) == 0)
                return it.value().toObject().value(QStringLiteral("message")).toString(s);
        }
        return s;
    };
    name = msg(m.value(QStringLiteral("name")).toString());
    if (name.isEmpty())
        name = QFileInfo(path).fileName();
    version = m.value(QStringLiteral("version")).toString();

    const QJsonObject action = m.value(QStringLiteral("action")).toObject().isEmpty()
                                   ? m.value(QStringLiteral("browser_action")).toObject()
                                   : m.value(QStringLiteral("action")).toObject();
    popup = action.value(QStringLiteral("default_popup")).toString();
    options = m.value(QStringLiteral("options_ui")).toObject().value(QStringLiteral("page")).toString();
    if (options.isEmpty())
        options = m.value(QStringLiteral("options_page")).toString();

    // самая крупная иконка
    iconFile.clear();
    const auto pickIcon = [&](const QJsonValue &v) {
        if (v.isString()) {
            iconFile = v.toString();
            return;
        }
        int best = -1;
        const QJsonObject o = v.toObject();
        for (auto it = o.begin(); it != o.end(); ++it) {
            if (it.key().toInt() > best) {
                best = it.key().toInt();
                iconFile = it.value().toString();
            }
        }
    };
    pickIcon(m.value(QStringLiteral("icons")));
    if (iconFile.isEmpty())
        pickIcon(action.value(QStringLiteral("default_icon")));
    return true;
}

QIcon BrowserExtension::icon() const
{
    if (iconFile.isEmpty())
        return {};
    const QString f = QDir(path).filePath(iconFile);
    return QFileInfo::exists(f) ? QIcon(f) : QIcon();
}

// ---------------------------------------------------------------- хранение

namespace WebApps {

QVector<WebApp> apps()
{
    AppSettings s;
    QVector<WebApp> out;
    const int n = s.beginReadArray(QStringLiteral("browser/apps"));
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        WebApp a;
        a.id = s.value(QStringLiteral("id")).toString();
        a.name = s.value(QStringLiteral("name")).toString();
        a.folder = s.value(QStringLiteral("folder")).toString();
        a.entry = s.value(QStringLiteral("entry"), QStringLiteral("index.html")).toString();
        a.types = s.value(QStringLiteral("types")).toStringList();
        a.openByDefault = s.value(QStringLiteral("default"), false).toBool();
        if (!a.id.isEmpty() && !a.folder.isEmpty())
            out << a;
    }
    s.endArray();
    return out;
}

void setApps(const QVector<WebApp> &list)
{
    AppSettings s;
    s.remove(QStringLiteral("browser/apps"));
    s.beginWriteArray(QStringLiteral("browser/apps"), int(list.size()));
    for (int i = 0; i < list.size(); ++i) {
        s.setArrayIndex(i);
        const WebApp &a = list[i];
        s.setValue(QStringLiteral("id"), a.id);
        s.setValue(QStringLiteral("name"), a.name);
        s.setValue(QStringLiteral("folder"), a.folder);
        s.setValue(QStringLiteral("entry"), a.entry);
        s.setValue(QStringLiteral("types"), a.types);
        s.setValue(QStringLiteral("default"), a.openByDefault);
    }
    s.endArray();
}

QVector<WebApp> appsFor(const QString &fileName)
{
    QVector<WebApp> out;
    for (const WebApp &a : apps()) {
        if (a.handles(fileName))
            out << a;
    }
    return out;
}

const WebApp *defaultFor(const QString &fileName, const QVector<WebApp> &list)
{
    for (const WebApp &a : list) {
        if (a.openByDefault && a.handles(fileName))
            return &a;
    }
    return nullptr;
}

QString makeId(const QString &name, const QVector<WebApp> &existing)
{
    QString base;
    for (QChar c : name.toLower()) {
        if ((c >= u'a' && c <= u'z') || (c >= u'0' && c <= u'9'))
            base += c;
        else if (!base.isEmpty() && !base.endsWith(u'-'))
            base += u'-';
    }
    while (base.endsWith(u'-'))
        base.chop(1);
    if (base.isEmpty())
        base = QStringLiteral("app");
    base = base.left(40);
    QString id = base;
    for (int n = 2;; ++n) {
        bool taken = false;
        for (const WebApp &a : existing)
            taken = taken || a.id == id;
        if (!taken)
            return id;
        id = base + QString::number(n);
    }
}

QVector<BrowserExtension> extensions()
{
    AppSettings s;
    QVector<BrowserExtension> out;
    const int n = s.beginReadArray(QStringLiteral("browser/extensions"));
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        BrowserExtension e;
        e.path = s.value(QStringLiteral("path")).toString();
        e.enabled = s.value(QStringLiteral("enabled"), true).toBool();
        e.id = s.value(QStringLiteral("id")).toString();
        if (e.path.isEmpty())
            continue;
        e.readManifest();
        out << e;
    }
    s.endArray();
    return out;
}

void setExtensions(const QVector<BrowserExtension> &list)
{
    AppSettings s;
    s.remove(QStringLiteral("browser/extensions"));
    s.beginWriteArray(QStringLiteral("browser/extensions"), int(list.size()));
    for (int i = 0; i < list.size(); ++i) {
        s.setArrayIndex(i);
        s.setValue(QStringLiteral("path"), list[i].path);
        s.setValue(QStringLiteral("enabled"), list[i].enabled);
        s.setValue(QStringLiteral("id"), list[i].id);
    }
    s.endArray();
}

QString homePage()
{
    return AppSettings().value(QStringLiteral("browser/home")).toString().trimmed();
}

QString searchUrl()
{
    QString s = AppSettings().value(QStringLiteral("browser/search")).toString().trimmed();
    if (!s.contains(QLatin1String("%1")))
        s = QStringLiteral("https://www.google.com/search?q=%1");
    return s;
}

QString downloadMode()
{
    return AppSettings().value(QStringLiteral("browser/downloads"), QStringLiteral("active")).toString();
}

QString urlFromInput(const QString &input)
{
    const QString text = input.trimmed();
    if (text.isEmpty())
        return {};
    static const QRegularExpression scheme(QStringLiteral("^[a-zA-Z][a-zA-Z0-9+.-]*:"));
    // C:\путь или C:/путь — локальный файл
    if (text.size() > 2 && text[1] == u':' && (text[2] == u'\\' || text[2] == u'/'))
        return QUrl::fromLocalFile(QDir::fromNativeSeparators(text)).toString(QUrl::FullyEncoded);
    if (text.startsWith(QLatin1String("\\\\")))
        return QUrl::fromLocalFile(QDir::fromNativeSeparators(text)).toString(QUrl::FullyEncoded);
    if (scheme.match(text).hasMatch() && !text.contains(u' ')) {
        // «localhost:8080» тоже похоже на схему — отличаем по цифрам после двоеточия
        static const QRegularExpression hostPort(QStringLiteral("^[\\w.-]+:\\d+(/|$)"));
        if (!hostPort.match(text).hasMatch())
            return text;
    }
    static const QRegularExpression hostLike(QStringLiteral("^([\\w-]+\\.)+[\\w-]{2,}(:\\d+)?(/\\S*)?$|^localhost(:\\d+)?(/\\S*)?$|^\\d{1,3}(\\.\\d{1,3}){3}(:\\d+)?(/\\S*)?$"));
    if (hostLike.match(text).hasMatch()) {
        const bool local = text.startsWith(QLatin1String("localhost")) || text.startsWith(QLatin1String("127.")) || text.startsWith(QLatin1String("192.168."));
        return (local ? QStringLiteral("http://") : QStringLiteral("https://")) + text;
    }
    return searchUrl().arg(QString::fromLatin1(QUrl::toPercentEncoding(text)));
}

bool isBrowserViewable(const QString &fileName)
{
    static const QStringList ext = {
        QStringLiteral("pdf"), QStringLiteral("svg"), QStringLiteral("htm"), QStringLiteral("html"), QStringLiteral("xhtml"),
        QStringLiteral("mp4"), QStringLiteral("m4v"), QStringLiteral("webm"), QStringLiteral("mkv"), QStringLiteral("mov"),
        QStringLiteral("mp3"), QStringLiteral("m4a"), QStringLiteral("aac"), QStringLiteral("ogg"), QStringLiteral("oga"),
        QStringLiteral("opus"), QStringLiteral("wav"), QStringLiteral("flac"),
        QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("gif"), QStringLiteral("webp"),
        QStringLiteral("avif"), QStringLiteral("bmp"), QStringLiteral("ico"),
        QStringLiteral("txt"), QStringLiteral("log"), QStringLiteral("json"), QStringLiteral("xml"), QStringLiteral("csv"),
        QStringLiteral("md")};
    return ext.contains(QFileInfo(fileName).suffix().toLower());
}

bool openInsideEnabled()
{
    return AppSettings().value(QStringLiteral("browser/openInside"), true).toBool();
}

QStringList openOutsideSuffixes()
{
    QStringList out;
    const QString raw = AppSettings().value(QStringLiteral("browser/openOutside")).toString();
    for (QString s : raw.split(QRegularExpression(QStringLiteral("[\\s,;]+")), Qt::SkipEmptyParts)) {
        while (s.startsWith(u'*') || s.startsWith(u'.'))
            s.remove(0, 1);
        if (!s.isEmpty())
            out << s.toLower();
    }
    return out;
}

bool shouldOpenInside(const QString &fileName)
{
    return openInsideEnabled() && isBrowserViewable(fileName)
           && !openOutsideSuffixes().contains(QFileInfo(fileName).suffix().toLower());
}

} // namespace WebApps
