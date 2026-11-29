#include "fileops.h"

#include "i18n.h"
#include "iconcache.h"
#include "searchmodel.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QMimeData>
#include <QProcess>
#include <QPushButton>
#include <QSet>
#include <QStyle>
#include <QUrl>
#include <QVBoxLayout>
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
    if (QFileInfo::exists(dst))
        QFile::remove(dst);
    return QFile::copy(src, dst);
}

bool mergeMove(const QString &src, const QString &dst)
{
    QFileInfo s(src), d(dst);
    if (d.exists() && d.isDir() && s.isDir() && !s.isSymLink()) {
        QDir sd(src);
        const auto entries = sd.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
        for (const QFileInfo &e : entries) {
            if (!mergeMove(e.absoluteFilePath(), dst + u'/' + e.fileName()))
                return false;
        }
        return QDir().rmdir(src);
    }
    if (d.exists()) {
        if (d.isDir() && !d.isSymLink())
            QDir(dst).removeRecursively();
        else
            QFile::remove(dst);
    }
    if (QDir().rename(src, dst))
        return true;
    if (!copyRecursively(src, dst))
        return false;
    return s.isDir() ? QDir(src).removeRecursively() : QFile::remove(src);
}
#endif

QString describe(qint64 size, qint64 mtime, bool isDir)
{
    QStringList parts;
    if (!isDir && size >= 0)
        parts << L("Размер: %1").arg(QLocale::system().formattedDataSize(size));
    if (mtime > 0)
        parts << L("Изменён: %1").arg(QLocale::system().toString(QDateTime::fromMSecsSinceEpoch(mtime), QLocale::ShortFormat));
    if (isDir)
        parts.prepend(L("Папка"));
    return parts.join(u'\n');
}

// Окно выбора для одного конфликта
class ConflictDialog : public QDialog
{
public:
    enum Choice { Replace, Skip, KeepBoth, Cancel };

    ConflictDialog(QWidget *parent, const FileOps::ConflictSource &src, const FileOps::ConflictTarget &dst, int remaining)
        : QDialog(parent)
    {
        setWindowTitle(L("Замена или пропуск файлов"));
        auto *lay = new QVBoxLayout(this);
        auto *title = new QLabel(src.isDir ? L("В папке назначения уже есть папка «%1».").arg(src.name)
                                           : L("В папке назначения уже есть файл «%1».").arg(src.name), this);
        QFont f = title->font();
        f.setPointSizeF(f.pointSizeF() * 1.15);
        title->setFont(f);
        title->setWordWrap(true);
        lay->addWidget(title);

        auto *grid = new QGridLayout;
        auto *iconNew = new QLabel(this);
        iconNew->setPixmap(IconCache::icon(src.name, src.isDir).pixmap(32, 32));
        auto *iconOld = new QLabel(this);
        iconOld->setPixmap(IconCache::icon(src.name, dst.isDir).pixmap(32, 32));
        grid->addWidget(iconNew, 0, 0, 2, 1, Qt::AlignTop);
        grid->addWidget(new QLabel(QStringLiteral("<b>") + L("Новый") + QStringLiteral("</b>"), this), 0, 1);
        grid->addWidget(new QLabel(describe(src.size, src.mtime, src.isDir), this), 1, 1);
        grid->addWidget(iconOld, 0, 2, 2, 1, Qt::AlignTop);
        grid->addWidget(new QLabel(QStringLiteral("<b>") + L("Существующий") + QStringLiteral("</b>"), this), 0, 3);
        grid->addWidget(new QLabel(describe(dst.size, dst.mtime, dst.isDir), this), 1, 3);
        grid->setColumnStretch(1, 1);
        grid->setColumnStretch(3, 1);
        grid->setHorizontalSpacing(12);
        lay->addLayout(grid);
        if (src.isDir && dst.isDir) {
            auto *note = new QLabel(L("«Заменить» объединит папки: файлы с одинаковыми именами будут заменены."), this);
            note->setWordWrap(true);
            lay->addWidget(note);
        }

        m_all = new QCheckBox(L("Сделать так для всех конфликтов (%1)").arg(remaining), this);
        m_all->setVisible(remaining > 1);
        lay->addWidget(m_all);

        auto *buttons = new QHBoxLayout;
        const auto add = [&](const QString &text, Choice c, bool def = false) {
            auto *b = new QPushButton(text, this);
            b->setDefault(def);
            connect(b, &QPushButton::clicked, this, [this, c] {
                m_choice = c;
                accept();
            });
            buttons->addWidget(b);
        };
        add(L("Заменить"), Replace);
        add(L("Пропустить"), Skip);
        add(L("Сохранить оба"), KeepBoth, true);
        buttons->addStretch();
        add(L("Отмена"), Cancel);
        lay->addLayout(buttons);
    }

