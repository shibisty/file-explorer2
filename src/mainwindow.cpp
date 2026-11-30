#include "mainwindow.h"

#include "addressbar.h"
#include "browserview.h"
#include "workspacedock.h"
#include "webserver.h"
#include "launcherpage.h"
#include "navtree.h"
#include "history.h"
#include "dirtreemodel.h"
#include "gripsplitter.h"
#include "uiscale.h"
#include "aichatpage.h"
#include "connections.h"
#include "folderview.h"
#include "i18n.h"
#include "iconcache.h"
#include "pane.h"
#include "settingspage.h"
#include "vfsmanager.h"
#include "thumbnails.h"
#include "uiutil.h"

#include <QAction>
#include <QActionGroup>
#include <QColorDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLineEdit>
#include <QPixmap>
#include <QStackedWidget>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QUrl>
#include <QClipboard>
#include <QDesktopServices>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QProgressBar>
#include <QGuiApplication>
#include <QScreen>
#include <QSet>
#include "appsettings.h"
#include <QPointer>
#include <QScrollArea>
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

namespace {
QList<QPointer<MainWindow>> &allWindows()
{
    static QList<QPointer<MainWindow>> list;
    return list;
}
} // namespace

MainWindow::MainWindow(const QString &startPath, QWidget *parent)
    : QMainWindow(parent)
{
    m_primary = true;
    init();
    restoreSession(startPath);
    applyNativeFrame(this);
}

MainWindow::MainWindow(Detached, const QRect &wanted)
    : QMainWindow(nullptr)
{
    setAttribute(Qt::WA_DeleteOnClose);
    init();
    // новое окно целиком на экране, где его бросили
    QRect geometry = wanted;
    QScreen *sc = QGuiApplication::screenAt(wanted.topLeft() + QPoint(120, 20));
    if (!sc)
        sc = QGuiApplication::primaryScreen();
    if (sc) {
        const QRect a = sc->availableGeometry();
        geometry.setSize(geometry.size().boundedTo(a.size()));
        geometry.moveLeft(qBound(a.left(), geometry.left(), a.right() - geometry.width() + 1));
        geometry.moveTop(qBound(a.top(), geometry.top(), a.bottom() - geometry.height() + 1));
    }
    m_mainSplitter->setSizes({240, qMax(400, geometry.width() - 240)});
    setGeometry(geometry);
    setWindowTitle(L("Проводник"));
    applyNativeFrame(this);
}

void MainWindow::init()
{
    allWindows().prepend(this);
    // Дерево папок: ленивое, с кэшем по дате изменения (DirCache)
    m_dirModel = new DirTreeModel(this);
    // Миниатюры общие для всех окон: вкладки переезжают между окнами
    static ThumbnailCache *thumbs = new ThumbnailCache(qApp);
    m_thumbs = thumbs;
    if (!VfsManager::instance()->uiParent())
        VfsManager::instance()->setUiParent(this);
    // Загрузки браузера — в открытую папку активной панели последнего активного окна
    Browser::setDownloadDirProvider([]() -> QString {
        const QList<MainWindow *> wins = MainWindow::windowsByActivation();
        return wins.isEmpty() ? QString() : wins.first()->activeLocalFolder();
    });

    buildActions();
    buildUi();
    // Размеры из «Специальных возможностей» поменялись — плитки областей пересобрать
    connect(UiScale::notifier(), &UiScale::Notifier::changed, this, [this] { rebuildDock(); });
    // История версий файлов: сообщения (ошибки копирования в облако и т. п.) — в строку состояния
    connect(History::instance(), &History::message, this, [this](const QString &t) { statusBar()->showMessage(t, 8000); });

    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *now) {
        for (QWidget *w = now; w; w = w->parentWidget()) {
            if (auto *v = qobject_cast<FolderView *>(w)) {
                if (v != m_active && v->window() == this)
                    setActive(v);
                return;
            }
        }
    });
}

QList<MainWindow *> MainWindow::windowsByActivation()
{
    QList<MainWindow *> out;
    for (const QPointer<MainWindow> &w : std::as_const(allWindows())) {
        if (w)
            out << w.data();
    }
    return out;
}

MainWindow *MainWindow::windowOf(Pane *pane)
{
    return pane ? qobject_cast<MainWindow *>(pane->window()) : nullptr;
}

MainWindow *MainWindow::createDetached(QWidget *tab, const QRect &geometry)
{
    return createDetachedTabs({tab}, tab, geometry);
}

MainWindow *MainWindow::createDetachedTabs(const QList<QWidget *> &tabs, QWidget *current, const QRect &geometry)
{
    auto *w = new MainWindow(Detached{}, geometry);
    Workspace *ws = w->newWorkspace(false);
    Pane *pane = w->createPane();
    w->relayoutPanes();
    for (QWidget *t : tabs)
        pane->insertWidget(t, -1, t == current);
    if (FolderView *v = pane->current())
        w->setActive(v);
    ws->notifyChanged();
    w->show();
    w->raise();
    w->activateWindow();
    QTimer::singleShot(0, w, [w] {
        if (w->m_active)
            w->updateWindow(); // дерево папок слева — к папке вкладки
    });
    return w;
}

MainWindow *MainWindow::createDetachedWorkspace(Workspace *ws, const QRect &geometry)
{
    MainWindow *owner = nullptr;
    if (!findWorkspace(ws->id, &owner))
        return nullptr;
    auto *w = new MainWindow(Detached{}, geometry);
    owner->detachWorkspace(ws);
    w->adoptWorkspace(ws, Workspace::MainZone, 0);
    w->show();
    w->raise();
    w->activateWindow();
    return w;
}

Workspace *MainWindow::findWorkspace(const QString &id, MainWindow **owner)
{
    for (MainWindow *w : windowsByActivation()) {
        for (Workspace *ws : std::as_const(w->m_workspaces)) {
            if (ws->id == id) {
                if (owner)
                    *owner = w;
                return ws;
            }
        }
    }
    return nullptr;
}

int MainWindow::maxPanes() { return kMaxPanes; }

QString MainWindow::activeLocalFolder() const
{
    if (!m_active || parseLocation(m_active->currentPath()).isVirtual())
        return QString();
    return m_active->currentPath();
}

void MainWindow::changeEvent(QEvent *e)
{
    if (e->type() == QEvent::ActivationChange && isActiveWindow()) {
        auto &list = allWindows();
        list.removeAll(QPointer<MainWindow>(this));
        list.prepend(this);
        if (!VfsManager::instance()->uiParent())
            VfsManager::instance()->setUiParent(this);
    }
    QMainWindow::changeEvent(e);
}

MainWindow::~MainWindow()
{
    allWindows().removeAll(QPointer<MainWindow>(this));
    if (VfsManager::instance()->uiParent() == this)
        VfsManager::instance()->setUiParent(nullptr);
}

// ---------------------------------------------------------------- действия

