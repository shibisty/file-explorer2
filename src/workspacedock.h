#pragma once

#include "workspace.h"

#include <QPointer>
#include <QWidget>

class QBoxLayout;
class QTimer;
class QToolButton;

// Плитка рабочей области на приборной панели: квадрат в цвете области, внутри до четырёх
// значков 2×2 (по панелям, а в области из одной панели — по вкладкам), без подписи —
// название и список вкладок во всплывающей подсказке. Щелчок — переключиться, перетаскивание —
// в другую зону/окно или за пределы окон (новое окно), правая кнопка — меню.
class WorkspaceTile : public QWidget
{
    Q_OBJECT
public:
    WorkspaceTile(Workspace *ws, Qt::Orientation o, QWidget *parent);
    Workspace *workspace() const { return m_ws; }
    void setCurrent(bool on);
    QSize sizeHint() const override;

    static constexpr const char *kMime = "application/x-explorer2-workspace";

signals:
    void activated(Workspace *ws);
    void menuRequested(Workspace *ws, const QPoint &globalPos);
    void renameRequested(Workspace *ws);
    void detachRequested(Workspace *ws, const QPoint &globalPos);

protected:
    void paintEvent(QPaintEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dragLeaveEvent(QDragLeaveEvent *e) override;
    void enterEvent(QEnterEvent *e) override;
    void leaveEvent(QEvent *e) override;

private:
    QPointer<Workspace> m_ws;
    Qt::Orientation m_orient;
    bool m_current = false;
    bool m_hover = false;
    QPoint m_pressPos;
    bool m_pressed = false;
    QTimer *m_hoverSwitch;
};

// Зона приборной панели: снизу слева (основная, там «+»), снизу справа, справа сверху и справа снизу.
// Плитки переставляются и переносятся между зонами перетаскиванием.
class DockZone : public QWidget
{
    Q_OBJECT
public:
    DockZone(Workspace::Zone zone, Qt::Orientation o, bool withAdd, QWidget *parent, bool alignEnd = false);
    Workspace::Zone zone() const { return m_zone; }
    void setTiles(const QList<Workspace *> &list, Workspace *current);
    Workspace *workspaceAt(const QPoint &globalPos, QRect *tileRect = nullptr) const;
    QList<WorkspaceTile *> tiles() const { return m_tiles; }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

    static void setDragging(bool on); // во всех окнах пустые зоны раскрываются под бросок

signals:
    void dropped(const QString &workspaceId, Workspace::Zone zone, int index);
    void addRequested();
    void activated(Workspace *ws);
    void menuRequested(Workspace *ws, const QPoint &globalPos);
    void renameRequested(Workspace *ws);
    void detachRequested(Workspace *ws, const QPoint &globalPos);

protected:
    void paintEvent(QPaintEvent *e) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dragMoveEvent(QDragMoveEvent *e) override;
    void dragLeaveEvent(QDragLeaveEvent *e) override;
    void dropEvent(QDropEvent *e) override;

private:
    int indexAt(const QPoint &pos) const;
    void applyDragging(bool on);

    Workspace::Zone m_zone;
    Qt::Orientation m_orient;
    QBoxLayout *m_lay;
    QToolButton *m_add = nullptr;
    bool m_alignEnd = false; // плитки прижаты к концу (справа снизу)
    QList<WorkspaceTile *> m_tiles;
    int m_dropIndex = -1;
    bool m_dragging = false;
};
