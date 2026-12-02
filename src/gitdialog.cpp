#include "gitdialog.h"

#include "fileops.h"
#include "git.h"
#include "i18n.h"
#include "uiutil.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QSplitter>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace {

const int kPage = 200;            // коммитов за раз
const int kMaxDiff = 1500000;     // байт diff в окне

QString esc(const QString &s) { return s.toHtmlEscaped(); }

QFont mono()
{
    QFont f(QStringLiteral("Consolas"));
    f.setStyleHint(QFont::Monospace);
    f.setFixedPitch(true);
    return f;
}

QString statusText(const Git::FileChange &f)
{
    if (f.conflict)
        return L("конфликт");
    if (f.untracked)
        return L("новый (не в git)");
    const QChar c = f.worktree != u'.' ? f.worktree : f.index;
    switch (c.toLatin1()) {
    case 'M': return L("изменён");
    case 'A': return L("добавлен");
    case 'D': return L("удалён");
    case 'R': return L("переименован");
    case 'C': return L("скопирован");
    case 'T': return L("сменился тип");
    default: return QString(c);
    }
}

QColor statusColor(const QString &code)
{
    if (code.contains(u'U') || code == u"конфликт")
        return QColor(0xd1, 0x34, 0x38);
    if (code.startsWith(u'A') || code.startsWith(u'?'))
        return QColor(0x2e, 0xa0, 0x43);
    if (code.startsWith(u'D'))
        return QColor(0xd1, 0x34, 0x38);
    return QColor(0xd0, 0x7a, 0x1c);
}

QTemporaryDir &tmpDir()
{
    static QTemporaryDir d;
    return d;
}

} // namespace

GitDialog *GitDialog::open(QWidget *parent, const QString &path, const QString &file)
{
    const QString repo = Git::isRepoRoot(path) ? path : Git::repoRootOf(path);
    if (repo.isEmpty()) {
        QMessageBox::information(parent, L("Просмотр git"), L("Здесь нет git-репозитория."));
        return nullptr;
    }
    if (!Git::available()) {
        QMessageBox::information(parent, L("Просмотр git"), L("git не найден. Установите Git for Windows (git-scm.com) и перезапустите программу."));
        return nullptr;
    }
    auto *d = new GitDialog(repo, file, parent);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->show();
    return d;
}

