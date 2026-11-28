#pragma once

#include <QFrame>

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

protected:
    bool eventFilter(QObject *obj, QEvent *e) override;

private:
    void updateTab(FolderView *v);
    void showTabMenu(const QPoint &pos);

    ThumbnailCache *m_thumbs;
    QTabWidget *m_tabs;
};
