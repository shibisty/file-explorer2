#include "mainwindow.h"

#include "addressbar.h"
#include "folderview.h"
#include "pane.h"
#include "thumbnails.h"
#include "uiutil.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QProgressBar>
#include <QSet>
#include <QSettings>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>

namespace {
const char *kThisPcKey = ":thispc:"; // пустой путь в настройках хранить ненадёжно
constexpr int kMaxPanes = 4;
} // namespace

MainWindow::MainWindow(const QString &startPath, QWidget *parent)
    : QMainWindow(parent)
{
    static QFileIconProvider iconProvider;
    m_dirModel = new QFileSystemModel(this);
    m_dirModel->setIconProvider(&iconProvider);
    m_dirModel->setRootPath(QString());
    m_thumbs = new ThumbnailCache(this);

    buildActions();
    buildUi();

    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *now) {
        for (QWidget *w = now; w; w = w->parentWidget()) {
            if (auto *v = qobject_cast<FolderView *>(w)) {
                if (v != m_active)
                    setActive(v);
                return;
            }
        }
    });

    restoreSession(startPath);
}

MainWindow::~MainWindow() = default;

// ---------------------------------------------------------------- действия

void MainWindow::buildActions()
{
    const QColor fg = palette().color(QPalette::WindowText);
    const QColor folderColor(0xE8, 0xB3, 0x3A);
    const auto make = [this](const QIcon &icon, const QString &text, const QKeySequence &key, auto slot) {
        auto *a = new QAction(icon, text, this);
        if (!key.isEmpty())
            a->setShortcut(key);
        connect(a, &QAction::triggered, this, slot);
        return a;
    };
    // Вызов метода активной вкладки
    const auto onActive = [this](void (FolderView::*fn)()) {
        return [this, fn] {
            if (m_active)
                (m_active.data()->*fn)();
        };
    };

    // Навигация — на уровне окна, действует на активную вкладку
    QList<QAction *> windowActions;
    windowActions << make(QIcon(), QStringLiteral("Назад"), QKeySequence(Qt::ALT | Qt::Key_Left), onActive(&FolderView::goBack));
    windowActions.last()->setShortcuts({QKeySequence(Qt::ALT | Qt::Key_Left), QKeySequence::Back});
    windowActions << make(QIcon(), QStringLiteral("Вперёд"), QKeySequence(Qt::ALT | Qt::Key_Right), onActive(&FolderView::goForward));
    windowActions << make(QIcon(), QStringLiteral("Вверх"), QKeySequence(Qt::ALT | Qt::Key_Up), onActive(&FolderView::goUp));
    windowActions << make(QIcon(), QStringLiteral("Обновить"), QKeySequence::Refresh, onActive(&FolderView::refresh));
    windowActions << make(QIcon(), QStringLiteral("Поиск"), QKeySequence::Find, onActive(&FolderView::focusSearch));
    windowActions.last()->setShortcuts({QKeySequence::Find, QKeySequence(Qt::Key_F3), QKeySequence(Qt::CTRL | Qt::Key_E)});
    windowActions << make(QIcon(), QStringLiteral("Адрес"), QKeySequence(Qt::CTRL | Qt::Key_L), onActive(&FolderView::editAddress));
    windowActions.last()->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_L), QKeySequence(Qt::ALT | Qt::Key_D), QKeySequence(Qt::Key_F4)});
    windowActions << make(QIcon(), QStringLiteral("Копировать путь"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C),
                          onActive(&FolderView::copyPathToClipboard));

    // Вкладки
    windowActions << make(QIcon(), QStringLiteral("Новая вкладка"), QKeySequence(Qt::CTRL | Qt::Key_T), [this] {
        if (Pane *p = paneOf(m_active))
            p->addTab(m_active->currentPath(), true, int(m_active->viewMode()));
    });
    windowActions << make(QIcon(), QStringLiteral("Закрыть вкладку"), QKeySequence(Qt::CTRL | Qt::Key_W), [this] {
        if (Pane *p = paneOf(m_active))
            p->closeCurrentTab();
    });
    windowActions << make(QIcon(), QStringLiteral("Следующая вкладка"), QKeySequence(Qt::CTRL | Qt::Key_Tab), [this] {
        if (Pane *p = paneOf(m_active))
            p->nextTab(1);
    });
    windowActions << make(QIcon(), QStringLiteral("Предыдущая вкладка"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), [this] {
        if (Pane *p = paneOf(m_active))
            p->nextTab(-1);
    });
    windowActions << make(QIcon(), QStringLiteral("Следующая панель"), QKeySequence(Qt::Key_F6), [this] { focusNextPane(1); });
    windowActions << make(QIcon(), QStringLiteral("Предыдущая панель"), QKeySequence(Qt::SHIFT | Qt::Key_F6), [this] { focusNextPane(-1); });
    addActions(windowActions);

    // Команды над файлами: работают, только когда фокус в списке файлов
    m_actNewFolder = make(glyphIcon(0xE8F4, QStyle::SP_FileDialogNewFolder, fg, folderColor), QStringLiteral("Создать папку"),
                          QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N), onActive(&FolderView::newFolder));
    addAction(m_actNewFolder);
    m_actCut = make(glyphIcon(0xE8C6, QStyle::SP_DialogDiscardButton, fg), QStringLiteral("Вырезать"), QKeySequence::Cut,
                    [this] { if (m_active) m_active->copySelected(true); });
    m_actCopy = make(glyphIcon(0xE8C8, QStyle::SP_FileIcon, fg), QStringLiteral("Копировать"), QKeySequence::Copy,
                     [this] { if (m_active) m_active->copySelected(false); });
    m_actPaste = make(glyphIcon(0xE77F, QStyle::SP_DialogSaveButton, fg), QStringLiteral("Вставить"), QKeySequence::Paste,
                      onActive(&FolderView::paste));
    m_actRename = make(glyphIcon(0xE8AC, QStyle::SP_FileDialogContentsView, fg), QStringLiteral("Переименовать"),
                       QKeySequence(Qt::Key_F2), onActive(&FolderView::renameSelected));
    m_actDelete = make(glyphIcon(0xE74D, QStyle::SP_TrashIcon, fg), QStringLiteral("Удалить"), QKeySequence::Delete,
                       [this] { if (m_active) m_active->deleteSelected(false); });
    m_actDeletePermanent = make(QIcon(), QStringLiteral("Удалить без корзины"), QKeySequence(Qt::SHIFT | Qt::Key_Delete),
                                [this] { if (m_active) m_active->deleteSelected(true); });
    m_actProperties = make(glyphIcon(0xE946, QStyle::SP_MessageBoxInformation, fg), QStringLiteral("Свойства"),
                           QKeySequence(Qt::ALT | Qt::Key_Return), onActive(&FolderView::showProperties));
    m_fileActions = {m_actCut, m_actCopy, m_actPaste, m_actRename, m_actDelete, m_actDeletePermanent, m_actProperties};
    for (QAction *a : std::as_const(m_fileActions))
        a->setShortcutContext(Qt::WidgetWithChildrenShortcut);

    // Общие настройки
    m_actShowHidden = new QAction(glyphIcon(0xE890, QStyle::SP_FileDialogInfoView, fg), QStringLiteral("Скрытые элементы"), this);
    m_actShowHidden->setCheckable(true);
    m_actShowHidden->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_H));
    connect(m_actShowHidden, &QAction::toggled, this, [this](bool on) {
        QDir::Filters df = QDir::Dirs | QDir::NoDotAndDotDot | QDir::Drives;
        if (on)
            df |= QDir::Hidden;
        m_dirModel->setFilter(df);
        for (Pane *p : std::as_const(m_panes)) {
            for (FolderView *v : p->views())
                v->setShowHidden(on);
        }
        pushSearchOptions();
    });
    addAction(m_actShowHidden);

    m_actRecursive = new QAction(QStringLiteral("Искать во вложенных папках"), this);
    m_actRecursive->setCheckable(true);
    m_actRecursive->setChecked(true);
    connect(m_actRecursive, &QAction::toggled, this, &MainWindow::pushSearchOptions);

    m_actCaseSensitive = new QAction(QStringLiteral("Учитывать регистр"), this);
    m_actCaseSensitive->setCheckable(true);
    connect(m_actCaseSensitive, &QAction::toggled, this, &MainWindow::pushSearchOptions);

    m_actHelp = new QAction(QStringLiteral("Синтаксис поиска…"), this);
    m_actHelp->setData(QStringLiteral("help"));
    m_actHelp->setShortcut(QKeySequence::HelpContents);
    connect(m_actHelp, &QAction::triggered, this, &MainWindow::showSearchHelp);
    addAction(m_actHelp);

    // Виды
    m_viewGroup = new QActionGroup(this);
    const struct { const char *text; FolderView::ViewMode mode; ushort glyph; QStyle::StandardPixmap fb; int key; } views[] = {
        {"Таблица", FolderView::Details, 0xE8EF, QStyle::SP_FileDialogDetailedView, 6},
        {"Список", FolderView::List, 0xEA37, QStyle::SP_FileDialogListView, 5},
        {"Обычные значки", FolderView::MediumIcons, 0xE80A, QStyle::SP_FileDialogContentsView, 3},
        {"Крупные значки", FolderView::LargeIcons, 0xE739, QStyle::SP_FileDialogContentsView, 2},
        {"Огромные значки", FolderView::ExtraLargeIcons, 0xE91B, QStyle::SP_FileDialogContentsView, 1},
    };
    for (const auto &v : views) {
        auto *a = new QAction(glyphIcon(v.glyph, v.fb, fg), QString::fromUtf8(v.text), this);
        a->setCheckable(true);
        a->setData(int(v.mode));
        a->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key(Qt::Key_0 + v.key)));
        m_viewGroup->addAction(a);
        m_viewActions << a;
        const FolderView::ViewMode mode = v.mode;
        connect(a, &QAction::triggered, this, [this, mode] {
            if (m_active)
                m_active->setViewMode(mode);
        });
    }
    addActions(m_viewActions);

    // Панели
    m_actSplit = make(glyphIcon(0xE8A9, QStyle::SP_TitleBarNormalButton, fg), QStringLiteral("Разделить"),
                      QKeySequence(Qt::CTRL | Qt::Key_Backslash), [this] { addPane(); });
    m_actSplit->setToolTip(QStringLiteral("Добавить панель (до 4), Ctrl+\\"));
    m_actClosePane = make(QIcon(), QStringLiteral("Закрыть панель"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_W),
                          [this] { removePane(paneOf(m_active)); });
    addActions({m_actSplit, m_actClosePane});

    m_layoutGroup = new QActionGroup(this);
    const struct { const char *text; Layout layout; } layouts[] = {
        {"Одна панель", Layout::One},
        {"Две рядом", Layout::TwoSideBySide},
        {"Две друг над другом", Layout::TwoStacked},
        {"Три", Layout::Three},
        {"Четыре (2 × 2)", Layout::Four},
    };
    int n = 1;
    for (const auto &l : layouts) {
        auto *a = new QAction(QString::fromUtf8(l.text), this);
        a->setCheckable(true);
        a->setData(int(l.layout));
        a->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key(Qt::Key_0 + n++)));
        m_layoutGroup->addAction(a);
        m_layoutActions << a;
        const Layout layout = l.layout;
        connect(a, &QAction::triggered, this, [this, layout] { applyLayout(layout); });
    }
    addActions(m_layoutActions);
}

