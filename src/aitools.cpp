#include "aitools.h"

#include "appcatalog.h"
#include "appsettings.h"
#include "fileops.h"
#include "fileusage.h"
#include "folderview.h"
#include "i18n.h"
#include "mainwindow.h"
#include "pane.h"
#include "browserview.h"
#include "vfs.h"
#include "webserver.h"
#include "workspace.h"

#include <QApplication>
#include <QCheckBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMimeDatabase>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QStringDecoder>
#include <QSysInfo>
#include <QThread>
#include <QVBoxLayout>

namespace AiTools {

namespace {

// ---------------------------------------------------------------- схемы

QJsonObject prop(const char *type, const QString &description)
{
    return QJsonObject{{QStringLiteral("type"), QString::fromLatin1(type)}, {QStringLiteral("description"), description}};
}

QJsonObject arrayOfStrings(const QString &description)
{
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                       {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
                       {QStringLiteral("description"), description}};
}

QJsonObject schema(const QJsonObject &props, const QStringList &required = {})
{
    QJsonObject s{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), props}};
    if (!required.isEmpty())
        s.insert(QStringLiteral("required"), QJsonArray::fromStringList(required));
    return s;
}

QString json(const QJsonValue &v)
{
    if (v.isObject())
        return QString::fromUtf8(QJsonDocument(v.toObject()).toJson(QJsonDocument::Indented));
    if (v.isArray())
        return QString::fromUtf8(QJsonDocument(v.toArray()).toJson(QJsonDocument::Indented));
    return v.toVariant().toString();
}

Result ok(const QJsonValue &v) { return Result{json(v), false}; }
Result ok(const QString &text) { return Result{text, false}; }
Result fail(const QString &text) { return Result{text, true}; }

QString native(const QString &p) { return QDir::toNativeSeparators(p); }

// ---------------------------------------------------------------- окно и пути

MainWindow *mainWindow()
{
    const QList<MainWindow *> list = MainWindow::windowsByActivation();
    return list.isEmpty() ? nullptr : list.first();
}

FolderView *activeView()
{
    MainWindow *w = mainWindow();
    return w ? w->active() : nullptr;
}

QString activeFolder()
{
    FolderView *v = activeView();
    if (v && !v->currentPath().isEmpty() && !v->isVirtual())
        return v->currentPath();
    return QDir::homePath();
}

// Путь от модели: родные разделители, «~», относительный — от активной папки
QString resolve(const QString &raw)
{
    QString p = raw.trimmed();
    if (p.size() >= 2 && p.startsWith(u'"') && p.endsWith(u'"'))
        p = p.mid(1, p.size() - 2);
    if (p.isEmpty() || p == u'.')
        return activeFolder();
    p = QDir::fromNativeSeparators(p);
    if (p == u'~' || p.startsWith(QLatin1String("~/")))
        p = QDir::homePath() + p.mid(1);
    if (QDir::isRelativePath(p))
        p = activeFolder() + u'/' + p;
    p = QDir::cleanPath(p);
#ifdef Q_OS_WIN
    if (p.size() == 2 && p.at(1) == u':')
        p += u'/'; // «C:» → «C:/»
#endif
    return p;
}

QStringList resolveList(const QJsonValue &v)
{
    QStringList out;
    if (v.isString())
        out << resolve(v.toString());
    for (const QJsonValue &x : v.toArray())
        out << resolve(x.toString());
    out.removeAll(QString());
    return out;
}

QString isoTime(const QDateTime &t) { return t.isValid() ? t.toString(Qt::ISODate) : QString(); }

QJsonObject entryJson(const QFileInfo &fi, bool withPath)
{
    QJsonObject o{{QStringLiteral("name"), fi.fileName()}, {QStringLiteral("type"), fi.isDir() ? QStringLiteral("dir") : QStringLiteral("file")}};
    if (withPath)
        o.insert(QStringLiteral("path"), native(fi.absoluteFilePath()));
    if (!fi.isDir())
        o.insert(QStringLiteral("size"), double(fi.size()));
    o.insert(QStringLiteral("modified"), isoTime(fi.lastModified()));
    if (fi.isSymLink())
        o.insert(QStringLiteral("link_target"), native(fi.symLinkTarget()));
    if (fi.isHidden())
        o.insert(QStringLiteral("hidden"), true);
    return o;
}

// Тяжёлая работа — в отдельном потоке, ответ — в главном
void runAsync(std::function<Result()> work, const Done &done)
{
    auto *res = new Result;
    QThread *t = QThread::create([res, work] { *res = work(); });
    QObject::connect(t, &QThread::finished, qApp, [t, res, done] {
        done(*res);
        delete res;
        t->deleteLater();
    });
    t->start();
}

bool looksBinary(const QByteArray &data)
{
    const int n = int(qMin<qsizetype>(data.size(), 8192));
    for (int i = 0; i < n; ++i) {
        if (data.at(i) == '\0')
            return true;
    }
    return false;
}