void MainWindow::buildActions()
{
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
    windowActions << make(QIcon(), L("Назад"), QKeySequence(Qt::ALT | Qt::Key_Left), onActive(&FolderView::goBack));
    windowActions.last()->setShortcuts({QKeySequence(Qt::ALT | Qt::Key_Left), QKeySequence::Back});
    windowActions << make(QIcon(), L("Вперёд"), QKeySequence(Qt::ALT | Qt::Key_Right), onActive(&FolderView::goForward));
    windowActions << make(QIcon(), L("Вверх"), QKeySequence(Qt::ALT | Qt::Key_Up), onActive(&FolderView::goUp));
    windowActions << make(QIcon(), L("Обновить"), QKeySequence::Refresh, onActive(&FolderView::refresh));
    windowActions << make(QIcon(), L("Поиск"), QKeySequence::Find, onActive(&FolderView::focusSearch));
    windowActions.last()->setShortcuts({QKeySequence::Find, QKeySequence(Qt::Key_F3), QKeySequence(Qt::CTRL | Qt::Key_E)});
    windowActions << make(QIcon(), L("Адрес"), QKeySequence(Qt::CTRL | Qt::Key_L), onActive(&FolderView::editAddress));
    windowActions.last()->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_L), QKeySequence(Qt::ALT | Qt::Key_D), QKeySequence(Qt::Key_F4)});
    windowActions << make(QIcon(), L("Копировать путь"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C),
                          onActive(&FolderView::copyPathToClipboard));

    // Вкладки
    windowActions << make(QIcon(), L("Новая вкладка"), QKeySequence(Qt::CTRL | Qt::Key_T), [this] {
        if (Pane *p = paneOf(m_active))
            p->addTab(m_active->currentPath(), true, int(m_active->viewMode()));
    });
    windowActions << make(QIcon(), L("Закрыть вкладку"), QKeySequence(Qt::CTRL | Qt::Key_W), [this] {
        if (Pane *p = paneOf(m_active))
            p->closeCurrentTab();
    });
    windowActions << make(QIcon(), L("Следующая вкладка"), QKeySequence(Qt::CTRL | Qt::Key_Tab), [this] {
        if (Pane *p = paneOf(m_active))
            p->nextTab(1);
    });
    windowActions << make(QIcon(), L("Предыдущая вкладка"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), [this] {
        if (Pane *p = paneOf(m_active))
            p->nextTab(-1);
    });
    windowActions << make(QIcon(), L("Следующая панель"), QKeySequence(Qt::Key_F6), [this] { focusNextPane(1); });
    windowActions << make(QIcon(), L("Предыдущая панель"), QKeySequence(Qt::SHIFT | Qt::Key_F6), [this] { focusNextPane(-1); });
    addActions(windowActions);

    // Команды над файлами: работают, только когда фокус в списке файлов
    m_actNewFolder = make(glyphIcon(0xE8F4, QStyle::SP_FileDialogNewFolder, folderColor), L("Создать папку"),
                          QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N), onActive(&FolderView::newFolder));
    addAction(m_actNewFolder);
    m_actCut = make(glyphIcon(0xE8C6, QStyle::SP_DialogDiscardButton), L("Вырезать"), QKeySequence::Cut,
                    [this] { if (m_active) m_active->copySelected(true); });
    m_actCopy = make(glyphIcon(0xE8C8, QStyle::SP_FileIcon), L("Копировать"), QKeySequence::Copy,
                     [this] { if (m_active) m_active->copySelected(false); });
    m_actPaste = make(glyphIcon(0xE77F, QStyle::SP_DialogSaveButton), L("Вставить"), QKeySequence::Paste,
                      onActive(&FolderView::paste));
    m_actRename = make(glyphIcon(0xE8AC, QStyle::SP_FileDialogContentsView), L("Переименовать"),
                       QKeySequence(Qt::Key_F2), onActive(&FolderView::renameSelected));
    m_actDelete = make(glyphIcon(0xE74D, QStyle::SP_TrashIcon), L("Удалить"), QKeySequence::Delete,
                       [this] { if (m_active) m_active->deleteSelected(false); });
    m_actDeletePermanent = make(QIcon(), L("Удалить без корзины"), QKeySequence(Qt::SHIFT | Qt::Key_Delete),
                                [this] { if (m_active) m_active->deleteSelected(true); });
    m_actProperties = make(glyphIcon(0xE946, QStyle::SP_MessageBoxInformation), L("Свойства"),
                           QKeySequence(Qt::ALT | Qt::Key_Return), onActive(&FolderView::showProperties));
    m_fileActions = {m_actCut, m_actCopy, m_actPaste, m_actRename, m_actDelete, m_actDeletePermanent, m_actProperties};
    for (QAction *a : std::as_const(m_fileActions))
        a->setShortcutContext(Qt::WidgetWithChildrenShortcut);

    // Общие настройки
    m_actSearchArchives = new QAction(L("Искать внутри архивов"), this);
    m_actSearchArchives->setCheckable(true);
    m_actSearchArchives->setChecked(true);
    connect(m_actSearchArchives, &QAction::toggled, this, &MainWindow::pushSearchOptions);

    m_actRecursive = new QAction(L("Искать во вложенных папках"), this);
    m_actRecursive->setCheckable(true);
    m_actRecursive->setChecked(true);
    connect(m_actRecursive, &QAction::toggled, this, &MainWindow::pushSearchOptions);

    m_actCaseSensitive = new QAction(L("Учитывать регистр"), this);
    m_actCaseSensitive->setCheckable(true);
    connect(m_actCaseSensitive, &QAction::toggled, this, &MainWindow::pushSearchOptions);

    m_actHelp = new QAction(L("Синтаксис поиска…"), this);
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
        auto *a = new QAction(glyphIcon(v.glyph, v.fb), L(v.text), this);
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
    m_actSplit = make(glyphIcon(0xE8A9, QStyle::SP_TitleBarNormalButton), L("Разделить"),
                      QKeySequence(Qt::CTRL | Qt::Key_Backslash), [this] { addPane(); });
    m_actSplit->setToolTip(L("Добавить панель (до 4), Ctrl+\\"));
    m_actClosePane = make(QIcon(), L("Закрыть панель"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_W),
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
        auto *a = new QAction(L(l.text), this);
        a->setCheckable(true);
        a->setData(int(l.layout));
        a->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key(Qt::Key_0 + n++)));
        m_layoutGroup->addAction(a);
        m_layoutActions << a;
        const Layout layout = l.layout;
        connect(a, &QAction::triggered, this, [this, layout] { applyLayout(layout); });
    }
    addActions(m_layoutActions);

    // Подключения, терминал, настройки
    m_actConnect = make(glyphIcon(0xE836, QStyle::SP_DriveNetIcon), L("Подключение"), QKeySequence(), [this] { addConnection(); });
    m_actConnect->setToolTip(L("Добавить подключение: FTP, SFTP/SSH, облака, GitHub/GitLab/Bitbucket"));
    m_actTerminal = make(glyphIcon(0xE756, QStyle::SP_ComputerIcon), L("Терминал"), QKeySequence(Qt::CTRL | Qt::Key_QuoteLeft), [this] {
        if (m_active)
            m_active->toggleTerminal();
    });
    m_actSettings = make(glyphIcon(0xE713, QStyle::SP_FileDialogDetailedView), L("Настройки"), QKeySequence(Qt::CTRL | Qt::Key_Comma),
                         [this] { openSettings(); });
    m_actBrowser = make(glyphIcon(0xE774, QStyle::SP_DriveNetIcon), L("Браузер"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_B),
                        [this] { openBrowser(); });
    m_actBrowser->setToolTip(L("Вкладка встроенного браузера (Ctrl+Shift+B)"));
    m_actApps = make(glyphIcon(0xE71D, QStyle::SP_DesktopIcon), L("Программы"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P),
                     [this] { openApps(); });
    m_actApps->setToolTip(L("Установленные программы по группам (Ctrl+Shift+P)"));
    m_actGames = make(glyphIcon(0xE7FC, QStyle::SP_MediaPlay), L("Игры"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G),
                      [this] { openGames(); });
    m_actGames->setToolTip(L("Игры из Steam, GOG, Epic Games, Ubisoft Connect и EA app (Ctrl+Shift+G)"));
    m_actAi = make(glyphIcon(0xE99A, QStyle::SP_MessageBoxQuestion), L("ИИ"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_A),
                   [this] { openAiChat(); });
    m_actAi->setToolTip(L("Чат с ИИ о файлах в открытой папке (Ctrl+Shift+A)"));
    addActions({m_actTerminal, m_actSettings, m_actBrowser, m_actApps, m_actGames, m_actAi});
}