void MainWindow::buildUi()
{
    setWindowTitle(QStringLiteral("Проводник"));
    resize(1280, 800);

    // Командная панель, как в Windows 11
    auto *cmd = new QToolBar(QStringLiteral("Команды"), this);
    cmd->setObjectName(QStringLiteral("commandBar"));
    cmd->setMovable(false);
    cmd->setFloatable(false);
    cmd->setIconSize(QSize(18, 18));
    cmd->setToolButtonStyle(Qt::ToolButtonIconOnly);
    const auto withText = [cmd](QAction *a) {
        if (auto *b = qobject_cast<QToolButton *>(cmd->widgetForAction(a)))
            b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    };
    cmd->addAction(m_actNewFolder);
    withText(m_actNewFolder);
    cmd->addSeparator();
    for (QAction *a : {m_actCut, m_actCopy, m_actPaste, m_actRename, m_actDelete})
        cmd->addAction(a);
    cmd->addSeparator();

    auto *viewBtn = new QToolButton(cmd);
    viewBtn->setText(QStringLiteral("Вид"));
    viewBtn->setIcon(m_viewActions.first()->icon());
    viewBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    viewBtn->setPopupMode(QToolButton::InstantPopup);
    viewBtn->setAutoRaise(true);
    auto *viewMenu = new QMenu(viewBtn);
    viewMenu->addActions(m_viewActions);
    viewMenu->addSeparator();
    viewMenu->addAction(m_actShowHidden);
    viewBtn->setMenu(viewMenu);
    cmd->addWidget(viewBtn);

    auto *paneBtn = new QToolButton(cmd);
    paneBtn->setDefaultAction(m_actSplit);
    paneBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    paneBtn->setPopupMode(QToolButton::MenuButtonPopup);
    paneBtn->setAutoRaise(true);
    auto *paneMenu = new QMenu(paneBtn);
    paneMenu->addActions(m_layoutActions);
    paneMenu->addSeparator();
    paneMenu->addAction(m_actSplit);
    paneMenu->addAction(m_actClosePane);
    paneBtn->setMenu(paneMenu);
    cmd->addWidget(paneBtn);

    cmd->addAction(m_actShowHidden);
    withText(m_actShowHidden);
    auto *spacer = new QWidget(cmd);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    cmd->addWidget(spacer);
    cmd->addAction(m_actProperties);
    addToolBar(Qt::TopToolBarArea, cmd);

    // Левая панель навигации
    m_mainSplitter = new QSplitter(Qt::Horizontal, this);
    auto *left = new QSplitter(Qt::Vertical, m_mainSplitter);
    m_quickAccess = new QTreeWidget(left);
    m_quickAccess->setHeaderHidden(true);
    m_quickAccess->setRootIsDecorated(false);
    m_quickAccess->setFrameShape(QFrame::NoFrame);
    m_quickAccess->setIndentation(8);
    m_quickAccess->setFocusPolicy(Qt::NoFocus);
    populateQuickAccess();
    connect(m_quickAccess, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *it) {
        const QVariant v = it->data(0, Qt::UserRole);
        if (v.isValid())
            navigateActive(v.toString());
    });

    m_dirTree = new QTreeView(left);
    m_dirTree->setModel(m_dirModel);
    m_dirTree->setHeaderHidden(true);
    m_dirTree->setFrameShape(QFrame::NoFrame);
    m_dirTree->setUniformRowHeights(true);
    m_dirTree->setAnimated(false);
    m_dirTree->setSortingEnabled(true);
    m_dirTree->sortByColumn(0, Qt::AscendingOrder);
    m_dirTree->setFocusPolicy(Qt::NoFocus); // фокус остаётся в активной вкладке
    for (int c = 1; c < m_dirModel->columnCount(); ++c)
        m_dirTree->hideColumn(c);
    m_dirModel->setFilter(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Drives);
    connect(m_dirTree, &QTreeView::clicked, this, [this](const QModelIndex &i) { navigateActive(m_dirModel->filePath(i)); });
    left->setStretchFactor(1, 1);
    left->setSizes({230, 500});

    // Область панелей: две строки по две панели
    m_rows = new QSplitter(Qt::Vertical, m_mainSplitter);
    m_rows->setChildrenCollapsible(false);
    for (QSplitter *&r : m_row) {
        r = new QSplitter(Qt::Horizontal, m_rows);
        r->setChildrenCollapsible(false);
        m_rows->addWidget(r);
    }

    m_mainSplitter->addWidget(left);
    m_mainSplitter->addWidget(m_rows);
    m_mainSplitter->setStretchFactor(0, 0);
    m_mainSplitter->setStretchFactor(1, 1);
    m_mainSplitter->setSizes({240, 1040});
    setCentralWidget(m_mainSplitter);

    // Строка состояния — по активной вкладке
    m_statusItems = new QLabel(this);
    m_statusSelection = new QLabel(this);
    m_statusSearch = new QLabel(this);
    m_searchProgress = new QProgressBar(this);
    m_searchProgress->setRange(0, 0);
    m_searchProgress->setMaximumWidth(120);
    m_searchProgress->setMaximumHeight(12);
    m_searchProgress->setTextVisible(false);
    m_searchProgress->hide();
    m_stopSearchBtn = new QToolButton(this);
    m_stopSearchBtn->setText(QStringLiteral("Стоп"));
    m_stopSearchBtn->setAutoRaise(true);
    m_stopSearchBtn->hide();
    connect(m_stopSearchBtn, &QToolButton::clicked, this, [this] {
        if (m_active)
            m_active->stopSearch();
    });
    statusBar()->addWidget(m_statusItems);
    statusBar()->addWidget(m_statusSelection);
    statusBar()->addPermanentWidget(m_statusSearch);
    statusBar()->addPermanentWidget(m_searchProgress);
    statusBar()->addPermanentWidget(m_stopSearchBtn);
}

