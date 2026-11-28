#include "folderview.h"

#include "addressbar.h"
#include "fileops.h"
#include "searchmodel.h"
#include "thumbnails.h"
#include "uiutil.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QDropEvent>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListView>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QMimeData>
#include <QRegularExpression>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace {
QFileIconProvider *iconProvider()
{
    // В Qt 6 у QFileSystemModel по умолчанию провайдер без значков стиля.
    static QFileIconProvider p;
    return &p;
}

QToolButton *navButton(QWidget *parent, const QIcon &icon, const QString &tip)
{
    auto *b = new QToolButton(parent);
    b->setIcon(icon);
    b->setToolTip(tip);
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus);
    b->setIconSize(QSize(16, 16));
    return b;
}
} // namespace

FolderView::FolderView(ThumbnailCache *thumbs, QWidget *parent)
    : QWidget(parent)
    , m_thumbs(thumbs)
{
    m_fsModel = new FsModel(this);
    m_fsModel->setReadOnly(false);
    m_fsModel->setResolveSymlinks(true);
    m_fsModel->setIconProvider(iconProvider());
    m_searchModel = new SearchModel(this);
    buildUi();
    setShowHidden(false);
}

FolderView::~FolderView()
{
    m_searchModel->clear();
}

void FolderView::buildUi()
{
    const QColor fg = palette().color(QPalette::WindowText);
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(2);

    // Строка навигации вкладки: ← → ↑ ⟳ [адрес] [поиск ⋯]
    auto *bar = new QWidget(this);
    auto *bl = new QHBoxLayout(bar);
    bl->setContentsMargins(2, 2, 2, 0);
    bl->setSpacing(1);
    m_backBtn = navButton(bar, glyphIcon(0xE72B, QStyle::SP_ArrowBack, fg), QStringLiteral("Назад (Alt+←)"));
    m_forwardBtn = navButton(bar, glyphIcon(0xE72A, QStyle::SP_ArrowForward, fg), QStringLiteral("Вперёд (Alt+→)"));
    m_upBtn = navButton(bar, glyphIcon(0xE74A, QStyle::SP_FileDialogToParent, fg), QStringLiteral("Вверх (Alt+↑)"));
    m_refreshBtn = navButton(bar, glyphIcon(0xE72C, QStyle::SP_BrowserReload, fg), QStringLiteral("Обновить (F5)"));
    connect(m_backBtn, &QToolButton::clicked, this, &FolderView::goBack);
    connect(m_forwardBtn, &QToolButton::clicked, this, &FolderView::goForward);
    connect(m_upBtn, &QToolButton::clicked, this, &FolderView::goUp);
    connect(m_refreshBtn, &QToolButton::clicked, this, &FolderView::refresh);
    for (QToolButton *b : {m_backBtn, m_forwardBtn, m_upBtn, m_refreshBtn})
        bl->addWidget(b);

    m_address = new AddressBar(bar);
    m_address->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    connect(m_address, &AddressBar::pathRequested, this, [this](const QString &p) { navigate(p); });
    bl->addWidget(m_address, 3);

    m_searchEdit = new QLineEdit(bar);
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setMinimumWidth(120);
    m_searchEdit->addAction(glyphIcon(0xE721, QStyle::SP_FileDialogContentsView, palette().color(QPalette::PlaceholderText)),
                            QLineEdit::LeadingPosition);
    m_searchEdit->setToolTip(QStringLiteral("Поиск в текущей папке. Примеры: *.jpg   отчёт type:doc   re:^IMG_\\d+   size:>10mb\nF1 — справка"));
    m_searchEdit->installEventFilter(this);
    bl->addWidget(m_searchEdit, 1);

    m_searchOptionsBtn = new QToolButton(bar);
    m_searchOptionsBtn->setText(QStringLiteral("⋯"));
    m_searchOptionsBtn->setAutoRaise(true);
    m_searchOptionsBtn->setFocusPolicy(Qt::NoFocus);
    m_searchOptionsBtn->setPopupMode(QToolButton::InstantPopup);
    m_searchOptionsBtn->setToolTip(QStringLiteral("Параметры поиска"));
    m_searchOptionsBtn->setStyleSheet(QStringLiteral("QToolButton::menu-indicator{image:none;}"));
    m_searchOptionsBtn->setMenu(new QMenu(m_searchOptionsBtn));
    bl->addWidget(m_searchOptionsBtn);
    lay->addWidget(bar);

    // Три представления
    m_viewStack = new QStackedWidget(this);

    m_detailsView = new QTreeView(m_viewStack);
    m_detailsView->setModel(m_fsModel);
    m_detailsView->setRootIsDecorated(false);
    m_detailsView->setItemsExpandable(false);
    m_detailsView->setUniformRowHeights(true);
    m_detailsView->setSortingEnabled(true);
    m_detailsView->sortByColumn(0, Qt::AscendingOrder);
    m_detailsView->setExpandsOnDoubleClick(false);
    m_detailsView->setAllColumnsShowFocus(true);
    m_detailsView->header()->setStretchLastSection(false);
    m_detailsView->header()->setSectionsMovable(true);
    m_detailsView->header()->moveSection(3, 1); // Имя | Дата изменения | Тип | Размер
    m_detailsView->header()->moveSection(3, 2);
    m_detailsView->setColumnWidth(0, 300);
    m_detailsView->setColumnWidth(1, 90);
    m_detailsView->setColumnWidth(2, 150);
    m_detailsView->setColumnWidth(3, 140);
    m_viewStack->addWidget(m_detailsView);

    m_iconView = new QListView(m_viewStack);
    m_iconView->setModel(m_fsModel);
    m_iconView->setUniformItemSizes(true);
    m_iconView->setItemDelegate(new ThumbnailDelegate(m_thumbs, m_iconView));
    m_viewStack->addWidget(m_iconView);
    connect(m_thumbs, &ThumbnailCache::ready, m_iconView->viewport(), [this] {
        if (m_viewStack->currentWidget() == m_iconView)
            m_iconView->viewport()->update();
    });

    m_resultsView = new QTreeView(m_viewStack);
    m_resultsView->setModel(m_searchModel);
    m_resultsView->setRootIsDecorated(false);
    m_resultsView->setItemsExpandable(false);
    m_resultsView->setUniformRowHeights(true);
    m_resultsView->setSortingEnabled(true);
    m_resultsView->header()->setSortIndicator(-1, Qt::AscendingOrder);
    m_resultsView->header()->setSectionsMovable(true);
    m_resultsView->header()->setStretchLastSection(false);
    m_resultsView->setAllColumnsShowFocus(true);
    m_resultsView->setColumnWidth(SearchModel::Name, 260);
    m_resultsView->setColumnWidth(SearchModel::Folder, 320);
    m_resultsView->setColumnWidth(SearchModel::Modified, 130);
    m_resultsView->setColumnWidth(SearchModel::Type, 140);
    m_resultsView->setColumnWidth(SearchModel::Size, 90);
    m_viewStack->addWidget(m_resultsView);

    for (QAbstractItemView *v : {static_cast<QAbstractItemView *>(m_detailsView),
                                 static_cast<QAbstractItemView *>(m_iconView),
                                 static_cast<QAbstractItemView *>(m_resultsView)}) {
        v->setFrameShape(QFrame::NoFrame);
        v->setSelectionMode(QAbstractItemView::ExtendedSelection);
        v->setEditTriggers(QAbstractItemView::EditKeyPressed | QAbstractItemView::SelectedClicked);
        v->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(v, &QWidget::customContextMenuRequested, this, &FolderView::showContextMenu);
        connect(v, &QAbstractItemView::activated, this, &FolderView::activate);
        v->setDragEnabled(true);
        v->setAcceptDrops(true);
        v->viewport()->setAcceptDrops(true);
        v->setDragDropMode(QAbstractItemView::DragDrop);
        v->viewport()->installEventFilter(this);
        v->installEventFilter(this);
    }
    lay->addWidget(m_viewStack, 1);

    // Поиск запускается через паузу после ввода
    m_searchTimer = new QTimer(this);
    m_searchTimer->setSingleShot(true);
    m_searchTimer->setInterval(250);
    connect(m_searchTimer, &QTimer::timeout, this, &FolderView::startSearch);
    connect(m_searchEdit, &QLineEdit::textChanged, this, &FolderView::scheduleSearch);
    connect(m_searchEdit, &QLineEdit::returnPressed, this, [this] {
        m_searchTimer->stop();
        startSearch();
    });

    m_statusTimer = new QTimer(this);
    m_statusTimer->setSingleShot(true);
    m_statusTimer->setInterval(50);
    connect(m_statusTimer, &QTimer::timeout, this, &FolderView::statusChanged);
    const auto kick = [this] { m_statusTimer->start(); };
    connect(m_searchModel, &SearchModel::progress, this, kick);
    connect(m_searchModel, &SearchModel::searchFinished, this, kick);
    connect(m_searchModel, &QAbstractItemModel::rowsInserted, this, kick);
    connect(m_fsModel, &QFileSystemModel::directoryLoaded, this, kick);
    connect(m_fsModel, &QAbstractItemModel::rowsInserted, this, kick);
    connect(m_fsModel, &QAbstractItemModel::rowsRemoved, this, kick);
    connect(m_detailsView->selectionModel(), &QItemSelectionModel::selectionChanged, this, kick);
    connect(m_resultsView->selectionModel(), &QItemSelectionModel::selectionChanged, this, kick);

    setViewMode(Details);
}