void MainWindow::buildUi()
{
    setWindowTitle(L("Проводник"));
    resize(1280, 800);

    // Командная панель, как в Windows 11
    auto *cmd = new QToolBar(L("Команды"), this);
    cmd->setObjectName(QStringLiteral("commandBar"));
    cmd->setMovable(false);
    cmd->setFloatable(false);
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
    viewBtn->setText(L("Вид"));
    viewBtn->setIcon(m_viewActions.first()->icon());
    viewBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    viewBtn->setPopupMode(QToolButton::InstantPopup);
    viewBtn->setAutoRaise(true);
    auto *viewMenu = new QMenu(viewBtn);
    viewMenu->addActions(m_viewActions);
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

    m_terminalBtn = new QToolButton(cmd);
    m_terminalBtn->setDefaultAction(m_actTerminal);
    m_terminalBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_terminalBtn->setPopupMode(QToolButton::MenuButtonPopup);
    m_terminalBtn->setAutoRaise(true);
    auto *termMenu = new QMenu(m_terminalBtn);
#ifdef Q_OS_WIN
    const struct { TerminalPanel::Shell s; bool admin; } shells[] = {
        {TerminalPanel::Cmd, false}, {TerminalPanel::PowerShell, false}, {TerminalPanel::Cmd, true}, {TerminalPanel::PowerShell, true}};
#else
    const struct { TerminalPanel::Shell s; bool admin; } shells[] = {{TerminalPanel::Bash, false}};
#endif
    for (const auto &sh : shells) {
        QAction *a = termMenu->addAction(TerminalPanel::shellName(sh.s, sh.admin), this, [this, sh] {
            if (m_active)
                m_active->openTerminal(sh.s, sh.admin);
        });
        if (sh.admin)
            a->setIcon(style()->standardIcon(QStyle::SP_VistaShield));
    }
    m_sshAction = termMenu->addAction(L("SSH-терминал этого подключения"), this, [this] {
        if (m_active)
            m_active->openSshTerminal();
    });
    m_terminalBtn->setMenu(termMenu);
    connect(termMenu, &QMenu::aboutToShow, this, [this] { m_sshAction->setVisible(m_active && m_active->canOpenSsh()); });
    cmd->addWidget(m_terminalBtn);
    cmd->addAction(m_actBrowser);
    withText(m_actBrowser);
    cmd->addAction(m_actApps);
    withText(m_actApps);
    cmd->addAction(m_actGames);
    withText(m_actGames);
    cmd->addAction(m_actAi);
    withText(m_actAi);
    cmd->addAction(m_actConnect);
    withText(m_actConnect);
    auto *spacer = new QWidget(cmd);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    cmd->addWidget(spacer);
    cmd->addAction(m_actProperties);
    cmd->addAction(m_actSettings);
    withText(m_actSettings);
    addToolBar(Qt::TopToolBarArea, cmd);

    // Левая панель навигации: быстрый доступ и дерево (высоты — ручкой между ними);
    // кнопкой со стрелкой сворачивается в полоску значков, но не исчезает совсем
    m_mainSplitter = new QSplitter(Qt::Horizontal, this);
    m_navPanel = new QWidget(m_mainSplitter);
    auto *navLay = new QHBoxLayout(m_navPanel);
    navLay->setContentsMargins(0, 0, 0, 0);
    navLay->setSpacing(0);
    m_navFull = new QWidget(m_navPanel);
    auto *fullLay = new QVBoxLayout(m_navFull);
    fullLay->setContentsMargins(0, 0, 0, 0);
    fullLay->setSpacing(0);
    auto *navHead = new QHBoxLayout;
    navHead->setContentsMargins(4, 2, 2, 0);
    navHead->addStretch(1);
    auto *collapseBtn = new QToolButton(m_navFull);
    collapseBtn->setIcon(glyphIcon(0xE76B, QStyle::SP_ArrowLeft)); // ‹
    collapseBtn->setToolTip(L("Свернуть панель до значков"));
    collapseBtn->setAutoRaise(true);
    collapseBtn->setFocusPolicy(Qt::NoFocus);
    connect(collapseBtn, &QToolButton::clicked, this, [this] { setNavCollapsed(true); });
    navHead->addWidget(collapseBtn);
    fullLay->addLayout(navHead);
    auto *left = new GripSplitter(Qt::Vertical, m_navFull);
    left->setChildrenCollapsible(false);
    left->setHandleWidth(7);
    m_navSplit = left;
    fullLay->addWidget(left, 1);
    navLay->addWidget(m_navFull, 1);

    m_navRail = new QWidget(m_navPanel);
    auto *railLay = new QVBoxLayout(m_navRail);
    railLay->setContentsMargins(2, 2, 2, 2);
    railLay->setSpacing(2);
    auto *expandBtn = new QToolButton(m_navRail);
    expandBtn->setIcon(glyphIcon(0xE76C, QStyle::SP_ArrowRight)); // ›
    expandBtn->setToolTip(L("Развернуть панель"));
    expandBtn->setAutoRaise(true);
    expandBtn->setFocusPolicy(Qt::NoFocus);
    connect(expandBtn, &QToolButton::clicked, this, [this] { setNavCollapsed(false); });
    railLay->addWidget(expandBtn, 0, Qt::AlignHCenter);
    auto *railScroll = new QScrollArea(m_navRail);
    railScroll->setFrameShape(QFrame::NoFrame);
    railScroll->setWidgetResizable(true);
    railScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    railScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_navRailItems = new QWidget(railScroll);
    auto *itemsLay = new QVBoxLayout(m_navRailItems);
    itemsLay->setContentsMargins(0, 0, 0, 0);
    itemsLay->setSpacing(2);
    railScroll->setWidget(m_navRailItems);
    railLay->addWidget(railScroll, 1);
    navLay->addWidget(m_navRail);
    m_navRail->hide();

    m_quickAccess = new QTreeWidget(left);
    m_quickAccess->setHeaderHidden(true);
    m_quickAccess->setRootIsDecorated(false);
    m_quickAccess->setFrameShape(QFrame::NoFrame);
    m_quickAccess->setIndentation(8);
    m_quickAccess->setFocusPolicy(Qt::NoFocus);
    m_quickAccess->setContextMenuPolicy(Qt::CustomContextMenu);
    populateQuickAccess();
    connect(ConnectionStore::instance(), &ConnectionStore::changed, this, &MainWindow::populateQuickAccess);
    connect(m_quickAccess, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *it) {
        openSidebarTarget(it->data(0, Qt::UserRole + 1).toString(), it->data(0, Qt::UserRole));
    });
    connect(m_quickAccess, &QWidget::customContextMenuRequested, this, &MainWindow::showSidebarMenu);

    m_dirTree = new NavTree(left);
    m_dirTree->setModel(m_dirModel);
    m_dirTree->setHeaderHidden(true);
    m_dirTree->setFrameShape(QFrame::NoFrame);
    m_dirTree->setUniformRowHeights(true);
    m_dirTree->setAnimated(false);
    m_dirTree->setSortingEnabled(true);
    m_dirTree->sortByColumn(0, Qt::AscendingOrder);
    m_dirTree->setFocusPolicy(Qt::NoFocus); // фокус остаётся в активной вкладке
    // Раскрытые папки — под наблюдением, свёрнутые сверятся по дате при раскрытии
    connect(m_dirTree, &QTreeView::expanded, m_dirModel, [this](const QModelIndex &i) { m_dirModel->setWatched(i, true); });
    connect(m_dirTree, &QTreeView::collapsed, m_dirModel, [this](const QModelIndex &i) { m_dirModel->setWatched(i, false); });
    connect(m_dirTree, &QTreeView::clicked, this, [this](const QModelIndex &i) { navigateActive(m_dirModel->filePath(i)); });
    left->setStretchFactor(1, 1);
    left->setSizes({230, 500});

    // Рабочие области: у каждой свои панели и вкладки, на экране — одна
    m_stack = new QStackedWidget(m_mainSplitter);
    m_mainSplitter->addWidget(m_navPanel);
    m_mainSplitter->addWidget(m_stack);
    m_mainSplitter->setStretchFactor(0, 0);
    m_mainSplitter->setStretchFactor(1, 1);
    m_mainSplitter->setSizes({240, 1040});
    m_mainSplitter->setCollapsible(0, false); // панель не пропадает: в крайнем случае — полоска значков
    m_navPanel->setMinimumWidth(48);
    // Сузили панель мышью почти до нуля — сворачиваем в значки
    connect(m_mainSplitter, &QSplitter::splitterMoved, this, [this] {
        if (!m_navCollapsed && m_mainSplitter->sizes().value(0) < 110) {
            m_navWidth = 240;
            setNavCollapsed(true);
        }
    });
    connect(UiScale::notifier(), &UiScale::Notifier::changed, this, [this] {
        rebuildNavRail();
        if (m_navCollapsed)
            setNavCollapsed(true);
    });

    // Приборная панель: внизу слева (основная), внизу справа и справа сбоку —
    // туда пользователь сам раскладывает плитки областей
    m_dockMain = new DockZone(Workspace::MainZone, Qt::Horizontal, true, this);
    m_dockCorner = new DockZone(Workspace::CornerZone, Qt::Horizontal, false, this);
    m_dockSide = new DockZone(Workspace::SideZone, Qt::Vertical, false, this);
    m_dockSideBottom = new DockZone(Workspace::SideBottomZone, Qt::Vertical, false, this, true);
    for (DockZone *z : {m_dockMain, m_dockCorner, m_dockSide, m_dockSideBottom}) {
        connect(z, &DockZone::activated, this, &MainWindow::switchToWorkspace);
        connect(z, &DockZone::addRequested, this, [this] { newWorkspace(true); });
        connect(z, &DockZone::menuRequested, this, &MainWindow::showWorkspaceMenu);
        connect(z, &DockZone::renameRequested, this, &MainWindow::renameWorkspace);
        connect(z, &DockZone::dropped, this, &MainWindow::moveWorkspace);
        connect(z, &DockZone::detachRequested, this, [this](Workspace *ws, const QPoint &pos) {
            MainWindow *owner = nullptr;
            if (!findWorkspace(ws->id, &owner) || owner != this)
                return;
            if (m_workspaces.size() == 1 && windowsByActivation().size() == 1) {
                move(pos - QPoint(width() / 2, height() - 30)); // единственная область — просто двигаем окно
                return;
            }
            createDetachedWorkspace(ws, QRect(pos - QPoint(200, 30), size() * 0.8));
        });
    }
    auto *bottom = new QWidget(this);
    bottom->setObjectName(QStringLiteral("workspaceDock"));
    auto *bl = new QHBoxLayout(bottom);
    bl->setContentsMargins(4, 0, 4, 0);
    bl->setSpacing(8);
    bl->addWidget(m_dockMain, 1);
    bl->addWidget(m_dockCorner, 0);

    auto *central = new QWidget(this);
    auto *grid = new QGridLayout(central);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(0);
    grid->addWidget(m_mainSplitter, 0, 0);
    // справа: две зоны — сверху и снизу
    auto *side = new QWidget(this);
    auto *sl = new QVBoxLayout(side);
    sl->setContentsMargins(0, 0, 0, 0);
    sl->setSpacing(0);
    sl->addWidget(m_dockSide, 0, Qt::AlignTop);
    sl->addStretch(1);
    sl->addWidget(m_dockSideBottom, 0, Qt::AlignBottom);
    grid->addWidget(side, 0, 1);
    grid->addWidget(bottom, 1, 0, 1, 2);
    grid->setColumnStretch(0, 1);
    grid->setRowStretch(0, 1);
    setCentralWidget(central);

    auto *nextWs = new QAction(this);
    nextWs->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_PageDown));
    connect(nextWs, &QAction::triggered, this, [this] { switchWorkspaceBy(1); });
    auto *prevWs = new QAction(this);
    prevWs->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_PageUp));
    connect(prevWs, &QAction::triggered, this, [this] { switchWorkspaceBy(-1); });
    auto *newWs = new QAction(this);
    newWs->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_N));
    connect(newWs, &QAction::triggered, this, [this] { newWorkspace(true); });
    addActions({nextWs, prevWs, newWs});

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
    m_stopSearchBtn->setText(L("Стоп"));
    m_stopSearchBtn->setAutoRaise(true);
    m_stopSearchBtn->hide();
    connect(m_stopSearchBtn, &QToolButton::clicked, this, [this] {
        if (m_active)
            m_active->stopSearch();
    });
    // Запущенные веб-серверы: адреса, открыть, остановить
    m_serversBtn = new QToolButton(this);
    m_serversBtn->setAutoRaise(true);
    m_serversBtn->setIcon(glyphIcon(0xE774, QStyle::SP_DriveNetIcon));
    m_serversBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_serversBtn->setPopupMode(QToolButton::InstantPopup);
    m_serversBtn->setMenu(new QMenu(m_serversBtn));
    connect(m_serversBtn->menu(), &QMenu::aboutToShow, this, [this] {
        QMenu *menu = m_serversBtn->menu();
        menu->clear();
        for (LocalWebServer *srv : WebServers::instance()->servers()) {
            QMenu *sub = menu->addMenu(glyphIcon(0xE774, QStyle::SP_DriveNetIcon),
                                       srv->url() + QStringLiteral("  —  ") + QDir::toNativeSeparators(srv->root()));
            const QString url = srv->url(), root = srv->root();
            sub->addAction(L("Открыть во встроенном браузере"), this, [this, url] { openBrowser(url); });
            sub->addAction(L("Открыть в системном браузере"), this, [url] { QDesktopServices::openUrl(QUrl(url)); });
            sub->addAction(L("Копировать адрес"), this, [url] { QApplication::clipboard()->setText(url); });
            sub->addAction(L("Открыть папку"), this, [this, root] { navigateActive(root); });
            sub->addSeparator();
            sub->addAction(L("Остановить веб-сервер"), this, [srv] { WebServers::instance()->stop(srv); });
        }
        menu->addSeparator();
        menu->addAction(L("Остановить все"), this, [] { WebServers::instance()->stopAll(); });
    });
    connect(WebServers::instance(), &WebServers::changed, this, &MainWindow::updateServersButton);
    statusBar()->addPermanentWidget(m_serversBtn);
    updateServersButton();
    statusBar()->addWidget(m_statusItems);
    statusBar()->addWidget(m_statusSelection);
    statusBar()->addPermanentWidget(m_statusSearch);
    statusBar()->addPermanentWidget(m_searchProgress);
    statusBar()->addPermanentWidget(m_stopSearchBtn);
}