void MainWindow::populateQuickAccess()
{
    QFileIconProvider icons;
    auto *quick = new QTreeWidgetItem(m_quickAccess, {QStringLiteral("Быстрый доступ")});
    quick->setFlags(Qt::ItemIsEnabled);
    QFont bold = quick->font(0);
    bold.setBold(true);
    quick->setFont(0, bold);

    const struct { QStandardPaths::StandardLocation loc; const char *name; } places[] = {
        {QStandardPaths::DesktopLocation, "Рабочий стол"},
        {QStandardPaths::DownloadLocation, "Загрузки"},
        {QStandardPaths::DocumentsLocation, "Документы"},
        {QStandardPaths::PicturesLocation, "Изображения"},
        {QStandardPaths::MusicLocation, "Музыка"},
        {QStandardPaths::MoviesLocation, "Видео"},
        {QStandardPaths::HomeLocation, "Домашняя папка"},
    };
    QSet<QString> seen;
    for (const auto &p : places) {
        const QString path = QStandardPaths::writableLocation(p.loc);
        if (path.isEmpty() || seen.contains(path) || !QFileInfo(path).isDir())
            continue;
        seen.insert(path);
        auto *it = new QTreeWidgetItem(quick, {QString::fromUtf8(p.name)});
        it->setIcon(0, icons.icon(QFileInfo(path)));
        it->setData(0, Qt::UserRole, path);
        it->setToolTip(0, QDir::toNativeSeparators(path));
    }

#ifdef Q_OS_WIN
    auto *pc = new QTreeWidgetItem(m_quickAccess, {QStringLiteral("Этот компьютер")});
    pc->setIcon(0, icons.icon(QFileIconProvider::Computer));
    pc->setData(0, Qt::UserRole, QString());
    pc->setFont(0, bold);
    for (const QFileInfo &d : QDir::drives()) {
        const QString path = d.absoluteFilePath();
        auto *it = new QTreeWidgetItem(pc, {AddressBar::displayName(path)});
        it->setIcon(0, icons.icon(d));
        it->setData(0, Qt::UserRole, path);
    }
#endif
    m_quickAccess->expandAll();
}

