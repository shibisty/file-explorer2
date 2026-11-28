#pragma once

#include "searchquery.h"

#include <QStringList>
#include <QWidget>

class AddressBar;
class FsModel;
class QAbstractItemView;
class QAction;
class QLineEdit;
class QListView;
class QModelIndex;
class QStackedWidget;
class QTimer;
class QToolButton;
class QTreeView;
class SearchModel;
class ThumbnailCache;

// Одна вкладка: своя папка, история, адресная строка, поиск и вид.
class FolderView : public QWidget
{
    Q_OBJECT
public:
    enum ViewMode { Details, List, MediumIcons, LargeIcons, ExtraLargeIcons };

    FolderView(ThumbnailCache *thumbs, QWidget *parent = nullptr);
    ~FolderView() override;

    // Действия окна (Вырезать, Копировать, Del, F2…) работают, когда фокус в списке этой вкладки.
    void addFileActions(const QList<QAction *> &actions);
    // Общие флажки поиска (подпапки, регистр, скрытые) и справка — в меню «⋯».
    void setSearchMenuActions(const QList<QAction *> &actions);

    // Навигация
    void navigate(const QString &path, bool addToHistory = true);
    void goBack();
    void goForward();
    void goUp();
    void refresh();
    bool canGoBack() const;
    bool canGoForward() const;
    bool canGoUp() const;
    QString currentPath() const { return m_currentPath; }
    QString title() const;

    // Вид
    void setViewMode(ViewMode mode);
    ViewMode viewMode() const { return m_viewMode; }
    void setShowHidden(bool on);
    void setSearchOptions(const SearchOptions &opt); // перезапускает активный поиск
    QByteArray saveHeaderState() const;
    void restoreHeaderState(const QByteArray &details, const QByteArray &results);
    QByteArray resultsHeaderState() const;

    // Поиск
    bool inSearch() const { return m_searchActive; }
    void focusSearch();
    void editAddress();

    // Файлы
    QStringList selectedPaths() const;
    void openSelected();
    void copySelected(bool cut);
    void paste();
    void deleteSelected(bool permanent);
    void renameSelected();
    void newFolder();
    void copyPathToClipboard();
    void showProperties();
    void forgetPaths(const QStringList &paths); // убрать исчезнувшие файлы из результатов поиска
    void focusView();

    // Строка состояния
    QString itemsText() const;
    QString selectionText() const;
    QString searchText() const;
    bool isSearchRunning() const;
    void stopSearch();

    static QString normalizePath(const QString &path);
    static QString parentPath(const QString &path);
    // Перетаскивание в папку target: по умолчанию перемещение, с Ctrl — копирование.
    // Используется и списком, и заголовком вкладки.
    bool handleDragMove(class QDropEvent *e, const QString &target);
    void handleDrop(QDropEvent *e, const QString &target);

signals:
    void pathChanged();
    void statusChanged();
    void openInNewTab(const QString &path);
    void filesChanged(const QStringList &paths);
    void message(const QString &text);

protected:
    bool eventFilter(QObject *obj, QEvent *e) override;

private:
    void buildUi();
    void updateViews();
    void updateNav();
    QAbstractItemView *currentView() const;
    QString pathAt(const QModelIndex &index) const;
    bool isDirAt(const QModelIndex &index) const;
    void activate(const QModelIndex &index);
    void showContextMenu(const QPoint &pos);
    void openContainingFolder();

    void scheduleSearch();
    void startSearch();
    void exitSearch(bool clearText = true);
    void addSearchFilter(const QString &q);

    ThumbnailCache *m_thumbs;
    FsModel *m_fsModel = nullptr;
    SearchModel *m_searchModel = nullptr;

    QToolButton *m_backBtn = nullptr;
    QToolButton *m_forwardBtn = nullptr;
    QToolButton *m_upBtn = nullptr;
    QToolButton *m_refreshBtn = nullptr;
    AddressBar *m_address = nullptr;
    QLineEdit *m_searchEdit = nullptr;
    QToolButton *m_searchOptionsBtn = nullptr;
    QStackedWidget *m_viewStack = nullptr;
    QTreeView *m_detailsView = nullptr;
    QListView *m_iconView = nullptr;
    QTreeView *m_resultsView = nullptr;
    QTimer *m_searchTimer = nullptr;
    QTimer *m_statusTimer = nullptr;

    QString m_currentPath;
    QStringList m_backStack;
    QStringList m_forwardStack;
    ViewMode m_viewMode = Details;
    bool m_searchActive = false;
    SearchOptions m_searchOpt;
};
