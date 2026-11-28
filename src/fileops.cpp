#include "fileops.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QMimeData>
#include <QProcess>
#include <QUrl>
#include <QWidget>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <shellapi.h>
#endif

namespace {

const char *kDropEffectMime = "application/x-qt-windows-mime;value=\"Preferred DropEffect\"";
const char *kGnomeMime = "x-special/gnome-copied-files";

#ifdef Q_OS_WIN
std::wstring doubleNullList(const QStringList &paths)
{
    std::wstring s;
    for (const QString &p : paths) {
        s += QDir::toNativeSeparators(p).toStdWString();
        s.push_back(L'\0');
    }
    s.push_back(L'\0');
    return s;
}

HWND hwndOf(QWidget *w)
{
    return w ? reinterpret_cast<HWND>(w->window()->winId()) : nullptr;
}
#else
bool copyRecursively(const QString &src, const QString &dst)
{
    QFileInfo fi(src);
    if (fi.isDir() && !fi.isSymLink()) {
        if (!QDir().mkpath(dst))
            return false;
        QDir d(src);
        const auto entries = d.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
        for (const QFileInfo &e : entries) {
            if (!copyRecursively(e.absoluteFilePath(), dst + u'/' + e.fileName()))
                return false;
        }
        return true;
    }
    return QFile::copy(src, dst);
}
#endif

} // namespace

