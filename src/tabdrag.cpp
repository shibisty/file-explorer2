#include "tabdrag.h"

#include "i18n.h"
#include "mainwindow.h"
#include "pane.h"
#include "uiutil.h"

#include <QApplication>
#include <QCursor>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QRubberBand>
#include <QScreen>
#include <QTabBar>
#include <QTimer>
#include "workspace.h"

#ifdef Q_OS_WIN
#  include <windows.h>
#endif

namespace {

// Ярлычок вкладки под курсором
class Preview : public QWidget
{
public:
    Preview(const QIcon &icon, const QString &title)
        : QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowTransparentForInput)
        , m_icon(icon)
        , m_title(title)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TranslucentBackground);
        resize(260, 52);
    }
    void setHint(const QString &h)
    {
        if (h != m_hint) {
            m_hint = h;
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QPalette pal = palette();
        QColor bg = pal.color(QPalette::Window);
        bg.setAlpha(235);
        p.setPen(QPen(accentColor(), 1.5));
        p.setBrush(bg);
        p.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 6, 6);
        m_icon.paint(&p, QRect(10, 8, 18, 18));
        p.setPen(pal.color(QPalette::WindowText));
        QFont f = font();
        f.setBold(true);
        p.setFont(f);
        p.drawText(QRect(36, 6, width() - 44, 22), Qt::AlignVCenter | Qt::AlignLeft,
                   p.fontMetrics().elidedText(m_title, Qt::ElideRight, width() - 44));
        f.setBold(false);
        f.setPointSizeF(f.pointSizeF() * 0.9);
        p.setFont(f);
        p.setPen(pal.color(QPalette::PlaceholderText));
        p.drawText(QRect(36, 27, width() - 44, 20), Qt::AlignVCenter | Qt::AlignLeft, m_hint);
    }

private:
    QIcon m_icon;
    QString m_title, m_hint;
};

// Ловит мышь и клавиатуру на время переноса: исходная панель может скрыться
// (переключение рабочей области), а скрытый виджет теряет захват
class Grabber : public QWidget
{
public:
    Grabber()
        : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint)
    {
        setAttribute(Qt::WA_ShowWithoutActivating);
        setWindowOpacity(0.01);
        resize(1, 1);
    }

protected:
    bool event(QEvent *e) override
    {
        if (TabDrag::isActive() && TabDrag::handle(e))
            return true;
        return QWidget::event(e);
    }
};

struct Target
{
    enum Kind { None, TabRow, Center, Left, Right, Top, Bottom, NewWindow, Tile } kind = None;
    QPointer<Workspace> workspace;
    QPointer<Pane> pane;
    int index = -1;
    QRect rect; // подсветка в глобальных координатах
};

struct State
{
    QPointer<Pane> source;
    QPointer<QWidget> tab;
    QPointer<QWidget> grabber;
    Preview *preview = nullptr;
    QRubberBand *band = nullptr;
    Target target;
    bool wholePane = false;
    QTimer *hover = nullptr; // задержка над плиткой области — переключиться на неё
    QPointer<Workspace> hoverWs;
    QTimer *poll = nullptr;  // Windows: курсор и кнопку опрашиваем сами (см. begin)
    QPoint lastPos;
};

State *g = nullptr;