GitDialog::GitDialog(const QString &repo, const QString &file, QWidget *parent)
    : QDialog(parent, Qt::Window)
    , m_repo(QDir::cleanPath(repo))
{
    if (!file.isEmpty())
        m_fileFilter = rel(file);
    setWindowTitle(L("Git — %1").arg(QFileInfo(m_repo).fileName()));
    resize(1100, 700);
    auto *lay = new QVBoxLayout(this);

    auto *top = new QHBoxLayout;
    m_head = new QLabel(this);
    m_head->setTextInteractionFlags(Qt::TextSelectableByMouse);
    top->addWidget(m_head, 1);
    auto *refresh = new QPushButton(L("Обновить"), this);
    top->addWidget(refresh);
    lay->addLayout(top);

    m_tabs = new QTabWidget(this);
    lay->addWidget(m_tabs, 1);

    // ---- изменения (что не закоммичено)
    auto *chSplit = new QSplitter(Qt::Horizontal);
    m_changes = new QTreeWidget(chSplit);
    m_changes->setHeaderLabels({L("Файл"), L("Состояние")});
    m_changes->setRootIsDecorated(true);
    m_changes->setContextMenuPolicy(Qt::CustomContextMenu);
    m_changeDiff = new QTextBrowser(chSplit);
    m_changeDiff->setFont(mono());
    m_changeDiff->setLineWrapMode(QTextEdit::NoWrap);
    chSplit->setStretchFactor(1, 2);
    chSplit->setSizes({360, 700});
    m_tabs->addTab(chSplit, L("Изменения"));

    // ---- история
    auto *hist = new QWidget;
    auto *hl = new QVBoxLayout(hist);
    hl->setContentsMargins(0, 6, 0, 0);
    auto *filters = new QHBoxLayout;
    filters->addWidget(new QLabel(L("Ветка:"), hist));
    m_branch = new QComboBox(hist);
    m_branch->setMinimumWidth(180);
    filters->addWidget(m_branch);
    m_search = new QLineEdit(hist);
    m_search->setPlaceholderText(L("Поиск в сообщениях коммитов"));
    m_search->setClearButtonEnabled(true);
    filters->addWidget(m_search, 1);
    m_fileLabel = new QLabel(hist);
    filters->addWidget(m_fileLabel);
    hl->addLayout(filters);

    auto *hSplit = new QSplitter(Qt::Horizontal, hist);
    m_log = new QTreeWidget(hSplit);
    m_log->setHeaderLabels({L("Сообщение"), L("Автор"), L("Дата"), L("Коммит")});
    m_log->setRootIsDecorated(false);
    m_log->setUniformRowHeights(true);
    m_log->setContextMenuPolicy(Qt::CustomContextMenu);
    m_log->header()->setStretchLastSection(false);
    m_log->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    auto *right = new QSplitter(Qt::Vertical, hSplit);
    m_commitInfo = new QTextBrowser(right);
    m_commitInfo->setOpenLinks(false);
    m_commitFiles = new QTreeWidget(right);
    m_commitFiles->setHeaderLabels({L("Файл"), L("Изменение")});
    m_commitFiles->setRootIsDecorated(false);
    m_commitFiles->setContextMenuPolicy(Qt::CustomContextMenu);
    m_commitDiff = new QTextBrowser(right);
    m_commitDiff->setFont(mono());
    m_commitDiff->setLineWrapMode(QTextEdit::NoWrap);
    right->setSizes({120, 140, 360});
    hSplit->setSizes({560, 520});
    hl->addWidget(hSplit, 1);
    m_more = new QPushButton(L("Загрузить ещё"), hist);
    m_more->hide();
    hl->addWidget(m_more, 0, Qt::AlignLeft);
    m_tabs->addTab(hist, L("История"));

    connect(refresh, &QPushButton::clicked, this, [this] {
        refreshStatus();
        loadBranches();
        loadLog(false);
    });
    connect(m_changes, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *it) { showChange(it); });
    connect(m_changes, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it) {
        const QString p = it->data(0, Qt::UserRole).toString();
        if (!p.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(m_repo + u'/' + p));
    });
    connect(m_changes, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QTreeWidgetItem *it = m_changes->itemAt(pos);
        if (!it || it->data(0, Qt::UserRole).toString().isEmpty())
            return;
        const QString p = it->data(0, Qt::UserRole).toString();
        QMenu m(this);
        m.addAction(L("Открыть"), this, [this, p] { QDesktopServices::openUrl(QUrl::fromLocalFile(m_repo + u'/' + p)); });
        m.addAction(L("Показать в папке"), this, [this, p] { emit openPathRequested(QFileInfo(m_repo + u'/' + p).absolutePath()); });
        m.addAction(L("История файла"), this, [this, p] {
            m_fileFilter = p;
            m_tabs->setCurrentIndex(1);
            loadLog(false);
        });
        m.addAction(L("Открыть версию из последнего коммита"), this, [this, p] { openFileAt(QStringLiteral("HEAD"), p); });
        m.addSeparator();
        m.addAction(L("Копировать путь"), this, [p] { QApplication::clipboard()->setText(p); });
        m.exec(m_changes->viewport()->mapToGlobal(pos));
    });
    connect(m_branch, &QComboBox::currentIndexChanged, this, [this] { loadLog(false); });
    auto *searchTimer = new QTimer(this);
    searchTimer->setSingleShot(true);
    searchTimer->setInterval(400);
    connect(m_search, &QLineEdit::textChanged, searchTimer, qOverload<>(&QTimer::start));
    connect(searchTimer, &QTimer::timeout, this, [this] { loadLog(false); });
    connect(m_log, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *it) { showCommit(it); });
    connect(m_log->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int v) {
        if (v == m_log->verticalScrollBar()->maximum() && m_more->isVisible())
            loadLog(true); // долистали — подгружаем следующую порцию
    });
    connect(m_more, &QPushButton::clicked, this, [this] { loadLog(true); });
    connect(m_log, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QTreeWidgetItem *it = m_log->itemAt(pos);
        if (!it)
            return;
        const QString hash = it->data(0, Qt::UserRole).toString();
        QMenu m(this);
        m.addAction(L("Копировать хеш"), this, [hash] { QApplication::clipboard()->setText(hash); });
        m.addAction(L("Копировать сообщение"), this, [it] { QApplication::clipboard()->setText(it->text(0)); });
        m.exec(m_log->viewport()->mapToGlobal(pos));
    });
    connect(m_commitFiles, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *it) { showCommitFile(it); });
    connect(m_commitFiles, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it) {
        openFileAt(m_currentCommit, it->data(0, Qt::UserRole).toString());
    });
    connect(m_commitFiles, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QTreeWidgetItem *it = m_commitFiles->itemAt(pos);
        if (!it || m_currentCommit.isEmpty())
            return;
        const QString p = it->data(0, Qt::UserRole).toString();
        const bool deleted = it->text(1).startsWith(u'D');
        QMenu m(this);
        const QString rev = deleted ? m_currentCommit + QStringLiteral("^") : m_currentCommit;
        m.addAction(L("Открыть эту версию"), this, [this, rev, p] { openFileAt(rev, p); });
        m.addAction(L("Сохранить эту версию рядом с файлом"), this, [this, rev, p] { saveFileAt(rev, p); });
        m.addAction(L("История файла"), this, [this, p] {
            m_fileFilter = p;
            loadLog(false);
        });
        m.addSeparator();
        m.addAction(L("Копировать путь"), this, [p] { QApplication::clipboard()->setText(p); });
        m.exec(m_commitFiles->viewport()->mapToGlobal(pos));
    });
    connect(Git::StatusCache::instance(), &Git::StatusCache::changed, this, [this](const QString &r) {
        if (QDir::cleanPath(r).compare(m_repo, Qt::CaseInsensitive) == 0)
            refreshStatus();
    });

    refreshStatus();
    Git::StatusCache::instance()->refresh(m_repo);
    loadBranches();
    if (!m_fileFilter.isEmpty())
        m_tabs->setCurrentIndex(1);
    loadLog(false);
}