void MainWindow::populateQuickAccess()
{
    m_quickAccess->clear();
    QFileIconProvider icons;
    auto *quick = new QTreeWidgetItem(m_quickAccess, {L("Быстрый доступ")});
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
        auto *it = new QTreeWidgetItem(quick, {L(p.name)});
        it->setIcon(0, icons.icon(QFileInfo(path)));
        it->setData(0, Qt::UserRole, path);
        it->setToolTip(0, QDir::toNativeSeparators(path));
    }

#ifdef Q_OS_WIN
    auto *pc = new QTreeWidgetItem(m_quickAccess, {L("Этот компьютер")});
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

    // Подключения: FTP, SFTP/SSH, облака, git-хостинги
    auto *conns = new QTreeWidgetItem(m_quickAccess, {L("Подключения")});
    conns->setFlags(Qt::ItemIsEnabled);
    conns->setFont(0, bold);
    for (const ConnectionProfile &p : ConnectionStore::instance()->all()) {
        auto *it = new QTreeWidgetItem(conns, {p.displayName()});
        it->setIcon(0, IconCache::iconForScheme(p.type));
        it->setData(0, Qt::UserRole + 1, p.id);
        QString typeName = p.type;
        for (const ConnectionType &t : connectionTypes()) {
            if (t.id == p.type)
                typeName = t.name;
        }
        it->setToolTip(0, typeName + (p.host.isEmpty() ? QString() : QStringLiteral(" · ") + p.host));
    }
    auto *add = new QTreeWidgetItem(conns, {L("Добавить подключение…")});
    add->setIcon(0, glyphIcon(0xE710, QStyle::SP_FileDialogNewFolder));
    add->setData(0, Qt::UserRole + 1, QStringLiteral("+"));
    m_quickAccess->expandAll();
    rebuildNavRail();
}

void MainWindow::openSidebarTarget(const QString &conn, const QVariant &path)
{
    if (conn == u"+") {
        addConnection();
        return;
    }
    if (!conn.isEmpty()) {
        if (m_active) {
            m_active->openConnection(conn);
            m_active->focusView();
        }
        return;
    }
    if (path.isValid())
        navigateActive(path.toString());
}

// Свёрнутая панель: те же места, что в быстром доступе, — крупными значками
void MainWindow::rebuildNavRail()
{
    if (!m_navRailItems)
        return;
    auto *lay = static_cast<QVBoxLayout *>(m_navRailItems->layout());
    while (QLayoutItem *li = lay->takeAt(0)) {
        delete li->widget();
        delete li;
    }
    const int side = UiScale::current().tileSize;
    const int icon = qMax(20, side * 3 / 5);
    for (int g = 0; g < m_quickAccess->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_quickAccess->topLevelItem(g);
        if (g > 0) {
            auto *sep = new QFrame(m_navRailItems);
            sep->setFrameShape(QFrame::HLine);
            sep->setFrameShadow(QFrame::Plain);
            sep->setEnabled(false);
            lay->addWidget(sep);
        }
        QList<QTreeWidgetItem *> items;
        if (group->data(0, Qt::UserRole).isValid())
            items << group; // «Этот компьютер» — тоже место
        for (int i = 0; i < group->childCount(); ++i)
            items << group->child(i);
        for (QTreeWidgetItem *it : std::as_const(items)) {
            auto *b = new QToolButton(m_navRailItems);
            b->setIcon(it->icon(0));
            b->setIconSize(QSize(icon, icon));
            b->setFixedSize(side, side);
            b->setAutoRaise(true);
            b->setFocusPolicy(Qt::NoFocus);
            const QString tip = it->toolTip(0);
            b->setToolTip(tip.isEmpty() || tip == it->text(0) ? it->text(0) : it->text(0) + u'\n' + tip);
            const QString conn = it->data(0, Qt::UserRole + 1).toString();
            const QVariant path = it->data(0, Qt::UserRole);
            connect(b, &QToolButton::clicked, this, [this, conn, path] { openSidebarTarget(conn, path); });
            lay->addWidget(b, 0, Qt::AlignHCenter);
        }
    }
    lay->addStretch(1);
}

void MainWindow::setNavCollapsed(bool collapsed)
{
    const int railW = UiScale::current().tileSize + 12;
    QList<int> sizes = m_mainSplitter->sizes();
    const int total = sizes.value(0) + sizes.value(1);
    if (collapsed) {
        if (!m_navCollapsed && sizes.value(0) >= 110)
            m_navWidth = sizes.value(0);
        m_navFull->hide();
        m_navRail->show();
        m_navPanel->setMinimumWidth(railW);
        m_navPanel->setMaximumWidth(railW);
        m_mainSplitter->setSizes({railW, qMax(100, total - railW)});
    } else {
        m_navRail->hide();
        m_navFull->show();
        m_navPanel->setMinimumWidth(48);
        m_navPanel->setMaximumWidth(QWIDGETSIZE_MAX);
        const int w = qMax(160, m_navWidth);
        m_mainSplitter->setSizes({w, qMax(100, total - w)});
    }
    m_navCollapsed = collapsed;
}

