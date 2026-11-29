#pragma once

#include <QFrame>
#include <QIcon>

class BrowserView;
class FolderView;
class QTabBar;
class QTabWidget;
class ThumbnailCache;

// Одна из (до четырёх) панелей окна: набор вкладок FolderView.
class Pane : public QFrame
{
    Q_OBJECT
public:
    explicit Pane(ThumbnailCache *thumbs, QWidget *parent = nullptr);

    FolderView *addTab(const QString &path, bool makeCurrent = true, int viewMode = -1);
    FolderView *current() const;
    QWidget *currentWidget() const;
    int addWidgetTab(QWidget *w, const QString &title, const QIcon &icon); // настройки и т.п.
    BrowserView *addBrowserTab(const QString &url = QString(), bool makeCurrent = true, const QString &boundFile = QString());
    void adoptBrowser(BrowserView *view, bool makeCurrent = true);
    QList<BrowserView *> browsers() const;

    // Перенос вкладок между панелями и окнами
    QWidget *takeTab(int index);                                   // вынуть, не удаляя
    int insertWidget(QWidget *w, int index = -1, bool makeCurrent = true); // вставить вынутую
    QWidget *widgetAt(int index) const;
    int indexOf(QWidget *w) const;
    QTabBar *tabBar() const;
    QRect tabRowGlobalRect() const;   // строка вкладок во всю ширину панели
    QRect contentGlobalRect() const;  // область под вкладками
    void focusCurrent();
    QList<FolderView *> views() const;
    int count() const;
    int currentIndex() const;
    void setCurrentIndex(int i);
    void closeTab(int index);
    void closeCurrentTab();
    void nextTab(int step);
    void setHighlighted(bool on);
    void setTabTitle(QWidget *w, const QString &title); // для вкладок-страниц (чат ИИ)

signals:
    void viewCreated(FolderView *view);
    void currentViewChanged(FolderView *view);
    void lastTabCloseRequested(Pane *pane);
    void browserCreated(BrowserView *view); // главное окно подключает сообщения и настройки
    void viewAdopted(FolderView *view);     // вкладка-папка пришла из другой панели
    void widgetAdopted(QWidget *w);         // прочие вкладки (настройки)
    void widgetTaken(QWidget *w);           // вкладку унесли
    void tabsChanged();                     // для плитки рабочей области

protected:
    bool eventFilter(QObject *obj, QEvent *e) override;
    void paintEvent(QPaintEvent *e) override;

private:
    void updateTab(FolderView *v);
    void updateBrowserTab(BrowserView *v);
    void connectView(FolderView *v);
    void connectBrowser(BrowserView *b);
    void showTabMenu(const QPoint &pos);

    ThumbnailCache *m_thumbs;
    QTabWidget *m_tabs;
    QPoint m_pressPos;
    bool m_highlighted = false;
    bool m_pressed = false;
    bool m_pressedEmpty = false; // пустое место строки вкладок — тянут всю панель
    bool m_synthRelease = false;
};
