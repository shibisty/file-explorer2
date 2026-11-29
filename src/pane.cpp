#include "pane.h"

#include "browserview.h"
#include "folderview.h"
#include "tabdrag.h"
#include "i18n.h"
#include "uiutil.h"
#include "vfsmanager.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QDropEvent>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

Pane::Pane(ThumbnailCache *thumbs, QWidget *parent)
    : QFrame(parent)
    , m_thumbs(thumbs)
{
    setObjectName(QStringLiteral("Pane"));
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(2, 2, 2, 2);

    m_tabs = new QTabWidget(this);
    m_tabs->setDocumentMode(true);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setElideMode(Qt::ElideRight);
    m_tabs->setUsesScrollButtons(true);
    m_tabs->tabBar()->setExpanding(false);
    m_tabs->tabBar()->setAcceptDrops(true);
    m_tabs->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tabs->tabBar()->installEventFilter(this);
    connect(m_tabs->tabBar(), &QWidget::customContextMenuRequested, this, &Pane::showTabMenu);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &Pane::closeTab);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this] {
        if (FolderView *v = current())
            emit currentViewChanged(v);
        emit tabsChanged();
    });
    connect(m_tabs->tabBar(), &QTabBar::tabMoved, this, &Pane::tabsChanged);

    auto *plus = new QToolButton(m_tabs);
    plus->setIcon(glyphIcon(0xE710, QStyle::SP_FileDialogNewFolder));
    plus->setText(QStringLiteral("+"));
    plus->setAutoRaise(true);
    plus->setFocusPolicy(Qt::NoFocus);
    plus->setToolTip(L("Новая вкладка (Ctrl+T)"));
    connect(plus, &QToolButton::clicked, this, [this] {
        FolderView *c = current();
        addTab(c ? c->currentPath() : QDir::homePath(), true, c ? int(c->viewMode()) : -1);
    });
    m_tabs->setCornerWidget(plus, Qt::TopRightCorner);
    lay->addWidget(m_tabs);
    setHighlighted(false);
}

FolderView *Pane::addTab(const QString &path, bool makeCurrent, int viewMode)
{
    auto *v = new FolderView(m_thumbs, m_tabs);
    if (viewMode >= 0)
        v->setViewMode(FolderView::ViewMode(viewMode));
    emit viewCreated(v); // главное окно подключает действия и сигналы до первой навигации
    connectView(v);

    const int at = m_tabs->currentIndex() + 1;
    m_tabs->insertTab(at, v, QString());
    v->navigate(path, false);
    updateTab(v);
    if (makeCurrent) {
        m_tabs->setCurrentIndex(at);
        QTimer::singleShot(0, v, [v] { v->focusView(); });
    }
    return v;
}

void Pane::connectView(FolderView *v)
{
    connect(v, &FolderView::pathChanged, this, [this, v] { updateTab(v); });
    connect(v, &FolderView::openInNewTab, this, [this, v](const QString &p) { addTab(p, false, int(v->viewMode())); });
    connect(v, &FolderView::openWebRequested, this, [this](const QString &url, const QString &file) { addBrowserTab(url, true, file); });
}

FolderView *Pane::current() const
{
    return qobject_cast<FolderView *>(m_tabs->currentWidget());
}

QList<FolderView *> Pane::views() const
{
    QList<FolderView *> out;
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto *v = qobject_cast<FolderView *>(m_tabs->widget(i)))
            out << v;
    }
    return out;
}

int Pane::count() const { return m_tabs->count(); }
int Pane::currentIndex() const { return m_tabs->currentIndex(); }
void Pane::setCurrentIndex(int i) { m_tabs->setCurrentIndex(i); }

void Pane::closeTab(int index)
{
    if (index < 0 || index >= m_tabs->count())
        return;
    if (m_tabs->count() == 1) {
        emit lastTabCloseRequested(this);
        return;
    }
    QWidget *w = m_tabs->widget(index);
    m_tabs->removeTab(index);
    w->deleteLater();
    emit tabsChanged();
    focusCurrent();
}

void Pane::focusCurrent()
{
    if (FolderView *v = current())
        v->focusView();
    else if (auto *b = qobject_cast<BrowserView *>(m_tabs->currentWidget()))
        b->focusPage();
}

void Pane::closeCurrentTab()
{
    closeTab(m_tabs->currentIndex());
}