void MainWindow::addConnection()
{
    ConnectionDialog dlg(ConnectionProfile(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const ConnectionProfile p = dlg.profile();
    ConnectionStore::instance()->put(p);
    if (m_active) {
        m_active->openConnection(p.id);
        m_active->focusView();
    }
}

void MainWindow::showSidebarMenu(const QPoint &pos)
{
    QTreeWidgetItem *it = m_quickAccess->itemAt(pos);
    if (!it)
        return;
    const QString conn = it->data(0, Qt::UserRole + 1).toString();
    QMenu menu(this);
    if (!conn.isEmpty() && conn != u"+") {
        const ConnectionProfile p = ConnectionStore::instance()->get(conn);
        menu.addAction(L("Открыть"), this, [this, conn] {
            if (m_active)
                m_active->openConnection(conn);
        });
        menu.addAction(L("Открыть в новой вкладке"), this, [this, conn] {
            if (Pane *pane = paneOf(m_active)) {
                FolderView *v = pane->addTab(m_active->currentPath(), true, int(m_active->viewMode()));
                v->openConnection(conn);
            }
        });
        if (p.type == u"sftp") {
            menu.addAction(L("SSH-терминал"), this, [this, conn] {
                if (!m_active)
                    return;
                m_active->openConnection(conn);
                QTimer::singleShot(1500, this, [this] {
                    if (m_active && m_active->canOpenSsh())
                        m_active->openSshTerminal();
                });
            });
        }
        menu.addSeparator();
        menu.addAction(L("Изменить…"), this, [this, conn] {
            ConnectionDialog dlg(ConnectionStore::instance()->get(conn), this);
            if (dlg.exec() == QDialog::Accepted) {
                VfsManager::instance()->close(dlg.profile().type + QStringLiteral("://") + conn);
                ConnectionStore::instance()->put(dlg.profile());
            }
        });
        menu.addAction(L("Отключиться"), this, [conn, p] {
            VfsManager::instance()->close(p.type + QStringLiteral("://") + conn);
        });
        menu.addAction(L("Удалить подключение"), this, [this, conn, p] {
            if (QMessageBox::question(this, L("Подключения"), L("Удалить подключение «%1»?").arg(p.displayName())) == QMessageBox::Yes) {
                VfsManager::instance()->close(p.type + QStringLiteral("://") + conn);
                ConnectionStore::instance()->remove(conn);
            }
        });
    } else if (conn == u"+" || it->text(0) == L("Подключения")) {
        menu.addAction(L("Добавить подключение…"), this, [this] { addConnection(); });
    } else {
        const QString path = it->data(0, Qt::UserRole).toString();
        if (path.isNull())
            return;
        menu.addAction(L("Открыть"), this, [this, path] { navigateActive(path); });
        menu.addAction(L("Открыть в новой вкладке"), this, [this, path] {
            if (Pane *pane = paneOf(m_active))
                pane->addTab(path, true, int(m_active->viewMode()));
        });
    }
    menu.exec(m_quickAccess->viewport()->mapToGlobal(pos));
}

void MainWindow::openSettings()
{
    Pane *pane = paneOf(m_active);
    if (!pane && !m_ws->panes.isEmpty())
        pane = m_ws->panes.first();
    if (!pane)
        return;
    auto *page = new SettingsPage;
    connect(page, &SettingsPage::restartRequested, this, &MainWindow::restartApp);
    pane->addWidgetTab(page, L("Настройки"), glyphIcon(0xE713, QStyle::SP_FileDialogDetailedView));
}

void MainWindow::openBrowser(const QString &url)
{
    Pane *pane = paneOf(m_active);
    if (!pane && !m_ws->panes.isEmpty())
        pane = m_ws->panes.first();
    if (pane)
        pane->addBrowserTab(url);
}

void MainWindow::openApps()
{
    Pane *pane = paneOf(m_active);
    if (!pane && m_ws && !m_ws->panes.isEmpty())
        pane = m_ws->panes.first();
    if (!pane)
        return;
    auto *page = new AppsPage;
    wireLauncherPage(page);
    pane->addWidgetTab(page, L("Программы"), glyphIcon(0xE71D, QStyle::SP_DesktopIcon));
}

void MainWindow::openGames()
{
    Pane *pane = paneOf(m_active);
    if (!pane && m_ws && !m_ws->panes.isEmpty())
        pane = m_ws->panes.first();
    if (!pane)
        return;
    auto *page = new GamesPage;
    wireLauncherPage(page);
    pane->addWidgetTab(page, L("Игры"), glyphIcon(0xE7FC, QStyle::SP_MediaPlay));
}

// Вкладка «ИИ»: в рабочей области уже есть чат — добавляем вложения в него,
// иначе новый чат во второй панели (если она есть), чтобы папка оставалась на виду
void MainWindow::openAiChat(const QStringList &attach)
{
    if (!m_ws)
        return;
    for (Pane *p : std::as_const(m_ws->panes)) {
        for (int i = 0; i < p->count(); ++i) {
            if (auto *chat = qobject_cast<AiChatPage *>(p->widgetAt(i))) {
                p->setCurrentIndex(i);
                chat->attach(attach);
                chat->focusInput();
                return;
            }
        }
    }
    Pane *active = paneOf(m_active);
    Pane *pane = active;
    for (Pane *p : std::as_const(m_ws->panes)) {
        if (p != active) {
            pane = p;
            break;
        }
    }
    if (!pane && !m_ws->panes.isEmpty())
        pane = m_ws->panes.first();
    if (!pane)
        return;
    auto *page = new AiChatPage;
    wireLauncherPage(page);
    pane->addWidgetTab(page, page->title(), glyphIcon(0xE99A, QStyle::SP_MessageBoxQuestion));
    page->attach(attach);
    page->focusInput();
}

// Страницы программ, игр и чата ИИ: «открыть папку» — вкладкой рядом, сообщения — в строку состояния
void MainWindow::wireLauncherPage(QWidget *page)
{
    const auto openFolder = [this, page](const QString &path) {
        Workspace *ws = workspaceOf(page);
        Pane *pane = nullptr;
        if (ws) {
            for (Pane *p : std::as_const(ws->panes)) {
                if (p->isAncestorOf(page))
                    pane = p;
            }
        }
        if (!pane)
            pane = paneOf(m_active);
        if (pane)
            setActive(pane->addTab(path, true));
    };
    const auto msg = [this](const QString &t) { statusBar()->showMessage(t, 5000); };
    if (auto *a = qobject_cast<AppsPage *>(page)) {
        connect(a, &AppsPage::openFolderRequested, this, openFolder);
        connect(a, &AppsPage::message, this, msg);
    } else if (auto *g = qobject_cast<GamesPage *>(page)) {
        connect(g, &GamesPage::openFolderRequested, this, openFolder);
        connect(g, &GamesPage::message, this, msg);
    } else if (auto *chat = qobject_cast<AiChatPage *>(page)) {
        connect(chat, &AiChatPage::openSettingsRequested, this, &MainWindow::openSettings);
        connect(chat, &AiChatPage::openPathRequested, this, [this, openFolder](const QString &path) {
            if (QFileInfo(path).isDir())
                openFolder(path);
            else if (m_active)
                m_active->openItem(path);
        });
        connect(chat, &AiChatPage::titleChanged, this, [chat](const QString &title) {
            for (QWidget *w = chat->parentWidget(); w; w = w->parentWidget()) {
                if (auto *p = qobject_cast<Pane *>(w)) {
                    p->setTabTitle(chat, title);
                    break;
                }
            }
        });
    }
}

void MainWindow::updateServersButton()
{
    const int n = int(WebServers::instance()->servers().size());
    m_serversBtn->setVisible(n > 0);
    m_serversBtn->setText(n == 1 ? WebServers::instance()->servers().first()->url() : L("Веб-серверы: %1").arg(n));
    m_serversBtn->setToolTip(L("Запущенные локальные веб-серверы"));
}

void MainWindow::restartApp()
{
    saveSession();
    m_restarting = true;
    for (MainWindow *w : windowsByActivation()) {
        if (w != this) {
            w->m_primary = false;
            w->m_restarting = true;
            w->close();
        }
    }
    m_primary = true;
    QProcess::startDetached(QCoreApplication::applicationFilePath(), {});
    close();
}

// ---------------------------------------------------------------- сессия

void MainWindow::restoreSession(const QString &startPath)
{
    AppSettings s;
    restoreGeometry(s.value(QStringLiteral("geometry")).toByteArray());
    m_mainSplitter->restoreState(s.value(QStringLiteral("navSplitter")).toByteArray());
    m_navSplit->restoreState(s.value(QStringLiteral("nav/split")).toByteArray());
    m_navWidth = s.value(QStringLiteral("nav/width"), 260).toInt();
    if (s.value(QStringLiteral("nav/collapsed"), false).toBool())
        setNavCollapsed(true);
    else if (m_mainSplitter->sizes().value(0) < 110)
        setNavCollapsed(false); // сохранённая ширина от свёрнутой панели — вернуть обычную
    m_detailsHeader = s.value(QStringLiteral("detailsHeader")).toByteArray();
    m_resultsHeader = s.value(QStringLiteral("resultsHeader")).toByteArray();
    m_actSearchArchives->setChecked(s.value(QStringLiteral("searchArchives"), true).toBool());
    m_actRecursive->setChecked(s.value(QStringLiteral("searchRecursive"), true).toBool());
    m_actCaseSensitive->setChecked(s.value(QStringLiteral("searchCaseSensitive"), false).toBool());

    // Рабочие области: панели, вкладки, размеры, цвет и место плитки на приборной панели
    const int n = s.beginReadArray(QStringLiteral("workspaces"));
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        loadWorkspace(s);
    }
    s.endArray();

    if (m_workspaces.isEmpty()) {
        // Первый запуск или сессия прежней версии (без областей)
        Workspace *ws = newWorkspace(false);
        m_ws = ws;
        ws->twoStacked = s.value(QStringLiteral("twoStacked"), false).toBool();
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
                if (!p.isEmpty() && !QFileInfo(p).isDir() && !parseLocation(p).isVirtual())
                    p = QDir::homePath();
                pane->addTab(p, true, modes.value(k, 0).toInt());
            }
            currents << s.value(QStringLiteral("current"), 0).toInt();
        }
        s.endArray();
        if (ws->panes.isEmpty()) {
            Pane *pane = createPane();
            pane->addTab(QDir::homePath(), true, s.value(QStringLiteral("viewMode"), 0).toInt());
            currents << 0;
        }
        for (int i = 0; i < ws->panes.size(); ++i)
            ws->panes[i]->setCurrentIndex(qBound(0, currents.value(i), ws->panes[i]->count() - 1));
        ws->relayout();
        const QByteArray rows = s.value(QStringLiteral("rowsSplitter")).toByteArray();
        if (!rows.isEmpty()) {
            ws->rows->restoreState(rows);
            ws->row[0]->restoreState(s.value(QStringLiteral("row0")).toByteArray());
            ws->row[1]->restoreState(s.value(QStringLiteral("row1")).toByteArray());
        }
        const int ai = qBound(0, s.value(QStringLiteral("activePane"), 0).toInt(), int(ws->panes.size()) - 1);
        ws->active = ws->panes[ai]->current();
        m_ws = nullptr;
    }

    Workspace *cur = m_workspaces.value(qBound(0, s.value(QStringLiteral("currentWorkspace"), 0).toInt(), int(m_workspaces.size()) - 1));
    m_ws = nullptr;
    switchToWorkspace(cur);
    if (!startPath.isEmpty() && (QFileInfo(startPath).isDir() || parseLocation(startPath).isVirtual())) {
        if (Pane *pane = targetPaneOf(cur)) {
            FolderView *v = pane->addTab(startPath, true);
            setActive(v);
        }
    }
    rebuildDock();
    QTimer::singleShot(0, this, [this] {
        if (m_active)
            m_active->focusView();
    });
}

Workspace *MainWindow::loadWorkspace(AppSettings &s)
{
    auto *ws = new Workspace(s.value(QStringLiteral("id")).toString());
    ws->name = s.value(QStringLiteral("name")).toString();
    if (ws->name.isEmpty())
        ws->name = uniqueWorkspaceName();
    ws->color = QColor(s.value(QStringLiteral("color")).toString());
    if (!ws->color.isValid())
        ws->color = Workspace::paletteColor(int(m_workspaces.size()));
    ws->zone = Workspace::Zone(qBound(0, s.value(QStringLiteral("zone"), 0).toInt(), Workspace::kZones - 1));
    ws->twoStacked = s.value(QStringLiteral("twoStacked"), false).toBool();
    m_stack->addWidget(ws);
    m_workspaces << ws;

    QPointer<Workspace> prev = m_ws;
    m_ws = ws;
    QList<int> currents;
    const int pc = qMin(s.beginReadArray(QStringLiteral("panes")), kMaxPanes);
    for (int i = 0; i < pc; ++i) {
        s.setArrayIndex(i);
        const QStringList tabs = s.value(QStringLiteral("tabs")).toStringList();
        Pane *pane = createPane();
        for (const QString &t : tabs) {
            const QString kind = t.section(u'|', 0, 0);
            if (kind == QLatin1String("dir")) {
                const int mode = t.section(u'|', 1, 1).toInt();
                QString path = t.section(u'|', 2);
                if (path == QLatin1String(kThisPcKey))
                    path.clear();
                if (!path.isEmpty() && !QFileInfo(path).isDir() && !parseLocation(path).isVirtual())
                    path = QDir::homePath();
                pane->addTab(path, true, mode);
            } else if (kind == QLatin1String("web")) {
                pane->addBrowserTab(t.section(u'|', 1), true);
            } else if (kind == QLatin1String("apps")) {
                auto *page = new AppsPage;
                wireLauncherPage(page);
                pane->addWidgetTab(page, L("Программы"), glyphIcon(0xE71D, QStyle::SP_DesktopIcon));
            } else if (kind == QLatin1String("games")) {
                auto *page = new GamesPage;
                wireLauncherPage(page);
                pane->addWidgetTab(page, L("Игры"), glyphIcon(0xE7FC, QStyle::SP_MediaPlay));
            } else if (kind == QLatin1String("ai")) {
                auto *page = new AiChatPage(t.section(u'|', 1));
                wireLauncherPage(page);
                pane->addWidgetTab(page, page->title(), glyphIcon(0xE99A, QStyle::SP_MessageBoxQuestion));
            }
        }
        if (pane->count() == 0) {
            ws->panes.removeOne(pane);
            delete pane;
            continue;
        }
        currents << s.value(QStringLiteral("current"), 0).toInt();
    }
    s.endArray();
    if (ws->panes.isEmpty()) {
        createPane()->addTab(QDir::homePath(), true);
        currents << 0;
    }
    for (int i = 0; i < ws->panes.size(); ++i)
        ws->panes[i]->setCurrentIndex(qBound(0, currents.value(i), ws->panes[i]->count() - 1));
    ws->relayout();
    ws->restoreSplitters(s.value(QStringLiteral("splitters")).toByteArray());
    Pane *ap = ws->panes.value(qBound(0, s.value(QStringLiteral("activePane"), 0).toInt(), int(ws->panes.size()) - 1));
    ws->active = ap->current() ? ap->current() : ap->views().value(0);
    m_ws = prev;
    return ws;
}