void FolderView::addFileActions(const QList<QAction *> &actions)
{
    m_viewStack->addActions(actions);
}

void FolderView::setSearchMenuActions(const QList<QAction *> &actions)
{
    QMenu *menu = m_searchOptionsBtn->menu();
    menu->clear();
    QAction *help = nullptr;
    for (QAction *a : actions) {
        if (a->data().toString() == u"help")
            help = a;
        else
            menu->addAction(a);
    }
    menu->addSeparator();
    const struct { const char *label; const char *query; } samples[] = {
        {"Изображения", "type:image"}, {"Видео", "type:video"}, {"Музыка", "type:audio"},
        {"Документы", "type:doc"}, {"Архивы", "type:archive"}, {"Только папки", "type:folder"},
        {"Больше 100 МБ", "size:>100mb"}, {"Изменены сегодня", "date:today"}, {"За неделю", "date:week"},
    };
    QMenu *filters = menu->addMenu(QStringLiteral("Добавить фильтр"));
    for (const auto &s : samples) {
        const QString q = QString::fromUtf8(s.query);
        filters->addAction(QString::fromUtf8(s.label) + QStringLiteral("    ") + q, this, [this, q] { addSearchFilter(q); });
    }
    if (help) {
        menu->addSeparator();
        menu->addAction(help);
    }
}