// ---------------------------------------------------------------- сессия

void MainWindow::restoreSession(const QString &startPath)
{
    QSettings s;
    restoreGeometry(s.value(QStringLiteral("geometry")).toByteArray());
    m_mainSplitter->restoreState(s.value(QStringLiteral("navSplitter")).toByteArray());
    m_detailsHeader = s.value(QStringLiteral("detailsHeader")).toByteArray();
    m_resultsHeader = s.value(QStringLiteral("resultsHeader")).toByteArray();
    m_actShowHidden->setChecked(s.value(QStringLiteral("showHidden"), false).toBool());
    m_actRecursive->setChecked(s.value(QStringLiteral("searchRecursive"), true).toBool());
    m_actCaseSensitive->setChecked(s.value(QStringLiteral("searchCaseSensitive"), false).toBool());
    emit m_actShowHidden->toggled(m_actShowHidden->isChecked());
    m_twoStacked = s.value(QStringLiteral("twoStacked"), false).toBool();

    const int paneCount = qMin(s.beginReadArray(QStringLiteral("panes")), kMaxPanes);
    QList<int> currents;
    for (int i = 0; i < paneCount; ++i) {
        s.setArrayIndex(i);
        const QStringList paths = s.value(QStringLiteral("paths")).toStringList();
        const QVariantList modes = s.value(QStringLiteral("views")).toList();
        if (paths.isEmpty())
            continue;
        Pane *pane = createPane();
        for (int k = 0; k < paths.size(); ++k) {
            QString p = paths[k] == QLatin1String(kThisPcKey) ? QString() : paths[k];
            if (!p.isEmpty() && !QFileInfo(p).isDir())
                p = QDir::homePath();
            pane->addTab(p, true, modes.value(k, 0).toInt());
        }
        currents << s.value(QStringLiteral("current"), 0).toInt();
    }
    s.endArray();

    if (m_panes.isEmpty()) {
        Pane *pane = createPane();
        QString p = startPath;
        if (p.isEmpty() || !QFileInfo(p).isDir())
            p = QDir::homePath();
        pane->addTab(p, true, s.value(QStringLiteral("viewMode"), 0).toInt());
        currents << 0;
    } else if (!startPath.isEmpty() && QFileInfo(startPath).isDir()) {
        currents.clear();
        for (Pane *p : std::as_const(m_panes))
            currents << p->currentIndex();
        const int ai = qBound(0, s.value(QStringLiteral("activePane"), 0).toInt(), m_panes.size() - 1);
        m_panes[ai]->addTab(startPath, true);
        currents[ai] = m_panes[ai]->currentIndex();
    }

    for (int i = 0; i < m_panes.size(); ++i)
        m_panes[i]->setCurrentIndex(qBound(0, currents.value(i), m_panes[i]->count() - 1));
    relayoutPanes();
    const QByteArray rows = s.value(QStringLiteral("rowsSplitter")).toByteArray();
    if (!rows.isEmpty()) {
        m_rows->restoreState(rows);
        m_row[0]->restoreState(s.value(QStringLiteral("row0")).toByteArray());
        m_row[1]->restoreState(s.value(QStringLiteral("row1")).toByteArray());
    }
    const int ai = qBound(0, s.value(QStringLiteral("activePane"), 0).toInt(), m_panes.size() - 1);
    setActive(m_panes[ai]->current());
    QTimer::singleShot(0, this, [this] {
        if (m_active)
            m_active->focusView();
    });
}

