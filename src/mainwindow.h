#pragma once

#include "folderview.h"

#include <QMainWindow>
#include <QPointer>

class Pane;
class QAction;
class QActionGroup;
class QFileSystemModel;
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

protected:
    void closeEvent(QCloseEvent *e) override;

private:
    enum class Layout { One, TwoSideBySide, TwoStacked, Three, Four };

    void buildActions();
    void buildUi();
    void populateQuickAccess();
    void addConnection();
    void showSidebarMenu(const QPoint &pos);
    void openSettings();
    void openBrowser(const QString &url = QString());
    void restartApp();
    void restoreSession(const QString &startPath);
    void saveSession();

    // Панели
    Pane *createPane();
    void addPane(const QString &path = QString(), bool afterActive = true);
    void removePane(Pane *pane);
    void applyLayout(Layout layout);
    void relayoutPanes();
    void focusNextPane(int step);
    Pane *paneOf(FolderView *v) const;

    // Активная вкладка
    void wireView(FolderView *v);
    void setActive(FolderView *v);
    FolderView *active() const { return m_active; }
    void updateWindow();
    void updateStatus();
    void updateActions();
    void syncTreeTo(const QString &path);
    void navigateActive(const QString &path);
    void showSearchHelp();
    void pushSearchOptions();

    // Общие ресурсы
    QFileSystemModel *m_dirModel = nullptr;
    ThumbnailCache *m_thumbs = nullptr;

    // Виджеты
    QTreeWidget *m_quickAccess = nullptr;
    QTreeView *m_dirTree = nullptr;
    QSplitter *m_mainSplitter = nullptr;
    QSplitter *m_rows = nullptr;
    QSplitter *m_row[2] = {nullptr, nullptr};
    QLabel *m_statusItems = nullptr;
    QLabel *m_statusSelection = nullptr;
    QLabel *m_statusSearch = nullptr;
    QProgressBar *m_searchProgress = nullptr;
    QToolButton *m_stopSearchBtn = nullptr;

    // Панели и вкладки
    QList<Pane *> m_panes;
    QPointer<FolderView> m_active;
    bool m_twoStacked = false;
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
    QAction *m_sshAction = nullptr;
    QToolButton *m_terminalBtn = nullptr;
    bool m_restarting = false;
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
