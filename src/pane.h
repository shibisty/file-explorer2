#pragma once

#include <QFrame>
#include <QIcon>

class BrowserView;
class FolderView;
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
    QList<FolderView *> views() const;
    int count() const;
    int currentIndex() const;
    void setCurrentIndex(int i);
    void closeTab(int index);
    void closeCurrentTab();
    void nextTab(int step);
    void setHighlighted(bool on);

signals:
    void viewCreated(FolderView *view);
    void currentViewChanged(FolderView *view);
    void lastTabCloseRequested(Pane *pane);
    void browserCreated(BrowserView *view); // главное окно подключает сообщения и настройки

protected:
    bool eventFilter(QObject *obj, QEvent *e) override;

private:
    void updateTab(FolderView *v);
    void updateBrowserTab(BrowserView *v);
    void focusCurrent();
    void showTabMenu(const QPoint &pos);

    ThumbnailCache *m_thumbs;
    QTabWidget *m_tabs;
};
