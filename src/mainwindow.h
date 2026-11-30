#pragma once

#include "folderview.h"
#include "workspace.h"

#include <QMainWindow>
#include <QPointer>

class BrowserView;
class DockZone;
class Pane;
class QStackedWidget;
class QAction;
class QActionGroup;
class QFileSystemModel;
class DirTreeModel;
class QLabel;
class QProgressBar;
class QSplitter;
class QToolButton;
class QTreeView;
class QTreeWidget;
class ThumbnailCache;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(const QString &startPath = QString(), QWidget *parent = nullptr);
    ~MainWindow() override;

    // Несколько окон: вкладки переносятся между ними (см. tabdrag.h)
    static QList<MainWindow *> windowsByActivation(); // последнее активное — первым
    static MainWindow *windowOf(Pane *pane);
    static MainWindow *createDetached(QWidget *tab, const QRect &geometry);
    static MainWindow *createDetachedTabs(const QList<QWidget *> &tabs, QWidget *current, const QRect &geometry);
    static MainWindow *createDetachedWorkspace(Workspace *ws, const QRect &geometry);
    static Workspace *findWorkspace(const QString &id, MainWindow **owner = nullptr);
    static int maxPanes();
    QList<Pane *> panes() const { return m_ws ? m_ws->panes : QList<Pane *>(); }

    // Рабочие области
    QList<Workspace *> workspaces() const { return m_workspaces; }
    Workspace *currentWorkspace() const { return m_ws; }
    Workspace *workspaceTileAt(const QPoint &globalPos, QRect *tileRect = nullptr) const; // плитка на приборной панели
    Pane *appendPane(Workspace *ws); // новая пустая панель в области (если их меньше четырёх)
    void switchToWorkspace(Workspace *ws);
    Workspace *newWorkspace(bool withTab = true);
    void detachWorkspace(Workspace *ws);  // отдать в другое окно (без удаления)
    void adoptWorkspace(Workspace *ws, Workspace::Zone zone, int index);
    Pane *targetPaneOf(Workspace *ws) const; // куда класть вкладки, брошенные на плитку
    Pane *insertPaneNear(Pane *target, int side); // 0 слева, 1 справа, 2 сверху, 3 снизу
    void paneEmptied(Pane *pane);
    QString activeLocalFolder() const;

protected:
    void closeEvent(QCloseEvent *e) override;
    void changeEvent(QEvent *e) override;

private:
    enum class Layout { One, TwoSideBySide, TwoStacked, Three, Four };

    struct Detached {};
    MainWindow(Detached, const QRect &geometry);
    void init();
    void buildActions();
    void buildUi();
    void populateQuickAccess();
    void addConnection();
    void showSidebarMenu(const QPoint &pos);
    void openSidebarTarget(const QString &conn, const QVariant &path); // щелчок по месту в панели
    void setNavCollapsed(bool collapsed);  // панель навигации ↔ узкая полоска значков
    void rebuildNavRail();
    void openSettings();
    void openApps();
    void openGames();
public:
    void openAiChat(const QStringList &attach = QStringList()); // вкладка «ИИ» (с вложениями)
    void openBrowser(const QString &url = QString());
    FolderView *active() const { return m_active; }