void GitDialog::showHistoryTab() { m_tabs->setCurrentIndex(1); }

QString GitDialog::rel(const QString &abs) const
{
    const QString a = QDir::cleanPath(QDir::fromNativeSeparators(abs));
    return QDir(m_repo).relativeFilePath(a);
}

void GitDialog::refreshStatus()
{
    const Git::Status s = Git::StatusCache::instance()->get(m_repo, false);
    m_head->setText(QStringLiteral("<b>%1</b> — %2").arg(esc(QDir::toNativeSeparators(m_repo)), esc(s.summary())));
    const QString current = m_changes->currentItem() ? m_changes->currentItem()->data(0, Qt::UserRole).toString() : QString();
    m_changes->clear();
    if (!s.valid)
        return;
    auto *conflicts = new QTreeWidgetItem(m_changes, {L("Конфликты")});
    auto *staged = new QTreeWidgetItem(m_changes, {L("Подготовлено к коммиту")});
    auto *notStaged = new QTreeWidgetItem(m_changes, {L("Изменено, не подготовлено")});
    auto *untracked = new QTreeWidgetItem(m_changes, {L("Новые файлы (не в git)")});
    QTreeWidgetItem *select = nullptr;
    const auto add = [&](QTreeWidgetItem *group, const Git::FileChange &f, bool cached, const QString &code) {
        auto *it = new QTreeWidgetItem(group, {f.origPath.isEmpty() ? f.path : f.origPath + QStringLiteral(" → ") + f.path, statusText(f)});
        it->setData(0, Qt::UserRole, f.path);
        it->setData(0, Qt::UserRole + 1, cached);
        it->setData(0, Qt::UserRole + 2, f.untracked);
        it->setForeground(1, statusColor(code));
        it->setToolTip(0, f.path);
        if (f.path == current && !select)
            select = it;
    };
    for (const Git::FileChange &f : s.files) {
        if (f.conflict)
            add(conflicts, f, false, QStringLiteral("U"));
        else if (f.untracked)
            add(untracked, f, false, QStringLiteral("?"));
        else {
            if (f.index != u'.')
                add(staged, f, true, QString(f.index));
            if (f.worktree != u'.')
                add(notStaged, f, false, QString(f.worktree));
        }
    }
    for (QTreeWidgetItem *g : {conflicts, staged, notStaged, untracked}) {
        if (g->childCount() == 0) {
            delete g;
            continue;
        }
        g->setText(0, g->text(0) + QStringLiteral(" (%1)").arg(g->childCount()));
        QFont f = g->font(0);
        f.setBold(true);
        g->setFont(0, f);
        g->setFirstColumnSpanned(true);
        g->setExpanded(true);
    }
    if (s.files.isEmpty()) {
        auto *it = new QTreeWidgetItem(m_changes, {L("Всё закоммичено")});
        it->setDisabled(true);
        m_changeDiff->clear();
    }
    m_changes->resizeColumnToContents(0);
    if (!select && !s.files.isEmpty() && m_changes->topLevelItemCount() > 0 && m_changes->topLevelItem(0)->childCount() > 0)
        select = m_changes->topLevelItem(0)->child(0); // сразу показать первое изменение
    if (select)
        m_changes->setCurrentItem(select);
    m_tabs->setTabText(0, s.files.isEmpty() ? L("Изменения") : L("Изменения (%1)").arg(s.files.size()));
}