    Choice choice() const { return m_choice; }
    bool applyToAll() const { return m_all->isChecked(); }

private:
    Choice m_choice = Cancel;
    QCheckBox *m_all;
};

QString splitName(const QString &name, bool isDir, QString *ext)
{
    if (isDir) {
        ext->clear();
        return name;
    }
    const int dot = name.lastIndexOf(u'.');
    if (dot <= 0) {
        ext->clear();
        return name;
    }
    *ext = name.mid(dot);
    return name.left(dot);
}

} // namespace

namespace FileOps {

QString uniqueName(const QString &dir, const QString &base)
{
    QDir d(dir);
    if (!d.exists(base))
        return base;
    QString ext;
    const QString stem = splitName(base, QFileInfo(d.filePath(base)).isDir(), &ext);
    for (int i = 2; i < 10000; ++i) {
        const QString n = QStringLiteral("%1 (%2)%3").arg(stem).arg(i).arg(ext);
        if (!d.exists(n))
            return n;
    }
    return base;
}

TargetLookup localLookup(const QString &dir)
{
    return [dir](const QString &name) {
        ConflictTarget t;
        const QFileInfo fi(dir + u'/' + name);
        if (fi.exists() || fi.isSymLink()) {
            t.exists = true;
            t.isDir = fi.isDir();
            t.size = fi.size();
            t.mtime = fi.lastModified().toMSecsSinceEpoch();
        }
        return t;
    };
}

bool resolveConflicts(QWidget *parent, const QVector<ConflictSource> &sources, const TargetLookup &lookup,
                      bool sameFolder, QVector<PlanItem> *plan)
{
    plan->clear();
    plan->resize(sources.size());
#ifdef Q_OS_WIN
    const auto key = [](const QString &n) { return n.toLower(); };
#else
    const auto key = [](const QString &n) { return n; };
#endif
    QSet<QString> taken; // имена, уже занятые в этой операции
    const auto taken_or_exists = [&](const QString &n) { return taken.contains(key(n)) || lookup(n).exists; };
    const auto freeName = [&](const ConflictSource &s, bool copySuffix) {
        QString ext;
        const QString stem = splitName(s.name, s.isDir, &ext);
        for (int i = 1; i < 10000; ++i) {
            QString n;
            if (copySuffix)
                n = i == 1 ? QStringLiteral("%1 - %2%3").arg(stem, L("копия"), ext)
                           : QStringLiteral("%1 - %2 (%3)%4").arg(stem, L("копия")).arg(i).arg(ext);
            else
                n = QStringLiteral("%1 (%2)%3").arg(stem).arg(i + 1).arg(ext);
            if (!taken_or_exists(n))
                return n;
        }
        return s.name;
    };

    // Сначала считаем конфликты, чтобы показать «для всех (N)».
    QVector<int> conflicts;
    for (int i = 0; i < sources.size(); ++i) {
        if (!sameFolder && lookup(sources[i].name).exists)
            conflicts << i;
    }

    int decided = -1; // выбор «для всех»
    int left = conflicts.size();
    for (int i = 0; i < sources.size(); ++i) {
        const ConflictSource &s = sources[i];
        PlanItem &p = (*plan)[i];
        p.destName = s.name;
        if (sameFolder) {
            p.destName = freeName(s, true);
            taken.insert(key(p.destName));
            continue;
        }
        const ConflictTarget t = lookup(s.name);
        if (!t.exists && !taken.contains(key(s.name))) {
            taken.insert(key(s.name));
            continue;
        }
        int choice = decided;
        if (choice < 0) {
            ConflictDialog dlg(parent, s, t, left);
            dlg.exec();
            choice = dlg.choice();
            if (choice == ConflictDialog::Cancel)
                return false;
            if (dlg.applyToAll())
                decided = choice;
        }
        --left;
        switch (choice) {
        case ConflictDialog::Replace:
            p.replace = true;
            taken.insert(key(s.name));
            break;
        case ConflictDialog::Skip:
            p.skip = true;
            break;
        case ConflictDialog::KeepBoth:
            p.destName = freeName(s, false);
            taken.insert(key(p.destName));
            break;
        }
    }
    return true;
}

bool copyOrMove(QWidget *parent, const QStringList &sources, const QString &destDir, bool move)
{
    if (sources.isEmpty() || destDir.isEmpty())
        return false;
    const QString destAbs = QFileInfo(destDir).absoluteFilePath();
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
    // Перемещение в ту же папку — ничего не делаем; копия в ту же папку — «… - копия».
    QStringList srcs;
    bool sameFolder = true;
    for (const QString &s : sources) {
        const QFileInfo fi(s);
        if (destAbs.compare(fi.absoluteFilePath(), cs) == 0 || destAbs.startsWith(fi.absoluteFilePath() + u'/', cs)) {
            QMessageBox::warning(parent, L("Проводник"), L("Нельзя поместить папку «%1» внутрь самой себя.").arg(fi.fileName()));
            return false;
        }
        const bool same = fi.absolutePath().compare(destAbs, cs) == 0;
        if (same && move)
            continue;
        sameFolder = sameFolder && same;
        srcs << s;
    }
    if (srcs.isEmpty())
        return false;

    QVector<ConflictSource> cs_;
    for (const QString &s : std::as_const(srcs)) {
        const QFileInfo fi(s);
        cs_ << ConflictSource{fi.fileName(), fi.isDir(), fi.size(), fi.lastModified().toMSecsSinceEpoch()};
    }
    QVector<PlanItem> plan;
    if (!resolveConflicts(parent, cs_, localLookup(destAbs), sameFolder, &plan))
        return false;

    QStringList from, to;
    for (int i = 0; i < srcs.size(); ++i) {
        if (plan[i].skip)
            continue;
        from << srcs[i];
        to << destAbs + u'/' + plan[i].destName;
    }
    if (from.isEmpty())
        return false;

#ifdef Q_OS_WIN
    // Каждому источнику — своё имя назначения; конфликты уже решены, поэтому без вопросов Windows.
    const std::wstring wfrom = doubleNullList(from);
    const std::wstring wto = doubleNullList(to);
    SHFILEOPSTRUCTW op = {};
    op.hwnd = hwndOf(parent);
    op.wFunc = move ? FO_MOVE : FO_COPY;
    op.pFrom = wfrom.c_str();
    op.pTo = wto.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_MULTIDESTFILES | FOF_NOCONFIRMATION | FOF_NOCONFIRMMKDIR;
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
#else
    bool ok = true;
    for (int i = 0; i < from.size(); ++i) {
        const QFileInfo fi(from[i]);
        if (move)
            ok &= mergeMove(from[i], to[i]);
        else if (fi.isDir() && QFileInfo(to[i]).isDir())
            ok &= copyRecursively(from[i], to[i]); // слияние
        else {
            if (QFileInfo(to[i]).isDir())
                QDir(to[i]).removeRecursively();
            ok &= copyRecursively(from[i], to[i]);
        }
    }
    if (!ok)
        QMessageBox::warning(parent, L("Ошибка"), L("Не все элементы удалось скопировать."));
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
                                           : L("эти элементы (%1)").arg(paths.size());
    const QString text = permanent ? L("Удалить %1 без возможности восстановления?").arg(what)
                                   : L("Переместить %1 в корзину?").arg(what);
    if (QMessageBox::question(parent, L("Удаление"), text) != QMessageBox::Yes)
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
    QMessageBox::information(parent, L("Свойства"),
                             L("%1\n\nРазмер: %2 байт\nИзменён: %3")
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