QString decodeText(const QByteArray &data)
{
    QStringDecoder utf8(QStringDecoder::Utf8);
    QString s = utf8.decode(data);
    if (!utf8.hasError())
        return s;
    QStringDecoder sys(QStringDecoder::System);
    return sys.decode(data);
}

// ---------------------------------------------------------------- инструменты

Result listDirectory(const QJsonObject &a)
{
    const QString dir = resolve(a.value(QStringLiteral("path")).toString());
    QFileInfo di(dir);
    if (parseLocation(dir).isVirtual())
        return fail(QStringLiteral("Only local folders are supported: %1").arg(dir));
    if (!di.isDir())
        return fail(QStringLiteral("Not a folder: %1").arg(native(dir)));
    const QString pattern = a.value(QStringLiteral("pattern")).toString();
    const int depth = qBound(1, a.value(QStringLiteral("depth")).toInt(1), 4);
    const int limit = qBound(1, a.value(QStringLiteral("limit")).toInt(500), 5000);
    const bool hidden = a.value(QStringLiteral("include_hidden")).toBool(true);
    QRegularExpression rx;
    if (!pattern.isEmpty())
        rx = QRegularExpression(QRegularExpression::wildcardToRegularExpression(pattern), QRegularExpression::CaseInsensitiveOption);

    QJsonArray items;
    int total = 0;
    bool truncated = false;
    std::function<void(const QString &, int)> walk = [&](const QString &path, int level) {
        QDir d(path);
        QDir::Filters f = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System;
        if (hidden)
            f |= QDir::Hidden;
        const QFileInfoList list = d.entryInfoList(f, QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
        for (const QFileInfo &fi : list) {
            const bool match = pattern.isEmpty() || rx.match(fi.fileName()).hasMatch();
            if (match) {
                ++total;
                if (items.size() < limit)
                    items.append(entryJson(fi, depth > 1));
                else
                    truncated = true;
            }
            if (fi.isDir() && !fi.isSymLink() && level + 1 < depth && items.size() < limit)
                walk(fi.absoluteFilePath(), level + 1);
        }
    };
    walk(di.absoluteFilePath(), 0);
    QJsonObject out{{QStringLiteral("path"), native(di.absoluteFilePath())}, {QStringLiteral("count"), total},
                    {QStringLiteral("items"), items}};
    if (truncated)
        out.insert(QStringLiteral("truncated"), true);
    return ok(out);
}

Result readTextFile(const QJsonObject &a)
{
    const QString path = resolve(a.value(QStringLiteral("path")).toString());
    QFileInfo fi(path);
    if (!fi.isFile())
        return fail(QStringLiteral("File not found: %1").arg(native(path)));
    const qint64 offset = qMax<qint64>(0, qint64(a.value(QStringLiteral("offset")).toDouble(0)));
    const qint64 maxBytes = qBound<qint64>(qint64(1), qint64(a.value(QStringLiteral("max_bytes")).toDouble(200000)), qint64(2000000));
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("Cannot open %1: %2").arg(native(path), f.errorString()));
    if (offset > 0 && !f.seek(offset))
        return fail(QStringLiteral("Offset is past the end of the file"));
    const QByteArray data = f.read(maxBytes);
    if (looksBinary(data))
        return fail(QStringLiteral("%1 is a binary file (%2 bytes); use file_info instead.").arg(native(path)).arg(fi.size()));
    QString text = decodeText(data);
    const qint64 end = offset + data.size();
    if (end < fi.size())
        text += QStringLiteral("\n\n[… truncated: read bytes %1–%2 of %3; call again with offset=%2 to continue]").arg(offset).arg(end).arg(fi.size());
    return ok(text);
}

Result fileInfo(const QJsonObject &a)
{
    const QString path = resolve(a.value(QStringLiteral("path")).toString());
    QFileInfo fi(path);
    if (!fi.exists())
        return fail(QStringLiteral("Not found: %1").arg(native(path)));
    QJsonObject o = entryJson(fi, true);
    o.insert(QStringLiteral("created"), isoTime(fi.birthTime()));
    o.insert(QStringLiteral("readable"), fi.isReadable());
    o.insert(QStringLiteral("writable"), fi.isWritable());
    if (fi.isDir()) {
        QDir d(path);
        o.insert(QStringLiteral("entries"), int(d.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System).size()));
        const QStorageInfo st(path);
        if (st.isValid()) {
            o.insert(QStringLiteral("volume"), st.displayName());
            o.insert(QStringLiteral("free_bytes"), double(st.bytesAvailable()));
            o.insert(QStringLiteral("total_bytes"), double(st.bytesTotal()));
        }
    } else {
        o.insert(QStringLiteral("mime"), QMimeDatabase().mimeTypeForFile(fi).name());
        o.insert(QStringLiteral("executable"), fi.isExecutable());
    }
    return ok(o);
}