// ---------------------------------------------------------------- навигация

QString FolderView::normalizePath(const QString &path)
{
    QString p = path.trimmed();
    if (p.isEmpty())
        return QString();
    if (p.startsWith(u'"') && p.endsWith(u'"') && p.size() > 1)
        p = p.mid(1, p.size() - 2);
    if (p.startsWith(QStringLiteral("file:")))
        p = QUrl(p).toLocalFile();
    p = QDir::fromNativeSeparators(p);
    if (p.startsWith(u'~'))
        p = QDir::homePath() + p.mid(1);
    // Переменные окружения: %USERPROFILE%, %APPDATA% …
    static const QRegularExpression envRe(QStringLiteral("%([^%]+)%"));
    QRegularExpressionMatch m;
    while ((m = envRe.match(p)).hasMatch()) {
        const QString val = qEnvironmentVariable(m.captured(1).toLocal8Bit().constData());
        if (val.isEmpty())
            break;
        p.replace(m.capturedStart(), m.capturedLength(), QDir::fromNativeSeparators(val));
    }
    if (p.size() == 2 && p[1] == u':')
        p += u'/';
    const bool unc = p.startsWith(QStringLiteral("//"));
    p = QDir::cleanPath(p);
    if (unc && !p.startsWith(QStringLiteral("//")))
        p.prepend(u'/');
    if (p.size() == 2 && p[1] == u':')
        p += u'/';
    return p;
}

QString FolderView::parentPath(const QString &path)
{
    if (path.isEmpty())
        return QString();
    QFileInfo fi(path);
    if (fi.isRoot()) {
#ifdef Q_OS_WIN
        return QString(); // «Этот компьютер»
#else
        return path;
#endif
    }
    return normalizePath(fi.absolutePath());
}

QString FolderView::title() const
{
    if (m_searchActive)
        return QStringLiteral("Поиск: %1").arg(m_searchEdit->text().trimmed());
    return AddressBar::displayName(m_currentPath);
}

void FolderView::navigate(const QString &rawPath, bool addToHistory)
{
    const QString path = normalizePath(rawPath);
    if (!path.isEmpty()) {
        const QFileInfo fi(path);
        if (!fi.exists()) {
            QMessageBox::warning(this, QStringLiteral("Проводник"),
                                 QStringLiteral("Не удаётся найти «%1». Проверьте правильность написания.")
                                     .arg(QDir::toNativeSeparators(rawPath)));
            m_address->setPath(m_currentPath);
            return;
        }
        if (!fi.isDir()) {
            FileOps::openPath(path);
            m_address->setPath(m_currentPath);
            return;
        }
    }

    if (m_searchActive)
        exitSearch();

    if (addToHistory && path != m_currentPath && !m_currentPath.isNull()) {
        m_backStack << m_currentPath;
        m_forwardStack.clear();
    }
    m_currentPath = path.isNull() ? QStringLiteral("") : path;

    m_fsModel->setRootPath(path);
    const QModelIndex root = m_fsModel->index(path);
    m_detailsView->setRootIndex(root);
    if (m_iconView->model() == m_fsModel)
        m_iconView->setRootIndex(root);
    m_detailsView->clearSelection();
    m_iconView->clearSelection();
    m_detailsView->scrollToTop();
    m_iconView->scrollToTop();

    m_address->setPath(path);
    m_searchEdit->setPlaceholderText(QStringLiteral("Поиск: %1").arg(AddressBar::displayName(path)));
    updateNav();
    emit pathChanged();
    m_statusTimer->start();
}