void Pane::nextTab(int step)
{
    const int n = m_tabs->count();
    if (n > 1)
        m_tabs->setCurrentIndex((m_tabs->currentIndex() + step + n) % n);
    focusCurrent();
}

BrowserView *Pane::addBrowserTab(const QString &url, bool makeCurrent, const QString &boundFile)
{
    auto *b = new BrowserView(url);
    if (!boundFile.isEmpty())
        b->setBoundFile(boundFile);
    adoptBrowser(b, makeCurrent);
    return b;
}

void Pane::connectBrowser(BrowserView *b)
{
    emit browserCreated(b);
    connect(b, &BrowserView::titleChanged, this, [this, b] { updateBrowserTab(b); });
    connect(b, &BrowserView::iconChanged, this, [this, b] { updateBrowserTab(b); });
    connect(b, &BrowserView::urlChanged, this, [this, b] { updateBrowserTab(b); });
    connect(b, &BrowserView::closeRequested, this, [this, b] {
        const int i = m_tabs->indexOf(b);
        if (i >= 0)
            closeTab(i);
    });
    connect(b, &BrowserView::newTabRequested, this, [this] { addBrowserTab(); });
    connect(b, &BrowserView::nextTabRequested, this, [this](int step) { nextTab(step); });
    connect(b, &BrowserView::newViewRequested, this, [this](BrowserView *nv) { adoptBrowser(nv, true); });
}

void Pane::adoptBrowser(BrowserView *b, bool makeCurrent)
{
    connectBrowser(b);
    const int at = m_tabs->currentIndex() + 1;
    m_tabs->insertTab(at, b, b->icon(), QString());
    updateBrowserTab(b);
    if (makeCurrent) {
        m_tabs->setCurrentIndex(at);
        QTimer::singleShot(0, b, [b] {
            if (b->url().isEmpty() || b->url() == BrowserView::startPageUrl())
                b->focusAddress();
            else
                b->focusPage();
        });
    }
}

QList<BrowserView *> Pane::browsers() const
{
    QList<BrowserView *> out;
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto *b = qobject_cast<BrowserView *>(m_tabs->widget(i)))
            out << b;
    }
    return out;
}

void Pane::updateBrowserTab(BrowserView *b)
{
    const int i = m_tabs->indexOf(b);
    if (i < 0)
        return;
    QString text = b->title();
    if (text.size() > 28)
        text = text.left(26) + QStringLiteral("…");
    m_tabs->setTabText(i, text);
    m_tabs->setTabToolTip(i, b->title() + QStringLiteral("\n") + b->url());
    m_tabs->setTabIcon(i, b->icon());
    emit tabsChanged();
}

int Pane::addWidgetTab(QWidget *w, const QString &title, const QIcon &icon)
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (m_tabs->widget(i)->objectName() == w->objectName() && !w->objectName().isEmpty()) {
            // Такая вкладка уже есть — показываем её
            w->deleteLater();
            m_tabs->setCurrentIndex(i);
            return i;
        }
    }
    const int at = m_tabs->currentIndex() + 1;
    m_tabs->insertTab(at, w, icon, title);
    m_tabs->setCurrentIndex(at);
    emit tabsChanged();
    return at;
}

QWidget *Pane::currentWidget() const
{
    return m_tabs->currentWidget();
}

QWidget *Pane::takeTab(int index)
{
    QWidget *w = m_tabs->widget(index);
    if (!w)
        return nullptr;
    w->setProperty("explorer2TabTitle", m_tabs->tabText(index));
    w->setProperty("explorer2TabIcon", QVariant::fromValue(m_tabs->tabIcon(index)));
    if (auto *b = qobject_cast<BrowserView *>(w))
        b->parkNative(); // окно страницы не должно погибнуть вместе со старым родителем
    disconnect(w, nullptr, this, nullptr);
    m_tabs->removeTab(index);
    w->hide();
    w->setParent(nullptr);
    emit widgetTaken(w);
    emit tabsChanged();
    return w;
}