Target targetAt(const QPoint &pos)
{
    Target t;
    for (MainWindow *w : MainWindow::windowsByActivation()) {
        if (!w->isVisible() || w->isMinimized() || !w->frameGeometry().contains(pos))
            continue;
        QRect tile;
        if (Workspace *ws = w->workspaceTileAt(pos, &tile)) {
            t.kind = Target::Tile;
            t.workspace = ws;
            t.rect = tile;
            return t;
        }
        const QList<Pane *> panes = w->panes();
        for (Pane *p : panes) {
            const QRect row = p->tabRowGlobalRect();
            if (row.contains(pos)) {
                if (g->wholePane && p == g->source)
                    return t;
                t.kind = Target::TabRow;
                t.pane = p;
                QTabBar *bar = p->tabBar();
                int i = bar->tabAt(bar->mapFromGlobal(pos));
                if (i >= 0 && pos.x() > bar->mapToGlobal(bar->tabRect(i).center()).x())
                    ++i; // правая половина вкладки — ставим после неё
                t.index = i < 0 ? p->tabBar()->count() : i;
                t.rect = row;
                return t;
            }
            const QRect c = p->contentGlobalRect();
            if (!c.contains(pos))
                continue;
            t.pane = p;
            const bool alone = p == g->source && (g->source->count() == 1 || g->wholePane);
            if (panes.size() < MainWindow::maxPanes() && !alone) {
                const double fx = double(pos.x() - c.left()) / qMax(1, c.width());
                const double fy = double(pos.y() - c.top()) / qMax(1, c.height());
                const double dl = fx, dr = 1 - fx, dt = fy, db = 1 - fy;
                const double m = qMin(qMin(dl, dr), qMin(dt, db));
                if (m < 0.22) {
                    if (m == dl) {
                        t.kind = Target::Left;
                        t.rect = QRect(c.left(), c.top(), c.width() / 2, c.height());
                    } else if (m == dr) {
                        t.kind = Target::Right;
                        t.rect = QRect(c.left() + c.width() / 2, c.top(), c.width() - c.width() / 2, c.height());
                    } else if (m == dt) {
                        t.kind = Target::Top;
                        t.rect = QRect(c.left(), c.top(), c.width(), c.height() / 2);
                    } else {
                        t.kind = Target::Bottom;
                        t.rect = QRect(c.left(), c.top() + c.height() / 2, c.width(), c.height() - c.height() / 2);
                    }
                    return t;
                }
            }
            if (p != g->source) {
                t.kind = Target::Center;
                t.index = -1;
                t.rect = c;
            }
            return t;
        }
        return t; // над окном, но не над панелью (боковая панель, строка состояния…)
    }
    t.kind = Target::NewWindow;
    return t;
}

QString hintFor(const Target &t)
{
    switch (t.kind) {
    case Target::TabRow:
    case Target::Center: return L("Переместить в эту панель");
    case Target::Left:
    case Target::Right:
    case Target::Top:
    case Target::Bottom: return L("Новая панель рядом");
    case Target::NewWindow: return L("Новое окно");
    case Target::Tile: return t.workspace ? L("В область «%1»").arg(t.workspace->name) : QString();
    case Target::None: break;
    }
    return L("Esc — отмена");
}

void update(const QPoint &pos)
{
    g->target = targetAt(pos);
    // задержались над плиткой — показываем эту область, чтобы бросить в нужную панель
    Workspace *over = g->target.kind == Target::Tile ? g->target.workspace.data() : nullptr;
    if (over != g->hoverWs) {
        g->hoverWs = over;
        if (over)
            g->hover->start();
        else
            g->hover->stop();
    }
    g->preview->setHint(hintFor(g->target));
    g->preview->move(pos + QPoint(14, 12));
    if (g->target.rect.isValid()) {
        g->band->setGeometry(g->target.rect);
        g->band->show();
        g->preview->raise();
    } else {
        g->band->hide();
    }
}

void cleanupSource(Pane *src)
{
    if (!src || src->count() > 0)
        return;
    if (MainWindow *w = MainWindow::windowOf(src))
        w->paneEmptied(src);
}

// Все вкладки панели — в другую (порядок и текущая вкладка сохраняются)
void moveAll(Pane *src, Pane *dst, int index)
{
    QWidget *cur = src->widgetAt(src->currentIndex());
    if (index < 0)
        index = dst->count();
    while (src->count() > 0) {
        QWidget *w = src->takeTab(0);
        dst->insertWidget(w, index++, w == cur);
    }
}

