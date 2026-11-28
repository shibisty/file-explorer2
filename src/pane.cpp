#include "pane.h"

#include "folderview.h"
#include "uiutil.h"

#include <QDir>
#include <QDropEvent>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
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
    });

    auto *plus = new QToolButton(m_tabs);
    plus->setIcon(glyphIcon(0xE710, QStyle::SP_FileDialogNewFolder, palette().color(QPalette::WindowText)));
    plus->setText(QStringLiteral("+"));
    plus->setAutoRaise(true);
    plus->setFocusPolicy(Qt::NoFocus);
    plus->setToolTip(QStringLiteral("Новая вкладка (Ctrl+T)"));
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
    connect(v, &FolderView::pathChanged, this, [this, v] { updateTab(v); });
    connect(v, &FolderView::openInNewTab, this, [this, v](const QString &p) { addTab(p, false, int(v->viewMode())); });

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

FolderView *Pane::current() const
{
    return qobject_cast<FolderView *>(m_tabs->currentWidget());
}

QList<FolderView *> Pane::views() const
{
    QList<FolderView *> out;
    for (int i = 0; i < m_tabs->count(); ++i)
        out << qobject_cast<FolderView *>(m_tabs->widget(i));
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
    if (FolderView *v = current())
        v->focusView();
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
    if (FolderView *v = current())
        v->focusView();
}

void Pane::setHighlighted(bool on)
{
    const QString color = on ? palette().color(QPalette::Highlight).name() : QStringLiteral("transparent");
    setStyleSheet(QStringLiteral("#Pane{border:2px solid %1;border-radius:4px;}").arg(color));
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
    m_tabs->setTabToolTip(i, v->currentPath().isEmpty() ? v->title() : QDir::toNativeSeparators(v->currentPath()));
    static QFileIconProvider icons;
    m_tabs->setTabIcon(i, v->currentPath().isEmpty() ? icons.icon(QFileIconProvider::Computer)
                                                     : icons.icon(QFileInfo(v->currentPath())));
}

void Pane::showTabMenu(const QPoint &pos)
{
    const int i = m_tabs->tabBar()->tabAt(pos);
    QMenu menu(this);
    menu.addAction(QStringLiteral("Новая вкладка\tCtrl+T"), this, [this] {
        FolderView *c = current();
        addTab(c ? c->currentPath() : QDir::homePath());
    });
    if (i >= 0) {
        auto *v = qobject_cast<FolderView *>(m_tabs->widget(i));
        menu.addAction(QStringLiteral("Дублировать вкладку"), this, [this, v] { addTab(v->currentPath(), true, int(v->viewMode())); });
        menu.addSeparator();
        menu.addAction(QStringLiteral("Закрыть вкладку\tCtrl+W"), this, [this, v] { closeTab(m_tabs->indexOf(v)); });
        menu.addAction(QStringLiteral("Закрыть другие вкладки"), this, [this, v] {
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

    switch (e->type()) {
    case QEvent::MouseButtonRelease: {
        auto *me = static_cast<QMouseEvent *>(e);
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
