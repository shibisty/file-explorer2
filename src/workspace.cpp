#include "workspace.h"

#include "browserview.h"
#include "folderview.h"
#include "i18n.h"
#include "pane.h"

#include <QDataStream>
#include <QMouseEvent>
#include <QPainter>
#include "uiutil.h"
#include <QIODevice>
#include <QSplitter>
#include <QTabBar>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>

namespace {
// Ручка между панелями: хватаем и тянем мышью; под курсором подсвечивается акцентным цветом
class GripHandle : public QSplitterHandle
{
public:
    GripHandle(Qt::Orientation o, QSplitter *parent) : QSplitterHandle(o, parent)
    {
        setAttribute(Qt::WA_Hover);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool hot = underMouse() || m_down;
        QColor c = hot ? accentColor() : palette().color(QPalette::Mid);
        if (!hot)
            c.setAlphaF(0.55);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        const QRectF r = rect();
        if (orientation() == Qt::Horizontal) {
            // вертикальная ручка: полоска при наведении, иначе три точки посередине
            if (hot)
                p.drawRoundedRect(QRectF(r.center().x() - 1.5, r.top() + 4, 3, r.height() - 8), 1.5, 1.5);
            else
                for (int i = -1; i <= 1; ++i)
                    p.drawEllipse(QPointF(r.center().x(), r.center().y() + i * 6), 1.3, 1.3);
        } else {
            if (hot)
                p.drawRoundedRect(QRectF(r.left() + 4, r.center().y() - 1.5, r.width() - 8, 3), 1.5, 1.5);
            else
                for (int i = -1; i <= 1; ++i)
                    p.drawEllipse(QPointF(r.center().x() + i * 6, r.center().y()), 1.3, 1.3);
        }
    }
    void mousePressEvent(QMouseEvent *e) override
    {
        m_down = true;
        update();
        QSplitterHandle::mousePressEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        m_down = false;
        update();
        QSplitterHandle::mouseReleaseEvent(e);
    }
    bool event(QEvent *e) override
    {
        if (e->type() == QEvent::HoverEnter || e->type() == QEvent::HoverLeave)
            update();
        return QSplitterHandle::event(e);
    }

private:
    bool m_down = false;
};

class GripSplitter : public QSplitter
{
public:
    GripSplitter(Qt::Orientation o, QWidget *parent) : QSplitter(o, parent) {}

protected:
    QSplitterHandle *createHandle() override { return new GripHandle(orientation(), this); }
};
} // namespace

Workspace::Workspace(const QString &wid, QWidget *parent)
    : QWidget(parent)
    , id(wid.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : wid)
{
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    rows = new GripSplitter(Qt::Vertical, this);
    rows->setChildrenCollapsible(false);
    rows->setHandleWidth(7); // удобно хватать мышью: размеры панелей меняются перетаскиванием
    for (QSplitter *&r : row) {
        r = new GripSplitter(Qt::Horizontal, rows);
        r->setChildrenCollapsible(false);
        r->setHandleWidth(7);
        rows->addWidget(r);
    }
    lay->addWidget(rows);

    m_changeTimer = new QTimer(this);
    m_changeTimer->setSingleShot(true);
    m_changeTimer->setInterval(60);
    connect(m_changeTimer, &QTimer::timeout, this, &Workspace::changed);
}

void Workspace::relayout()
{
    const int n = panes.size();
    QList<Pane *> top, bottom;
    if (n == 1) {
        top = {panes[0]};
    } else if (n == 2) {
        if (twoStacked) {
            top = {panes[0]};
            bottom = {panes[1]};
        } else {
            top = {panes[0], panes[1]};
        }
    } else if (n > 2) {
        top = {panes[0], panes[1]};
        bottom = panes.mid(2);
    }
    for (int i = 0; i < top.size(); ++i)
        row[0]->insertWidget(i, top[i]);
    for (int i = 0; i < bottom.size(); ++i)
        row[1]->insertWidget(i, bottom[i]);
    for (Pane *p : std::as_const(panes))
        p->show();
    row[1]->setVisible(!bottom.isEmpty());
    row[0]->setSizes(QList<int>(qMax(1, int(top.size())), 1000));
    if (!bottom.isEmpty())
        row[1]->setSizes(QList<int>(bottom.size(), 1000));
    rows->setSizes({1000, bottom.isEmpty() ? 0 : 1000});
    notifyChanged();
}

QByteArray Workspace::saveSplitters() const
{
    QByteArray out;
    QDataStream ds(&out, QIODevice::WriteOnly);
    ds << rows->saveState() << row[0]->saveState() << row[1]->saveState();
    return out;
}

void Workspace::restoreSplitters(const QByteArray &state)
{
    if (state.isEmpty())
        return;
    QDataStream ds(state);
    QByteArray a, b, c;
    ds >> a >> b >> c;
    if (ds.status() != QDataStream::Ok)
        return;
    // Строки, которых нет на экране, не трогаем — иначе пустая строка займёт место
    if (row[1]->isVisibleTo(this) || panes.size() <= 2)
        rows->restoreState(a);
    row[0]->restoreState(b);
    row[1]->restoreState(c);
    if (!row[1]->isVisibleTo(this) && panes.size() > 0)
        rows->setSizes({1000, 0});
}

QList<Workspace::PaneInfo> Workspace::summary() const
{
    QList<PaneInfo> out;
    for (Pane *p : panes) {
        PaneInfo pi;
        pi.tabs = p->count();
        const int i = p->currentIndex();
        if (i >= 0)
            pi.icon = p->tabBar()->tabIcon(i);
        out << pi;
    }
    return out;
}

QList<QIcon> Workspace::tabIcons(int max) const
{
    QList<QIcon> out;
    for (Pane *p : panes) {
        const int n = p->count(), cur = qMax(0, p->currentIndex());
        for (int k = 0; k < n && out.size() < max; ++k)
            out << p->tabBar()->tabIcon((cur + k) % n);
    }
    return out;
}

int Workspace::tabCount() const
{
    int n = 0;
    for (Pane *p : panes)
        n += p->count();
    return n;
}

QString Workspace::tooltip() const
{
    QStringList lines{QStringLiteral("<b>%1</b>").arg(name.toHtmlEscaped())};
    int k = 1;
    for (Pane *p : panes) {
        QStringList titles;
        for (int i = 0; i < p->count(); ++i)
            titles << p->tabBar()->tabText(i).toHtmlEscaped();
        lines << QStringLiteral("%1 %2: %3").arg(L("Панель")).arg(k++).arg(titles.join(QStringLiteral(", ")));
    }
    return lines.join(QStringLiteral("<br>"));
}

QList<QColor> Workspace::palette()
{
    // первым — акцентный цвет системы
    const QColor accent = accentColor();
    QList<QColor> list{QColor(0x3b82f6), QColor(0x22c55e), QColor(0xf97316), QColor(0xa855f7),
            QColor(0xef4444), QColor(0x14b8a6), QColor(0xeab308), QColor(0xec4899)};
    if (accent.isValid() && !list.contains(accent)) {
        list.removeFirst();
        list.prepend(accent);
    }
    return list;
}

QColor Workspace::paletteColor(int i)
{
    const QList<QColor> p = palette();
    return p[((i % p.size()) + p.size()) % p.size()];
}

void Workspace::notifyChanged()
{
    m_changeTimer->start();
}

Workspace *workspaceOf(const QWidget *w)
{
    for (const QWidget *p = w; p; p = p->parentWidget()) {
        if (auto *ws = qobject_cast<const Workspace *>(p))
            return const_cast<Workspace *>(ws);
    }
    return nullptr;
}