Result searchFiles(const QJsonObject &a)
{
    const QString root = resolve(a.value(QStringLiteral("root")).toString());
    if (!QFileInfo(root).isDir())
        return fail(QStringLiteral("Not a folder: %1").arg(native(root)));
    const QString query = a.value(QStringLiteral("name")).toString().trimmed();
    const QString content = a.value(QStringLiteral("content")).toString();
    const int limit = qBound(1, a.value(QStringLiteral("limit")).toInt(200), 2000);
    const int maxDepth = qBound(1, a.value(QStringLiteral("max_depth")).toInt(20), 64);
    if (query.isEmpty() && content.isEmpty())
        return fail(QStringLiteral("Give a name pattern, a content string, or both"));
    QRegularExpression rx;
    const bool wildcard = query.contains(u'*') || query.contains(u'?');
    if (wildcard)
        rx = QRegularExpression(QRegularExpression::wildcardToRegularExpression(query), QRegularExpression::CaseInsensitiveOption);
    const QByteArray needle = content.toUtf8();
    const int rootDepth = int(QDir::cleanPath(root).count(u'/'));

    QJsonArray found;
    QElapsedTimer timer;
    timer.start();
    int scanned = 0;
    bool timedOut = false;
    QDirIterator it(root, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo fi = it.fileInfo();
        if (++scanned % 512 == 0 && timer.elapsed() > 25000) {
            timedOut = true;
            break;
        }
        if (int(fi.absoluteFilePath().count(u'/')) - rootDepth > maxDepth)
            continue;
        const QString name = fi.fileName();
        if (!query.isEmpty()) {
            const bool hit = wildcard ? rx.match(name).hasMatch() : name.contains(query, Qt::CaseInsensitive);
            if (!hit)
                continue;
        }
        if (!needle.isEmpty()) {
            if (!fi.isFile() || fi.size() > 8 * 1024 * 1024)
                continue;
            QFile f(fi.absoluteFilePath());
            if (!f.open(QIODevice::ReadOnly))
                continue;
            const QByteArray data = f.readAll();
            if (looksBinary(data))
                continue;
            const int pos = int(data.indexOf(needle));
            if (pos < 0)
                continue;
            QJsonObject o = entryJson(fi, true);
            const int line = int(data.left(pos).count('\n')) + 1;
            const int ls = int(data.lastIndexOf('\n', pos)) + 1;
            int le = int(data.indexOf('\n', pos));
            if (le < 0)
                le = int(data.size());
            o.insert(QStringLiteral("line"), line);
            o.insert(QStringLiteral("match"), decodeText(data.mid(ls, qMin(le - ls, 300))).trimmed());
            found.append(o);
        } else {
            found.append(entryJson(fi, true));
        }
        if (found.size() >= limit)
            break;
    }
    QJsonObject out{{QStringLiteral("root"), native(root)}, {QStringLiteral("results"), found}, {QStringLiteral("scanned"), scanned}};
    if (found.size() >= limit)
        out.insert(QStringLiteral("limit_reached"), true);
    if (timedOut)
        out.insert(QStringLiteral("timed_out"), true);
    return ok(out);
}

QJsonObject tabJson(QWidget *w)
{
    if (auto *v = qobject_cast<FolderView *>(w))
        return QJsonObject{{QStringLiteral("kind"), QStringLiteral("folder")},
                           {QStringLiteral("path"), v->currentPath().isEmpty() ? QStringLiteral("This PC") : native(v->currentPath())}};
    if (auto *b = qobject_cast<BrowserView *>(w))
        return QJsonObject{{QStringLiteral("kind"), QStringLiteral("browser")}, {QStringLiteral("url"), b->url()}, {QStringLiteral("title"), b->title()}};
    return QJsonObject{{QStringLiteral("kind"), QString::fromLatin1(w->metaObject()->className())}};
}

Result getState(const QJsonObject &)
{
    QJsonArray windows;
    const QList<MainWindow *> list = MainWindow::windowsByActivation();
    for (MainWindow *mw : list) {
        QJsonArray wss;
        for (Workspace *ws : mw->workspaces()) {
            QJsonArray panes;
            for (Pane *p : std::as_const(ws->panes)) {
                QJsonArray tabs;
                for (int i = 0; i < p->count(); ++i) {
                    QJsonObject t = tabJson(p->widgetAt(i));
                    if (i == p->currentIndex())
                        t.insert(QStringLiteral("current"), true);
                    tabs.append(t);
                }
                panes.append(QJsonObject{{QStringLiteral("tabs"), tabs}});
            }
            QJsonObject wo{{QStringLiteral("name"), ws->name}, {QStringLiteral("panes"), panes}};
            if (ws == mw->currentWorkspace())
                wo.insert(QStringLiteral("current"), true);
            wss.append(wo);
        }
        windows.append(QJsonObject{{QStringLiteral("workspaces"), wss}});
    }
    QJsonObject out{{QStringLiteral("os"), QSysInfo::prettyProductName()}, {QStringLiteral("home"), native(QDir::homePath())},
                    {QStringLiteral("windows"), windows}};
    if (FolderView *v = activeView()) {
        out.insert(QStringLiteral("active_folder"), native(v->currentPath()));
        QJsonArray sel;
        for (const QString &p : v->selectedPaths())
            sel.append(native(p));
        out.insert(QStringLiteral("selection"), sel);
    }
    return ok(out);
}

