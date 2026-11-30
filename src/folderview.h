#pragma once

#include "searchquery.h"
#include "terminalwidget.h"
#include "vfs.h"

#include <QPointer>
#include <QFileInfo>
#include <QStringList>
#include <QWidget>

#include <atomic>
#include <memory>

class AddressBar;
class FsModel;
class QAbstractItemView;
class QAction;
class QLineEdit;
class QListView;
class QMenu;
class QModelIndex;
class QSplitter;
class QStackedWidget;
class QTimer;
class QToolButton;
class QTreeView;
class SearchModel;
class ThumbnailCache;
class VfsSession;
class VirtualModel;

// Одна вкладка: своя папка (на диске, в архиве или на сервере), история, адресная строка,
// поиск, вид и терминал.
class FolderView : public QWidget
{
    Q_OBJECT
public:
    enum ViewMode { Details, List, MediumIcons, LargeIcons, ExtraLargeIcons };

    FolderView(ThumbnailCache *thumbs, QWidget *parent = nullptr);
    ~FolderView() override;

    void addFileActions(const QList<QAction *> &actions);
    void removeFileActions(const QList<QAction *> &actions);
    void setSearchMenuActions(const QList<QAction *> &actions);

    // Навигация
    void navigate(const QString &path, bool addToHistory = true);
    void openConnection(const QString &connectionId);
    void goBack();
    void goForward();
    void goUp();
    void refresh();
    bool canGoBack() const;
    bool canGoForward() const;
    bool canGoUp() const;
    QString currentPath() const { return m_currentPath; }
    VLocation location() const { return m_loc; }
    bool isVirtual() const { return m_loc.isVirtual(); }
    bool isWritable() const;
    QString title() const;
    QIcon icon() const;

    // Вид
    void setViewMode(ViewMode mode);
    ViewMode viewMode() const { return m_viewMode; }
    void setSearchOptions(const SearchOptions &opt);
    QByteArray saveHeaderState() const;
    void restoreHeaderState(const QByteArray &details, const QByteArray &results);
    QByteArray resultsHeaderState() const;

    // Поиск
    bool inSearch() const { return m_searchActive; }
    void focusSearch();
    void editAddress();

    // Файлы
    QStringList selectedPaths() const;
    void openItem(const QString &path) { openPath(path, QFileInfo(path).isDir()); } // как двойной щелчок
    void openSelected();
    void copySelected(bool cut);
    void paste();
    void deleteSelected(bool permanent);
    void renameSelected();
    void newFolder();
    void copyPathToClipboard();
    void showProperties();
    void forgetPaths(const QStringList &paths);
    void focusView();

    // Терминал под списком файлов
    void openTerminal(TerminalPanel::Shell shell, bool elevated);
    void toggleTerminal();
    void openSshTerminal();
    bool canOpenSsh() const;
    bool terminalVisible() const;

    // Строка состояния
    QString itemsText() const;
    QString selectionText() const;
    QString searchText() const;
    bool isSearchRunning() const;
    void stopSearch();

    static QString normalizePath(const QString &path);
    static QString parentPath(const QString &path);

    // Перетаскивание в папку target: по умолчанию перемещение, с Ctrl — копирование.
    bool handleDragMove(class QDropEvent *e, const QString &target);
    void handleDrop(QDropEvent *e, const QString &target);

signals:
    void pathChanged();
    void statusChanged();
    void openInNewTab(const QString &path);
    void filesChanged(const QStringList &paths);
    void message(const QString &text);
    void openWebRequested(const QString &url, const QString &boundFile); // вкладка браузера
    void askAiRequested(const QStringList &paths);                        // «Спросить ИИ»

protected:
    bool eventFilter(QObject *obj, QEvent *e) override;
    void showEvent(QShowEvent *e) override;

private:
    void selectAllItems(); // все строки папки, а не только подгруженные
    void showWhoUses(const QString &path);
    QMenu *webServerMenu(QWidget *parent, const QString &folder, const QString &openPath = QString());
    void buildUi();
    void updateViews();
    void updateNav();
    QAbstractItemView *currentView() const;
    QString pathAt(const QModelIndex &index) const;
    bool isDirAt(const QModelIndex &index) const;
    void activate(const QModelIndex &index);
    void openPath(const QString &path, bool isDir);
    void showContextMenu(const QPoint &pos);
    void openContainingFolder();
    void loadVirtual(bool useCache);
    void selectName(const QString &name, bool edit);
    void watchForNewItem();

    void scheduleSearch();
    void startSearch();
    void exitSearch(bool clearText = true);
    void addSearchFilter(const QString &q);

    ThumbnailCache *m_thumbs;
    FsModel *m_fsModel = nullptr;
    SearchModel *m_searchModel = nullptr;
    VirtualModel *m_virtualModel = nullptr;
    QPointer<VfsSession> m_session;

    QToolButton *m_backBtn = nullptr;
    QToolButton *m_forwardBtn = nullptr;
    QToolButton *m_upBtn = nullptr;
    QToolButton *m_refreshBtn = nullptr;
    AddressBar *m_address = nullptr;
    QLineEdit *m_searchEdit = nullptr;
    QToolButton *m_searchOptionsBtn = nullptr;
    QSplitter *m_splitter = nullptr;
    QStackedWidget *m_viewStack = nullptr;
    QTreeView *m_detailsView = nullptr;
    QTreeView *m_virtualView = nullptr;
    QListView *m_iconView = nullptr;
    QTreeView *m_resultsView = nullptr;
    TerminalPanel *m_terminal = nullptr;
    QTimer *m_searchTimer = nullptr;
    QTimer *m_statusTimer = nullptr;

    QString m_currentPath;
    VLocation m_loc;
    QString m_loadError;
    QStringList m_backStack;
    QStringList m_forwardStack;
    ViewMode m_viewMode = Details;
    bool m_searchActive = false;
    SearchOptions m_searchOpt;
    std::shared_ptr<std::atomic<bool>> m_vsearchCancel;
    TerminalPanel::Shell m_lastShell = TerminalPanel::Cmd;
    bool m_lastElevated = false;
};