void GitDialog::setDiff(QTextBrowser *view, const QByteArray &diffBytes, const QString &header)
{
    QByteArray diff = diffBytes;
    bool cut = false;
    if (diff.size() > kMaxDiff) {
        diff.truncate(kMaxDiff);
        cut = true;
    }
    if (diff.contains('\0')) {
        view->setHtml(header + L("<p>Двоичный файл — показать изменения текстом нельзя.</p>"));
        return;
    }
    const bool dark = palette().color(QPalette::Base).lightness() < 128;
    const QString add = dark ? QStringLiteral("#12361f") : QStringLiteral("#e6ffec");
    const QString del = dark ? QStringLiteral("#4a1d1f") : QStringLiteral("#ffebe9");
    const QString hunk = dark ? QStringLiteral("#1f2d4a") : QStringLiteral("#ddf4ff");
    QString html = header + QStringLiteral("<pre style='margin:0'>");
    const QStringList lines = QString::fromUtf8(diff).split(u'\n');
    for (const QString &l : lines) {
        QString bg;
        if (l.startsWith(QLatin1String("+++")) || l.startsWith(QLatin1String("---")) || l.startsWith(QLatin1String("diff ")) || l.startsWith(QLatin1String("index ")))
            bg = QStringLiteral("font-weight:bold");
        else if (l.startsWith(u'+'))
            bg = QStringLiteral("background-color:") + add;
        else if (l.startsWith(u'-'))
            bg = QStringLiteral("background-color:") + del;
        else if (l.startsWith(QLatin1String("@@")))
            bg = QStringLiteral("background-color:") + hunk;
        html += bg.isEmpty() ? esc(l) + u'\n' : QStringLiteral("<span style='%1'>%2</span>\n").arg(bg, esc(l));
    }
    html += QStringLiteral("</pre>");
    if (cut)
        html += L("<p>… изменения слишком большие, показано начало.</p>");
    if (lines.size() <= 1 && diff.trimmed().isEmpty())
        html = header + L("<p>Нет текстовых изменений (например, изменились только права файла).</p>");
    view->setHtml(html);
}