void MainWindow::saveSession()
{
    QSettings s;
    s.setValue(QStringLiteral("geometry"), saveGeometry());
    s.setValue(QStringLiteral("navSplitter"), m_mainSplitter->saveState());
    s.setValue(QStringLiteral("rowsSplitter"), m_rows->saveState());
    s.setValue(QStringLiteral("row0"), m_row[0]->saveState());
    s.setValue(QStringLiteral("row1"), m_row[1]->saveState());
    if (m_active) {
        s.setValue(QStringLiteral("detailsHeader"), m_active->saveHeaderState());
        s.setValue(QStringLiteral("resultsHeader"), m_active->resultsHeaderState());
        s.setValue(QStringLiteral("viewMode"), int(m_active->viewMode()));
    }
    s.setValue(QStringLiteral("showHidden"), m_actShowHidden->isChecked());
    s.setValue(QStringLiteral("searchRecursive"), m_actRecursive->isChecked());
    s.setValue(QStringLiteral("searchCaseSensitive"), m_actCaseSensitive->isChecked());
    s.setValue(QStringLiteral("twoStacked"), m_twoStacked);
    s.setValue(QStringLiteral("activePane"), qMax(0, m_panes.indexOf(paneOf(m_active))));

    s.beginWriteArray(QStringLiteral("panes"), m_panes.size());
    for (int i = 0; i < m_panes.size(); ++i) {
        s.setArrayIndex(i);
        QStringList paths;
        QVariantList modes;
        for (FolderView *v : m_panes[i]->views()) {
            paths << (v->currentPath().isEmpty() ? QString::fromLatin1(kThisPcKey) : v->currentPath());
            modes << int(v->viewMode());
        }
        s.setValue(QStringLiteral("paths"), paths);
        s.setValue(QStringLiteral("views"), modes);
        s.setValue(QStringLiteral("current"), m_panes[i]->currentIndex());
    }
    s.endArray();
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    saveSession();
    QMainWindow::closeEvent(e);
}