Result openPath(const QJsonObject &a)
{
    const QString path = resolve(a.value(QStringLiteral("path")).toString());
    const bool newTab = a.value(QStringLiteral("new_tab")).toBool(false);
    MainWindow *mw = mainWindow();
    FolderView *v = activeView();
    if (!mw || !v)
        return fail(QStringLiteral("No window is open"));
    QFileInfo fi(path);
    if (!fi.exists() && !parseLocation(path).isVirtual())
        return fail(QStringLiteral("Not found: %1").arg(native(path)));
    if (fi.isDir() || parseLocation(path).isVirtual()) {
        Pane *pane = nullptr;
        for (QWidget *w = v->parentWidget(); w && !pane; w = w->parentWidget())
            pane = qobject_cast<Pane *>(w);
        if (newTab && pane) {
            pane->addTab(path, true);
        } else {
            v->navigate(path);
        }
        mw->raise();
        mw->activateWindow();
        return ok(QStringLiteral("Opened folder %1").arg(native(path)));
    }
    v->openItem(path);
    return ok(QStringLiteral("Opened file %1").arg(native(path)));
}

Result whoUses(const QJsonObject &a)
{
    const QString path = resolve(a.value(QStringLiteral("path")).toString());
    if (!QFileInfo::exists(path))
        return fail(QStringLiteral("Not found: %1").arg(native(path)));
    const FileUsage u = FileUsage::query(path);
    QJsonArray users;
    for (const FileUser &x : u.users)
        users.append(QJsonObject{{QStringLiteral("pid"), double(x.pid)},
                                 {QStringLiteral("process"), x.process},
                                 {QStringLiteral("app"), x.appName},
                                 {QStringLiteral("exe"), native(x.exe)},
                                 {QStringLiteral("how"), FileUsage::kindText(x.kind)},
                                 {QStringLiteral("what"), native(x.path)}});
    QJsonObject out{{QStringLiteral("path"), native(path)}, {QStringLiteral("users"), users}};
    if (u.inaccessible > 0)
        out.insert(QStringLiteral("inaccessible_processes"), u.inaccessible);
    if (!u.error.isEmpty())
        out.insert(QStringLiteral("error"), u.error);
    return ok(out);
}

Result listPrograms(const QJsonObject &a)
{
    const QString q = a.value(QStringLiteral("query")).toString().trimmed();
    const QString cat = a.value(QStringLiteral("category")).toString().trimmed();
    QJsonArray out;
    for (const AppEntry &e : AppCatalog::scanApps()) {
        const QString c = AppCatalog::categoryOverride(e.id).isEmpty() ? e.category : AppCatalog::categoryOverride(e.id);
        if (!q.isEmpty() && !e.name.contains(q, Qt::CaseInsensitive))
            continue;
        if (!cat.isEmpty() && c != cat)
            continue;
        out.append(QJsonObject{{QStringLiteral("id"), e.id}, {QStringLiteral("name"), e.name}, {QStringLiteral("category"), c}});
    }
    QJsonArray cats;
    for (const auto &c : AppCatalog::categories())
        cats.append(c.key);
    return ok(QJsonObject{{QStringLiteral("programs"), out}, {QStringLiteral("categories"), cats}});
}

// ---------------------------------------------------------------- изменения

QString listForHuman(const QStringList &paths)
{
    QStringList lines;
    for (int i = 0; i < paths.size() && i < 15; ++i)
        lines << native(paths.at(i));
    if (paths.size() > 15)
        lines << L("… и ещё %1").arg(paths.size() - 15);
    return lines.join(u'\n');
}

struct Plan
{
    QString title;
    QString details;
    std::function<Result()> run;
};