void MainWindow::saveWorkspace(AppSettings &s, Workspace *ws)
{
    s.setValue(QStringLiteral("id"), ws->id);
    s.setValue(QStringLiteral("name"), ws->name);
    s.setValue(QStringLiteral("color"), ws->color.name());
    s.setValue(QStringLiteral("zone"), int(ws->zone));
    s.setValue(QStringLiteral("twoStacked"), ws->twoStacked);
    s.setValue(QStringLiteral("splitters"), ws->saveSplitters());
    FolderView *act = ws == m_ws ? m_active.data() : ws->active.data();
    int activePane = 0;
    for (int i = 0; i < ws->panes.size(); ++i) {
        if (act && ws->panes[i]->isAncestorOf(act))
            activePane = i;
    }
    s.setValue(QStringLiteral("activePane"), activePane);
    s.beginWriteArray(QStringLiteral("panes"), int(ws->panes.size()));
    for (int i = 0; i < ws->panes.size(); ++i) {
        s.setArrayIndex(i);
        Pane *p = ws->panes[i];
        QStringList tabs;
        int current = 0;
        for (int k = 0; k < p->count(); ++k) {
            QWidget *w = p->widgetAt(k);
            if (auto *v = qobject_cast<FolderView *>(w)) {
                tabs << QStringLiteral("dir|%1|%2").arg(int(v->viewMode())).arg(v->currentPath().isEmpty() ? QString::fromLatin1(kThisPcKey) : v->currentPath());
            } else if (auto *b = qobject_cast<BrowserView *>(w)) {
                tabs << QStringLiteral("web|") + b->url();
            } else if (qobject_cast<AppsPage *>(w)) {
                tabs << QStringLiteral("apps|");
            } else if (qobject_cast<GamesPage *>(w)) {
                tabs << QStringLiteral("games|");
            } else if (auto *chat = qobject_cast<AiChatPage *>(w)) {
                tabs << QStringLiteral("ai|") + chat->chatId();
            } else {
                continue; // настройки не восстанавливаем
            }
            if (k == p->currentIndex())
                current = int(tabs.size()) - 1;
        }
        s.setValue(QStringLiteral("tabs"), tabs);
        s.setValue(QStringLiteral("current"), current);
    }
    s.endArray();
}

void MainWindow::saveSession()
{
    AppSettings s;
    s.setValue(QStringLiteral("geometry"), saveGeometry());
    s.setValue(QStringLiteral("navSplitter"), m_mainSplitter->saveState());
    s.setValue(QStringLiteral("nav/split"), m_navSplit->saveState());
    s.setValue(QStringLiteral("nav/collapsed"), m_navCollapsed);
    if (!m_navCollapsed)
        m_navWidth = m_mainSplitter->sizes().value(0);
    s.setValue(QStringLiteral("nav/width"), m_navWidth);
    if (m_active) {
        s.setValue(QStringLiteral("detailsHeader"), m_active->saveHeaderState());
        s.setValue(QStringLiteral("resultsHeader"), m_active->resultsHeaderState());
        s.setValue(QStringLiteral("viewMode"), int(m_active->viewMode()));
    }
    s.setValue(QStringLiteral("searchArchives"), m_actSearchArchives->isChecked());
    s.setValue(QStringLiteral("searchRecursive"), m_actRecursive->isChecked());
    s.setValue(QStringLiteral("searchCaseSensitive"), m_actCaseSensitive->isChecked());
    // ключи прежней версии больше не нужны
    for (const char *k : {"panes", "rowsSplitter", "row0", "row1", "twoStacked", "activePane"})
        s.remove(QString::fromLatin1(k));
    s.remove(QStringLiteral("workspaces"));
    s.beginWriteArray(QStringLiteral("workspaces"), int(m_workspaces.size()));
    for (int i = 0; i < m_workspaces.size(); ++i) {
        s.setArrayIndex(i);
        saveWorkspace(s, m_workspaces[i]);
    }
    s.endArray();
    s.setValue(QStringLiteral("currentWorkspace"), qMax(0, int(m_workspaces.indexOf(m_ws))));
}

// ---------------------------------------------------------------- рабочие области

QString MainWindow::uniqueWorkspaceName() const
{
    for (int n = 1;; ++n) {
        const QString name = L("Область %1").arg(n);
        bool taken = false;
        for (Workspace *ws : m_workspaces)
            taken = taken || ws->name == name;
        if (!taken)
            return name;
    }
}

Workspace *MainWindow::newWorkspace(bool withTab)
{
    auto *ws = new Workspace;
    ws->name = uniqueWorkspaceName();
    // первый цвет палитры, которого ещё нет
    ws->color = Workspace::paletteColor(int(m_workspaces.size()));
    for (const QColor &c : Workspace::palette()) {
        bool used = false;
        for (Workspace *o : std::as_const(m_workspaces))
            used = used || o->color == c;
        if (!used) {
            ws->color = c;
            break;
        }
    }
    m_stack->addWidget(ws);
    m_workspaces << ws;
    if (!m_ws) {
        m_ws = ws;
        m_stack->setCurrentWidget(ws);
    }
    if (withTab) {
        const QString path = activeLocalFolder().isEmpty() ? QDir::homePath() : activeLocalFolder();
        const int mode = m_active ? int(m_active->viewMode()) : 0;
        QPointer<Workspace> prev = m_ws;
        m_ws = ws;
        Pane *pane = createPane();
        FolderView *v = pane->addTab(path, true, mode);
        ws->relayout();
        ws->active = v;
        m_ws = prev;
        switchToWorkspace(ws);
    }
    rebuildDock();
    return ws;
}

void MainWindow::switchToWorkspace(Workspace *ws)
{
    if (!ws || !m_workspaces.contains(ws))
        return;
    if (ws == m_ws && m_stack->currentWidget() == ws) {
        rebuildDock();
        return;
    }
    if (m_ws)
        m_ws->active = m_active;
    m_ws = ws;
    m_stack->setCurrentWidget(ws);
    m_active = nullptr;
    FolderView *v = ws->active;
    if (!v) {
        for (Pane *p : std::as_const(ws->panes)) {
            if ((v = p->current() ? p->current() : p->views().value(0)))
                break;
        }
    }
    if (v) {
        setActive(v);
    } else {
        setWindowTitle(ws->name + L(" — Проводник"));
        updateStatus();
        updateActions();
    }
    for (Pane *p : std::as_const(ws->panes))
        p->setHighlighted(ws->panes.size() > 1 && p == paneOf(m_active));
    rebuildDock();
    QTimer::singleShot(0, this, [this] {
        if (Pane *p = m_active ? paneOf(m_active) : (m_ws && !m_ws->panes.isEmpty() ? m_ws->panes.first() : nullptr))
            p->focusCurrent();
    });
}

void MainWindow::switchWorkspaceBy(int step)
{
    // порядок — как на приборной панели: снизу слева, снизу справа, справа
    QList<Workspace *> order;
    for (int z = 0; z < Workspace::kZones; ++z) {
        for (Workspace *ws : std::as_const(m_workspaces)) {
            if (ws->zone == z)
                order << ws;
        }
    }
    const int n = int(order.size());
    if (n < 2)
        return;
    const int i = qMax(0, int(order.indexOf(m_ws)));
    switchToWorkspace(order[(i + step + n) % n]);
}

void MainWindow::rebuildDock()
{
    if (!m_dockMain)
        return;
    QList<Workspace *> zones[Workspace::kZones];
    for (Workspace *ws : std::as_const(m_workspaces))
        zones[qBound(0, int(ws->zone), Workspace::kZones - 1)] << ws;
    m_dockMain->setTiles(zones[0], m_ws);
    m_dockCorner->setTiles(zones[1], m_ws);
    m_dockSide->setTiles(zones[2], m_ws);
    m_dockSideBottom->setTiles(zones[3], m_ws);
}

Workspace *MainWindow::workspaceTileAt(const QPoint &globalPos, QRect *tileRect) const
{
    for (DockZone *z : {m_dockMain, m_dockCorner, m_dockSide, m_dockSideBottom}) {
        if (Workspace *ws = z ? z->workspaceAt(globalPos, tileRect) : nullptr)
            return ws;
    }
    return nullptr;
}

Pane *MainWindow::appendPane(Workspace *ws)
{
    if (!ws || ws->panes.size() >= kMaxPanes || !m_workspaces.contains(ws))
        return nullptr;
    QPointer<Workspace> prev = m_ws;
    m_ws = ws;
    Pane *p = createPane();
    m_ws = prev;
    ws->relayout();
    return p;
}

Pane *MainWindow::targetPaneOf(Workspace *ws) const
{
    if (!ws || ws->panes.isEmpty())
        return nullptr;
    FolderView *act = ws == m_ws ? m_active.data() : ws->active.data();
    for (Pane *p : std::as_const(ws->panes)) {
        if (act && p->isAncestorOf(act))
            return p;
    }
    return ws->panes.first();
}

void MainWindow::closeWorkspace(Workspace *ws)
{
    if (!ws || !m_workspaces.contains(ws))
        return;
    if (m_workspaces.size() == 1) {
        if (windowsByActivation().size() > 1)
            close();
        return;
    }
    if (ws == m_ws) {
        const int i = int(m_workspaces.indexOf(ws));
        switchToWorkspace(m_workspaces.value(i > 0 ? i - 1 : 1));
    }
    m_workspaces.removeOne(ws);
    m_stack->removeWidget(ws);
    ws->hide();
    ws->deleteLater();
    rebuildDock();
}