void GitDialog::showChange(QTreeWidgetItem *it)
{
    if (!it || it->data(0, Qt::UserRole).toString().isEmpty())
        return;
    const QString p = it->data(0, Qt::UserRole).toString();
    const bool cached = it->data(0, Qt::UserRole + 1).toBool();
    const bool untracked = it->data(0, Qt::UserRole + 2).toBool();
    QPointer<GitDialog> self(this);
    if (untracked) {
        // нового файла нет в git — показываем его целиком как добавленный
        Git::run(m_repo, {QStringLiteral("diff"), QStringLiteral("--no-index"), QStringLiteral("--"), QStringLiteral("/dev/null"), p}, this,
                 [self](const QByteArray &out, const QByteArray &, int) {
                     if (self)
                         self->setDiff(self->m_changeDiff, out);
                 });
        return;
    }
    QStringList args = {QStringLiteral("diff")};
    if (cached)
        args << QStringLiteral("--cached");
    args << QStringLiteral("--") << p;
    Git::run(m_repo, args, this, [self](const QByteArray &out, const QByteArray &err, int code) {
        if (!self)
            return;
        if (code != 0 && out.isEmpty())
            self->m_changeDiff->setPlainText(QString::fromUtf8(err));
        else
            self->setDiff(self->m_changeDiff, out);
    });
}

void GitDialog::loadBranches()
{
    QPointer<GitDialog> self(this);
    Git::run(m_repo, {QStringLiteral("branch"), QStringLiteral("-a"), QStringLiteral("--format=%(refname:short)")}, this,
             [self](const QByteArray &out, const QByteArray &, int) {
                 if (!self)
                     return;
                 const QString cur = self->m_branch->currentData().toString();
                 self->m_branch->blockSignals(true);
                 self->m_branch->clear();
                 self->m_branch->addItem(L("текущая (HEAD)"), QStringLiteral("HEAD"));
                 self->m_branch->addItem(L("все ветки"), QStringLiteral("--all"));
                 for (const QByteArray &b : out.split('\n')) {
                     const QString name = QString::fromUtf8(b.trimmed());
                     if (!name.isEmpty() && !name.endsWith(QLatin1String("/HEAD")))
                         self->m_branch->addItem(name, name);
                 }
                 const int i = self->m_branch->findData(cur);
                 self->m_branch->setCurrentIndex(i < 0 ? 0 : i);
                 self->m_branch->blockSignals(false);
             });
}

void GitDialog::loadLog(bool append)
{
    if (!append) {
        m_loaded = 0;
        m_log->clear();
        m_commitInfo->clear();
        m_commitFiles->clear();
        m_commitDiff->clear();
        m_currentCommit.clear();
    }
    m_fileLabel->setText(m_fileFilter.isEmpty() ? QString()
                                                : L("файл: <b>%1</b> <a href='#'>×</a>").arg(esc(m_fileFilter)));
    m_fileLabel->setTextFormat(Qt::RichText);
    disconnect(m_fileLabel, &QLabel::linkActivated, nullptr, nullptr);
    connect(m_fileLabel, &QLabel::linkActivated, this, [this] {
        m_fileFilter.clear();
        loadLog(false);
    });
    const int gen = ++m_logGeneration;
    m_more->hide();
    // \x1f между полями, \x1e — между коммитами
    QStringList args = {QStringLiteral("log"), QStringLiteral("--date=iso-strict"),
                        QStringLiteral("--format=%H%x1f%h%x1f%an%x1f%ae%x1f%ad%x1f%s%x1f%D%x1e"),
                        QStringLiteral("--max-count=%1").arg(kPage), QStringLiteral("--skip=%1").arg(m_loaded)};
    const QString branch = m_branch->currentData().toString();
    args << (branch.isEmpty() ? QStringLiteral("HEAD") : branch);
    if (!m_search->text().trimmed().isEmpty())
        args << QStringLiteral("-i") << (QStringLiteral("--grep=") + m_search->text().trimmed());
    if (!m_fileFilter.isEmpty())
        args << QStringLiteral("--follow") << QStringLiteral("--") << m_fileFilter;
    QPointer<GitDialog> self(this);
    Git::run(m_repo, args, this, [self, gen](const QByteArray &out, const QByteArray &err, int code) {
        if (!self || gen != self->m_logGeneration)
            return;
        if (code != 0 && out.isEmpty()) {
            if (self->m_loaded == 0) {
                auto *it = new QTreeWidgetItem(self->m_log, {QString::fromUtf8(err).trimmed().section(u'\n', 0, 0)});
                it->setDisabled(true);
            }
            return;
        }
        int n = 0;
        for (const QByteArray &rec : out.split('\x1e')) {
            const QByteArray r = rec.trimmed();
            if (r.isEmpty())
                continue;
            const QList<QByteArray> f = r.split('\x1f');
            if (f.size() < 7)
                continue;
            ++n;
            QString subject = QString::fromUtf8(f.at(5));
            const QString refs = QString::fromUtf8(f.at(6)).trimmed();
            auto *it = new QTreeWidgetItem(self->m_log);
            it->setText(0, refs.isEmpty() ? subject : QStringLiteral("[%1]  %2").arg(refs, subject));
            it->setText(1, QString::fromUtf8(f.at(2)));
            it->setToolTip(1, QString::fromUtf8(f.at(3)));
            it->setText(2, QLocale::system().toString(QDateTime::fromString(QString::fromUtf8(f.at(4)), Qt::ISODate).toLocalTime(), QLocale::ShortFormat));
            it->setText(3, QString::fromUtf8(f.at(1)));
            it->setData(0, Qt::UserRole, QString::fromUtf8(f.at(0)));
            it->setToolTip(0, subject);
            if (!refs.isEmpty()) {
                QFont bf = it->font(0);
                bf.setBold(true);
                it->setFont(0, bf);
            }
        }
        self->m_loaded += n;
        self->m_more->setVisible(n == kPage);
        if (self->m_loaded == n) {
            for (int c = 1; c < 4; ++c)
                self->m_log->resizeColumnToContents(c);
            if (self->m_log->topLevelItemCount() > 0)
                self->m_log->setCurrentItem(self->m_log->topLevelItem(0));
            else {
                auto *it = new QTreeWidgetItem(self->m_log, {L("Коммитов не найдено")});
                it->setDisabled(true);
            }
        }
        self->m_tabs->setTabText(1, L("История (%1%2)").arg(self->m_loaded).arg(self->m_more->isVisible() ? QStringLiteral("+") : QString()));
    });
}