// Подготовить изменение: проверить аргументы и описать для подтверждения
bool planModify(const QString &name, const QJsonObject &a, Plan *plan, QString *error)
{
    QWidget *parent = mainWindow();
    if (name == u"write_text_file") {
        const QString path = resolve(a.value(QStringLiteral("path")).toString());
        const QString content = a.value(QStringLiteral("content")).toString();
        const bool overwrite = a.value(QStringLiteral("overwrite")).toBool(false);
        const bool exists = QFileInfo::exists(path);
        if (exists && !overwrite) {
            *error = QStringLiteral("%1 already exists; pass overwrite=true to replace it").arg(native(path));
            return false;
        }
        if (QFileInfo(path).isDir()) {
            *error = QStringLiteral("%1 is a folder").arg(native(path));
            return false;
        }
        plan->title = exists ? L("Перезаписать файл %1").arg(native(path)) : L("Создать файл %1").arg(native(path));
        plan->details = content.left(4000) + (content.size() > 4000 ? QStringLiteral("\n…") : QString());
        plan->run = [path, content] {
            QDir().mkpath(QFileInfo(path).absolutePath());
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                return fail(QStringLiteral("Cannot write %1: %2").arg(native(path), f.errorString()));
            const QByteArray data = content.toUtf8();
            f.write(data);
            return ok(QStringLiteral("Wrote %1 bytes to %2").arg(data.size()).arg(native(path)));
        };
        return true;
    }
    if (name == u"create_folder") {
        const QString path = resolve(a.value(QStringLiteral("path")).toString());
        if (QFileInfo(path).isDir()) {
            *error = QStringLiteral("Folder already exists: %1").arg(native(path));
            return false;
        }
        plan->title = L("Создать папку %1").arg(native(path));
        plan->run = [path] {
            return QDir().mkpath(path) ? ok(QStringLiteral("Created %1").arg(native(path))) : fail(QStringLiteral("Cannot create %1").arg(native(path)));
        };
        return true;
    }
    if (name == u"copy_items" || name == u"move_items") {
        const bool move = name == u"move_items";
        const QStringList src = resolveList(a.value(QStringLiteral("sources")));
        const QString dest = resolve(a.value(QStringLiteral("destination")).toString());
        if (src.isEmpty()) {
            *error = QStringLiteral("No sources given");
            return false;
        }
        for (const QString &s : src) {
            if (!QFileInfo::exists(s)) {
                *error = QStringLiteral("Not found: %1").arg(native(s));
                return false;
            }
        }
        if (!QFileInfo(dest).isDir()) {
            *error = QStringLiteral("Destination folder does not exist: %1").arg(native(dest));
            return false;
        }
        plan->title = (move ? L("Переместить в %1") : L("Скопировать в %1")).arg(native(dest));
        plan->details = listForHuman(src);
        plan->run = [src, dest, move, parent = QPointer<QWidget>(parent)] {
            const bool done = FileOps::copyOrMove(parent, src, dest, move);
            return done ? ok(QStringLiteral("%1 %2 item(s) to %3").arg(move ? QStringLiteral("Moved") : QStringLiteral("Copied")).arg(src.size()).arg(native(dest)))
                        : fail(QStringLiteral("The operation failed or was cancelled"));
        };
        return true;
    }
    if (name == u"rename_item") {
        const QString path = resolve(a.value(QStringLiteral("path")).toString());
        const QString newName = a.value(QStringLiteral("new_name")).toString().trimmed();
        if (!QFileInfo::exists(path)) {
            *error = QStringLiteral("Not found: %1").arg(native(path));
            return false;
        }
        if (newName.isEmpty() || newName.contains(u'/') || newName.contains(u'\\')) {
            *error = QStringLiteral("new_name must be a plain name without folders");
            return false;
        }
        const QString target = QFileInfo(path).absolutePath() + u'/' + newName;
        if (QFileInfo::exists(target)) {
            *error = QStringLiteral("%1 already exists").arg(native(target));
            return false;
        }
        plan->title = L("Переименовать %1 → %2").arg(native(path), newName);
        plan->run = [path, target] {
            return QDir().rename(path, target) ? ok(QStringLiteral("Renamed to %1").arg(native(target)))
                                               : fail(QStringLiteral("Cannot rename %1").arg(native(path)));
        };
        return true;
    }
    if (name == u"delete_items") {
        const QStringList paths = resolveList(a.value(QStringLiteral("paths")));
        const bool permanent = a.value(QStringLiteral("permanent")).toBool(false);
        if (paths.isEmpty()) {
            *error = QStringLiteral("No paths given");
            return false;
        }
        for (const QString &p : paths) {
            if (!QFileInfo::exists(p)) {
                *error = QStringLiteral("Not found: %1").arg(native(p));
                return false;
            }
            if (QDir(p).isRoot() || QDir::cleanPath(p) == QDir::cleanPath(QDir::homePath())) {
                *error = QStringLiteral("Refusing to delete %1").arg(native(p));
                return false;
            }
        }
        plan->title = permanent ? L("Удалить навсегда (%1)").arg(paths.size()) : L("Удалить в корзину (%1)").arg(paths.size());
        plan->details = listForHuman(paths);
        plan->run = [paths, permanent, parent = QPointer<QWidget>(parent)] {
            return FileOps::remove(parent, paths, permanent)
                       ? ok(QStringLiteral("Deleted %1 item(s)%2").arg(paths.size()).arg(permanent ? QString() : QStringLiteral(" (to the recycle bin)")))
                       : fail(QStringLiteral("The deletion failed or was cancelled"));
        };
        return true;
    }
    if (name == u"open_with_system") {
        const QString path = resolve(a.value(QStringLiteral("path")).toString());
        if (!QFileInfo::exists(path)) {
            *error = QStringLiteral("Not found: %1").arg(native(path));
            return false;
        }
        plan->title = L("Открыть программой системы: %1").arg(native(path));
        plan->run = [path] {
            FileOps::openPath(path);
            return ok(QStringLiteral("Opened %1").arg(native(path)));
        };
        return true;
    }
    if (name == u"launch_program") {
        const QString id = a.value(QStringLiteral("id")).toString();
        const QString nm = a.value(QStringLiteral("name")).toString();
        AppEntry found;
        bool have = false;
        for (const AppEntry &e : AppCatalog::scanApps()) {
            if ((!id.isEmpty() && e.id == id) || (id.isEmpty() && !nm.isEmpty() && e.name.compare(nm, Qt::CaseInsensitive) == 0)) {
                found = e;
                have = true;
                break;
            }
        }
        if (!have) {
            *error = QStringLiteral("Program not found; call list_programs first");
            return false;
        }
        plan->title = L("Запустить программу «%1»").arg(found.name);
        plan->run = [found] {
            QString err;
            return AppCatalog::launchApp(found, false, &err) ? ok(QStringLiteral("Started %1").arg(found.name)) : fail(err);
        };
        return true;
    }
    if (name == u"start_web_server") {
        const QString folder = resolve(a.value(QStringLiteral("folder")).toString());
        const bool open = a.value(QStringLiteral("open_in_browser")).toBool(true);
        if (!QFileInfo(folder).isDir()) {
            *error = QStringLiteral("Not a folder: %1").arg(native(folder));
            return false;
        }
        plan->title = L("Запустить веб-сервер для папки %1").arg(native(folder));
        plan->run = [folder, open] {
            QString err;
            LocalWebServer *s = WebServers::instance()->start(folder, &err);
            if (!s)
                return fail(err);
            if (open) {
                if (MainWindow *mw = mainWindow())
                    mw->openBrowser(s->url());
            }
            return ok(QStringLiteral("Serving %1 at %2").arg(native(folder), s->url()));
        };
        return true;
    }
    *error = QStringLiteral("Unknown tool %1").arg(name);
    return false;
}

