#include "workspacedock.h"
#include "uiscale.h"

#include "i18n.h"
#include "mainwindow.h"
#include "uiutil.h"

#include <QApplication>
#include <QBoxLayout>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDrag>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>

namespace {

class DockSignals : public QObject
{
    Q_OBJECT
public:
    static DockSignals *instance()
    {
        static DockSignals *s = new DockSignals;
        return s;
    }
signals:
    void draggingChanged(bool on);
};

// сторона квадрата плитки — из «Специальных возможностей»
static int tileSide() { return UiScale::current().tileSize; }

// Ячейки 2×2 внутри квадрата: 1 — один крупный значок, 2 — рядом или друг над другом,
// 3 — две сверху и одна снизу, 4 — сетка
QList<QRectF> cells(const QRectF &r, int n, bool stacked)
{
    const double gap = 2.5;
    const double hw = (r.width() - gap) / 2, hh = (r.height() - gap) / 2;
    const QRectF tl(r.left(), r.top(), hw, hh), tr(r.left() + hw + gap, r.top(), hw, hh);
    const QRectF bl(r.left(), r.top() + hh + gap, hw, hh), br(r.left() + hw + gap, r.top() + hh + gap, hw, hh);
    switch (n) {
    case 0:
    case 1: return {r};
    case 2:
        if (stacked)
            return {QRectF(r.left(), r.top(), r.width(), hh), QRectF(r.left(), r.top() + hh + gap, r.width(), hh)};
        return {QRectF(r.left(), r.top(), hw, r.height()), QRectF(r.left() + hw + gap, r.top(), hw, r.height())};
    case 3: return {tl, tr, QRectF(r.left(), r.top() + hh + gap, r.width(), hh)};
    default: return {tl, tr, bl, br};
    }
}

} // namespace

// ================================================================ плитка

WorkspaceTile::WorkspaceTile(Workspace *ws, Qt::Orientation o, QWidget *parent)
    : QWidget(parent)
    , m_ws(ws)
    , m_orient(o)
{
    setAcceptDrops(true);
    setAttribute(Qt::WA_Hover);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_hoverSwitch = new QTimer(this);
    m_hoverSwitch->setSingleShot(true);
    m_hoverSwitch->setInterval(650);
    connect(m_hoverSwitch, &QTimer::timeout, this, [this] {
        if (m_ws)
            emit activated(m_ws);
    });
    connect(ws, &Workspace::changed, this, [this] {
        update();
        if (m_ws)
            setToolTip(m_ws->tooltip());
    });
    setToolTip(ws->tooltip());
}

QSize WorkspaceTile::sizeHint() const
{
    // квадрат + место под полоску текущей области (снизу или слева)
    return m_orient == Qt::Horizontal ? QSize(tileSide() + 4, tileSide() + 6) : QSize(tileSide() + 8, tileSide() + 4);
}

void WorkspaceTile::setCurrent(bool on)
{
    if (m_current != on) {
        m_current = on;
        update();
    }
}