void performPane(State st, const QPoint &pos)
{
    Pane *src = st.source;
    const Target t = st.target;
    if (!src || src->count() == 0)
        return;
    MainWindow *srcWin = MainWindow::windowOf(src);
    switch (t.kind) {
    case Target::None:
        return;
    case Target::TabRow:
    case Target::Center:
        if (!t.pane || t.pane == src)
            return;
        moveAll(src, t.pane, t.index);
        break;
    case Target::Left:
    case Target::Right:
    case Target::Top:
    case Target::Bottom: {
        MainWindow *dw = t.pane ? MainWindow::windowOf(t.pane) : nullptr;
        if (!dw || t.pane == src)
            return;
        const int side = t.kind == Target::Left ? 0 : t.kind == Target::Right ? 1 : t.kind == Target::Top ? 2 : 3;
        Pane *np = dw->insertPaneNear(t.pane, side);
        if (!np)
            return;
        moveAll(src, np, 0);
        dw->activateWindow();
        break;
    }
    case Target::Tile: {
        MainWindow *owner = nullptr;
        Workspace *ws = t.workspace ? MainWindow::findWorkspace(t.workspace->id, &owner) : nullptr;
        if (!ws || !owner || workspaceOf(src) == ws)
            return;
        Pane *dst = owner->appendPane(ws); // своей панелью, если есть место
        if (!dst)
            dst = owner->targetPaneOf(ws);
        if (!dst)
            return;
        moveAll(src, dst, -1);
        owner->switchToWorkspace(ws);
        owner->activateWindow();
        break;
    }
    case Target::NewWindow: {
        const QSize size = srcWin ? srcWin->size() * 0.8 : QSize(1000, 680);
        QRect geom(pos - QPoint(120, 20), size);
        if (QScreen *sc = QGuiApplication::screenAt(pos)) {
            const QRect a = sc->availableGeometry();
            geom.moveLeft(qBound(a.left(), geom.left(), qMax(a.left(), a.right() - geom.width())));
            geom.moveTop(qBound(a.top(), geom.top(), qMax(a.top(), a.bottom() - geom.height())));
        }
        QWidget *cur = src->widgetAt(src->currentIndex());
        QList<QWidget *> tabs;
        while (src->count() > 0)
            tabs << src->takeTab(0);
        MainWindow::createDetachedTabs(tabs, cur, geom);
        break;
    }
    }
    cleanupSource(src);
}

void perform(State st, const QPoint &pos)
{
    if (st.wholePane) {
        performPane(st, pos);
        return;
    }
    Pane *src = st.source;
    QWidget *tab = st.tab;
    const Target t = st.target;
    if (!src || !tab)
        return;
    const int from = src->indexOf(tab);
    if (from < 0)
        return;
    MainWindow *srcWin = MainWindow::windowOf(src);

    switch (t.kind) {
    case Target::None:
        return;
    case Target::TabRow:
    case Target::Center: {
        Pane *dst = t.pane;
        if (!dst)
            return;
        if (dst == src) {
            int to = t.index < 0 ? src->count() - 1 : t.index;
            if (to > from)
                --to; // индекс после удаления исходной
            src->tabBar()->moveTab(from, qBound(0, to, src->count() - 1));
            src->setCurrentIndex(src->indexOf(tab));
            return;
        }
        QWidget *w = src->takeTab(from);
        dst->insertWidget(w, t.index, true);
        if (MainWindow *dw = MainWindow::windowOf(dst))
            dw->activateWindow();
        cleanupSource(src);
        return;
    }
    case Target::Left:
    case Target::Right:
    case Target::Top:
    case Target::Bottom: {
        MainWindow *dw = t.pane ? MainWindow::windowOf(t.pane) : nullptr;
        if (!dw)
            return;
        const int side = t.kind == Target::Left ? 0 : t.kind == Target::Right ? 1 : t.kind == Target::Top ? 2 : 3;
        Pane *np = dw->insertPaneNear(t.pane, side);
        if (!np)
            return;
        QWidget *w = src->takeTab(src->indexOf(tab));
        np->insertWidget(w, -1, true);
        dw->activateWindow();
        cleanupSource(src);
        return;
    }
    case Target::Tile: {
        MainWindow *owner = nullptr;
        Workspace *ws = t.workspace ? MainWindow::findWorkspace(t.workspace->id, &owner) : nullptr;
        Pane *dst = owner ? owner->targetPaneOf(ws) : nullptr;
        if (!dst || dst == src)
            return;
        QWidget *w = src->takeTab(from);
        dst->insertWidget(w, -1, true);
        owner->switchToWorkspace(ws);
        owner->activateWindow();
        cleanupSource(src);
        return;
    }
    case Target::NewWindow: {
        const QSize size = srcWin ? srcWin->size() * 0.8 : QSize(1000, 680);
        QRect geom(pos - QPoint(120, 20), size);
        if (QScreen *sc = QGuiApplication::screenAt(pos)) {
            const QRect a = sc->availableGeometry();
            geom.moveLeft(qBound(a.left(), geom.left(), qMax(a.left(), a.right() - geom.width())));
            geom.moveTop(qBound(a.top(), geom.top(), qMax(a.top(), a.bottom() - geom.height())));
        }
        QWidget *w = src->takeTab(from);
        MainWindow::createDetached(w, geom);
        cleanupSource(src);
        return;
    }
    }
}