void MainWindow::renameWorkspace(Workspace *ws)
{
    if (!ws)
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, L("Рабочая область"), L("Название:"), QLineEdit::Normal, ws->name, &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    ws->name = name;
    ws->notifyChanged();
    if (ws == m_ws)
        updateWindow();
}

void MainWindow::showWorkspaceMenu(Workspace *ws, const QPoint &pos)
{
    if (!ws)
        return;
    QMenu menu(this);
    menu.addAction(L("Переключиться"), this, [this, ws] { switchToWorkspace(ws); })->setEnabled(ws != m_ws);
    menu.addAction(L("Переименовать…"), this, [this, ws] { renameWorkspace(ws); });
    QMenu *colors = menu.addMenu(L("Цвет"));
    for (const QColor &c : Workspace::palette()) {
        QPixmap pm(16, 16);
        pm.fill(c);
        QAction *a = colors->addAction(QIcon(pm), c.name(), this, [ws, c] {
            ws->color = c;
            ws->notifyChanged();
        });
        a->setCheckable(true);
        a->setChecked(ws->color == c);
    }
    colors->addSeparator();
    colors->addAction(L("Другой…"), this, [this, ws] {
        const QColor c = QColorDialog::getColor(ws->color, this, L("Цвет области"));
        if (c.isValid()) {
            ws->color = c;
            ws->notifyChanged();
        }
    });
    QMenu *place = menu.addMenu(L("Положение плитки"));
    const struct { Workspace::Zone z; const char *text; } zones[] = {
        {Workspace::MainZone, "Внизу слева"}, {Workspace::CornerZone, "Внизу справа"}, {Workspace::SideZone, "Справа сверху"},
        {Workspace::SideBottomZone, "Справа снизу"}};
    for (const auto &z : zones) {
        QAction *a = place->addAction(L(z.text), this, [this, ws, zz = z.z] { moveWorkspace(ws->id, zz, 1 << 20); });
        a->setCheckable(true);
        a->setChecked(ws->zone == z.z);
    }
    menu.addAction(L("Открыть в новом окне"), this, [this, ws, pos] {
        createDetachedWorkspace(ws, QRect(pos + QPoint(40, -height() / 2), size() * 0.85));
    })->setEnabled(m_workspaces.size() > 1);
    menu.addSeparator();
    menu.addAction(L("Новая рабочая область\tCtrl+Alt+N"), this, [this] { newWorkspace(true); });
    menu.addAction(L("Закрыть область"), this, [this, ws] {
        if (ws->tabCount() > 0
            && QMessageBox::question(this, L("Рабочая область"), L("Закрыть область «%1» и все её вкладки (%2)?").arg(ws->name).arg(ws->tabCount()))
                   != QMessageBox::Yes)
            return;
        closeWorkspace(ws);
    })->setEnabled(m_workspaces.size() > 1 || windowsByActivation().size() > 1);
    menu.exec(pos);
}

void MainWindow::moveWorkspace(const QString &id, Workspace::Zone zone, int index)
{
    MainWindow *owner = nullptr;
    Workspace *ws = findWorkspace(id, &owner);
    if (!ws)
        return;
    if (owner != this) {
        // плитку принесли из другого окна — область переезжает сюда целиком
        owner->detachWorkspace(ws);
        adoptWorkspace(ws, zone, index);
        switchToWorkspace(ws);
        activateWindow();
        return;
    }
    QList<Workspace *> same;
    for (Workspace *w : std::as_const(m_workspaces)) {
        if (w->zone == zone)
            same << w;
    }
    const int old = int(same.indexOf(ws));
    if (old >= 0 && old < index)
        --index;
    same.removeOne(ws);
    m_workspaces.removeOne(ws);
    ws->zone = zone;
    index = qBound(0, index, int(same.size()));
    if (index < same.size())
        m_workspaces.insert(m_workspaces.indexOf(same[index]), ws);
    else if (!same.isEmpty())
        m_workspaces.insert(m_workspaces.indexOf(same.last()) + 1, ws);
    else
        m_workspaces.append(ws);
    rebuildDock();
}

void MainWindow::detachWorkspace(Workspace *ws)
{
    if (!ws || !m_workspaces.contains(ws))
        return;
    if (ws == m_ws) {
        const int i = int(m_workspaces.indexOf(ws));
        Workspace *other = m_workspaces.value(i > 0 ? i - 1 : 1);
        if (other && other != ws) {
            switchToWorkspace(other);
        } else {
            m_ws->active = m_active;
            m_active = nullptr;
            m_ws = nullptr;
        }
    }
    for (Pane *pane : std::as_const(ws->panes)) {
        for (int k = 0; k < pane->count(); ++k) {
            QWidget *w = pane->widgetAt(k);
            if (auto *b = qobject_cast<BrowserView *>(w))
                b->parkNative();
            unwire(w);
        }
        disconnect(pane, nullptr, this, nullptr);
    }
    m_workspaces.removeOne(ws);
    m_stack->removeWidget(ws);
    ws->setParent(nullptr);
    rebuildDock();
    if (m_workspaces.isEmpty())
        QTimer::singleShot(0, this, &QWidget::close); // окно опустело
}

void MainWindow::adoptWorkspace(Workspace *ws, Workspace::Zone zone, int index)
{
    ws->zone = zone;
    m_stack->addWidget(ws);
    m_workspaces << ws;
    moveWorkspace(ws->id, zone, index); // на нужное место в зоне
    for (Pane *pane : std::as_const(ws->panes)) {
        connectPane(pane);
        for (int k = 0; k < pane->count(); ++k) {
            QWidget *w = pane->widgetAt(k);
            if (auto *v = qobject_cast<FolderView *>(w))
                wireView(v, false);
            else if (auto *b = qobject_cast<BrowserView *>(w))
                wireBrowser(b, pane);
            else
                wireOther(w);
        }
    }
    if (!m_ws) {
        m_ws = nullptr;
        switchToWorkspace(ws);
    }
    rebuildDock();
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    MainWindow *other = nullptr;
    for (MainWindow *w : windowsByActivation()) {
        if (w != this && w->isVisible()) {
            other = w;
            break;
        }
    }
    if (m_primary) {
        if (other) {
            other->m_primary = true; // сессию сохранит окно, которое закроется последним
            m_primary = false;
        } else if (!m_restarting) {
            saveSession();
        }
    }
    if (VfsManager::instance()->uiParent() == this)
        VfsManager::instance()->setUiParent(other);
    if (!other)
        VfsManager::instance()->closeAll();
    QMainWindow::closeEvent(e);
}

// ---------------------------------------------------------------- панели

Pane *MainWindow::createPane()
{
    // Без родителя: QSplitter сам добавил бы дочерний виджет как лишнюю секцию.
    auto *pane = new Pane(m_thumbs);
    connectPane(pane);
    m_ws->panes << pane;
    return pane;
}

void MainWindow::connectPane(Pane *pane)
{
    connect(pane, &Pane::viewCreated, this, [this](FolderView *v) { wireView(v, true); });
    connect(pane, &Pane::viewAdopted, this, [this](FolderView *v) { wireView(v, false); });
    connect(pane, &Pane::widgetAdopted, this, &MainWindow::wireOther);
    connect(pane, &Pane::widgetTaken, this, &MainWindow::unwire);
    connect(pane, &Pane::currentViewChanged, this, [this](FolderView *v) {
        if (workspaceOf(v) == m_ws)
            setActive(v);
    });
    connect(pane, &Pane::browserCreated, this, [this, pane](BrowserView *b) { wireBrowser(b, pane); });
    connect(pane, &Pane::tabsChanged, this, [pane] {
        if (Workspace *ws = workspaceOf(pane))
            ws->notifyChanged();
    });
    connect(pane, &Pane::lastTabCloseRequested, this, [this](Pane *p) {
        Workspace *ws = workspaceOf(p);
        if (ws && ws->panes.size() > 1)
            removePane(p);
        else if (m_workspaces.size() > 1 && ws)
            closeWorkspace(ws);
        else if (windowsByActivation().size() > 1)
            close(); // последняя вкладка окна, а другие окна открыты — закрываем это окно
    });
}

void MainWindow::wireBrowser(BrowserView *b, Pane *pane)
{
    connect(b, &BrowserView::message, this, [this](const QString &t) { statusBar()->showMessage(t, 5000); });
    connect(b, &BrowserView::settingsRequested, this, [this] { openSettings(); });
    connect(b, &BrowserView::activated, this, [this, pane] {
        // фокус в странице — активной становится её панель
        if (paneOf(m_active) != pane && !pane->views().isEmpty())
            setActive(pane->views().first());
    });
}

void MainWindow::addPane(const QString &path, bool afterActive)
{
    if (m_ws->panes.size() >= kMaxPanes) {
        statusBar()->showMessage(L("Не больше четырёх панелей"), 3000);
        return;
    }
    const QString p = !path.isNull() ? path : (m_active ? m_active->currentPath() : QDir::homePath());
    const int mode = m_active ? int(m_active->viewMode()) : 0;
    // «Разделить» ставит новую панель сразу после активной, выбор раскладки — в конец
    const int at = afterActive ? m_ws->panes.indexOf(paneOf(m_active)) + 1 : m_ws->panes.size();
    Pane *pane = createPane();
    m_ws->panes.removeLast();
    m_ws->panes.insert(at > 0 ? at : m_ws->panes.size(), pane);
    FolderView *v = pane->addTab(p, true, mode);
    relayoutPanes();
    setActive(v);
    v->focusView();
}

void MainWindow::removePane(Pane *pane)
{
    Workspace *ws = workspaceOf(pane);
    if (!pane || !ws || ws->panes.size() <= 1)
        return;
    const int idx = ws->panes.indexOf(pane);
    ws->panes.removeOne(pane);
    pane->hide();
    pane->setParent(nullptr);
    pane->deleteLater();
    ws->relayout();
    if (ws == m_ws) {
        relayoutPanes();
        focusPane(m_ws->panes.value(qMin(idx, int(m_ws->panes.size()) - 1)));
    }
}