void WorkspaceTile::paintEvent(QPaintEvent *)
{
    if (!m_ws)
        return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette pal = palette();
    const QColor c = m_ws->color.isValid() ? m_ws->color : accentColor();

    // квадрат в цвете области; у текущей и под курсором — ярче
    const QRectF sq = m_orient == Qt::Horizontal ? QRectF((width() - tileSide()) / 2.0, 1, tileSide(), tileSide())
                                                 : QRectF(width() - tileSide() - 2, (height() - tileSide()) / 2.0, tileSide(), tileSide());
    QColor fill = c;
    if (!m_current)
        fill = m_hover ? c.lighter(112) : c;
    fill.setAlphaF(m_current ? 1.0 : (m_hover ? 0.92 : 0.78));
    p.setPen(m_current ? QPen(c.darker(135), 1.2) : Qt::NoPen);
    p.setBrush(fill);
    p.drawRoundedRect(sq, 8, 8);

    // индикатор текущей области — как у панели задач Windows
    if (m_current) {
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        if (m_orient == Qt::Horizontal)
            p.drawRoundedRect(QRectF(width() / 2.0 - 8, height() - 3.5, 16, 3), 1.5, 1.5);
        else
            p.drawRoundedRect(QRectF(0.5, height() / 2.0 - 8, 3, 16), 1.5, 1.5);
    }

    // до четырёх значков 2×2: по панелям, а если панель одна — по её вкладкам
    QList<QIcon> icons;
    QList<int> counts;
    const QList<Workspace::PaneInfo> info = m_ws->summary();
    if (info.size() > 1) {
        for (const auto &pi : info) {
            icons << pi.icon;
            counts << pi.tabs;
        }
    } else {
        icons = m_ws->tabIcons(4);
    }
    const QRectF inner = sq.adjusted(5, 5, -5, -5);
    const QList<QRectF> cs = cells(inner, int(qMin<qsizetype>(icons.size(), 4)), m_ws->twoStacked && info.size() == 2);
    QColor cellBg(255, 255, 255, 215);
    for (int i = 0; i < cs.size() && i < icons.size(); ++i) {
        const QRectF cell = cs[i];
        if (info.size() > 1 || icons.size() > 1) {
            p.setPen(Qt::NoPen);
            p.setBrush(cellBg);
            p.drawRoundedRect(cell, 3, 3);
        }
        const double s = qMin(qMin(cell.width(), cell.height()) - (icons.size() > 1 ? 3 : 0), icons.size() > 1 ? 13.0 : 22.0);
        if (!icons[i].isNull())
            icons[i].paint(&p, QRectF(cell.center().x() - s / 2, cell.center().y() - s / 2, s, s).toRect());
    }

    // всего вкладок, если не все видны значками
    const int total = m_ws->tabCount();
    if (total > int(cs.size())) {
        QFont f = font();
        f.setPixelSize(9);
        f.setBold(true);
        p.setFont(f);
        const QString t = total > 99 ? QStringLiteral("99+") : QString::number(total);
        const double w = qMax(13.0, double(p.fontMetrics().horizontalAdvance(t)) + 6);
        const QRectF b(sq.right() - w + 3, sq.top() - 3, w, 13);
        p.setPen(QPen(pal.color(QPalette::Window), 1.5));
        p.setBrush(c.darker(150));
        p.drawRoundedRect(b, 6.5, 6.5);
        p.setPen(Qt::white);
        p.drawText(b, Qt::AlignCenter, t);
    }
    Q_UNUSED(counts)
}

void WorkspaceTile::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton) {
        m_pressed = true;
        m_pressPos = e->position().toPoint();
    }
    QWidget::mousePressEvent(e);
}

void WorkspaceTile::mouseMoveEvent(QMouseEvent *e)
{
    if (!m_pressed || !m_ws || (e->position().toPoint() - m_pressPos).manhattanLength() < QApplication::startDragDistance())
        return;
    m_pressed = false;
    auto *mime = new QMimeData;
    mime->setData(QString::fromLatin1(kMime), m_ws->id.toUtf8());
    auto *drag = new QDrag(this);
    drag->setMimeData(mime);
    drag->setPixmap(grab());
    drag->setHotSpot(m_pressPos);
    QPointer<Workspace> ws = m_ws;
    QPointer<WorkspaceTile> self(this);
    DockZone::setDragging(true);
    const Qt::DropAction res = drag->exec(Qt::MoveAction);
    DockZone::setDragging(false);
    if (res == Qt::IgnoreAction && ws) {
        // брошено вне окон программы — область уходит в новое окно
        const QPoint pos = QCursor::pos();
        bool overWindow = false;
        for (MainWindow *w : MainWindow::windowsByActivation())
            overWindow = overWindow || (w->isVisible() && w->frameGeometry().contains(pos));
        if (!overWindow && self)
            emit detachRequested(ws, pos);
    }
}

void WorkspaceTile::mouseReleaseEvent(QMouseEvent *e)
{
    if (m_pressed && e->button() == Qt::LeftButton && m_ws)
        emit activated(m_ws);
    m_pressed = false;
    if (e->button() == Qt::MiddleButton && m_ws)
        emit menuRequested(m_ws, e->globalPosition().toPoint());
}

void WorkspaceTile::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && m_ws)
        emit renameRequested(m_ws);
}

void WorkspaceTile::contextMenuEvent(QContextMenuEvent *e)
{
    if (m_ws)
        emit menuRequested(m_ws, e->globalPos());
}

// Файлы, перетаскиваемые над плиткой, — через мгновение область открывается (как на панели задач)
void WorkspaceTile::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->mimeData()->hasUrls()) {
        m_hoverSwitch->start();
        e->acceptProposedAction();
        return;
    }
    e->ignore(); // перестановка плиток — забота зоны
}