int Pane::insertWidget(QWidget *w, int index, bool makeCurrent)
{
    if (index < 0 || index > m_tabs->count())
        index = m_tabs->count();
    if (auto *v = qobject_cast<FolderView *>(w)) {
        emit viewAdopted(v);
        connectView(v);
        m_tabs->insertTab(index, v, v->icon(), QString());
        updateTab(v);
    } else if (auto *b = qobject_cast<BrowserView *>(w)) {
        connectBrowser(b);
        m_tabs->insertTab(index, b, b->icon(), QString());
        updateBrowserTab(b);
    } else {
        m_tabs->insertTab(index, w, w->property("explorer2TabIcon").value<QIcon>(), w->property("explorer2TabTitle").toString());
        emit widgetAdopted(w);
    }
    if (makeCurrent) {
        m_tabs->setCurrentIndex(index);
        if (auto *v = qobject_cast<FolderView *>(w))
            emit currentViewChanged(v);
        QTimer::singleShot(0, this, [this] { focusCurrent(); });
    }
    return index;
}

QWidget *Pane::widgetAt(int index) const { return m_tabs->widget(index); }
int Pane::indexOf(QWidget *w) const { return m_tabs->indexOf(w); }
QTabBar *Pane::tabBar() const { return m_tabs->tabBar(); }

QRect Pane::tabRowGlobalRect() const
{
    QTabBar *bar = m_tabs->tabBar();
    const QPoint tl = m_tabs->mapToGlobal(QPoint(0, 0));
    return QRect(tl.x(), bar->mapToGlobal(QPoint(0, 0)).y(), m_tabs->width(), bar->height());
}

QRect Pane::contentGlobalRect() const
{
    const QRect row = tabRowGlobalRect();
    const QRect all(m_tabs->mapToGlobal(QPoint(0, 0)), m_tabs->size());
    return QRect(all.left(), row.bottom() + 1, all.width(), all.bottom() - row.bottom());
}

void Pane::setHighlighted(bool on)
{
    if (m_highlighted != on) {
        m_highlighted = on;
        update();
    }
}

// Рамка активной панели — акцентным цветом системы (без таблицы стилей, чтобы не ломать стиль ОС)
void Pane::paintEvent(QPaintEvent *e)
{
    QFrame::paintEvent(e);
    if (!m_highlighted)
        return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(accentColor(), 2));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 4, 4);
}

void Pane::updateTab(FolderView *v)
{
    const int i = m_tabs->indexOf(v);
    if (i < 0)
        return;
    QString text = v->title();
    if (text.size() > 28)
        text = text.left(26) + QStringLiteral("…");
    m_tabs->setTabText(i, text);
    m_tabs->setTabToolTip(i, v->currentPath().isEmpty() ? v->title() : VfsManager::instance()->displayPath(v->currentPath()));
    m_tabs->setTabIcon(i, v->icon());
    emit tabsChanged();
}

void Pane::showTabMenu(const QPoint &pos)
{
    const int i = m_tabs->tabBar()->tabAt(pos);
    QMenu menu(this);
    menu.addAction(L("Новая вкладка\tCtrl+T"), this, [this] {
        FolderView *c = current();
        addTab(c ? c->currentPath() : QDir::homePath());
    });
    menu.addAction(L("Новая вкладка браузера"), this, [this] { addBrowserTab(); });
    if (i >= 0) {
        QWidget *w = m_tabs->widget(i);
        if (auto *v = qobject_cast<FolderView *>(w))
            menu.addAction(L("Дублировать вкладку"), this, [this, v] { addTab(v->currentPath(), true, int(v->viewMode())); });
        if (auto *b = qobject_cast<BrowserView *>(w)) {
            menu.addAction(L("Дублировать вкладку"), this, [this, b] { addBrowserTab(b->url(), true, b->boundFile()); });
            menu.addAction(L("Обновить"), b, &BrowserView::reload);
        }
        auto *v = w;
        menu.addSeparator();
        menu.addAction(L("Закрыть вкладку\tCtrl+W"), this, [this, v] { closeTab(m_tabs->indexOf(v)); });
        menu.addAction(L("Закрыть другие вкладки"), this, [this, v] {
            for (int k = m_tabs->count() - 1; k >= 0; --k) {
                if (m_tabs->widget(k) != v)
                    closeTab(k);
            }
        })->setEnabled(m_tabs->count() > 1);
    }
    menu.exec(m_tabs->tabBar()->mapToGlobal(pos));
}