QVector<Tool> buildTools()
{
    QVector<Tool> t;
    const auto add = [&](const char *name, const QString &desc, const QJsonObject &s, Kind k) {
        t.append(Tool{QString::fromLatin1(name), desc, s, k});
    };
    const QString pathNote = QStringLiteral(" Relative paths are resolved against the folder open in the active pane.");
    add("get_state",
        QStringLiteral("Get what is open in Explorer 2: windows, workspaces, panes and tabs, the active folder and the selected files. "
                       "Call this first when the user refers to \"this folder\", \"these files\" or \"what I have open\"."),
        schema({}), Kind::Read);
    add("list_directory",
        QStringLiteral("List a folder: names, types, sizes and modification times. Optional wildcard filter (e.g. *.pdf) and depth up to 4.") + pathNote,
        schema({{QStringLiteral("path"), prop("string", QStringLiteral("Folder path; empty means the active folder"))},
                {QStringLiteral("pattern"), prop("string", QStringLiteral("Wildcard filter for names, e.g. *.jpg"))},
                {QStringLiteral("depth"), prop("integer", QStringLiteral("1 = this folder only (default), up to 4"))},
                {QStringLiteral("include_hidden"), prop("boolean", QStringLiteral("Include hidden items (default true)"))},
                {QStringLiteral("limit"), prop("integer", QStringLiteral("Maximum entries to return (default 500)"))}}),
        Kind::Read);
    add("read_text_file",
        QStringLiteral("Read a text file (source code, logs, configs, CSV, Markdown…). Large files are returned in chunks: use offset to continue.") + pathNote,
        schema({{QStringLiteral("path"), prop("string", QStringLiteral("File path"))},
                {QStringLiteral("offset"), prop("integer", QStringLiteral("Byte offset to start from"))},
                {QStringLiteral("max_bytes"), prop("integer", QStringLiteral("Maximum bytes to read (default 200000)"))}},
               {QStringLiteral("path")}),
        Kind::Read);
    add("file_info", QStringLiteral("Details about a file or folder: size, dates, MIME type, permissions, free space on its drive.") + pathNote,
        schema({{QStringLiteral("path"), prop("string", QStringLiteral("File or folder path"))}}, {QStringLiteral("path")}), Kind::Read);
    add("search_files",
        QStringLiteral("Search a folder tree by file name (substring or wildcard) and/or by text inside files. Returns paths, and for text matches the line.") + pathNote,
        schema({{QStringLiteral("root"), prop("string", QStringLiteral("Folder to search in; empty means the active folder"))},
                {QStringLiteral("name"), prop("string", QStringLiteral("Name substring or wildcard, e.g. report or *.docx"))},
                {QStringLiteral("content"), prop("string", QStringLiteral("Text to find inside files (case-sensitive)"))},
                {QStringLiteral("max_depth"), prop("integer", QStringLiteral("How deep to go (default 20)"))},
                {QStringLiteral("limit"), prop("integer", QStringLiteral("Maximum results (default 200)"))}}),
        Kind::Read);
    add("who_uses_file",
        QStringLiteral("Find which processes have a file or folder open or locked (why it cannot be deleted or renamed).") + pathNote,
        schema({{QStringLiteral("path"), prop("string", QStringLiteral("File or folder path"))}}, {QStringLiteral("path")}), Kind::Read);
    add("open_in_explorer",
        QStringLiteral("Show a folder in Explorer 2 (navigates the active pane or opens a new tab), or open a file the way a double-click does."),
        schema({{QStringLiteral("path"), prop("string", QStringLiteral("Folder or file path"))},
                {QStringLiteral("new_tab"), prop("boolean", QStringLiteral("Open a folder in a new tab instead of the current one"))}},
               {QStringLiteral("path")}),
        Kind::Read);
    add("list_programs", QStringLiteral("List installed programs with their groups (games, browsers, 3D, databases…). Filter by name or category."),
        schema({{QStringLiteral("query"), prop("string", QStringLiteral("Part of the program name"))},
                {QStringLiteral("category"), prop("string", QStringLiteral("Category id from the categories list"))}}),
        Kind::Read);

    add("write_text_file", QStringLiteral("Create or overwrite a text file (UTF-8). Missing parent folders are created. The user may be asked to confirm.") + pathNote,
        schema({{QStringLiteral("path"), prop("string", QStringLiteral("File path"))},
                {QStringLiteral("content"), prop("string", QStringLiteral("Full file content"))},
                {QStringLiteral("overwrite"), prop("boolean", QStringLiteral("Replace the file if it exists (default false)"))}},
               {QStringLiteral("path"), QStringLiteral("content")}),
        Kind::Modify);
    add("create_folder", QStringLiteral("Create a folder (with missing parents).") + pathNote,
        schema({{QStringLiteral("path"), prop("string", QStringLiteral("Folder path"))}}, {QStringLiteral("path")}), Kind::Modify);
    add("copy_items", QStringLiteral("Copy files or folders into a destination folder (asks the user on name conflicts).") + pathNote,
        schema({{QStringLiteral("sources"), arrayOfStrings(QStringLiteral("Paths to copy"))},
                {QStringLiteral("destination"), prop("string", QStringLiteral("Destination folder"))}},
               {QStringLiteral("sources"), QStringLiteral("destination")}),
        Kind::Modify);
    add("move_items", QStringLiteral("Move files or folders into a destination folder.") + pathNote,
        schema({{QStringLiteral("sources"), arrayOfStrings(QStringLiteral("Paths to move"))},
                {QStringLiteral("destination"), prop("string", QStringLiteral("Destination folder"))}},
               {QStringLiteral("sources"), QStringLiteral("destination")}),
        Kind::Modify);
    add("rename_item", QStringLiteral("Rename a file or folder in place.") + pathNote,
        schema({{QStringLiteral("path"), prop("string", QStringLiteral("Item to rename"))},
                {QStringLiteral("new_name"), prop("string", QStringLiteral("New name, without folders"))}},
               {QStringLiteral("path"), QStringLiteral("new_name")}),
        Kind::Modify);
    add("delete_items", QStringLiteral("Delete files or folders. By default they go to the recycle bin.") + pathNote,
        schema({{QStringLiteral("paths"), arrayOfStrings(QStringLiteral("Paths to delete"))},
                {QStringLiteral("permanent"), prop("boolean", QStringLiteral("Delete permanently instead of the recycle bin (default false)"))}},
               {QStringLiteral("paths")}),
        Kind::Modify);
    add("open_with_system", QStringLiteral("Open a file or folder with the app assigned in the operating system."),
        schema({{QStringLiteral("path"), prop("string", QStringLiteral("File path"))}}, {QStringLiteral("path")}), Kind::Modify);
    add("launch_program", QStringLiteral("Start an installed program by the id (or exact name) returned by list_programs."),
        schema({{QStringLiteral("id"), prop("string", QStringLiteral("Program id"))}, {QStringLiteral("name"), prop("string", QStringLiteral("Exact program name"))}}),
        Kind::Modify);
    add("start_web_server",
        QStringLiteral("Serve a folder over HTTP on 127.0.0.1 with live reload (for HTML/JS projects) and optionally open it in a browser tab."),
        schema({{QStringLiteral("folder"), prop("string", QStringLiteral("Folder to serve"))},
                {QStringLiteral("open_in_browser"), prop("boolean", QStringLiteral("Open the site in a browser tab (default true)"))}},
               {QStringLiteral("folder")}),
        Kind::Modify);
    return t;
}

} // namespace