void MainWindow::focusPane(Pane *p)
{
    if (!p)
        return;
    if (FolderView *v = p->current())
        setActive(v);
    else if (!p->views().isEmpty())
        setActive(p->views().first());
    p->focusCurrent();
}

Pane *MainWindow::insertPaneNear(Pane *target, int side)
{
    if (m_ws->panes.size() >= kMaxPanes)
        return nullptr;
    Pane *pane = createPane();
    m_ws->panes.removeLast();
    const int t = m_ws->panes.indexOf(target);
    const int at = t < 0 ? m_ws->panes.size() : t + ((side == 1 || side == 3) ? 1 : 0);
    m_ws->panes.insert(at, pane);
    if (m_ws->panes.size() == 2)
        m_ws->twoStacked = side == 2 || side == 3;
    relayoutPanes();
    return pane;
}

void MainWindow::paneEmptied(Pane *pane)
{
    Workspace *ws = workspaceOf(pane);
    if (!pane || pane->count() > 0 || !ws || !m_workspaces.contains(ws))
        return;
    if (ws->panes.size() > 1)
        removePane(pane);
    else if (m_workspaces.size() > 1)
        closeWorkspace(ws); // область опустела
    else
        close(); // последняя вкладка окна ушла в другое окно
}

void MainWindow::applyLayout(Layout layout)
{
    int want = 1;
    switch (layout) {
    case Layout::One: want = 1; break;
    case Layout::TwoSideBySide: want = 2; m_ws->twoStacked = false; break;
    case Layout::TwoStacked: want = 2; m_ws->twoStacked = true; break;
    case Layout::Three: want = 3; break;
    case Layout::Four: want = 4; break;
    }
    while (m_ws->panes.size() < want)
        addPane(QString(), false);
    while (m_ws->panes.size() > want) {
        // Убираем с конца, но не активную панель
        Pane *victim = m_ws->panes.last() == paneOf(m_active) ? m_ws->panes[m_ws->panes.size() - 2] : m_ws->panes.last();
        removePane(victim);
    }
    relayoutPanes();
}

void MainWindow::relayoutPanes()
{
    if (!m_ws)
        return;
    m_ws->relayout();
    const int n = m_ws->panes.size();
    for (Pane *p : std::as_const(m_ws->panes))
        p->setHighlighted(n > 1 && p == paneOf(m_active));
    updateActions();
}

void MainWindow::focusNextPane(int step)
{
    const int n = m_ws->panes.size();
    if (n < 2)
        return;
    const int i = (qMax(0, int(m_ws->panes.indexOf(paneOf(m_active)))) + step + n) % n;
    focusPane(m_ws->panes[i]);
}

Pane *MainWindow::paneOf(FolderView *v) const
{
    if (!v)
        return nullptr;
    for (Workspace *ws : m_workspaces) {
        for (Pane *p : std::as_const(ws->panes)) {
            if (p->isAncestorOf(v))
                return p;
        }
    }
    return nullptr;
}

// ---------------------------------------------------------------- вкладки

void MainWindow::wireView(FolderView *v, bool fresh)
{
    v->addFileActions(m_fileActions);
    v->setSearchMenuActions({m_actRecursive, m_actCaseSensitive, m_actSearchArchives, m_actHelp});
    SearchOptions opt;
    opt.recursive = m_actRecursive->isChecked();
    opt.caseSensitive = m_actCaseSensitive->isChecked();
    opt.includeHidden = true;
    opt.searchArchives = m_actSearchArchives->isChecked();
    v->setSearchOptions(opt);
    if (fresh)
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
    connect(v, &FolderView::askAiRequested, this, [this](const QStringList &paths) { openAiChat(paths); });
    connect(v, &FolderView::filesChanged, this, [this](const QStringList &paths) {
        for (Workspace *ws : std::as_const(m_workspaces)) {
            for (Pane *p : std::as_const(ws->panes)) {
                for (FolderView *fv : p->views())
                    fv->forgetPaths(paths);
            }
        }
    });
}

// Вкладку унесли в другую панель или окно: отвязываем от этого окна
void MainWindow::unwire(QWidget *w)
{
    disconnect(w, nullptr, this, nullptr);
    if (auto *v = qobject_cast<FolderView *>(w)) {
        v->removeFileActions(m_fileActions);
        if (m_active == v) {
            m_active = nullptr;
            const QList<Pane *> panes = m_ws ? m_ws->panes : QList<Pane *>();
            for (Pane *p : panes) {
                if (FolderView *c = p->current() ? p->current() : p->views().value(0)) {
                    setActive(c);
                    break;
                }
            }
        }
    }
}

void MainWindow::wireOther(QWidget *w)
{
    wireLauncherPage(w);
    if (auto *page = qobject_cast<SettingsPage *>(w))
        connect(page, &SettingsPage::restartRequested, this, &MainWindow::restartApp);
}

void MainWindow::setActive(FolderView *v)
{
    if (!v || !m_ws)
        return;
    if (m_active && m_active != v) {
        // Ширины колонок переносим на новые вкладки
        m_detailsHeader = m_active->saveHeaderState();
        m_resultsHeader = m_active->resultsHeaderState();
    }
    m_active = v;
    Pane *ap = paneOf(v);
    for (Pane *p : std::as_const(m_ws->panes))
        p->setHighlighted(m_ws->panes.size() > 1 && p == ap);
    updateWindow();
}

void MainWindow::updateWindow()
{
    if (!m_active)
        return;
    setWindowTitle(m_active->title() + L(" — Проводник"));
    syncTreeTo(m_active->inSearch() ? QString() : m_active->currentPath());
    updateStatus();
    updateActions();
}

void MainWindow::updateActions()
{
    if (!m_ws)
        return;
    const bool has = m_active;
    const bool folder = has && !m_active->currentPath().isEmpty();
    m_actNewFolder->setEnabled(folder && !m_active->inSearch());
    m_actPaste->setEnabled(folder);
    m_actSplit->setEnabled(m_ws->panes.size() < kMaxPanes);
    m_actClosePane->setEnabled(m_ws->panes.size() > 1);
    if (has) {
        for (QAction *a : std::as_const(m_viewActions))
            a->setChecked(a->data().toInt() == int(m_active->viewMode()));
    }
    Layout cur = Layout::One;
    switch (m_ws->panes.size()) {
    case 2: cur = m_ws->twoStacked ? Layout::TwoStacked : Layout::TwoSideBySide; break;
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
    // Ветки до папки читаются по мере надобности (из кэша — сразу)
    QPointer<QTreeView> tree(m_dirTree);
    m_dirModel->reveal(path, [tree](const QModelIndex &idx) {
        if (!tree || !idx.isValid())
            return;
        for (QModelIndex p = idx.parent(); p.isValid(); p = p.parent())
            tree->expand(p);
        tree->setCurrentIndex(idx);
        tree->scrollTo(idx);
    });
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
    opt.includeHidden = true;
    opt.searchArchives = m_actSearchArchives->isChecked();
    // Во всех областях окна. При восстановлении сессии вызывается ещё до создания областей
    // (setChecked из настроек → toggled), поэтому m_ws здесь может быть пустым.
    for (Workspace *ws : std::as_const(m_workspaces)) {
        for (Pane *p : std::as_const(ws->panes)) {
            for (FolderView *v : p->views())
                v->setSearchOptions(opt);
        }
    }
}

void MainWindow::showSearchHelp()
{
    const QString ru = QStringLiteral(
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
        "<p>Архивы (zip, 7z, rar, tar…) просматриваются как обычные папки.</p>"
        "<p>Пример: <b>*.jpg *.png size:&gt;2mb date:year -thumb</b></p>"
        "<p>Enter — искать сразу, Esc — закрыть результаты. Ctrl+F, F3 — перейти к поиску.</p>");
    const QString en = QStringLiteral(
        "<h3>Search in the current folder</h3>"
        "<p>Searches file and folder names in the open folder and all subfolders "
        "(can be turned off in the ⋯ menu). Space-separated conditions are combined with AND.</p>"
        "<table cellspacing='4'>"
        "<tr><td><b>report</b></td><td>name contains “report” (case-insensitive)</td></tr>"
        "<tr><td><b>\"my file\"</b></td><td>phrase with spaces</td></tr>"
        "<tr><td><b>*.jpg</b></td><td>wildcard; <b>?</b> matches one character</td></tr>"
        "<tr><td><b>*.jpg *.png</b></td><td>several masks — any of them (OR)</td></tr>"
        "<tr><td><b>*.jpg;*.png</b></td><td>same as one word (also with |)</td></tr>"
        "<tr><td><b>IMG_????.*</b></td><td>mask for the whole name</td></tr>"
        "<tr><td><b>re:^IMG_\\d{4}</b></td><td>regular expression (or <b>/^IMG_\\d{4}/</b>)</td></tr>"
        "<tr><td><b>ext:jpg,png</b></td><td>by extension</td></tr>"
        "<tr><td><b>type:image</b></td><td>image, video, audio, doc, archive, code, exe, font, folder, file</td></tr>"
        "<tr><td><b>size:&gt;10mb</b></td><td>&lt;, &gt;, &lt;=, &gt;=, range <b>1mb..50mb</b>; "
        "empty, tiny, small, medium, large, huge</td></tr>"
        "<tr><td><b>date:today</b></td><td>yesterday, week, month, year, <b>&gt;2025-01-01</b>, "
        "<b>2024-01-01..2024-06-30</b>, <b>2023</b></td></tr>"
        "<tr><td><b>-tmp</b>, <b>-*.bak</b></td><td>exclude</td></tr>"
        "</table>"
        "<p>Archives (zip, 7z, rar, tar…) are searched like ordinary folders.</p>"
        "<p>Example: <b>*.jpg *.png size:&gt;2mb date:year -thumb</b></p>"
        "<p>Enter — search now, Esc — close results. Ctrl+F, F3 — go to search.</p>");
    const QString html = I18n::language() == Lang::En ? en : ru;
    QMessageBox box(this);
    box.setWindowTitle(L("Синтаксис поиска"));
    box.setTextFormat(Qt::RichText);
    box.setText(html);
    box.exec();
}