void FolderView::goBack()
{
    if (m_searchActive) {
        exitSearch();
        return;
    }
    if (m_backStack.isEmpty())
        return;
    m_forwardStack << m_currentPath;
    navigate(m_backStack.takeLast(), false);
}

void FolderView::goForward()
{
    if (m_forwardStack.isEmpty())
        return;
    m_backStack << m_currentPath;
    navigate(m_forwardStack.takeLast(), false);
}

void FolderView::goUp()
{
    if (m_searchActive) {
        exitSearch();
        return;
    }
    const QString child = m_currentPath;
    const QString parent = parentPath(child);
    if (parent == child)
        return;
    navigate(parent);
    // Как в Проводнике: выделяем папку, из которой пришли.
    const QModelIndex idx = m_fsModel->index(child);
    if (idx.isValid()) {
        currentView()->setCurrentIndex(idx);
        currentView()->scrollTo(idx);
    }
}

void FolderView::refresh()
{
    if (m_searchActive) {
        startSearch();
        return;
    }
    const QString p = m_currentPath;
    m_fsModel->setRootPath(QString());
    m_fsModel->setRootPath(p);
    const QModelIndex root = m_fsModel->index(p);
    m_detailsView->setRootIndex(root);
    if (m_iconView->model() == m_fsModel)
        m_iconView->setRootIndex(root);
    m_statusTimer->start();
}

bool FolderView::canGoBack() const { return !m_backStack.isEmpty() || m_searchActive; }
bool FolderView::canGoForward() const { return !m_forwardStack.isEmpty(); }
bool FolderView::canGoUp() const { return m_searchActive || parentPath(m_currentPath) != m_currentPath; }

void FolderView::updateNav()
{
    m_backBtn->setEnabled(canGoBack());
    m_forwardBtn->setEnabled(canGoForward());
    m_upBtn->setEnabled(canGoUp());
}

void FolderView::editAddress()
{
    m_address->startEditing();
}

void FolderView::focusSearch()
{
    m_searchEdit->setFocus();
    m_searchEdit->selectAll();
}

void FolderView::focusView()
{
    currentView()->setFocus();
}

// ---------------------------------------------------------------- вид

QAbstractItemView *FolderView::currentView() const
{
    return qobject_cast<QAbstractItemView *>(m_viewStack->currentWidget());
}

void FolderView::setViewMode(ViewMode mode)
{
    m_viewMode = mode;
    switch (mode) {
    case Details:
        break;
    case List:
        m_iconView->setViewMode(QListView::ListMode);
        m_iconView->setFlow(QListView::TopToBottom);
        m_iconView->setWrapping(true);
        m_iconView->setResizeMode(QListView::Adjust);
        m_iconView->setIconSize(QSize(16, 16));
        m_iconView->setGridSize(QSize());
        m_iconView->setSpacing(1);
        m_iconView->setWordWrap(false);
        break;
    case MediumIcons:
    case LargeIcons:
    case ExtraLargeIcons: {
        const int s = mode == MediumIcons ? 48 : mode == LargeIcons ? 96 : 192;
        m_iconView->setViewMode(QListView::IconMode);
        m_iconView->setFlow(QListView::LeftToRight);
        m_iconView->setWrapping(true);
        m_iconView->setResizeMode(QListView::Adjust);
        m_iconView->setMovement(QListView::Static);
        m_iconView->setIconSize(QSize(s, s));
        m_iconView->setGridSize(QSize(s + 40, s + fontMetrics().height() * 2 + 16));
        m_iconView->setSpacing(4);
        m_iconView->setWordWrap(true);
        m_iconView->setTextElideMode(Qt::ElideRight);
        break;
    }
    }
    updateViews();
}

void FolderView::updateViews()
{
    QAbstractItemView *target = nullptr;
    if (m_viewMode == Details) {
        target = m_searchActive ? static_cast<QAbstractItemView *>(m_resultsView) : m_detailsView;
    } else {
        QAbstractItemModel *want = m_searchActive ? static_cast<QAbstractItemModel *>(m_searchModel) : m_fsModel;
        if (m_iconView->model() != want) {
            m_iconView->setModel(want);
            connect(m_iconView->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                    [this] { m_statusTimer->start(); });
        }
        m_iconView->setRootIndex(m_searchActive ? QModelIndex() : m_fsModel->index(m_currentPath));
        target = m_iconView;
    }
    QWidget *fw = QApplication::focusWidget();
    const bool hadFocus = fw && m_viewStack->isAncestorOf(fw);
    m_viewStack->setCurrentWidget(target);
    if (hadFocus)
        target->setFocus();
    updateNav();
    m_statusTimer->start();
}