Policy policyFromCode(const QString &code)
{
    if (code == u"read")
        return Policy::ReadOnly;
    if (code == u"all")
        return Policy::AllowAll;
    return Policy::Ask;
}

QString policyCode(Policy p)
{
    return p == Policy::ReadOnly ? QStringLiteral("read") : p == Policy::AllowAll ? QStringLiteral("all") : QStringLiteral("ask");
}

Policy policy(const QString &settingsKey)
{
    return policyFromCode(AppSettings().value(settingsKey, QStringLiteral("ask")).toString());
}

const QVector<Tool> &tools()
{
    static const QVector<Tool> t = buildTools();
    return t;
}

const Tool *find(const QString &name)
{
    for (const Tool &t : tools()) {
        if (t.name == name)
            return &t;
    }
    return nullptr;
}

QVector<Tool> toolsFor(Policy p)
{
    QVector<Tool> out;
    for (const Tool &t : tools()) {
        if (p != Policy::ReadOnly || t.kind == Kind::Read)
            out.append(t);
    }
    return out;
}

void call(const QString &name, const QJsonObject &args, Policy pol, const QString &source, const Confirm &confirm, const Done &done)
{
    const Tool *tool = find(name);
    if (!tool) {
        done(fail(QStringLiteral("Unknown tool: %1").arg(name)));
        return;
    }
    if (tool->kind == Kind::Read) {
        if (name == u"get_state")
            done(getState(args));
        else if (name == u"open_in_explorer")
            done(openPath(args));
        else if (name == u"list_directory")
            runAsync([args] { return listDirectory(args); }, done);
        else if (name == u"read_text_file")
            runAsync([args] { return readTextFile(args); }, done);
        else if (name == u"file_info")
            runAsync([args] { return fileInfo(args); }, done);
        else if (name == u"search_files")
            runAsync([args] { return searchFiles(args); }, done);
        else if (name == u"who_uses_file")
            runAsync([args] { return whoUses(args); }, done);
        else if (name == u"list_programs")
            runAsync([args] { return listPrograms(args); }, done);
        else
            done(fail(QStringLiteral("Not implemented: %1").arg(name)));
        return;
    }

    if (pol == Policy::ReadOnly) {
        done(fail(QStringLiteral("Changes are disabled in Explorer 2 settings (read-only mode). Tell the user what you would do instead.")));
        return;
    }
    // launch_program ищет программу сканированием — это небыстро, но и не часто
    Plan plan;
    QString error;
    if (!planModify(name, args, &plan, &error)) {
        done(fail(error));
        return;
    }
    if (pol == Policy::AllowAll || !confirm) {
        done(plan.run());
        return;
    }
    confirm(plan.title, plan.details, [plan, done, source](bool allowed) {
        if (!allowed) {
            done(fail(QStringLiteral("The user declined this action.")));
            return;
        }
        done(plan.run());
    });
}