void GitDialog::showCommit(QTreeWidgetItem *it)
{
    m_commitFiles->clear();
    m_commitDiff->clear();
    if (!it || it->data(0, Qt::UserRole).toString().isEmpty())
        return;
    const QString hash = it->data(0, Qt::UserRole).toString();
    m_currentCommit = hash;
    QPointer<GitDialog> self(this);
    Git::run(m_repo, {QStringLiteral("show"), QStringLiteral("-s"), QStringLiteral("--date=iso-strict"),
                      QStringLiteral("--format=%H%x1f%an <%ae>%x1f%ad%x1f%cn%x1f%P%x1f%B"), hash},
             this, [self, hash](const QByteArray &out, const QByteArray &, int) {
                 if (!self || self->m_currentCommit != hash)
                     return;
                 const QList<QByteArray> f = out.split('\x1f');
                 if (f.size() < 6)
                     return;
                 const QString date = QLocale::system().toString(QDateTime::fromString(QString::fromUtf8(f.at(2)), Qt::ISODate).toLocalTime(), QLocale::LongFormat);
                 self->m_commitInfo->setHtml(QStringLiteral("<p><b>%1</b></p><p style='white-space:pre-wrap'>%2</p><p style='color:gray'>%3 · %4<br>%5<br>%6</p>")
                                                 .arg(esc(QString::fromUtf8(f.at(5)).section(u'\n', 0, 0)),
                                                      esc(QString::fromUtf8(f.at(5)).section(u'\n', 1).trimmed()),
                                                      esc(QString::fromUtf8(f.at(1))), esc(date),
                                                      L("коммит %1").arg(esc(QString::fromUtf8(f.at(0)))),
                                                      f.at(4).trimmed().isEmpty() ? L("первый коммит") : L("родитель: %1").arg(esc(QString::fromUtf8(f.at(4).trimmed()).replace(u' ', QStringLiteral(", "))))));
             });
    Git::run(m_repo, {QStringLiteral("show"), QStringLiteral("--name-status"), QStringLiteral("--format="), QStringLiteral("-M"), hash}, this,
             [self, hash](const QByteArray &out, const QByteArray &, int) {
                 if (!self || self->m_currentCommit != hash)
                     return;
                 for (const QByteArray &line : out.split('\n')) {
                     const QList<QByteArray> parts = line.split('\t');
                     if (parts.size() < 2)
                         continue;
                     const QString code = QString::fromLatin1(parts.at(0));
                     const QString path = QString::fromUtf8(parts.last());
                     auto *fi = new QTreeWidgetItem(self->m_commitFiles);
                     fi->setText(0, parts.size() > 2 ? QString::fromUtf8(parts.at(1)) + QStringLiteral(" → ") + path : path);
                     fi->setText(1, code);
                     fi->setForeground(1, statusColor(code));
                     fi->setData(0, Qt::UserRole, path);
                 }
                 self->m_commitFiles->resizeColumnToContents(0);
                 // История файла — сразу его изменения в этом коммите
                 QTreeWidgetItem *pick = nullptr;
                 for (int i = 0; i < self->m_commitFiles->topLevelItemCount(); ++i) {
                     QTreeWidgetItem *c = self->m_commitFiles->topLevelItem(i);
                     if (!self->m_fileFilter.isEmpty() && c->data(0, Qt::UserRole).toString() == self->m_fileFilter)
                         pick = c;
                 }
                 if (!pick && self->m_commitFiles->topLevelItemCount() == 1)
                     pick = self->m_commitFiles->topLevelItem(0);
                 if (pick)
                     self->m_commitFiles->setCurrentItem(pick);
             });
}