void WorkspaceTile::dragLeaveEvent(QDragLeaveEvent *)
{
    m_hoverSwitch->stop();
}

void WorkspaceTile::enterEvent(QEnterEvent *)
{
    m_hover = true;
    update();
}

void WorkspaceTile::leaveEvent(QEvent *)
{
    m_hover = false;
    update();
}

// ================================================================ зона

DockZone::DockZone(Workspace::Zone zone, Qt::Orientation o, bool withAdd, QWidget *parent, bool alignEnd)
    : QWidget(parent)
    , m_zone(zone)
    , m_orient(o)
    , m_alignEnd(alignEnd)
{
    setAcceptDrops(true);
    m_lay = new QBoxLayout(o == Qt::Horizontal ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom, this);
    m_lay->setContentsMargins(3, 2, 3, 2);
    m_lay->setSpacing(3);
    if (withAdd) {
        m_add = new QToolButton(this);
        m_add->setIcon(glyphIcon(0xE710, QStyle::SP_FileDialogNewFolder));
        m_add->setText(QStringLiteral("+"));
        m_add->setAutoRaise(true);
        m_add->setFocusPolicy(Qt::NoFocus);
        m_add->setToolTip(L("Новая рабочая область (Ctrl+Alt+N)"));
        m_add->setFixedSize(30, tileSide());
        connect(m_add, &QToolButton::clicked, this, &DockZone::addRequested);
        m_lay->addWidget(m_add);
    }
    if (m_alignEnd)
        m_lay->insertStretch(0, 1);
    else
        m_lay->addStretch(1);
    setSizePolicy(o == Qt::Horizontal ? QSizePolicy::Preferred : QSizePolicy::Fixed,
                  o == Qt::Horizontal ? QSizePolicy::Fixed : QSizePolicy::Preferred);
    connect(DockSignals::instance(), &DockSignals::draggingChanged, this, &DockZone::applyDragging);
    connect(UiScale::notifier(), &UiScale::Notifier::changed, this, [this] {
        if (m_add)
            m_add->setFixedSize(30, tileSide());
        updateGeometry();
    });
}

void DockZone::setDragging(bool on)
{
    emit DockSignals::instance()->draggingChanged(on);
}

void DockZone::applyDragging(bool on)
{
    m_dragging = on;
    updateGeometry();
    update();
}

QSize DockZone::sizeHint() const
{
    const int thick = m_orient == Qt::Horizontal ? tileSide() + 10 : tileSide() + 14;
    if (m_tiles.isEmpty() && !m_add) {
        // пустая зона — не занимает места, а во время перетаскивания — место под бросок
        if (!m_dragging)
            return m_orient == Qt::Horizontal ? QSize(0, thick) : QSize(0, 0);
        return m_orient == Qt::Horizontal ? QSize(64, thick) : QSize(thick, 64);
    }
    if (m_orient == Qt::Horizontal)
        return QSize(QWidget::sizeHint().width(), thick);
    return QSize(thick, QWidget::sizeHint().height());
}

QSize DockZone::minimumSizeHint() const
{
    const QSize s = sizeHint();
    return m_orient == Qt::Horizontal ? QSize(qMin(s.width(), m_add ? 40 : s.width()), s.height()) : QSize(s.width(), 0);
}

void DockZone::setTiles(const QList<Workspace *> &list, Workspace *current)
{
    // Плитки пересоздаём: их мало, а порядок и зоны меняются
    for (WorkspaceTile *t : std::as_const(m_tiles))
        t->deleteLater();
    m_tiles.clear();
    const int base = (m_add ? 1 : 0) + (m_alignEnd ? 1 : 0);
    for (int i = 0; i < list.size(); ++i) {
        auto *t = new WorkspaceTile(list[i], m_orient, this);
        t->setCurrent(list[i] == current);
        connect(t, &WorkspaceTile::activated, this, &DockZone::activated);
        connect(t, &WorkspaceTile::menuRequested, this, &DockZone::menuRequested);
        connect(t, &WorkspaceTile::renameRequested, this, &DockZone::renameRequested);
        connect(t, &WorkspaceTile::detachRequested, this, &DockZone::detachRequested);
        m_lay->insertWidget(base + i, t, 0, m_orient == Qt::Horizontal ? Qt::AlignVCenter : Qt::AlignHCenter);
        m_tiles << t;
    }
    updateGeometry();
    update();
}