void FolderView::setShowHidden(bool on)
{
    QDir::Filters f = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::AllDirs | QDir::Drives | QDir::System;
    if (on)
        f |= QDir::Hidden;
    m_fsModel->setFilter(f);
    m_searchOpt.includeHidden = on;
}

void FolderView::setSearchOptions(const SearchOptions &opt)
{
    const bool changed = opt.recursive != m_searchOpt.recursive || opt.caseSensitive != m_searchOpt.caseSensitive
                         || opt.includeHidden != m_searchOpt.includeHidden;
    m_searchOpt = opt;
    if (changed && m_searchActive)
        startSearch();
}

QByteArray FolderView::saveHeaderState() const
{
    return m_detailsView->header()->saveState();
}

QByteArray FolderView::resultsHeaderState() const
{
    return m_resultsView->header()->saveState();
}

void FolderView::restoreHeaderState(const QByteArray &details, const QByteArray &results)
{
    if (!details.isEmpty())
        m_detailsView->header()->restoreState(details);
    if (!results.isEmpty())
        m_resultsView->header()->restoreState(results);
}

// ---------------------------------------------------------------- поиск

void FolderView::scheduleSearch()
{
    if (m_searchEdit->text().trimmed().isEmpty()) {
        m_searchTimer->stop();
        if (m_searchActive)
            exitSearch(false);
        return;
    }
    m_searchTimer->start();
}

void FolderView::startSearch()
{
    const QString text = m_searchEdit->text().trimmed();
    if (text.isEmpty()) {
        exitSearch(false);
        return;
    }
    QString error;
    const SearchQuery q = SearchQuery::parse(text, m_searchOpt, &error);
    m_searchEdit->setStyleSheet(error.isEmpty() ? QString() : QStringLiteral("QLineEdit{border:1px solid #d13438;}"));
    m_searchEdit->setToolTip(error);
    if (!error.isEmpty())
        emit message(error);
    if (!error.isEmpty() || q.isEmpty())
        return;

    QStringList roots;
    if (m_currentPath.isEmpty()) {
        for (const QFileInfo &d : QDir::drives())
            roots << d.absoluteFilePath();
    } else {
        roots << m_currentPath;
    }

    const bool wasInSearch = m_searchActive;
    m_searchActive = true;
    m_thumbs->cancelPending();
    m_searchModel->startSearch(roots, q, m_searchOpt);
    if (!wasInSearch)
        updateViews();
    m_address->setPath(m_currentPath, QStringLiteral("Результаты поиска"));
    updateNav();
    emit pathChanged();
    m_statusTimer->start();
}

void FolderView::exitSearch(bool clearText)
{
    m_searchTimer->stop();
    m_searchModel->clear();
    const bool was = m_searchActive;
    m_searchActive = false;
    if (clearText) {
        QSignalBlocker b(m_searchEdit);
        m_searchEdit->clear();
    }
    m_searchEdit->setStyleSheet(QString());
    m_address->setPath(m_currentPath);
    updateViews();
    if (was)
        emit pathChanged();
}

void FolderView::addSearchFilter(const QString &q)
{
    const QString t = m_searchEdit->text().trimmed();
    m_searchEdit->setText(t.isEmpty() ? q : t + u' ' + q);
    m_searchTimer->stop();
    startSearch();
}

void FolderView::stopSearch()
{
    m_searchModel->stop();
}

bool FolderView::isSearchRunning() const
{
    return m_searchActive && m_searchModel->isRunning();
}

QString FolderView::searchText() const
{
    if (!m_searchActive)
        return QString();
    const QString scanned = QStringLiteral("просмотрено %1 объектов в %2 папках")
                                .arg(humanCount(m_searchModel->scannedEntries()), humanCount(m_searchModel->scannedDirs()));
    if (m_searchModel->isRunning())
        return QStringLiteral("Поиск… найдено %1 · %2").arg(humanCount(m_searchModel->rowCount()), scanned);
    QString t = QStringLiteral("Найдено %1 · %2").arg(humanCount(m_searchModel->rowCount()), scanned);
    if (m_searchModel->limitReached())
        t += QStringLiteral(" · показаны первые результаты");
    return t;
}

// ---------------------------------------------------------------- файлы

QString FolderView::pathAt(const QModelIndex &index) const
{
    if (!index.isValid())
        return QString();
    if (index.model() == m_searchModel)
        return m_searchModel->filePath(index.row());
    return m_fsModel->filePath(index);
}

bool FolderView::isDirAt(const QModelIndex &index) const
{
    if (index.model() == m_searchModel)
        return m_searchModel->isDir(index.row());
    return m_fsModel->isDir(index);
}