bool Pane::eventFilter(QObject *obj, QEvent *e)
{
    QTabBar *bar = m_tabs->tabBar();
    if (obj != bar)
        return QFrame::eventFilter(obj, e);

    if (m_synthRelease)
        return false; // своё «отпускание» для QTabBar — пропускаем
    if (TabDrag::isActive())
        return false; // перенос идёт: мышь и клавиатура у «ловушки» TabDrag

    switch (e->type()) {
    case QEvent::MouseButtonPress: {
        auto *me = static_cast<QMouseEvent *>(e);
        m_pressed = me->button() == Qt::LeftButton && bar->tabAt(me->position().toPoint()) >= 0;
        m_pressedEmpty = me->button() == Qt::LeftButton && bar->tabAt(me->position().toPoint()) < 0;
        m_pressPos = me->position().toPoint();
        break;
    }
    case QEvent::MouseMove: {
        auto *me = static_cast<QMouseEvent *>(e);
        if (m_pressedEmpty && (me->buttons() & Qt::LeftButton)
            && (me->position().toPoint() - m_pressPos).manhattanLength() > QApplication::startDragDistance() * 2) {
            // за пустое место строки вкладок — переносим всю панель
            m_pressedEmpty = false;
            TabDrag::startPane(this, me->globalPosition().toPoint());
            return true;
        }
        // Вкладку утащили за пределы полосы вкладок — переносим в другую панель или окно
        if (!m_pressed || !(me->buttons() & Qt::LeftButton))
            break;
        const QPoint p = me->position().toPoint();
        // вдоль строки вкладок — обычная перестановка, в стороны — перенос
        const QRect zone(-bar->x() - 40, -24, m_tabs->width() + 80, bar->height() + 48);
        if (zone.contains(p))
            break;
        m_pressed = false;
        const int index = m_tabs->currentIndex();
        if (index < 0)
            break;
        // QTabBar сам двигает вкладку внутри полосы — завершаем это «отпусканием»
        QMouseEvent rel(QEvent::MouseButtonRelease, p, me->globalPosition(), Qt::LeftButton, Qt::NoButton, me->modifiers());
        m_synthRelease = true;
        QCoreApplication::sendEvent(bar, &rel);
        m_synthRelease = false;
        TabDrag::start(this, m_tabs->widget(index), me->globalPosition().toPoint());
        return true;
    }
    case QEvent::MouseButtonRelease: {
        auto *me = static_cast<QMouseEvent *>(e);
        m_pressed = false;
        m_pressedEmpty = false;
        if (me->button() == Qt::MiddleButton) {
            const int i = bar->tabAt(me->position().toPoint());
            if (i >= 0) {
                closeTab(i);
                return true;
            }
        }
        break;
    }
    case QEvent::MouseButtonDblClick: {
        auto *me = static_cast<QMouseEvent *>(e);
        if (bar->tabAt(me->position().toPoint()) < 0) {
            FolderView *c = current();
            addTab(c ? c->currentPath() : QDir::homePath());
            return true;
        }
        break;
    }
    // Файлы, брошенные на заголовок вкладки, попадают в папку этой вкладки.
    case QEvent::DragEnter:
    case QEvent::DragMove:
    case QEvent::Drop: {
        auto *de = static_cast<QDropEvent *>(e);
        if (!de->mimeData()->hasUrls())
            return false;
        const int i = bar->tabAt(de->position().toPoint());
        auto *v = i >= 0 ? qobject_cast<FolderView *>(m_tabs->widget(i)) : nullptr;
        if (!v) {
            if (e->type() == QEvent::DragEnter)
                de->accept(); // продолжаем получать события, пока курсор над панелью вкладок
            else
                de->ignore();
            return true;
        }
        if (i != m_tabs->currentIndex() && e->type() != QEvent::Drop)
            m_tabs->setCurrentIndex(i); // при наведении с файлами вкладка открывается
        if (e->type() == QEvent::Drop) {
            v->handleDrop(de, v->currentPath());
        } else {
            v->handleDragMove(de, v->currentPath());
            if (e->type() == QEvent::DragEnter)
                de->accept();
        }
        return true;
    }
    default:
        break;
    }
    return QFrame::eventFilter(obj, e);
}

void Pane::setTabTitle(QWidget *w, const QString &title)
{
    const int i = m_tabs->indexOf(w);
    if (i < 0)
        return;
    m_tabs->setTabText(i, title);
    m_tabs->setTabToolTip(i, title);
    emit tabsChanged();
}