Workspace *DockZone::workspaceAt(const QPoint &globalPos, QRect *tileRect) const
{
    for (WorkspaceTile *t : m_tiles) {
        const QRect r(t->mapToGlobal(QPoint(0, 0)), t->size());
        if (t->isVisible() && r.contains(globalPos)) {
            if (tileRect)
                *tileRect = r;
            return t->workspace();
        }
    }
    return nullptr;
}

int DockZone::indexAt(const QPoint &pos) const
{
    for (int i = 0; i < m_tiles.size(); ++i) {
        const QRect g = m_tiles[i]->geometry();
        const int mid = m_orient == Qt::Horizontal ? g.center().x() : g.center().y();
        const int v = m_orient == Qt::Horizontal ? pos.x() : pos.y();
        if (v < mid)
            return i;
    }
    return int(m_tiles.size());
}

void DockZone::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette pal = palette();
    if (m_dragging && (m_tiles.isEmpty() || m_dropIndex >= 0)) {
        QColor c = accentColor();
        c.setAlphaF(m_dropIndex >= 0 ? 0.18 : 0.07);
        p.setBrush(c);
        QPen pen(accentColor(), 1, Qt::DashLine);
        p.setPen(pen);
        p.drawRoundedRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5), 6, 6);
        if (m_tiles.isEmpty() && !m_add) {
            QFont f = font();
            f.setPointSizeF(f.pointSizeF() * 0.85);
            p.setFont(f);
            p.setPen(pal.color(QPalette::PlaceholderText));
            p.drawText(rect().adjusted(2, 2, -2, -2), Qt::AlignCenter | Qt::TextWordWrap, QStringLiteral("+"));
        }
    }
    if (m_dropIndex >= 0) {
        // куда встанет плитка
        int at;
        if (m_dropIndex < m_tiles.size()) {
            const QRect g = m_tiles[m_dropIndex]->geometry();
            at = m_orient == Qt::Horizontal ? g.left() - 3 : g.top() - 3;
        } else if (!m_tiles.isEmpty()) {
            const QRect g = m_tiles.last()->geometry();
            at = m_orient == Qt::Horizontal ? g.right() + 3 : g.bottom() + 3;
        } else {
            at = m_orient == Qt::Horizontal ? (m_add ? m_add->geometry().right() + 4 : 6) : 6;
        }
        p.setPen(Qt::NoPen);
        p.setBrush(accentColor());
        if (m_orient == Qt::Horizontal)
            p.drawRoundedRect(QRectF(at - 1.5, 4, 3, height() - 8), 1.5, 1.5);
        else
            p.drawRoundedRect(QRectF(4, at - 1.5, width() - 8, 3), 1.5, 1.5);
    }
}

void DockZone::dragEnterEvent(QDragEnterEvent *e)
{
    if (!e->mimeData()->hasFormat(QString::fromLatin1(WorkspaceTile::kMime))) {
        e->ignore();
        return;
    }
    e->acceptProposedAction();
    m_dropIndex = indexAt(e->position().toPoint());
    update();
}

void DockZone::dragMoveEvent(QDragMoveEvent *e)
{
    if (!e->mimeData()->hasFormat(QString::fromLatin1(WorkspaceTile::kMime))) {
        e->ignore();
        return;
    }
    e->acceptProposedAction();
    const int i = indexAt(e->position().toPoint());
    if (i != m_dropIndex) {
        m_dropIndex = i;
        update();
    }
}

void DockZone::dragLeaveEvent(QDragLeaveEvent *)
{
    m_dropIndex = -1;
    update();
}

void DockZone::dropEvent(QDropEvent *e)
{
    const QByteArray id = e->mimeData()->data(QString::fromLatin1(WorkspaceTile::kMime));
    const int index = indexAt(e->position().toPoint());
    m_dropIndex = -1;
    update();
    if (id.isEmpty())
        return;
    e->setDropAction(Qt::MoveAction);
    e->accept();
    // Обработка — после завершения QDrag::exec
    const QString wid = QString::fromUtf8(id);
    const Workspace::Zone z = m_zone;
    QTimer::singleShot(0, this, [this, wid, z, index] { emit dropped(wid, z, index); });
}

#include "workspacedock.moc"