// ---------------------------------------------------------------- панели

Pane *MainWindow::createPane()
{
    // Без родителя: QSplitter сам добавил бы дочерний виджет как лишнюю секцию.
    auto *pane = new Pane(m_thumbs);
    connect(pane, &Pane::viewCreated, this, &MainWindow::wireView);
    connect(pane, &Pane::currentViewChanged, this, [this](FolderView *v) { setActive(v); });
    connect(pane, &Pane::lastTabCloseRequested, this, [this](Pane *p) {
        if (m_panes.size() > 1)
            removePane(p);
    });
    m_panes << pane;
    return pane;
}

void MainWindow::addPane(const QString &path, bool afterActive)
{
    if (m_panes.size() >= kMaxPanes) {
        statusBar()->showMessage(QStringLiteral("Не больше четырёх панелей"), 3000);
        return;
    }
    const QString p = !path.isNull() ? path : (m_active ? m_active->currentPath() : QDir::homePath());
    const int mode = m_active ? int(m_active->viewMode()) : 0;
    // «Разделить» ставит новую панель сразу после активной, выбор раскладки — в конец
    const int at = afterActive ? m_panes.indexOf(paneOf(m_active)) + 1 : m_panes.size();
    Pane *pane = createPane();
    m_panes.removeLast();
    m_panes.insert(at > 0 ? at : m_panes.size(), pane);
    FolderView *v = pane->addTab(p, true, mode);
    relayoutPanes();
    setActive(v);
    v->focusView();
}

void MainWindow::removePane(Pane *pane)
{
    if (!pane || m_panes.size() <= 1)
        return;
    const int idx = m_panes.indexOf(pane);
    m_panes.removeOne(pane);
    pane->hide();
    pane->setParent(nullptr);
    pane->deleteLater();
    relayoutPanes();
    Pane *next = m_panes.value(qMin(idx, int(m_panes.size()) - 1));
    setActive(next->current());
    next->current()->focusView();
}