QString contextSummary()
{
    QStringList lines;
    lines << QStringLiteral("OS: %1").arg(QSysInfo::prettyProductName());
    lines << QStringLiteral("Home folder: %1").arg(native(QDir::homePath()));
    if (FolderView *v = activeView()) {
        lines << QStringLiteral("Folder open in the active pane: %1").arg(v->currentPath().isEmpty() ? QStringLiteral("This PC") : native(v->currentPath()));
        const QStringList sel = v->selectedPaths();
        if (!sel.isEmpty()) {
            QStringList s;
            for (int i = 0; i < sel.size() && i < 30; ++i)
                s << native(sel.at(i));
            lines << QStringLiteral("Selected items (%1): %2").arg(sel.size()).arg(s.join(QStringLiteral("; ")));
        }
    }
    return lines.join(u'\n');
}

void confirmWithDialog(const QString &source, const QString &title, const QString &details, std::function<void(bool)> done)
{
    QWidget *parent = mainWindow();
    auto *dlg = new QDialog(parent);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(L("%1 просит разрешения").arg(source));
    dlg->setMinimumWidth(480);
    auto *lay = new QVBoxLayout(dlg);
    auto *head = new QLabel(QStringLiteral("<b>%1</b>").arg(title.toHtmlEscaped()), dlg);
    head->setWordWrap(true);
    lay->addWidget(head);
    if (!details.isEmpty()) {
        auto *view = new QPlainTextEdit(details, dlg);
        view->setReadOnly(true);
        view->setMinimumSize(520, 160);
        lay->addWidget(view);
    }
    auto *box = new QDialogButtonBox(dlg);
    QPushButton *allow = box->addButton(L("Разрешить"), QDialogButtonBox::AcceptRole);
    box->addButton(L("Отклонить"), QDialogButtonBox::RejectRole);
    allow->setDefault(false);
    lay->addWidget(box);
    QObject::connect(box, &QDialogButtonBox::accepted, dlg, &QDialog::accept);
    QObject::connect(box, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
    auto answered = std::make_shared<bool>(false);
    QObject::connect(dlg, &QDialog::finished, dlg, [done, answered](int r) {
        if (*answered)
            return;
        *answered = true;
        done(r == QDialog::Accepted);
    });
    dlg->show();
    dlg->raise();
    dlg->activateWindow();
    QApplication::alert(dlg);
}

} // namespace AiTools