void GitDialog::showCommitFile(QTreeWidgetItem *it)
{
    if (!it || m_currentCommit.isEmpty())
        return;
    const QString path = it->data(0, Qt::UserRole).toString();
    const QString hash = m_currentCommit;
    QPointer<GitDialog> self(this);
    Git::run(m_repo, {QStringLiteral("show"), QStringLiteral("--format="), QStringLiteral("-M"), hash, QStringLiteral("--"), path}, this,
             [self, hash](const QByteArray &out, const QByteArray &, int) {
                 if (self && self->m_currentCommit == hash)
                     self->setDiff(self->m_commitDiff, out);
             });
}

void GitDialog::openFileAt(const QString &rev, const QString &path)
{
    QPointer<GitDialog> self(this);
    const QFileInfo fi(path);
    const QString shortRev = rev.left(rev.endsWith(u'^') ? 9 : 8);
    const QString target = tmpDir().path() + u'/' + fi.completeBaseName() + QStringLiteral(" @") + QString(shortRev).remove(u'^') +
                           (fi.suffix().isEmpty() ? QString() : u'.' + fi.suffix());
    Git::run(m_repo, {QStringLiteral("show"), rev + u':' + path}, this, [self, target](const QByteArray &out, const QByteArray &err, int code) {
        if (!self)
            return;
        if (code != 0) {
            QMessageBox::warning(self, L("Просмотр git"), QString::fromUtf8(err));
            return;
        }
        QFile f(target);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(out);
            f.close();
            QDesktopServices::openUrl(QUrl::fromLocalFile(target));
        }
    });
}

void GitDialog::saveFileAt(const QString &rev, const QString &path)
{
    QPointer<GitDialog> self(this);
    const QFileInfo fi(m_repo + u'/' + path);
    QDir().mkpath(fi.absolutePath());
    const QString name = fi.completeBaseName() + QStringLiteral(" (%1)").arg(QString(rev).remove(u'^').left(8)) + (fi.suffix().isEmpty() ? QString() : u'.' + fi.suffix());
    const QString target = fi.absolutePath() + u'/' + FileOps::uniqueName(fi.absolutePath(), name);
    Git::run(m_repo, {QStringLiteral("show"), rev + u':' + path}, this, [self, target](const QByteArray &out, const QByteArray &err, int code) {
        if (!self)
            return;
        if (code != 0) {
            QMessageBox::warning(self, L("Просмотр git"), QString::fromUtf8(err));
            return;
        }
        QFile f(target);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(out);
            self->m_head->setText(L("Сохранено: %1").arg(esc(QDir::toNativeSeparators(target))));
        }
    });
}