private:
    void wireLauncherPage(QWidget *page);
    void updateServersButton();
    void restartApp();
    void restoreSession(const QString &startPath);
    void saveSession();

    // Рабочие области и приборная панель
    void rebuildDock();
    void closeWorkspace(Workspace *ws);
    void renameWorkspace(Workspace *ws);
    void showWorkspaceMenu(Workspace *ws, const QPoint &pos);
    void moveWorkspace(const QString &id, Workspace::Zone zone, int index);
    void switchWorkspaceBy(int step);
    QString uniqueWorkspaceName() const;
    void connectWorkspace(Workspace *ws);
    void saveWorkspace(class AppSettings &s, Workspace *ws);
    Workspace *loadWorkspace(class AppSettings &s);

    // Панели
    Pane *createPane();
    void connectPane(Pane *pane);
    void wireBrowser(BrowserView *b, Pane *pane);
    void addPane(const QString &path = QString(), bool afterActive = true);
    void removePane(Pane *pane);
    void applyLayout(Layout layout);
    void relayoutPanes();
    void focusNextPane(int step);
    Pane *paneOf(FolderView *v) const;

    // Активная вкладка
    void wireView(FolderView *v, bool fresh = true);
    void unwire(QWidget *w);
    void wireOther(QWidget *w);
    void focusPane(Pane *p);
    void setActive(FolderView *v);
    void updateWindow();
    void updateStatus();
    void updateActions();
    void syncTreeTo(const QString &path);
    void navigateActive(const QString &path);
    void showSearchHelp();
    void pushSearchOptions();

    // Общие ресурсы
    DirTreeModel *m_dirModel = nullptr;
    ThumbnailCache *m_thumbs = nullptr;

    // Виджеты
    QTreeWidget *m_quickAccess = nullptr;
    QTreeView *m_dirTree = nullptr;
    QSplitter *m_mainSplitter = nullptr;
    QWidget *m_navPanel = nullptr;     // левая панель целиком
    QWidget *m_navFull = nullptr;      // развёрнута: быстрый доступ + дерево
    QSplitter *m_navSplit = nullptr;   // высоты быстрого доступа и дерева
    QWidget *m_navRail = nullptr;      // свёрнута: только значки
    QWidget *m_navRailItems = nullptr;
    bool m_navCollapsed = false;
    int m_navWidth = 260;
    QStackedWidget *m_stack = nullptr;
    DockZone *m_dockMain = nullptr;   // снизу слева
    DockZone *m_dockCorner = nullptr; // снизу справа
    DockZone *m_dockSide = nullptr;       // справа сверху
    DockZone *m_dockSideBottom = nullptr; // справа снизу
    QLabel *m_statusItems = nullptr;
    QLabel *m_statusSelection = nullptr;
    QLabel *m_statusSearch = nullptr;
    QProgressBar *m_searchProgress = nullptr;
    QToolButton *m_stopSearchBtn = nullptr;
    QToolButton *m_serversBtn = nullptr; // запущенные веб-серверы

    // Панели и вкладки
    QList<Workspace *> m_workspaces;
    QPointer<Workspace> m_ws; // на экране
    QPointer<FolderView> m_active;
    QByteArray m_detailsHeader;
    QByteArray m_resultsHeader;

    // Действия
    QList<QAction *> m_fileActions;
    QAction *m_actNewFolder = nullptr;
    QAction *m_actCut = nullptr;
    QAction *m_actCopy = nullptr;
    QAction *m_actPaste = nullptr;
    QAction *m_actRename = nullptr;
    QAction *m_actDelete = nullptr;
    QAction *m_actDeletePermanent = nullptr;
    QAction *m_actProperties = nullptr;
    QAction *m_actSearchArchives = nullptr;
    QAction *m_actConnect = nullptr;
    QAction *m_actTerminal = nullptr;
    QAction *m_actSettings = nullptr;
    QAction *m_actBrowser = nullptr;
    QAction *m_actApps = nullptr;
    QAction *m_actGames = nullptr;
    QAction *m_actAi = nullptr;
    QAction *m_sshAction = nullptr;
    QToolButton *m_terminalBtn = nullptr;
    bool m_restarting = false;
    bool m_primary = false; // сохраняет сессию; переходит к другому окну, если закрыто первым
    QAction *m_actRecursive = nullptr;
    QAction *m_actCaseSensitive = nullptr;
    QAction *m_actHelp = nullptr;
    QAction *m_actSplit = nullptr;
    QAction *m_actClosePane = nullptr;
    QActionGroup *m_viewGroup = nullptr;
    QList<QAction *> m_viewActions;
    QActionGroup *m_layoutGroup = nullptr;
    QList<QAction *> m_layoutActions;
};