QStringList FolderView::selectedPaths() const
{
    QStringList out;
    QAbstractItemView *v = currentView();
    if (!v || !v->selectionModel())
        return out;
    const QModelIndexList rows = v->selectionModel()->selectedRows(0);
    for (const QModelIndex &i : rows)
        out << pathAt(i);
    return out;
}

void FolderView::activate(const QModelIndex &index)
{
    if (!index.isValid())
        return;
    const QString p = pathAt(index);
    if (isDirAt(index))
        navigate(p);
    else
        FileOps::openPath(p);
}

void FolderView::openSelected()
{
    const QStringList paths = selectedPaths();
    if (paths.size() == 1 && QFileInfo(paths.first()).isDir()) {
        navigate(paths.first());
        return;
    }
    for (const QString &p : paths) {
        if (QFileInfo(p).isDir())
            emit openInNewTab(p);
        else
            FileOps::openPath(p);
    }
}

void FolderView::copySelected(bool cut)
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;
    FileOps::setClipboard(paths, cut);
    emit message(cut ? QStringLiteral("Вырезано: %1").arg(paths.size()) : QStringLiteral("Скопировано: %1").arg(paths.size()));
}

void FolderView::paste()
{
    if (m_currentPath.isEmpty())
        return;
    bool cut = false;
    const QStringList src = FileOps::clipboardPaths(&cut);
    if (src.isEmpty())
        return;
    if (FileOps::copyOrMove(this, src, m_currentPath, cut) && cut)
        QApplication::clipboard()->clear();
    emit filesChanged(src);
}

void FolderView::deleteSelected(bool permanent)
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;
    FileOps::remove(this, paths, permanent);
    emit filesChanged(paths);
}

void FolderView::forgetPaths(const QStringList &paths)
{
    if (m_searchActive)
        m_searchModel->removeMissing(paths);
    m_statusTimer->start();
}

void FolderView::renameSelected()
{
    QAbstractItemView *v = currentView();
    const QModelIndex idx = v->currentIndex();
    if (idx.isValid())
        v->edit(idx.siblingAtColumn(0));
}

void FolderView::newFolder()
{
    if (m_currentPath.isEmpty() || m_searchActive)
        return;
    const QString name = FileOps::uniqueName(m_currentPath, QStringLiteral("Новая папка"));
    const QModelIndex idx = m_fsModel->mkdir(m_fsModel->index(m_currentPath), name);
    if (!idx.isValid()) {
        QMessageBox::warning(this, QStringLiteral("Проводник"), QStringLiteral("Не удалось создать папку."));
        return;
    }
    QAbstractItemView *v = currentView();
    v->setFocus();
    v->setCurrentIndex(idx);
    v->scrollTo(idx);
    v->edit(idx);
}

void FolderView::copyPathToClipboard()
{
    QStringList paths = selectedPaths();
    if (paths.isEmpty() && !m_currentPath.isEmpty())
        paths << m_currentPath;
    QStringList native;
    for (const QString &p : std::as_const(paths))
        native << u'"' + QDir::toNativeSeparators(p) + u'"';
    QApplication::clipboard()->setText(native.join(u'\n'));
    emit message(QStringLiteral("Путь скопирован"));
}

void FolderView::showProperties()
{
    QStringList paths = selectedPaths();
    if (paths.isEmpty() && !m_currentPath.isEmpty())
        paths << m_currentPath;
    if (!paths.isEmpty())
        FileOps::showProperties(this, paths.first());
}

void FolderView::openContainingFolder()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;
    const QString target = paths.first();
    navigate(QFileInfo(target).absolutePath());
    const QModelIndex idx = m_fsModel->index(target);
    if (idx.isValid()) {
        currentView()->setCurrentIndex(idx);
        currentView()->scrollTo(idx);
    }
}