void finish(bool commit, const QPoint &pos)
{
    State st = *g;
    if (st.grabber) {
        st.grabber->releaseMouse();
        st.grabber->releaseKeyboard();
        st.grabber->hide();
        st.grabber->deleteLater(); // мы внутри его обработчика событий
    }
    delete st.preview;
    delete st.band;
    if (st.poll) {
        st.poll->stop();
        st.poll->deleteLater();
    }
    if (st.hover) {
        st.hover->stop();
        st.hover->deleteLater(); // может быть, мы внутри его срабатывания
    }
    delete g;
    g = nullptr;
    QApplication::restoreOverrideCursor();
    if (!commit)
        return;
    // Вне обработчика событий полосы вкладок: панели и окна могут исчезнуть
    QTimer::singleShot(0, qApp, [st, pos] { perform(st, pos); });
}

} // namespace

namespace TabDrag {

static void begin(Pane *source, QWidget *tab, bool wholePane, const QPoint &globalPos)
{
    if (g || !source || !tab)
        return;
    g = new State;
    g->source = source;
    g->tab = tab;
    g->wholePane = wholePane;
    g->grabber = new Grabber;
    g->hover = new QTimer;
    g->hover->setSingleShot(true);
    g->hover->setInterval(700);
    QObject::connect(g->hover, &QTimer::timeout, [] {
        if (!g || !g->hoverWs)
            return;
        MainWindow *owner = nullptr;
        if (Workspace *ws = MainWindow::findWorkspace(g->hoverWs->id, &owner))
            owner->switchToWorkspace(ws);
    });
    const int i = source->indexOf(tab);
    const QString title = wholePane ? L("Панель: вкладок %1").arg(source->count()) : source->tabBar()->tabText(i);
    g->preview = new Preview(source->tabBar()->tabIcon(i), title);
    g->band = new QRubberBand(QRubberBand::Rectangle);
    QApplication::setOverrideCursor(Qt::DragMoveCursor);
    g->grabber->move(globalPos + QPoint(-2, -2));
    g->grabber->show();
    g->grabber->grabMouse();
    g->grabber->grabKeyboard();
    g->preview->show();
    g->lastPos = globalPos;
    update(globalPos);
#ifdef Q_OS_WIN
    // В Windows захват мыши может остаться у окна, где нажали кнопку (особенно когда в окне
    // есть «родные» дочерние окна — встроенный браузер), и тогда ловушка не получает ни
    // движений, ни отпускания: вкладка просто выделяется. Поэтому положение курсора, левую
    // кнопку и Esc опрашиваем напрямую — так перенос работает при любом захвате.
    g->poll = new QTimer;
    g->poll->setInterval(15);
    QObject::connect(g->poll, &QTimer::timeout, [] {
        if (!g)
            return;
        const QPoint pos = QCursor::pos();
        if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
            finish(false, QPoint());
            return;
        }
        const int button = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
        if (!(GetAsyncKeyState(button) & 0x8000)) {
            g->target = targetAt(pos);
            finish(true, pos);
            return;
        }
        if (pos != g->lastPos) {
            g->lastPos = pos;
            update(pos);
        }
    });
    g->poll->start();
#endif
}

void start(Pane *source, QWidget *tab, const QPoint &globalPos)
{
    begin(source, tab, false, globalPos);
}

void startPane(Pane *source, const QPoint &globalPos)
{
    if (source && source->count() > 0)
        begin(source, source->widgetAt(source->currentIndex()), true, globalPos);
}

bool isActive() { return g != nullptr; }

bool handle(QEvent *e)
{
    if (!g)
        return false;
    switch (e->type()) {
    case QEvent::MouseMove:
        g->lastPos = static_cast<QMouseEvent *>(e)->globalPosition().toPoint();
        update(g->lastPos);
        return true;
    case QEvent::MouseButtonRelease: {
        auto *me = static_cast<QMouseEvent *>(e);
        if (me->button() == Qt::LeftButton) {
            const QPoint pos = me->globalPosition().toPoint();
            g->target = targetAt(pos);
            finish(true, pos);
        }
        return true;
    }
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
        return true;
    case QEvent::KeyPress:
        if (static_cast<QKeyEvent *>(e)->key() == Qt::Key_Escape)
            finish(false, QPoint());
        return true;
    default:
        return false;
    }
}

} // namespace TabDrag