namespace FileOps {

QString uniqueName(const QString &dir, const QString &base)
{
    QDir d(dir);
    if (!d.exists(base))
        return base;
    const QFileInfo fi(base);
    const QString stem = fi.completeBaseName().isEmpty() ? base : fi.completeBaseName();
    const QString ext = fi.suffix().isEmpty() || fi.completeBaseName().isEmpty() ? QString() : u'.' + fi.suffix();
    for (int i = 2; i < 10000; ++i) {
        const QString n = QStringLiteral("%1 (%2)%3").arg(stem).arg(i).arg(ext);
        if (!d.exists(n))
            return n;
    }
    return base;
}

bool copyOrMove(QWidget *parent, const QStringList &sources, const QString &destDir, bool move)
{
    if (sources.isEmpty() || destDir.isEmpty())
        return false;
#ifdef Q_OS_WIN
    bool sameDir = false;
    for (const QString &s : sources) {
        if (QFileInfo(s).absolutePath().compare(QFileInfo(destDir).absoluteFilePath(), Qt::CaseInsensitive) == 0)
            sameDir = true;
    }
    if (move && sameDir)
        return false; // перемещение в ту же папку — ничего не делаем
    const std::wstring from = doubleNullList(sources);
    const std::wstring to = doubleNullList({destDir});
    SHFILEOPSTRUCTW op = {};
    op.hwnd = hwndOf(parent);
    op.wFunc = move ? FO_MOVE : FO_COPY;
    op.pFrom = from.c_str();
    op.pTo = to.c_str();
    op.fFlags = FOF_ALLOWUNDO | (sameDir ? FOF_RENAMEONCOLLISION : 0);
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
#else
    bool ok = true;
    for (const QString &s : sources) {
        const QFileInfo fi(s);
        QString name = fi.fileName();
        if (QFileInfo(destDir).absoluteFilePath() == fi.absolutePath()) {
            if (move)
                continue;
            name = uniqueName(destDir, name);
        } else if (QFileInfo::exists(destDir + u'/' + name)) {
            const auto r = QMessageBox::question(parent, QStringLiteral("Замена файла"),
                                                 QStringLiteral("«%1» уже существует. Заменить?").arg(name),
                                                 QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
            if (r == QMessageBox::Cancel)
                return false;
            if (r == QMessageBox::No)
                continue;
            QFileInfo old(destDir + u'/' + name);
            if (old.isDir())
                QDir(old.absoluteFilePath()).removeRecursively();
            else
                QFile::remove(old.absoluteFilePath());
        }
        const QString dst = destDir + u'/' + name;
        if (move) {
            if (!QDir().rename(s, dst)) {
                if (copyRecursively(s, dst))
                    ok &= fi.isDir() ? QDir(s).removeRecursively() : QFile::remove(s);
                else
                    ok = false;
            }
        } else {
            ok &= copyRecursively(s, dst);
        }
    }
    if (!ok)
        QMessageBox::warning(parent, QStringLiteral("Ошибка"), QStringLiteral("Не все элементы удалось скопировать."));
    return ok;
#endif
}

bool remove(QWidget *parent, const QStringList &paths, bool permanent)
{
    if (paths.isEmpty())
        return false;
#ifdef Q_OS_WIN
    const std::wstring from = doubleNullList(paths);
    SHFILEOPSTRUCTW op = {};
    op.hwnd = hwndOf(parent);
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    // Без FOF_ALLOWUNDO — безвозвратно; Windows сама спросит подтверждение.
    op.fFlags = permanent ? 0 : (FOF_ALLOWUNDO | FOF_WANTNUKEWARNING);
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
#else
    const QString what = paths.size() == 1 ? QStringLiteral("«%1»").arg(QFileInfo(paths.first()).fileName())
                                           : QStringLiteral("эти элементы (%1)").arg(paths.size());
    const QString text = permanent ? QStringLiteral("Удалить %1 без возможности восстановления?").arg(what)
                                   : QStringLiteral("Переместить %1 в корзину?").arg(what);
    if (QMessageBox::question(parent, QStringLiteral("Удаление"), text) != QMessageBox::Yes)
        return false;
    bool ok = true;
    for (const QString &p : paths) {
        if (!permanent && QFile::moveToTrash(p))
            continue;
        QFileInfo fi(p);
        ok &= fi.isDir() && !fi.isSymLink() ? QDir(p).removeRecursively() : QFile::remove(p);
    }
    return ok;
#endif
}

void showProperties(QWidget *parent, const QString &path)
{
#ifdef Q_OS_WIN
    const std::wstring file = QDir::toNativeSeparators(path).toStdWString();
    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_NOASYNC;
    sei.hwnd = hwndOf(parent);
    sei.lpVerb = L"properties";
    sei.lpFile = file.c_str();
    sei.nShow = SW_SHOW;
    ShellExecuteExW(&sei);
#else
    QFileInfo fi(path);
    QMessageBox::information(parent, QStringLiteral("Свойства"),
                             QStringLiteral("%1\n\nРазмер: %2 байт\nИзменён: %3")
                                 .arg(QDir::toNativeSeparators(fi.absoluteFilePath()))
                                 .arg(fi.size())
                                 .arg(fi.lastModified().toString()));
#endif
}

void revealInSystemExplorer(const QString &path)
{
#ifdef Q_OS_WIN
    QProcess p;
    p.setProgram(QStringLiteral("explorer.exe"));
    p.setNativeArguments(QStringLiteral("/select,\"%1\"").arg(QDir::toNativeSeparators(path)));
    p.startDetached();
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
#endif
}

void openPath(const QString &path)
{
#ifdef Q_OS_WIN
    const std::wstring file = QDir::toNativeSeparators(path).toStdWString();
    const std::wstring dir = QDir::toNativeSeparators(QFileInfo(path).absolutePath()).toStdWString();
    ShellExecuteW(nullptr, nullptr, file.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
#endif
}

void openWith(QWidget *parent, const QString &path)
{
#ifdef Q_OS_WIN
    const std::wstring file = QDir::toNativeSeparators(path).toStdWString();
    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_INVOKEIDLIST;
    sei.hwnd = hwndOf(parent);
    sei.lpVerb = L"openas";
    sei.lpFile = file.c_str();
    sei.nShow = SW_SHOW;
    ShellExecuteExW(&sei);
#else
    Q_UNUSED(parent)
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
#endif
}

void setClipboard(const QStringList &paths, bool cut)
{
    auto *mime = new QMimeData;
    QList<QUrl> urls;
    QByteArray gnome = cut ? "cut" : "copy";
    for (const QString &p : paths) {
        const QUrl u = QUrl::fromLocalFile(p);
        urls << u;
        gnome += '\n' + u.toEncoded();
    }
    mime->setUrls(urls);
    // DROPEFFECT_COPY = 1 | DROPEFFECT_LINK = 4, DROPEFFECT_MOVE = 2
    QByteArray effect(4, '\0');
    effect[0] = cut ? 2 : 5;
    mime->setData(QString::fromLatin1(kDropEffectMime), effect);
    mime->setData(QString::fromLatin1(kGnomeMime), gnome);
    QApplication::clipboard()->setMimeData(mime);
}

QStringList clipboardPaths(bool *cut)
{
    *cut = false;
    const QMimeData *m = QApplication::clipboard()->mimeData();
    if (!m || !m->hasUrls())
        return {};
    QStringList out;
    for (const QUrl &u : m->urls()) {
        if (u.isLocalFile())
            out << u.toLocalFile();
    }
    const QByteArray eff = m->data(QString::fromLatin1(kDropEffectMime));
    if (eff.size() >= 1)
        *cut = (eff[0] & 2) && !(eff[0] & 1);
    else if (m->data(QString::fromLatin1(kGnomeMime)).startsWith("cut"))
        *cut = true;
    return out;
}

} // namespace FileOps