void MainWindow::applyLayout(Layout layout)
{
    int want = 1;
    switch (layout) {
    case Layout::One: want = 1; break;
    case Layout::TwoSideBySide: want = 2; m_twoStacked = false; break;
    case Layout::TwoStacked: want = 2; m_twoStacked = true; break;
    case Layout::Three: want = 3; break;
    case Layout::Four: want = 4; break;
    }
    while (m_panes.size() < want)
        addPane(QString(), false);
    while (m_panes.size() > want) {
        // Убираем с конца, но не активную панель
        Pane *victim = m_panes.last() == paneOf(m_active) ? m_panes[m_panes.size() - 2] : m_panes.last();
        removePane(victim);
    }
    relayoutPanes();
}

void MainWindow::relayoutPanes()
{
    const int n = m_panes.size();
    QList<Pane *> top, bottom;
    if (n == 1) {
        top = {m_panes[0]};
    } else if (n == 2) {
        if (m_twoStacked) {
            top = {m_panes[0]};
            bottom = {m_panes[1]};
        } else {
            top = {m_panes[0], m_panes[1]};
        }
    } else {
        top = {m_panes[0], m_panes[1]};
        bottom = m_panes.mid(2);
    }
    for (int i = 0; i < top.size(); ++i)
        m_row[0]->insertWidget(i, top[i]);
    for (int i = 0; i < bottom.size(); ++i)
        m_row[1]->insertWidget(i, bottom[i]);
    for (Pane *p : std::as_const(m_panes))
        p->show();
    m_row[1]->setVisible(!bottom.isEmpty());

    // Поровну
    m_row[0]->setSizes(QList<int>(top.size(), 1000));
    if (!bottom.isEmpty())
        m_row[1]->setSizes(QList<int>(bottom.size(), 1000));
    m_rows->setSizes({1000, bottom.isEmpty() ? 0 : 1000});

    for (Pane *p : std::as_const(m_panes))
        p->setHighlighted(n > 1 && p == paneOf(m_active));
    updateActions();
}

void MainWindow::focusNextPane(int step)
{
    const int n = m_panes.size();
    if (n < 2)
        return;
    const int i = (m_panes.indexOf(paneOf(m_active)) + step + n) % n;
    setActive(m_panes[i]->current());
    m_panes[i]->current()->focusView();
}

Pane *MainWindow::paneOf(FolderView *v) const
{
    if (!v)
        return nullptr;
    for (Pane *p : m_panes) {
        if (p->isAncestorOf(v))
            return p;
    }
    return nullptr;
}

// ---------------------------------------------------------------- вкладки

void MainWindow::wireView(FolderView *v)
{
    v->addFileActions(m_fileActions);
    v->setSearchMenuActions({m_actRecursive, m_actCaseSensitive, m_actShowHidden, m_actHelp});
    v->setShowHidden(m_actShowHidden->isChecked());
    SearchOptions opt;
    opt.recursive = m_actRecursive->isChecked();
    opt.caseSensitive = m_actCaseSensitive->isChecked();
    opt.includeHidden = m_actShowHidden->isChecked();
    v->setSearchOptions(opt);
    v->restoreHeaderState(m_detailsHeader, m_resultsHeader);

    connect(v, &FolderView::pathChanged, this, [this, v] {
        if (v == m_active)
            updateWindow();
    });
    connect(v, &FolderView::statusChanged, this, [this, v] {
        if (v == m_active) {
            updateStatus();
            updateActions();
        }
    });
    connect(v, &FolderView::message, this, [this](const QString &t) { statusBar()->showMessage(t, 4000); });
    connect(v, &FolderView::filesChanged, this, [this](const QStringList &paths) {
        for (Pane *p : std::as_const(m_panes)) {
            for (FolderView *fv : p->views())
                fv->forgetPaths(paths);
        }
    });
}

void MainWindow::setActive(FolderView *v)
{
    if (!v)
        return;
    if (m_active && m_active != v) {
        // Ширины колонок переносим на новые вкладки
        m_detailsHeader = m_active->saveHeaderState();
        m_resultsHeader = m_active->resultsHeaderState();
    }
    m_active = v;
    Pane *ap = paneOf(v);
    for (Pane *p : std::as_const(m_panes))
        p->setHighlighted(m_panes.size() > 1 && p == ap);
    updateWindow();
}

void MainWindow::updateWindow()
{
    if (!m_active)
        return;
    setWindowTitle(m_active->title() + QStringLiteral(" — Проводник"));
    syncTreeTo(m_active->inSearch() ? QString() : m_active->currentPath());
    updateStatus();
    updateActions();
}