void FolderView::showContextMenu(const QPoint &pos)
{
    QAbstractItemView *v = currentView();
    const QModelIndex idx = v->indexAt(pos);
    if (idx.isValid() && !v->selectionModel()->isSelected(idx)) {
        v->selectionModel()->select(idx, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        v->setCurrentIndex(idx);
    }
    if (!idx.isValid())
        v->clearSelection();

    QMenu menu(this);
    const QStringList paths = selectedPaths();
    if (!paths.isEmpty()) {
        const bool single = paths.size() == 1;
        const bool dir = single && QFileInfo(paths.first()).isDir();
        QAction *open = menu.addAction(QStringLiteral("Открыть"), this, &FolderView::openSelected);
        QFont f = open->font();
        f.setBold(true);
        open->setFont(f);
        if (dir)
            menu.addAction(QStringLiteral("Открыть в новой вкладке"), this, [this, p = paths.first()] { emit openInNewTab(p); });
        if (single && !dir)
            menu.addAction(QStringLiteral("Открыть с помощью…"), this, [this, p = paths.first()] { FileOps::openWith(this, p); });
        if (m_searchActive)
            menu.addAction(QStringLiteral("Открыть расположение файла"), this, &FolderView::openContainingFolder);
        menu.addAction(QStringLiteral("Показать в Проводнике Windows"), this,
                       [p = paths.first()] { FileOps::revealInSystemExplorer(p); });
        menu.addSeparator();
        menu.addAction(QStringLiteral("Вырезать\tCtrl+X"), this, [this] { copySelected(true); });
        menu.addAction(QStringLiteral("Копировать\tCtrl+C"), this, [this] { copySelected(false); });
        menu.addAction(QStringLiteral("Копировать как путь\tCtrl+Shift+C"), this, &FolderView::copyPathToClipboard);
        menu.addSeparator();
        menu.addAction(QStringLiteral("Переименовать\tF2"), this, &FolderView::renameSelected)->setEnabled(single);
        menu.addAction(QStringLiteral("Удалить\tDel"), this, [this] { deleteSelected(false); });
        menu.addAction(QStringLiteral("Удалить без корзины\tShift+Del"), this, [this] { deleteSelected(true); });
        menu.addSeparator();
        menu.addAction(QStringLiteral("Свойства\tAlt+Enter"), this, &FolderView::showProperties);
    } else {
        QMenu *view = menu.addMenu(QStringLiteral("Вид"));
        const struct { const char *t; ViewMode m; } modes[] = {
            {"Таблица", Details}, {"Список", List}, {"Обычные значки", MediumIcons},
            {"Крупные значки", LargeIcons}, {"Огромные значки", ExtraLargeIcons}};
        for (const auto &m : modes) {
            QAction *a = view->addAction(QString::fromUtf8(m.t), this, [this, mode = m.m] {
                setViewMode(mode);
                emit statusChanged();
            });
            a->setCheckable(true);
            a->setChecked(m_viewMode == m.m);
        }
        menu.addAction(QStringLiteral("Обновить\tF5"), this, &FolderView::refresh);
        menu.addSeparator();
        bool cut = false;
        menu.addAction(QStringLiteral("Вставить\tCtrl+V"), this, &FolderView::paste)
            ->setEnabled(!m_currentPath.isEmpty() && !FileOps::clipboardPaths(&cut).isEmpty());
        menu.addAction(QStringLiteral("Создать папку\tCtrl+Shift+N"), this, &FolderView::newFolder)
            ->setEnabled(!m_currentPath.isEmpty() && !m_searchActive);
        menu.addSeparator();
        if (!m_currentPath.isEmpty()) {
            menu.addAction(QStringLiteral("Открыть в Проводнике Windows"), this, [this] { FileOps::openPath(m_currentPath); });
            menu.addAction(QStringLiteral("Копировать путь к папке"), this, &FolderView::copyPathToClipboard);
            menu.addAction(QStringLiteral("Свойства"), this, &FolderView::showProperties);
        }
    }
    menu.exec(v->viewport()->mapToGlobal(pos));
}

// ---------------------------------------------------------------- строка состояния

QString FolderView::itemsText() const
{
    const int count = m_searchActive ? m_searchModel->rowCount() : m_fsModel->rowCount(m_fsModel->index(m_currentPath));
    return QStringLiteral("Элементов: %1").arg(humanCount(count));
}

QString FolderView::selectionText() const
{
    QAbstractItemView *v = currentView();
    if (!v || !v->selectionModel())
        return QString();
    const QModelIndexList rows = v->selectionModel()->selectedRows(0);
    if (rows.isEmpty())
        return QString();
    qint64 total = 0;
    bool onlyFiles = true;
    for (const QModelIndex &i : rows) {
        if (isDirAt(i)) {
            onlyFiles = false;
            continue;
        }
        total += i.model() == m_searchModel ? m_searchModel->fileSize(i.row()) : m_fsModel->size(i);
    }
    if (onlyFiles)
        return QStringLiteral("Выбрано: %1 (%2)").arg(rows.size()).arg(QLocale::system().formattedDataSize(total));
    return QStringLiteral("Выбрано: %1").arg(rows.size());
}

// ---------------------------------------------------------------- перетаскивание

bool FolderView::handleDragMove(QDropEvent *e, const QString &target)
{
    const QMimeData *md = e->mimeData();
    if (!md->hasUrls() || target.isEmpty()) {
        e->ignore();
        return false;
    }
    // По умолчанию — перемещение (в том числе между панелями), Ctrl — копирование.
    Qt::DropAction action = Qt::MoveAction;
    if (e->modifiers() & Qt::ControlModifier)
        action = Qt::CopyAction;
    if (!(e->possibleActions() & action))
        action = (e->possibleActions() & Qt::CopyAction) ? Qt::CopyAction : Qt::MoveAction;

    const QString t = QFileInfo(target).absoluteFilePath();
    bool allSame = true;
    for (const QUrl &u : md->urls()) {
        const QString p = u.toLocalFile();
        if (p.isEmpty())
            continue;
        const QFileInfo fi(p);
        if (fi.absoluteFilePath().compare(t, Qt::CaseInsensitive) == 0) {
            e->ignore(); // папку в саму себя
            return false;
        }
        if (fi.absolutePath().compare(t, Qt::CaseInsensitive) != 0)
            allSame = false;
    }
    if (allSame && action == Qt::MoveAction) {
        e->ignore(); // перемещение в ту же папку ничего не делает
        return false;
    }
    e->setDropAction(action);
    e->accept();
    return true;
}

void FolderView::handleDrop(QDropEvent *e, const QString &target)
{
    if (!handleDragMove(e, target))
        return;
    QStringList src;
    for (const QUrl &u : e->mimeData()->urls()) {
        const QString p = u.toLocalFile();
        if (!p.isEmpty())
            src << p;
    }
    const bool move = e->dropAction() == Qt::MoveAction;
    // Источнику сообщаем «ничего не сделано», чтобы Qt/Проводник не удаляли файлы второй раз.
    e->setDropAction(Qt::IgnoreAction);
    e->accept();
    if (src.isEmpty())
        return;
    QTimer::singleShot(0, this, [this, src, target, move] {
        FileOps::copyOrMove(this, src, target, move);
        emit filesChanged(src);
    });
}

// ---------------------------------------------------------------- события

bool FolderView::eventFilter(QObject *obj, QEvent *e)
{
    if (obj == m_searchEdit && e->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(e);
        if (ke->key() == Qt::Key_Escape) {
            if (m_searchActive || !m_searchEdit->text().isEmpty())
                exitSearch(true);
            focusView();
            return true;
        }
        if (ke->key() == Qt::Key_Down) {
            QAbstractItemView *v = currentView();
            v->setFocus();
            if (!v->currentIndex().isValid() && v->model()->rowCount(v->rootIndex()) > 0)
                v->setCurrentIndex(v->model()->index(0, 0, v->rootIndex()));
            return true;
        }
    }

    if (qobject_cast<QAbstractItemView *>(obj) && e->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(e);
        if (ke->key() == Qt::Key_Backspace) { // во время переименования фокус у редактора
            goUp();
            return true;
        }
    }

    QWidget *viewport = qobject_cast<QWidget *>(obj);
    QAbstractItemView *owner = viewport ? qobject_cast<QAbstractItemView *>(viewport->parentWidget()) : nullptr;
    if (owner && owner->viewport() == viewport) {
        switch (e->type()) {
        case QEvent::MouseButtonPress: {
            auto *me = static_cast<QMouseEvent *>(e);
            if (me->button() == Qt::BackButton) {
                goBack();
                return true;
            }
            if (me->button() == Qt::ForwardButton) {
                goForward();
                return true;
            }
            if (me->button() == Qt::MiddleButton) {
                const QModelIndex idx = owner->indexAt(me->position().toPoint());
                if (idx.isValid() && isDirAt(idx)) {
                    emit openInNewTab(pathAt(idx));
                    return true;
                }
            }
            break;
        }
        case QEvent::Wheel: {
            auto *we = static_cast<QWheelEvent *>(e);
            if (we->modifiers() & Qt::ControlModifier) {
                const int dir = we->angleDelta().y() > 0 ? 1 : -1;
                const int m = qBound(0, int(m_viewMode) + dir, int(ExtraLargeIcons));
                if (m != int(m_viewMode)) {
                    setViewMode(ViewMode(m));
                    emit statusChanged();
                }
                return true;
            }
            break;
        }
        case QEvent::DragEnter:
        case QEvent::DragMove:
        case QEvent::Drop: {
            auto *de = static_cast<QDropEvent *>(e);
            const QModelIndex idx = owner->indexAt(de->position().toPoint());
            QString target;
            if (idx.isValid() && isDirAt(idx))
                target = pathAt(idx);
            else if (!m_searchActive)
                target = m_currentPath;
            if (e->type() == QEvent::Drop) {
                handleDrop(de, target);
            } else {
                handleDragMove(de, target);
                // Вход принимаем всегда, иначе не придут события над вложенными папками.
                if (e->type() == QEvent::DragEnter && de->mimeData()->hasUrls())
                    de->accept();
            }
            return true;
        }
        default:
            break;
        }
    }
    return QWidget::eventFilter(obj, e);
}