void MainWindow::updateActions()
{
    const bool has = m_active;
    const bool folder = has && !m_active->currentPath().isEmpty();
    m_actNewFolder->setEnabled(folder && !m_active->inSearch());
    m_actPaste->setEnabled(folder);
    m_actSplit->setEnabled(m_panes.size() < kMaxPanes);
    m_actClosePane->setEnabled(m_panes.size() > 1);
    if (has) {
        for (QAction *a : std::as_const(m_viewActions))
            a->setChecked(a->data().toInt() == int(m_active->viewMode()));
    }
    Layout cur = Layout::One;
    switch (m_panes.size()) {
    case 2: cur = m_twoStacked ? Layout::TwoStacked : Layout::TwoSideBySide; break;
    case 3: cur = Layout::Three; break;
    case 4: cur = Layout::Four; break;
    default: break;
    }
    for (QAction *a : std::as_const(m_layoutActions))
        a->setChecked(a->data().toInt() == int(cur));
}

void MainWindow::updateStatus()
{
    if (!m_active)
        return;
    m_statusItems->setText(m_active->itemsText());
    const QString sel = m_active->selectionText();
    m_statusSelection->setText(sel.isEmpty() ? QString() : QStringLiteral("   ") + sel);
    m_statusSearch->setText(m_active->searchText());
    const bool running = m_active->isSearchRunning();
    m_searchProgress->setVisible(running);
    m_stopSearchBtn->setVisible(running);
}

void MainWindow::syncTreeTo(const QString &path)
{
    if (path.isEmpty()) {
        m_dirTree->clearSelection();
        return;
    }
    const QModelIndex idx = m_dirModel->index(path);
    if (!idx.isValid())
        return;
    for (QModelIndex p = idx.parent(); p.isValid(); p = p.parent())
        m_dirTree->expand(p);
    m_dirTree->setCurrentIndex(idx);
    m_dirTree->scrollTo(idx);
}

void MainWindow::navigateActive(const QString &path)
{
    if (!m_active)
        return;
    m_active->navigate(path);
    m_active->focusView();
}

void MainWindow::pushSearchOptions()
{
    SearchOptions opt;
    opt.recursive = m_actRecursive->isChecked();
    opt.caseSensitive = m_actCaseSensitive->isChecked();
    opt.includeHidden = m_actShowHidden->isChecked();
    for (Pane *p : std::as_const(m_panes)) {
        for (FolderView *v : p->views())
            v->setSearchOptions(opt);
    }
}

void MainWindow::showSearchHelp()
{
    const QString html = QStringLiteral(
        "<h3>Поиск в текущей папке</h3>"
        "<p>Поиск идёт по именам файлов и папок в открытой папке и во всех вложенных "
        "(отключается в меню ⋯). Условия через пробел объединяются по И.</p>"
        "<table cellspacing='4'>"
        "<tr><td><b>отчёт</b></td><td>имя содержит «отчёт» (регистр не важен)</td></tr>"
        "<tr><td><b>\"мой файл\"</b></td><td>фраза с пробелами</td></tr>"
        "<tr><td><b>*.jpg</b></td><td>маска; <b>?</b> — один любой символ</td></tr>"
        "<tr><td><b>*.jpg *.png</b></td><td>несколько масок — любая из них (ИЛИ)</td></tr>"
        "<tr><td><b>*.jpg;*.png</b></td><td>то же одним словом (также через |)</td></tr>"
        "<tr><td><b>IMG_????.*</b></td><td>маска по всему имени</td></tr>"
        "<tr><td><b>re:^IMG_\\d{4}</b></td><td>регулярное выражение (или <b>/^IMG_\\d{4}/</b>)</td></tr>"
        "<tr><td><b>ext:jpg,png</b></td><td>по расширению</td></tr>"
        "<tr><td><b>type:image</b></td><td>image, video, audio, doc, archive, code, exe, font, folder, file</td></tr>"
        "<tr><td><b>size:&gt;10mb</b></td><td>&lt;, &gt;, &lt;=, &gt;=, диапазон <b>1mb..50mb</b>; "
        "empty, tiny, small, medium, large, huge</td></tr>"
        "<tr><td><b>date:today</b></td><td>yesterday, week, month, year, <b>&gt;2025-01-01</b>, "
        "<b>2024-01-01..2024-06-30</b>, <b>2023</b></td></tr>"
        "<tr><td><b>-tmp</b>, <b>-*.bak</b></td><td>исключить</td></tr>"
        "</table>"
        "<p>Пример: <b>*.jpg *.png size:&gt;2mb date:year -thumb</b></p>"
        "<p>Enter — искать сразу, Esc — закрыть результаты. Ctrl+F, F3 — перейти к поиску.</p>");
    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("Синтаксис поиска"));
    box.setTextFormat(Qt::RichText);
    box.setText(html);
    box.exec();
}
