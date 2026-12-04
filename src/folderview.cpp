#include "git.h"
#include "gitdialog.h"
#include "folderview.h"

#include "addressbar.h"
#include "browserview.h"
#include "connections.h"
#include "fileops.h"
#include "i18n.h"
#include "iconcache.h"
#include "providers.h"
#include "searchmodel.h"
#include "shellmenu.h"
#include "thumbnails.h"
#include "transfers.h"
#include "uiutil.h"
#include "vfsmanager.h"
#include "virtualmodel.h"
#include "webapps.h"
#include "uiscale.h"
#include "history.h"
#include "historydialog.h"
#include "webserver.h"
#include "whousesdialog.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListView>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointer>
#include <QRegularExpression>
#include <QScreen>
#include <QSet>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QChildEvent>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace {

const char *kCutMime = "application/x-explorer2-vfs-cut";

QFileIconProvider *iconProvider()
{
    // В Qt 6 у QFileSystemModel по умолчанию провайдер без значков стиля.
    static QFileIconProvider p;
    return &p;
}

QToolButton *navButton(QWidget *parent, const QIcon &icon, const QString &tip)
{
    auto *b = new QToolButton(parent);
    b->setIcon(icon);
    b->setToolTip(tip);
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus);
    return b;
}

void setupDetailsView(QTreeView *v)
{
    v->setRootIsDecorated(false);
    v->setItemsExpandable(false);
    v->setUniformRowHeights(true);
    v->setSortingEnabled(true);
    v->setExpandsOnDoubleClick(false);
    v->setAllColumnsShowFocus(true);
    v->header()->setStretchLastSection(false);
    v->header()->setSectionsMovable(true);
}

// Меню, у которого самые важные пункты оказываются ближе к курсору: если меню
// не помещается под курсором и открывается вверх — разделы идут в обратном порядке.
// Не помещается на экран целиком — прокручивается.
class NearCursorMenu
{
public:
    using Section = QList<QObject *>; // QAction* или QMenu*

    void add(int section, QObject *entry)
    {
        if (section >= m_sections.size())
            m_sections.resize(section + 1);
        m_sections[section] << entry;
    }

    void exec(QMenu *menu, const QPoint &pos)
    {
        makeMenuScrollable(menu);
        fill(menu, false);
        const QSize sz = menu->sizeHint();
        const QScreen *screen = QGuiApplication::screenAt(pos);
        const QRect avail = screen ? screen->availableGeometry() : QRect(0, 0, 1920, 1080);
        const int below = avail.bottom() - pos.y();
        const int above = pos.y() - avail.top();
        QPoint at = pos;
        if (sz.height() > below && above > below) {
            fill(menu, true);
            at.setY(qMax(avail.top(), pos.y() - menu->sizeHint().height()));
        }
        menu->exec(at);
    }

private:
    void fill(QMenu *menu, bool reversed)
    {
        menu->clear();
        QVector<Section> secs;
        for (const Section &s : std::as_const(m_sections)) {
            if (!s.isEmpty())
                secs << s;
        }
        if (reversed) {
            std::reverse(secs.begin(), secs.end());
            for (Section &s : secs)
                std::reverse(s.begin(), s.end());
        }
        for (int i = 0; i < secs.size(); ++i) {
            if (i > 0)
                menu->addSeparator();
            for (QObject *o : std::as_const(secs[i])) {
                if (auto *m = qobject_cast<QMenu *>(o))
                    menu->addMenu(m);
                else if (auto *a = qobject_cast<QAction *>(o))
                    menu->addAction(a);
            }
        }
    }
    QVector<Section> m_sections;
};

} // namespace

FolderView::FolderView(ThumbnailCache *thumbs, QWidget *parent)
    : QWidget(parent)
    , m_thumbs(thumbs)
{
    // Своя модель папки: чтение в фоне, строки порциями, кэш списков (fsmodel.h).
    // Скрытые и системные файлы видны всегда.
    m_fsModel = new FsModel(this);
    m_fsModel->setIconProvider(iconProvider());
    m_searchModel = new SearchModel(this);
    m_searchModel->setDisplayDir([](const QString &d) { return VfsManager::instance()->displayPath(d); });
    m_virtualModel = new VirtualModel(this);
    connect(m_virtualModel, &VirtualModel::renameRequested, this, [this](int row, const QString &newName) {
        if (!m_session)
            return;
        const QString from = m_virtualModel->innerPathAt(row);
        const QString to = vJoin(m_loc.inner, newName);
        QPointer<VfsSession> s = m_session;
        s->exec(this, [=](Provider *p, QString *e) { return p->rename(from, to, e); }, [=](bool ok, const QString &e) {
            if (!ok)
                QMessageBox::warning(this, L("Переименование"), e);
            if (s)
                s->invalidate(vParent(from));
        });
    });
#ifdef Q_OS_WIN
    m_lastShell = TerminalPanel::Cmd;
#else
    m_lastShell = TerminalPanel::Bash;
#endif
    buildUi();
}

FolderView::~FolderView()
{
    m_searchModel->clear();
}

void FolderView::buildUi()
{
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(2);

    // Строка навигации вкладки: ← → ↑ ⟳ [адрес] [поиск ⋯]
    auto *bar = new QWidget(this);
    auto *bl = new QHBoxLayout(bar);
    bl->setContentsMargins(2, 2, 2, 0);
    bl->setSpacing(1);
    m_backBtn = navButton(bar, glyphIcon(0xE72B, QStyle::SP_ArrowBack), L("Назад (Alt+←)"));
    m_forwardBtn = navButton(bar, glyphIcon(0xE72A, QStyle::SP_ArrowForward), L("Вперёд (Alt+→)"));
    m_upBtn = navButton(bar, glyphIcon(0xE74A, QStyle::SP_FileDialogToParent), L("Вверх (Alt+↑)"));
    m_refreshBtn = navButton(bar, glyphIcon(0xE72C, QStyle::SP_BrowserReload), L("Обновить (F5)"));
    connect(m_backBtn, &QToolButton::clicked, this, &FolderView::goBack);
    connect(m_forwardBtn, &QToolButton::clicked, this, &FolderView::goForward);
    connect(m_upBtn, &QToolButton::clicked, this, &FolderView::goUp);
    connect(m_refreshBtn, &QToolButton::clicked, this, &FolderView::refresh);
    for (QToolButton *b : {m_backBtn, m_forwardBtn, m_upBtn, m_refreshBtn})
        bl->addWidget(b);

    m_address = new AddressBar(bar);
    m_address->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    connect(m_address, &AddressBar::pathRequested, this, [this](const QString &p) { navigate(p); });
    bl->addWidget(m_address, 3);

    m_searchEdit = new QLineEdit(bar);
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setMinimumWidth(120);
    m_searchEdit->addAction(glyphIcon(0xE721, QStyle::SP_FileDialogContentsView), QLineEdit::LeadingPosition);
    m_searchEdit->setToolTip(L("Поиск в текущей папке. Примеры: *.jpg   отчёт type:doc   re:^IMG_\\d+   size:>10mb\nF1 — справка"));
    m_searchEdit->installEventFilter(this);
    bl->addWidget(m_searchEdit, 1);

    m_searchOptionsBtn = new QToolButton(bar);
    m_searchOptionsBtn->setText(QStringLiteral("⋯"));
    m_searchOptionsBtn->setAutoRaise(true);
    m_searchOptionsBtn->setFocusPolicy(Qt::NoFocus);
    m_searchOptionsBtn->setPopupMode(QToolButton::InstantPopup);
    m_searchOptionsBtn->setToolTip(L("Параметры поиска"));
    m_searchOptionsBtn->setStyleSheet(QStringLiteral("QToolButton::menu-indicator{image:none;}"));
    m_searchOptionsBtn->setMenu(new QMenu(m_searchOptionsBtn));
    bl->addWidget(m_searchOptionsBtn);
    lay->addWidget(bar);

    // Представления и терминал
    m_splitter = new QSplitter(Qt::Vertical, this);
    m_splitter->setChildrenCollapsible(false);
    m_viewStack = new QStackedWidget(m_splitter);
    m_splitter->addWidget(m_viewStack);

    m_detailsView = new QTreeView(m_viewStack);
    m_detailsView->setMouseTracking(true); // подсветка строки под курсором
    m_detailsView->viewport()->setAttribute(Qt::WA_Hover);
    m_detailsView->setModel(m_fsModel);
    setupDetailsView(m_detailsView);
    m_detailsView->sortByColumn(0, Qt::AscendingOrder);
    m_detailsView->header()->moveSection(3, 1); // Имя | Дата изменения | Тип | Размер
    m_detailsView->header()->moveSection(3, 2);
    m_detailsView->setColumnWidth(0, 300);
    m_detailsView->setColumnWidth(1, 90);
    m_detailsView->setColumnWidth(2, 150);
    m_detailsView->setColumnWidth(3, 140);
    m_viewStack->addWidget(m_detailsView);

    m_virtualView = new QTreeView(m_viewStack);
    m_virtualView->setModel(m_virtualModel);
    setupDetailsView(m_virtualView);
    m_virtualView->sortByColumn(0, Qt::AscendingOrder);
    m_virtualView->header()->moveSection(3, 1);
    m_virtualView->header()->moveSection(3, 2);
    m_virtualView->setColumnWidth(0, 300);
    m_virtualView->setColumnWidth(1, 90);
    m_virtualView->setColumnWidth(2, 150);
    m_virtualView->setColumnWidth(3, 140);
    m_viewStack->addWidget(m_virtualView);

    m_iconView = new QListView(m_viewStack);
    m_iconView->setMouseTracking(true); // подсветка строки под курсором
    m_iconView->viewport()->setAttribute(Qt::WA_Hover);
    m_iconView->setModel(m_fsModel);
    m_iconView->setUniformItemSizes(true);
    m_iconView->setItemDelegate(new ThumbnailDelegate(m_thumbs, m_iconView));
    m_viewStack->addWidget(m_iconView);
    connect(m_thumbs, &ThumbnailCache::ready, m_iconView->viewport(), [this] {
        if (m_viewStack->currentWidget() == m_iconView)
            m_iconView->viewport()->update();
    });

    m_resultsView = new QTreeView(m_viewStack);
    m_resultsView->setModel(m_searchModel);
    setupDetailsView(m_resultsView);
    m_resultsView->header()->setSortIndicator(-1, Qt::AscendingOrder);
    m_resultsView->setColumnWidth(SearchModel::Name, 260);
    m_resultsView->setColumnWidth(SearchModel::Folder, 320);
    m_resultsView->setColumnWidth(SearchModel::Modified, 130);
    m_resultsView->setColumnWidth(SearchModel::Type, 140);
    m_resultsView->setColumnWidth(SearchModel::Size, 90);
    m_viewStack->addWidget(m_resultsView);

    for (QAbstractItemView *v : {static_cast<QAbstractItemView *>(m_detailsView), static_cast<QAbstractItemView *>(m_virtualView),
                                 static_cast<QAbstractItemView *>(m_iconView), static_cast<QAbstractItemView *>(m_resultsView)}) {
        v->setFrameShape(QFrame::NoFrame);
        v->setSelectionMode(QAbstractItemView::ExtendedSelection);
        v->setEditTriggers(QAbstractItemView::EditKeyPressed | QAbstractItemView::SelectedClicked);
        v->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(v, &QWidget::customContextMenuRequested, this, &FolderView::showContextMenu);
        connect(v, &QAbstractItemView::activated, this, &FolderView::activate);
        v->setDragEnabled(true);
        v->setAcceptDrops(true);
        v->viewport()->setAcceptDrops(true);
        v->setDragDropMode(QAbstractItemView::DragDrop);
        v->viewport()->installEventFilter(this);
        v->installEventFilter(this);
    }
    lay->addWidget(m_splitter, 1);

    m_searchTimer = new QTimer(this);
    m_searchTimer->setSingleShot(true);
    m_searchTimer->setInterval(250);
    connect(m_searchTimer, &QTimer::timeout, this, &FolderView::startSearch);
    connect(m_searchEdit, &QLineEdit::textChanged, this, &FolderView::scheduleSearch);
    connect(m_searchEdit, &QLineEdit::returnPressed, this, [this] {
        m_searchTimer->stop();
        startSearch();
    });

    m_statusTimer = new QTimer(this);
    m_statusTimer->setSingleShot(true);
    m_statusTimer->setInterval(50);
    connect(m_statusTimer, &QTimer::timeout, this, &FolderView::statusChanged);
    const auto kick = [this] { m_statusTimer->start(); };
    connect(m_searchModel, &SearchModel::progress, this, kick);
    connect(m_searchModel, &SearchModel::searchFinished, this, kick);
    connect(m_searchModel, &QAbstractItemModel::rowsInserted, this, kick);
    connect(m_fsModel, &FsModel::directoryLoaded, this, kick);
    connect(m_fsModel, &QAbstractItemModel::modelReset, this, kick);
    connect(m_fsModel, &QAbstractItemModel::rowsInserted, this, kick);
    connect(m_fsModel, &QAbstractItemModel::rowsRemoved, this, kick);
    connect(m_virtualModel, &QAbstractItemModel::modelReset, this, kick);
    for (QAbstractItemView *v : {static_cast<QAbstractItemView *>(m_detailsView), static_cast<QAbstractItemView *>(m_virtualView),
                                 static_cast<QAbstractItemView *>(m_resultsView)})
        connect(v->selectionModel(), &QItemSelectionModel::selectionChanged, this, kick);

    setViewMode(Details);
    connect(UiScale::notifier(), &UiScale::Notifier::changed, this, [this] { setViewMode(m_viewMode); });
}

void FolderView::addFileActions(const QList<QAction *> &actions)
{
    m_viewStack->addActions(actions);
}

void FolderView::removeFileActions(const QList<QAction *> &actions)
{
    for (QAction *a : actions)
        m_viewStack->removeAction(a);
}

void FolderView::setSearchMenuActions(const QList<QAction *> &actions)
{
    QMenu *menu = m_searchOptionsBtn->menu();
    menu->clear();
    QAction *help = nullptr;
    for (QAction *a : actions) {
        if (a->data().toString() == u"help")
            help = a;
        else
            menu->addAction(a);
    }
    menu->addSeparator();
    const struct { const char *label; const char *query; } samples[] = {
        {"Изображения", "type:image"}, {"Видео", "type:video"}, {"Музыка", "type:audio"},
        {"Документы", "type:doc"}, {"Архивы", "type:archive"}, {"Только папки", "type:folder"},
        {"Больше 100 МБ", "size:>100mb"}, {"Изменены сегодня", "date:today"}, {"За неделю", "date:week"},
    };
    QMenu *filters = menu->addMenu(L("Добавить фильтр"));
    for (const auto &s : samples) {
        const QString q = QString::fromUtf8(s.query);
        filters->addAction(L(s.label) + QStringLiteral("    ") + q, this, [this, q] { addSearchFilter(q); });
    }
    if (help) {
        menu->addSeparator();
        menu->addAction(help);
    }
}

// ---------------------------------------------------------------- навигация

QString FolderView::normalizePath(const QString &path)
{
    QString p = path.trimmed();
    if (p.isEmpty())
        return QString();
    if (p.startsWith(u'"') && p.endsWith(u'"') && p.size() > 1)
        p = p.mid(1, p.size() - 2);
    if (p.startsWith(QStringLiteral("file:")))
        p = QUrl(p).toLocalFile();

    // Адрес подключения: scheme://id/путь; вместо id можно написать название подключения
    const int sch = p.indexOf(QStringLiteral("://"));
    if (sch > 1) {
        VLocation loc = parseLocation(p);
        const QString id = loc.root.mid(sch + 3);
        if (!ConnectionStore::instance()->contains(id)) {
            for (const ConnectionProfile &c : ConnectionStore::instance()->all()) {
                if (c.displayName().compare(id, Qt::CaseInsensitive) == 0 && c.type == loc.scheme) {
                    loc.root = loc.scheme + QStringLiteral("://") + c.id;
                    break;
                }
            }
        }
        return loc.full();
    }

    p = QDir::fromNativeSeparators(p);
    if (p.startsWith(u'~'))
        p = QDir::homePath() + p.mid(1);
    static const QRegularExpression envRe(QStringLiteral("%([^%]+)%"));
    QRegularExpressionMatch m;
    while ((m = envRe.match(p)).hasMatch()) {
        const QString val = qEnvironmentVariable(m.captured(1).toLocal8Bit().constData());
        if (val.isEmpty())
            break;
        p.replace(m.capturedStart(), m.capturedLength(), QDir::fromNativeSeparators(val));
    }
    if (p.size() == 2 && p[1] == u':')
        p += u'/';
    const bool unc = p.startsWith(QStringLiteral("//"));
    p = QDir::cleanPath(p);
    if (unc && !p.startsWith(QStringLiteral("//")))
        p.prepend(u'/');
    if (p.size() == 2 && p[1] == u':')
        p += u'/';
    return p;
}

QString FolderView::parentPath(const QString &path)
{
    if (path.isEmpty())
        return QString();
    const VLocation loc = parseLocation(path);
    if (loc.kind == VLocation::Remote)
        return loc.inner == u"/" ? path : loc.root + vParent(loc.inner);
    if (loc.kind == VLocation::Archive) {
        if (loc.inner == u"/")
            return normalizePath(QFileInfo(loc.root).absolutePath());
        VLocation up = loc;
        up.inner = vParent(loc.inner);
        return up.full();
    }
    QFileInfo fi(path);
    if (fi.isRoot()) {
#ifdef Q_OS_WIN
        return QString(); // «Этот компьютер»
#else
        return path;
#endif
    }
    return normalizePath(fi.absolutePath());
}

QString FolderView::title() const
{
    if (m_searchActive)
        return L("Поиск: %1").arg(m_searchEdit->text().trimmed());
    if (m_loc.kind == VLocation::Remote)
        return m_loc.inner == u"/" ? VfsManager::instance()->rootTitle(m_loc) : vName(m_loc.inner);
    if (m_loc.kind == VLocation::Archive)
        return m_loc.inner == u"/" ? QFileInfo(m_loc.root).fileName() : vName(m_loc.inner);
    return AddressBar::displayName(m_currentPath);
}

QIcon FolderView::icon() const
{
    if (m_loc.kind == VLocation::Archive)
        return IconCache::archiveIcon();
    if (m_loc.kind == VLocation::Remote)
        return IconCache::iconForScheme(m_loc.scheme);
    if (m_currentPath.isEmpty())
        return iconProvider()->icon(QFileIconProvider::Computer);
    return iconProvider()->icon(QFileInfo(m_currentPath));
}

bool FolderView::isWritable() const
{
    if (m_loc.isVirtual())
        return m_session && m_session->writable();
    return !m_currentPath.isEmpty();
}

void FolderView::openConnection(const QString &connectionId)
{
    const ConnectionProfile p = ConnectionStore::instance()->get(connectionId);
    if (p.id.isEmpty())
        return;
    const QString root = p.type + QStringLiteral("://") + p.id;
    VLocation loc = parseLocation(root);
    QString err;
    VfsSession *s = VfsManager::instance()->session(loc, &err);
    if (!s) {
        QMessageBox::warning(this, p.displayName(), err);
        return;
    }
    const QString fallback = initialPathFor(p);
    emit message(L("Подключение к %1…").arg(p.displayName()));
    s->exec(this, [](Provider *, QString *) { return true; }, [=](bool ok, const QString &e) {
        if (!ok) {
            QMessageBox::warning(this, p.displayName(), e);
            VfsManager::instance()->close(root);
            return;
        }
        // Начальная папка — по ответу провайдера (домашняя на SFTP)
        auto initial = std::make_shared<QString>(fallback);
        s->exec(this, [initial](Provider *pr, QString *) {
            *initial = pr->initialPath();
            return true;
        }, [=](bool, const QString &) { navigate(root + *initial); });
    });
}

void FolderView::navigate(const QString &rawPath, bool addToHistory)
{
    const QString path = normalizePath(rawPath);
    const VLocation loc = parseLocation(path);
    QPointer<VfsSession> session;

    if (loc.isVirtual()) {
        QString err;
        session = VfsManager::instance()->session(loc, &err);
        if (!session) {
            QMessageBox::warning(this, L("Проводник"), err);
            m_address->setPath(m_currentPath);
            return;
        }
    } else if (!path.isEmpty()) {
        const QFileInfo fi(path);
        if (!fi.exists()) {
            QMessageBox::warning(this, L("Проводник"),
                                 L("Не удаётся найти «%1». Проверьте правильность написания.").arg(QDir::toNativeSeparators(rawPath)));
            m_address->setPath(m_currentPath);
            return;
        }
        if (!fi.isDir()) {
            FileOps::openPath(path);
            m_address->setPath(m_currentPath);
            return;
        }
    }

    if (m_searchActive)
        exitSearch();

    if (addToHistory && path != m_currentPath && !m_currentPath.isNull()) {
        m_backStack << m_currentPath;
        m_forwardStack.clear();
    }
    const QString previous = m_currentPath;
    m_currentPath = path.isNull() ? QStringLiteral("") : path;
    m_loc = loc;
    m_loadError.clear();

    if (m_session && m_session != session)
        disconnect(m_session, nullptr, this, nullptr);
    m_session = session;

    if (loc.isVirtual()) {
        if (session) {
            disconnect(session, &VfsSession::changed, this, nullptr);
            connect(session, &VfsSession::changed, this, [this](const QString &dir) {
                if (m_loc.isVirtual() && dir == m_loc.inner)
                    loadVirtual(false);
            });
        }
        m_virtualModel->setLocation(loc, session);
        loadVirtual(true);
    } else {
        // Вкладка не на экране — папку прочитаем, когда её покажут
        m_fsModel->setRootPath(path, isVisible());
    }
    m_detailsView->clearSelection();
    m_iconView->clearSelection();
    m_detailsView->scrollToTop();
    m_iconView->scrollToTop();
    updateViews();

    m_address->setPath(m_currentPath);
    m_searchEdit->setPlaceholderText(L("Поиск: %1").arg(title()));
    updateNav();
    emit pathChanged();
    m_statusTimer->start();
    Q_UNUSED(previous)
}

void FolderView::loadVirtual(bool useCache)
{
    if (!m_session)
        return;
    m_virtualModel->setLoading(true);
    const VLocation loc = m_loc;
    m_session->list(loc.inner, this, [this, loc](bool ok, const QVector<VEntry> &entries, const QString &err) {
        if (m_loc.root != loc.root || m_loc.inner != loc.inner)
            return; // уже ушли в другую папку
        m_virtualModel->setLoading(false);
        if (ok) {
            m_loadError.clear();
            m_virtualModel->setEntries(entries);
        } else {
            m_loadError = err;
            m_virtualModel->setEntries({});
            emit message(err);
        }
        m_statusTimer->start();
    }, useCache);
}

void FolderView::goBack()
{
    if (m_searchActive) {
        exitSearch();
        return;
    }
    if (m_backStack.isEmpty())
        return;
    m_forwardStack << m_currentPath;
    navigate(m_backStack.takeLast(), false);
}

void FolderView::goForward()
{
    if (m_forwardStack.isEmpty())
        return;
    m_backStack << m_currentPath;
    navigate(m_forwardStack.takeLast(), false);
}

void FolderView::goUp()
{
    if (m_searchActive) {
        exitSearch();
        return;
    }
    const QString child = m_currentPath;
    const QString parent = parentPath(child);
    if (parent == child)
        return;
    navigate(parent);
    // Как в Проводнике: выделяем папку (или архив), из которой пришли.
    const QString childName = parseLocation(child).isVirtual() && parseLocation(child).inner != u"/" ? vName(parseLocation(child).inner)
                                                                                                    : QFileInfo(parseLocation(child).root).fileName();
    if (!m_loc.isVirtual()) {
        const QString target = parseLocation(child).isVirtual() ? parseLocation(child).root : child;
        const auto select = [this, target] {
            const QModelIndex idx = m_fsModel->index(target);
            if (idx.isValid()) {
                currentView()->setCurrentIndex(idx);
                currentView()->scrollTo(idx);
            }
            return idx.isValid();
        };
        // Папка ещё читается — выделим, когда список придёт
        if (!select()) {
            auto *conn = new QMetaObject::Connection;
            *conn = connect(m_fsModel, &FsModel::directoryLoaded, this, [this, select, conn, at = m_currentPath](const QString &p) {
                QObject::disconnect(*conn);
                delete conn;
                if (p == at)
                    select();
            });
        }
    } else {
        QTimer::singleShot(300, this, [this, childName] { selectName(childName, false); });
    }
}

void FolderView::refresh()
{
    if (m_searchActive) {
        startSearch();
        return;
    }
    if (m_loc.isVirtual()) {
        if (m_session)
            m_session->invalidate(m_loc.inner); // сигнал changed перечитает папку
        return;
    }
    m_fsModel->refresh();
    m_statusTimer->start();
}

bool FolderView::canGoBack() const { return !m_backStack.isEmpty() || m_searchActive; }
bool FolderView::canGoForward() const { return !m_forwardStack.isEmpty(); }
bool FolderView::canGoUp() const { return m_searchActive || parentPath(m_currentPath) != m_currentPath; }

void FolderView::updateNav()
{
    m_backBtn->setEnabled(canGoBack());
    m_forwardBtn->setEnabled(canGoForward());
    m_upBtn->setEnabled(canGoUp());
}

void FolderView::editAddress()
{
    m_address->startEditing();
}

void FolderView::focusSearch()
{
    m_searchEdit->setFocus();
    m_searchEdit->selectAll();
}

void FolderView::focusView()
{
    currentView()->setFocus();
}

void FolderView::selectName(const QString &name, bool edit)
{
    QModelIndex idx;
    if (m_loc.isVirtual()) {
        const int row = m_virtualModel->rowOfName(name);
        if (row >= 0)
            idx = m_virtualModel->index(row, 0);
    } else {
        idx = m_fsModel->index(m_currentPath + u'/' + name);
    }
    if (!idx.isValid())
        return;
    QAbstractItemView *v = currentView();
    v->setFocus();
    v->setCurrentIndex(idx);
    v->scrollTo(idx);
    if (edit)
        v->edit(idx);
}

// ---------------------------------------------------------------- вид

QAbstractItemView *FolderView::currentView() const
{
    return qobject_cast<QAbstractItemView *>(m_viewStack->currentWidget());
}

void FolderView::setViewMode(ViewMode mode)
{
    m_viewMode = mode;
    switch (mode) {
    case Details:
        break;
    case List:
        m_iconView->setViewMode(QListView::ListMode);
        m_iconView->setFlow(QListView::TopToBottom);
        m_iconView->setWrapping(true);
        m_iconView->setResizeMode(QListView::Adjust);
        m_iconView->setIconSize(QSize(UiScale::current().listIcon, UiScale::current().listIcon));
        m_iconView->setGridSize(QSize());
        m_iconView->setSpacing(1);
        m_iconView->setWordWrap(false);
        break;
    case MediumIcons:
    case LargeIcons:
    case ExtraLargeIcons: {
        const int s = mode == MediumIcons ? 48 : mode == LargeIcons ? 96 : 192;
        m_iconView->setViewMode(QListView::IconMode);
        m_iconView->setFlow(QListView::LeftToRight);
        m_iconView->setWrapping(true);
        m_iconView->setResizeMode(QListView::Adjust);
        m_iconView->setMovement(QListView::Static);
        m_iconView->setIconSize(QSize(s, s));
        // подпись — две строки; ширина клетки — не уже 96 px, чтобы слова помещались
        m_iconView->setGridSize(QSize(qMax(s + 40, 96), s + fontMetrics().height() * 2 + 18));
        m_iconView->setSpacing(4);
        m_iconView->setWordWrap(true);
        m_iconView->setTextElideMode(Qt::ElideRight);
        break;
    }
    }
    // QListView::setViewMode/setMovement(Static) выключают перетаскивание и приём файлов
    // (вместо переноса получалась рамка выделения) — возвращаем: значки не двигаются
    // внутри вида, но файлы перетаскиваются в другие папки, вкладки и окна.
    m_iconView->setDragEnabled(true);
    m_iconView->setAcceptDrops(true);
    m_iconView->viewport()->setAcceptDrops(true);
    m_iconView->setDragDropMode(QAbstractItemView::DragDrop);
    updateViews();
}

void FolderView::updateViews()
{
    QAbstractItemView *target = nullptr;
    if (m_viewMode == Details) {
        if (m_searchActive)
            target = m_resultsView;
        else if (m_loc.isVirtual())
            target = m_virtualView;
        else
            target = m_detailsView;
    } else {
        QAbstractItemModel *want = m_searchActive ? static_cast<QAbstractItemModel *>(m_searchModel)
                                   : m_loc.isVirtual() ? static_cast<QAbstractItemModel *>(m_virtualModel)
                                                       : m_fsModel;
        if (m_iconView->model() != want) {
            m_iconView->setModel(want);
            connect(m_iconView->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                    [this] { m_statusTimer->start(); });
        }
        m_iconView->setRootIndex(QModelIndex());
        target = m_iconView;
    }
    QWidget *fw = QApplication::focusWidget();
    const bool hadFocus = fw && m_viewStack->isAncestorOf(fw);
    m_viewStack->setCurrentWidget(target);
    if (hadFocus)
        target->setFocus();
    updateNav();
    m_statusTimer->start();
}

void FolderView::setSearchOptions(const SearchOptions &opt)
{
    const bool changed = opt.recursive != m_searchOpt.recursive || opt.caseSensitive != m_searchOpt.caseSensitive
                         || opt.searchArchives != m_searchOpt.searchArchives;
    m_searchOpt = opt;
    m_searchOpt.includeHidden = true;
    if (changed && m_searchActive)
        startSearch();
}

QByteArray FolderView::saveHeaderState() const
{
    return m_detailsView->header()->saveState();
}

QByteArray FolderView::resultsHeaderState() const
{
    return m_resultsView->header()->saveState();
}

void FolderView::restoreHeaderState(const QByteArray &details, const QByteArray &results)
{
    if (!details.isEmpty()) {
        m_detailsView->header()->restoreState(details);
        m_virtualView->header()->restoreState(details);
    }
    if (!results.isEmpty())
        m_resultsView->header()->restoreState(results);
}

// ---------------------------------------------------------------- поиск

void FolderView::scheduleSearch()
{
    if (m_searchEdit->text().trimmed().isEmpty()) {
        m_searchTimer->stop();
        if (m_searchActive)
            exitSearch(false);
        return;
    }
    m_searchTimer->start();
}

void FolderView::startSearch()
{
    const QString text = m_searchEdit->text().trimmed();
    if (text.isEmpty()) {
        exitSearch(false);
        return;
    }
    QString error;
    const SearchQuery q = SearchQuery::parse(text, m_searchOpt, &error);
    m_searchEdit->setStyleSheet(error.isEmpty() ? QString() : QStringLiteral("QLineEdit{border:1px solid #d13438;}"));
    m_searchEdit->setToolTip(error);
    if (!error.isEmpty())
        emit message(error);
    if (!error.isEmpty() || q.isEmpty())
        return;

    const bool wasInSearch = m_searchActive;
    m_searchActive = true;
    m_thumbs->cancelPending();
    if (m_vsearchCancel)
        m_vsearchCancel->store(true);

    if (m_loc.isVirtual()) {
        if (!m_session)
            return;
        auto cancel = std::make_shared<std::atomic<bool>>(false);
        m_vsearchCancel = cancel;
        m_searchModel->startExternal([cancel] { cancel->store(true); });
        QPointer<SearchModel> model = m_searchModel;
        m_session->search(m_loc.inner, q, cancel, this,
                          [model, cancel](const QVector<SearchHit> &hits) {
                              if (model && !cancel->load())
                                  model->addHits(hits);
                          },
                          [model, cancel](qint64 s, qint64 d) {
                              if (model && !cancel->load())
                                  model->setExternalProgress(s, d);
                          },
                          [this, model, cancel](bool ok, const QString &err) {
                              if (!model || cancel->load())
                                  return;
                              model->finishExternal(false);
                              if (!ok)
                                  emit message(err);
                          });
    } else {
        QStringList roots;
        if (m_currentPath.isEmpty()) {
            for (const QFileInfo &d : QDir::drives())
                roots << d.absoluteFilePath();
        } else {
            roots << m_currentPath;
        }
        m_searchModel->startSearch(roots, q, m_searchOpt);
    }
    if (!wasInSearch)
        updateViews();
    m_address->setPath(m_currentPath, L("Результаты поиска"));
    updateNav();
    emit pathChanged();
    m_statusTimer->start();
}

void FolderView::exitSearch(bool clearText)
{
    m_searchTimer->stop();
    if (m_vsearchCancel)
        m_vsearchCancel->store(true);
    m_searchModel->clear();
    const bool was = m_searchActive;
    m_searchActive = false;
    if (clearText) {
        QSignalBlocker b(m_searchEdit);
        m_searchEdit->clear();
    }
    m_searchEdit->setStyleSheet(QString());
    m_address->setPath(m_currentPath);
    updateViews();
    if (was)
        emit pathChanged();
}

void FolderView::addSearchFilter(const QString &q)
{
    const QString t = m_searchEdit->text().trimmed();
    m_searchEdit->setText(t.isEmpty() ? q : t + u' ' + q);
    m_searchTimer->stop();
    startSearch();
}

void FolderView::stopSearch()
{
    m_searchModel->stop();
}

bool FolderView::isSearchRunning() const
{
    return m_searchActive && m_searchModel->isRunning();
}

QString FolderView::searchText() const
{
    if (!m_searchActive)
        return QString();
    const QString scanned = L("просмотрено %1 объектов в %2 папках")
                                .arg(humanCount(m_searchModel->scannedEntries()), humanCount(m_searchModel->scannedDirs()));
    if (m_searchModel->isRunning())
        return L("Поиск… найдено %1 · %2").arg(humanCount(m_searchModel->rowCount()), scanned);
    QString t = L("Найдено %1 · %2").arg(humanCount(m_searchModel->rowCount()), scanned);
    if (m_searchModel->limitReached())
        t += L(" · показаны первые результаты");
    return t;
}

// ---------------------------------------------------------------- файлы

void FolderView::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    // Вкладку показали — теперь можно читать папку (фоновые вкладки не грузят диск на старте)
    if (!m_loc.isVirtual())
        m_fsModel->activate();
}

void FolderView::selectAllItems()
{
    QAbstractItemView *v = currentView();
    if (v && v->model() == m_fsModel)
        m_fsModel->fetchAll();
    if (v)
        v->selectAll();
}

QString FolderView::pathAt(const QModelIndex &index) const
{
    if (!index.isValid())
        return QString();
    if (index.model() == m_searchModel)
        return m_searchModel->filePath(index.row());
    if (index.model() == m_virtualModel)
        return m_virtualModel->pathAt(index.row());
    return m_fsModel->filePath(index);
}

bool FolderView::isDirAt(const QModelIndex &index) const
{
    if (index.model() == m_searchModel)
        return m_searchModel->isDir(index.row());
    if (index.model() == m_virtualModel)
        return m_virtualModel->entry(index.row()).isDir;
    return m_fsModel->isDir(index);
}

QStringList FolderView::selectedPaths() const
{
    QStringList out;
    QAbstractItemView *v = currentView();
    if (!v || !v->selectionModel())
        return out;
    const QModelIndexList rows = v->selectionModel()->selectedRows(0);
    for (const QModelIndex &i : rows)
        out << pathAt(i);
    return out;
}

void FolderView::openPath(const QString &path, bool isDir)
{
    if (isDir) {
        navigate(path);
        return;
    }
    const VLocation loc = parseLocation(path);
    if (loc.kind == VLocation::Archive && loc.inner == QLatin1String("/")) {
        navigate(path); // сам файл архива на диске — открываем как папку
        return;
    }
    if (loc.isVirtual()) {
        // Архив внутри архива или на сервере — скачиваем и открываем как файл
        Transfers::openVirtualFile(this, path);
        return;
    }
    if (isArchiveFileName(path)) {
        navigate(path); // архив — как папка
        return;
    }
    const QVector<WebApp> apps = WebApps::apps();
    if (const WebApp *app = WebApps::defaultFor(path, apps)) {
        emit openWebRequested(BrowserView::appUrlFor(*app, path), path);
        return;
    }
    // Сама программа умеет показать файл (PDF, картинки, видео, звук, HTML, текст) — во вкладке;
    // иначе, или если так задано в настройках, — программой, назначенной в системе
    if (Browser::isSupported() && !Browser::runtimeVersion().isEmpty() && WebApps::shouldOpenInside(path)) {
        emit openWebRequested(BrowserView::viewUrlFor(path), path);
        return;
    }
    FileOps::openPath(path);
}

void FolderView::activate(const QModelIndex &index)
{
    if (index.isValid())
        openPath(pathAt(index), isDirAt(index));
}

void FolderView::openSelected()
{
    QAbstractItemView *v = currentView();
    const QModelIndexList rows = v->selectionModel()->selectedRows(0);
    if (rows.size() == 1) {
        activate(rows.first());
        return;
    }
    for (const QModelIndex &i : rows) {
        if (isDirAt(i))
            emit openInNewTab(pathAt(i));
        else
            openPath(pathAt(i), false);
    }
}

void FolderView::copySelected(bool cut)
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;
    bool anyVirtual = false;
    for (const QString &p : paths)
        anyVirtual = anyVirtual || isVirtualItem(p);
    if (anyVirtual) {
        auto *mime = new QMimeData;
        mime->setData(QString::fromLatin1(VirtualModel::kMime), paths.join(u'\n').toUtf8());
        mime->setData(QString::fromLatin1(kCutMime), cut ? "1" : "0");
        QStringList shown;
        for (const QString &p : paths)
            shown << VfsManager::instance()->displayPath(p);
        mime->setText(shown.join(u'\n'));
        QApplication::clipboard()->setMimeData(mime);
    } else {
        FileOps::setClipboard(paths, cut);
    }
    emit message(cut ? L("Вырезано: %1").arg(paths.size()) : L("Скопировано: %1").arg(paths.size()));
}

void FolderView::paste()
{
    if (m_currentPath.isEmpty() || m_searchActive)
        return;
    const QMimeData *m = QApplication::clipboard()->mimeData();
    QStringList src;
    bool cut = false;
    if (m && m->hasFormat(QString::fromLatin1(VirtualModel::kMime))) {
        src = QString::fromUtf8(m->data(QString::fromLatin1(VirtualModel::kMime))).split(u'\n', Qt::SkipEmptyParts);
        cut = m->data(QString::fromLatin1(kCutMime)) == "1";
    } else {
        src = FileOps::clipboardPaths(&cut);
    }
    if (src.isEmpty())
        return;
    QPointer<FolderView> guard(this);
    Transfers::copyOrMove(this, src, m_currentPath, cut, [guard, cut](const QStringList &touched) {
        if (!guard)
            return;
        if (cut)
            QApplication::clipboard()->clear();
        emit guard->filesChanged(touched);
        if (guard->m_loc.isVirtual())
            guard->loadVirtual(false);
    });
}

void FolderView::deleteSelected(bool permanent)
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;
    QStringList local, remote;
    for (const QString &p : paths)
        (isVirtualItem(p) ? remote : local) << p;
    if (!local.isEmpty()) {
        FileOps::remove(this, local, permanent);
        emit filesChanged(local);
    }
    if (!remote.isEmpty()) {
        if (parseLocation(remote.first()).kind == VLocation::Archive) {
            QMessageBox::information(this, L("Удаление"), L("Удалять файлы внутри архива нельзя — архив открыт только для чтения."));
            return;
        }
        QPointer<FolderView> guard(this);
        Transfers::removeVirtual(this, remote, [guard, remote] {
            if (guard) {
                guard->m_searchModel->removePaths(remote);
                emit guard->filesChanged(remote);
            }
        });
    }
}

void FolderView::forgetPaths(const QStringList &paths)
{
    if (m_searchActive)
        m_searchModel->removeMissing(paths);
    m_statusTimer->start();
}

void FolderView::renameSelected()
{
    QAbstractItemView *v = currentView();
    const QModelIndex idx = v->currentIndex();
    if (idx.isValid())
        v->edit(idx.siblingAtColumn(0));
}

void FolderView::newFolder()
{
    if (m_currentPath.isEmpty() || m_searchActive)
        return;
    if (m_loc.isVirtual()) {
        if (!isWritable())
            return;
        bool ok = false;
        const QString name = QInputDialog::getText(this, L("Создать папку"), L("Имя папки:"), QLineEdit::Normal, L("Новая папка"), &ok).trimmed();
        if (!ok || name.isEmpty())
            return;
        const QString path = vJoin(m_loc.inner, name);
        QPointer<VfsSession> s = m_session;
        s->exec(this, [path](Provider *p, QString *e) { return p->mkdir(path, e); }, [=](bool done, const QString &e) {
            if (!done)
                QMessageBox::warning(this, L("Создать папку"), e);
            if (s)
                s->invalidate(m_loc.inner);
            QTimer::singleShot(500, this, [this, name] { selectName(name, false); });
        });
        return;
    }
    const QString name = FileOps::uniqueName(m_currentPath, L("Новая папка"));
    const QModelIndex idx = m_fsModel->mkdir(name);
    if (!idx.isValid()) {
        QMessageBox::warning(this, L("Проводник"), L("Не удалось создать папку."));
        return;
    }
    QAbstractItemView *v = currentView();
    v->setFocus();
    v->setCurrentIndex(idx);
    v->scrollTo(idx);
    v->edit(idx);
}

void FolderView::copyPathToClipboard()
{
    QStringList paths = selectedPaths();
    if (paths.isEmpty() && !m_currentPath.isEmpty())
        paths << m_currentPath;
    QStringList shown;
    for (const QString &p : std::as_const(paths)) {
        if (parseLocation(p).kind == VLocation::Remote)
            shown << VfsManager::instance()->displayPath(p);
        else
            shown << u'"' + QDir::toNativeSeparators(p) + u'"';
    }
    QApplication::clipboard()->setText(shown.join(u'\n'));
    emit message(L("Путь скопирован"));
}

void FolderView::showProperties()
{
    QStringList paths = selectedPaths();
    if (paths.isEmpty() && !m_currentPath.isEmpty())
        paths << m_currentPath;
    if (paths.isEmpty())
        return;
    const QString p = paths.first();
    if (!isVirtualItem(p)) {
        FileOps::showProperties(this, p);
        return;
    }
    // Сведения о файле на сервере или в архиве
    QAbstractItemView *v = currentView();
    QString text = VfsManager::instance()->displayPath(p);
    const QModelIndex idx = v->currentIndex();
    if (idx.isValid() && idx.model() == m_virtualModel) {
        const VEntry &e = m_virtualModel->entry(idx.row());
        text += QStringLiteral("\n\n") + L("Тип: %1").arg(IconCache::type(e.name, e.isDir));
        if (!e.isDir)
            text += u'\n' + L("Размер: %1 (%2 байт)").arg(QLocale::system().formattedDataSize(e.size)).arg(QLocale::system().toString(e.size));
        if (e.mtime > 0)
            text += u'\n' + L("Изменён: %1").arg(QLocale::system().toString(QDateTime::fromMSecsSinceEpoch(e.mtime), QLocale::LongFormat));
    }
    QMessageBox::information(this, L("Свойства"), text);
}

void FolderView::openContainingFolder()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;
    const QString target = paths.first();
    const QString parent = parentPath(target);
    navigate(parent);
    const VLocation tl = parseLocation(target);
    const QString name = tl.isVirtual() && tl.inner != u"/" ? vName(tl.inner) : QFileInfo(target).fileName();
    if (m_loc.isVirtual())
        QTimer::singleShot(400, this, [this, name] { selectName(name, false); });
    else
        selectName(name, false);
}

// Новый элемент после команды «Создать ►» оболочки: выделить и начать переименование, как в Проводнике
void FolderView::watchForNewItem()
{
    if (m_loc.isVirtual() || m_currentPath.isEmpty())
        return;
    auto before = std::make_shared<QSet<QString>>();
    for (const QString &n : QDir(m_currentPath).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
        before->insert(n);
    auto tries = std::make_shared<int>(0);
    auto *timer = new QTimer(this);
    timer->setInterval(150);
    const QString dir = m_currentPath;
    connect(timer, &QTimer::timeout, this, [this, timer, before, tries, dir] {
        if (++*tries > 30 || m_currentPath != dir) {
            timer->deleteLater();
            return;
        }
        for (const QString &n : QDir(dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)) {
            if (!before->contains(n)) {
                timer->deleteLater();
                QTimer::singleShot(200, this, [this, n] { selectName(n, true); });
                return;
            }
        }
    });
    timer->start();
}

// ---------------------------------------------------------------- контекстное меню

// «Кто использует файл?» — процессы, которые держат файл или папку
void FolderView::showWhoUses(const QString &path)
{
    auto *dlg = new WhoUsesDialog(path, window());
    connect(dlg, &WhoUsesDialog::openFolderRequested, this, [this](const QString &dir) { emit openInNewTab(dir); });
    dlg->show();
}

// Подменю «Веб-сервер» для папки: запустить и открыть страницу, остановить, адрес
QMenu *FolderView::webServerMenu(QWidget *parent, const QString &folder, const QString &openPath)
{
    LocalWebServer *srv = WebServers::instance()->serverFor(folder);
    if (!srv && !openPath.isEmpty())
        srv = WebServers::instance()->serverContaining(openPath);
    auto *m = new QMenu(srv ? L("Веб-сервер — %1").arg(srv->url()) : L("Веб-сервер"), parent);
    m->setIcon(glyphIcon(0xE774, QStyle::SP_DriveNetIcon));
    QPointer<FolderView> self(this);
    const auto ensure = [self, folder, openPath]() -> QString {
        QString err;
        LocalWebServer *s = WebServers::instance()->serverFor(folder);
        if (!s && !openPath.isEmpty())
            s = WebServers::instance()->serverContaining(openPath);
        if (!s)
            s = WebServers::instance()->start(folder, &err);
        if (!s) {
            if (self)
                emit self->message(L("Не удалось запустить веб-сервер: %1").arg(err));
            return QString();
        }
        return openPath.isEmpty() ? s->url() : s->urlFor(openPath);
    };
    m->addAction(srv ? L("Открыть во встроенном браузере") : L("Запустить и открыть во встроенном браузере"), this, [this, ensure] {
        const QString u = ensure();
        if (!u.isEmpty())
            emit openWebRequested(u, QString());
    });
    m->addAction(srv ? L("Открыть в системном браузере") : L("Запустить и открыть в системном браузере"), this, [ensure] {
        const QString u = ensure();
        if (!u.isEmpty())
            QDesktopServices::openUrl(QUrl(u));
    });
    m->addAction(L("Копировать адрес"), this, [this, ensure] {
        const QString u = ensure();
        if (!u.isEmpty()) {
            QApplication::clipboard()->setText(u);
            emit message(L("Скопировано: %1").arg(u));
        }
    });
    if (srv) {
        m->addSeparator();
        m->addAction(L("Остановить веб-сервер"), this, [srv] { WebServers::instance()->stop(srv); });
    }
    return m;
}

void FolderView::showContextMenu(const QPoint &pos)
{
    QAbstractItemView *v = currentView();
    const QModelIndex idx = v->indexAt(pos);
    if (idx.isValid() && !v->selectionModel()->isSelected(idx)) {
        v->selectionModel()->select(idx, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        v->setCurrentIndex(idx);
    }
    if (!idx.isValid())
        v->clearSelection();
    const QPoint global = v->viewport()->mapToGlobal(pos);

    QMenu menu(this);
    QObject actionOwner; // пункты не должны принадлежать меню: оно пересобирается при открытии вверх
    NearCursorMenu nm;
    enum { Primary, Edit, Extra, Last };
    const auto act = [&](int section, const QString &text, auto slot, const QString &shortcut = QString()) {
        QAction *a = new QAction(shortcut.isEmpty() ? text : text + u'\t' + shortcut, &actionOwner);
        QObject::connect(a, &QAction::triggered, this, slot);
        nm.add(section, a);
        return a;
    };

    const QStringList paths = selectedPaths();
    bool localOnly = !m_loc.isVirtual();
    for (const QString &p : paths)
        localOnly = localOnly && !isVirtualItem(p);

    // Подменю «Git» для репозиториев: что не закоммичено, история (и история файла)
    const auto addGitMenu = [&](const QString &target, bool isRepoFolder) {
        if (m_loc.isVirtual() || target.isEmpty())
            return;
        const QString repo = isRepoFolder ? target : Git::repoRootOf(target);
        if (repo.isEmpty())
            return;
        auto *gm = new QMenu(QStringLiteral("Git"), &menu);
        gm->setIcon(glyphIcon(0xE8AB, QStyle::SP_DirLinkIcon));
        const auto openDlg = [this](const QString &r, const QString &file, bool history) {
            GitDialog *d = GitDialog::open(this, r, file);
            if (!d)
                return;
            if (history)
                d->showHistoryTab();
            connect(d, &GitDialog::openPathRequested, this, [this](const QString &p) { navigate(p); });
        };
        gm->addAction(L("Просмотр git (изменения)…"), this, [openDlg, repo] { openDlg(repo, QString(), false); });
        gm->addAction(L("История коммитов…"), this, [openDlg, repo] { openDlg(repo, QString(), true); });
        if (!isRepoFolder && QDir::cleanPath(target) != QDir::cleanPath(repo))
            gm->addAction(QFileInfo(target).isDir() ? L("История этой папки в git…") : L("История этого файла в git…"), this,
                          [openDlg, repo, target] { openDlg(repo, target, true); });
        gm->addSeparator();
        const Git::Status st = Git::StatusCache::instance()->get(repo);
        QAction *info = gm->addAction(Git::available() ? st.summary() : L("git не найден — установите Git for Windows"));
        info->setEnabled(false);
        gm->addAction(L("Обновить состояние"), this, [repo] { Git::StatusCache::instance()->refresh(repo); });
        gm->addAction(L("Копировать путь к репозиторию"), this, [repo] { QApplication::clipboard()->setText(QDir::toNativeSeparators(repo)); });
        nm.add(Last, gm);
    };
    const bool shiftHeld = QGuiApplication::keyboardModifiers() & Qt::ShiftModifier;

    // Меню оболочки Windows (с пунктами 7-Zip и других программ)
    std::unique_ptr<ShellMenu> shell;
    QList<ShellMenu::Item> shellItems;
    if (localOnly && !m_currentPath.isEmpty() && !(paths.isEmpty() && m_searchActive)) {
        shell = std::make_unique<ShellMenu>(this);
        // Пункты для файлов из разных папок (результаты поиска) оболочка не строит — только из одной
        QStringList sameDir;
        for (const QString &p : paths) {
            if (QFileInfo(p).absolutePath() == QFileInfo(paths.first()).absolutePath())
                sameDir << p;
        }
        const bool ok = paths.isEmpty() ? shell->loadForBackground(m_currentPath, shiftHeld)
                                        : sameDir.size() == paths.size() && shell->loadForItems(paths, shiftHeld);
        if (ok)
            shellItems = shell->items();
    }
    const QString shellDir = paths.isEmpty() ? m_currentPath : QFileInfo(paths.value(0)).absolutePath();
    ShellMenu *shellPtr = shell.get();

    // Перевод пунктов оболочки в QAction/QMenu
    bool newContext = false; // идёт перевод подменю «Создать ►»
    std::function<QObject *(const ShellMenu::Item &, QMenu *)> toQt = [&](const ShellMenu::Item &it, QMenu *parent) -> QObject * {
        if (!it.children.isEmpty()) {
            auto *sub = new QMenu(it.text, parent);
            sub->setIcon(it.icon);
            makeMenuScrollable(sub);
            for (const ShellMenu::Item &c : it.children) {
                if (c.separator) {
                    sub->addSeparator();
                } else if (QObject *o = toQt(c, sub)) {
                    if (auto *m = qobject_cast<QMenu *>(o))
                        sub->addMenu(m);
                    else
                        sub->addAction(qobject_cast<QAction *>(o));
                }
            }
            return sub;
        }
        auto *a = new QAction(it.icon, it.text, parent == &menu ? static_cast<QObject *>(&actionOwner) : parent);
        a->setEnabled(it.enabled);
        if (it.checked) {
            a->setCheckable(true);
            a->setChecked(true);
        }
        const int id = it.id;
        const bool creates = newContext;
        QObject::connect(a, &QAction::triggered, this, [this, shellPtr, id, global, shellDir, creates] {
            shellPtr->invoke(id, global, shellDir);
            if (creates)
                watchForNewItem(); // как в Проводнике: новый файл сразу выделить и переименовать
        });
        return a;
    };
    const auto hasVerb = [](const ShellMenu::Item &it, const QString &verb) {
        for (const ShellMenu::Item &c : it.children) {
            if (c.verb == verb)
                return true;
        }
        return false;
    };

    // Глаголы, которые делаем сами (переименование, вставка с выбором при совпадении имён и т.п.)
    static const QSet<QString> ours = {
        QStringLiteral("open"), QStringLiteral("explore"), QStringLiteral("opennewwindow"), QStringLiteral("opennewprocess"),
        QStringLiteral("opennewtab"), QStringLiteral("find"), QStringLiteral("cut"), QStringLiteral("copy"),
        QStringLiteral("paste"), QStringLiteral("delete"), QStringLiteral("rename"), QStringLiteral("properties"),
        QStringLiteral("copyaspath"), QStringLiteral("refresh"), QStringLiteral("view"), QStringLiteral("arrange")};

    int shellProperties = -1, shellDefault = -1, shellLink = -1, shellPasteLink = -1, shellRunAs = -1;
    QMenu *openWith = nullptr;
    QMenu *shellNew = nullptr;
    QList<QObject *> extra;
    QString defaultVerb;
    for (const ShellMenu::Item &it : std::as_const(shellItems)) {
        if (it.separator) {
            extra << nullptr; // разделитель внутри раздела
            continue;
        }
        if (it.isDefault && it.children.isEmpty()) {
            shellDefault = it.id;
            defaultVerb = it.verb;
        }
        if (it.verb == u"properties") {
            shellProperties = it.id;
            continue;
        }
        if (it.verb == u"link") {
            shellLink = it.id;
            continue;
        }
        if (it.verb == u"pastelink") {
            shellPasteLink = it.id;
            continue;
        }
        if (it.verb == u"runas") {
            shellRunAs = it.id;
            continue;
        }
        if (ours.contains(it.verb))
            continue;
        if (it.verb == u"openas" || it.verb == u"openwith" || hasVerb(it, QStringLiteral("openas"))) {
            QObject *o = toQt(it, &menu);
            openWith = qobject_cast<QMenu *>(o);
            if (!openWith) {
                openWith = new QMenu(it.text, &menu);
                openWith->addAction(qobject_cast<QAction *>(o));
            }
            continue;
        }
        if (hasVerb(it, QStringLiteral("newfolder"))) {
            newContext = true;
            shellNew = qobject_cast<QMenu *>(toQt(it, &menu));
            newContext = false;
            continue;
        }
        extra << toQt(it, &menu);
    }

    if (!paths.isEmpty()) {
        // ---- элементы
        const bool single = paths.size() == 1;
        const QModelIndex cur = v->currentIndex();
        const bool dir = single && cur.isValid() && isDirAt(cur);
        const bool archive = single && !dir && isArchiveFileName(paths.first()) && !isVirtualItem(paths.first());
        QAction *open = act(Primary, L("Открыть"), [this] { openSelected(); }, QStringLiteral("Enter"));
        QFont f = open->font();
        f.setBold(true);
        open->setFont(f);
        if (dir)
            act(Primary, L("Открыть в новой вкладке"), [this, p = paths.first()] { emit openInNewTab(p); });
        if (archive) {
            const int def = shellDefault;
            act(Primary, L("Открыть в программе по умолчанию"), [this, shellPtr, def, global, shellDir, p = paths.first()] {
                if (shellPtr && def >= 0)
                    shellPtr->invoke(def, global, shellDir);
                else
                    FileOps::openPath(p);
            });
        }
        if (single && !dir && !archive && localOnly) {
            // встроенный браузер: просмотр и свои веб-приложения
            const QString p = paths.first();
            const QVector<WebApp> apps = WebApps::appsFor(p);
            if (apps.size() == 1) {
                act(Primary, L("Открыть в «%1»").arg(apps.first().name), [this, p, a = apps.first()] { emit openWebRequested(BrowserView::appUrlFor(a, p), p); });
            } else if (apps.size() > 1) {
                auto *sub = new QMenu(L("Открыть в веб-приложении"), &menu);
                for (const WebApp &a : apps)
                    sub->addAction(a.name, this, [this, p, a] { emit openWebRequested(BrowserView::appUrlFor(a, p), p); });
                nm.add(Primary, sub);
            }
            if (WebApps::isBrowserViewable(p))
                act(Primary, L("Просмотреть во вкладке"), [this, p] { emit openWebRequested(BrowserView::viewUrlFor(p), p); });
            const QString sfx = QFileInfo(p).suffix().toLower();
            if (sfx == u"html" || sfx == u"htm" || sfx == u"xhtml" || sfx == u"svg")
                nm.add(Primary, webServerMenu(&menu, QFileInfo(p).absolutePath(), p));
        }
        if (dir && localOnly)
            nm.add(Primary, webServerMenu(&menu, paths.first()));
        if (shellRunAs >= 0)
            act(Primary, L("Запуск от имени администратора"), [shellPtr, id = shellRunAs, global, shellDir] { shellPtr->invoke(id, global, shellDir); });
        if (openWith) {
            nm.add(Primary, openWith);
        } else if (single && !dir && localOnly) {
            act(Primary, L("Открыть с помощью…"), [this, p = paths.first()] { FileOps::openWith(this, p); });
        }
        if (m_searchActive)
            act(Primary, L("Открыть расположение файла"), [this] { openContainingFolder(); });
        if (dir && localOnly) {
            auto *term = new QMenu(L("Терминал в этой папке"), &menu);
#ifdef Q_OS_WIN
            const struct { TerminalPanel::Shell s; bool admin; } shells[] = {
                {TerminalPanel::Cmd, false}, {TerminalPanel::PowerShell, false}, {TerminalPanel::Cmd, true}, {TerminalPanel::PowerShell, true}};
#else
            const struct { TerminalPanel::Shell s; bool admin; } shells[] = {{TerminalPanel::Bash, false}};
#endif
            for (const auto &sh : shells) {
                term->addAction(TerminalPanel::shellName(sh.s, sh.admin), this, [this, sh, p = paths.first()] {
                    navigate(p);
                    openTerminal(sh.s, sh.admin);
                });
            }
            nm.add(Primary, term);
        }
        if (!localOnly) {
            act(Primary, L("Скачать в…"), [this, paths] {
                const QString dest = QFileDialog::getExistingDirectory(this, L("Куда сохранить"), QDir::homePath());
                if (!dest.isEmpty())
                    Transfers::copyOrMove(this, paths, dest, false);
            });
        }

        const bool writable = localOnly || isWritable();
        if (writable)
            act(Edit, L("Вырезать"), [this] { copySelected(true); }, QStringLiteral("Ctrl+X"));
        act(Edit, L("Копировать"), [this] { copySelected(false); }, QStringLiteral("Ctrl+C"));
        act(Edit, localOnly ? L("Копировать как путь") : L("Копировать адрес"), [this] { copyPathToClipboard(); }, QStringLiteral("Ctrl+Shift+C"));
        if (shellLink >= 0)
            act(Edit, L("Создать ярлык"), [shellPtr, id = shellLink, global, shellDir] { shellPtr->invoke(id, global, shellDir); });
        if (writable) {
            act(Edit, L("Переименовать"), [this] { renameSelected(); }, QStringLiteral("F2"))->setEnabled(single);
            act(Edit, L("Удалить"), [this] { deleteSelected(false); }, QStringLiteral("Del"));
            if (localOnly)
                act(Edit, L("Удалить без корзины"), [this] { deleteSelected(true); }, QStringLiteral("Shift+Del"));
        }

        for (QObject *o : std::as_const(extra)) {
            if (o)
                nm.add(Extra, o);
        }

        if (localOnly)
            act(Last, paths.size() == 1 ? L("Спросить ИИ об этом") : L("Спросить ИИ о выбранном (%1)").arg(paths.size()),
                [this, paths] { emit askAiRequested(paths); })
                ->setIcon(glyphIcon(0xE99A, QStyle::SP_MessageBoxQuestion));
        if (single && localOnly && !dir) {
            const QString p = paths.first();
            if (History::instance()->isTracked(p)) {
                act(Last, L("История версий…"), [this, p] { HistoryUi::showHistory(this, p); })->setIcon(glyphIcon(0xE81C, QStyle::SP_FileDialogContentsView));
            } else {
                act(Last, L("Писать историю изменений…"), [this, p] {
                    if (HistoryUi::askTrack(this, p))
                        emit message(L("История «%1» пишется").arg(QFileInfo(p).fileName()));
                })->setIcon(glyphIcon(0xE81C, QStyle::SP_FileDialogContentsView));
            }
        }
        if (single && localOnly)
            addGitMenu(paths.first(), dir && Git::isRepoRoot(paths.first()));
        if (single && localOnly) {
            QAction *who = act(Last, dir ? L("Кто использует папку?") : L("Кто использует файл?"), [this, p = paths.first()] { showWhoUses(p); });
            who->setIcon(glyphIcon(0xE72E, QStyle::SP_MessageBoxQuestion));
        }
        if (shellProperties >= 0)
            act(Last, L("Свойства"), [shellPtr, id = shellProperties, global, shellDir] { shellPtr->invoke(id, global, shellDir); }, QStringLiteral("Alt+Enter"));
        else
            act(Last, L("Свойства"), [this] { showProperties(); }, QStringLiteral("Alt+Enter"));
        if (localOnly)
            act(Last,
#ifdef Q_OS_WIN
                L("Показать в Проводнике Windows"),
#else
                L("Показать в файловом менеджере"),
#endif
                [p = paths.first()] { FileOps::revealInSystemExplorer(p); });
    } else {
        // ---- пустое место папки
        const bool writable = isWritable() && !m_searchActive;
        bool cutFlag = false;
        const QMimeData *md = QApplication::clipboard()->mimeData();
        const bool canPaste = writable && md
                              && (md->hasFormat(QString::fromLatin1(VirtualModel::kMime)) || !FileOps::clipboardPaths(&cutFlag).isEmpty());
        act(Primary, L("Вставить"), [this] { paste(); }, QStringLiteral("Ctrl+V"))->setEnabled(canPaste);
        if (shellPasteLink >= 0)
            act(Primary, L("Вставить ярлык"), [shellPtr, id = shellPasteLink, global, shellDir] { shellPtr->invoke(id, global, shellDir); });
        if (writable) {
            auto *create = shellNew ? shellNew : new QMenu(L("Создать"), &menu);
            create->setIcon(glyphIcon(0xE710, QStyle::SP_FileDialogNewFolder));
            // «Папку» — нашей командой (сразу с переименованием); пункт оболочки убираем
            for (QAction *a : create->actions()) {
                if (a->text().contains(QStringLiteral("Folder"), Qt::CaseInsensitive)
                    || a->text().contains(QStringLiteral("Папк"), Qt::CaseInsensitive)) {
                    create->removeAction(a);
                    break;
                }
            }
            QAction *folder = new QAction(glyphIcon(0xE8F4, QStyle::SP_DirIcon, QColor(0xE8, 0xB3, 0x3A)), L("Папку"), create);
            connect(folder, &QAction::triggered, this, [this] { newFolder(); });
            const QList<QAction *> acts = create->actions();
            create->insertAction(acts.isEmpty() ? nullptr : acts.first(), folder);
            if (!shellNew && !m_loc.isVirtual()) {
                create->addAction(L("Текстовый документ"), this, [this] {
                    const QString name = FileOps::uniqueName(m_currentPath, L("Новый текстовый документ.txt"));
                    QFile f(m_currentPath + u'/' + name);
                    if (f.open(QIODevice::WriteOnly)) {
                        f.close();
                        QTimer::singleShot(300, this, [this, name] { selectName(name, true); });
                    }
                });
            }
            nm.add(Primary, create);
        }
        if (!m_loc.isVirtual() && !m_currentPath.isEmpty()) {
            auto *term = new QMenu(L("Открыть терминал здесь"), &menu);
            term->setIcon(glyphIcon(0xE756, QStyle::SP_ComputerIcon));
#ifdef Q_OS_WIN
            const struct { TerminalPanel::Shell s; bool admin; } shells[] = {
                {TerminalPanel::Cmd, false}, {TerminalPanel::PowerShell, false}, {TerminalPanel::Cmd, true}, {TerminalPanel::PowerShell, true}};
#else
            const struct { TerminalPanel::Shell s; bool admin; } shells[] = {{TerminalPanel::Bash, false}};
#endif
            for (const auto &sh : shells)
                term->addAction(TerminalPanel::shellName(sh.s, sh.admin), this, [this, sh] { openTerminal(sh.s, sh.admin); });
            nm.add(Primary, term);
        }
        if (canOpenSsh())
            act(Primary, L("SSH-терминал"), [this] { openSshTerminal(); });
        act(Primary, L("Обновить"), [this] { refresh(); }, QStringLiteral("F5"));
        if (!m_loc.isVirtual() && !m_currentPath.isEmpty() && !m_searchActive)
            nm.add(Primary, webServerMenu(&menu, m_currentPath));

        auto *view = new QMenu(L("Вид"), &menu);
        const struct { const char *t; ViewMode m; } modes[] = {
            {"Таблица", Details}, {"Список", List}, {"Обычные значки", MediumIcons},
            {"Крупные значки", LargeIcons}, {"Огромные значки", ExtraLargeIcons}};
        for (const auto &m : modes) {
            QAction *a = view->addAction(L(m.t), this, [this, mode = m.m] {
                setViewMode(mode);
                emit statusChanged();
            });
            a->setCheckable(true);
            a->setChecked(m_viewMode == m.m);
        }
        nm.add(Edit, view);
        auto *sort = new QMenu(L("Сортировка"), &menu);
        QTreeView *tv = m_loc.isVirtual() ? m_virtualView : m_detailsView;
        const struct { const char *t; int col; } cols[] = {{"Имя", 0}, {"Дата изменения", 3}, {"Тип", 2}, {"Размер", 1}};
        for (const auto &c : cols) {
            QAction *a = sort->addAction(L(c.t), this, [tv, col = c.col] {
                const bool same = tv->header()->sortIndicatorSection() == col;
                const Qt::SortOrder order = same && tv->header()->sortIndicatorOrder() == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder;
                tv->sortByColumn(col, order);
            });
            a->setCheckable(true);
            a->setChecked(tv->header()->sortIndicatorSection() == c.col);
        }
        nm.add(Edit, sort);
        act(Edit, L("Выделить всё"), [this] { selectAllItems(); }, QStringLiteral("Ctrl+A"));

        for (QObject *o : std::as_const(extra)) {
            if (o)
                nm.add(Extra, o);
        }

        if (!m_currentPath.isEmpty()) {
            act(Last, m_loc.isVirtual() ? L("Копировать адрес папки") : L("Копировать путь к папке"), [this] { copyPathToClipboard(); });
            if (!m_loc.isVirtual())
                act(Last,
#ifdef Q_OS_WIN
                    L("Открыть в Проводнике Windows"),
#else
                    L("Открыть в файловом менеджере"),
#endif
                    [this] { FileOps::openPath(m_currentPath); });
            if (!m_loc.isVirtual() && !m_currentPath.isEmpty())
                addGitMenu(m_currentPath, Git::isRepoRoot(m_currentPath));
            if (!m_loc.isVirtual() && !m_currentPath.isEmpty()) {
                act(Last, L("Спросить ИИ об этой папке"), [this] { emit askAiRequested({m_currentPath}); })
                    ->setIcon(glyphIcon(0xE99A, QStyle::SP_MessageBoxQuestion));
                act(Last, L("Кто использует эту папку?"), [this] { showWhoUses(m_currentPath); })
                    ->setIcon(glyphIcon(0xE72E, QStyle::SP_MessageBoxQuestion));
            }
            if (shellProperties >= 0)
                act(Last, L("Свойства"), [shellPtr, id = shellProperties, global, shellDir] { shellPtr->invoke(id, global, shellDir); });
            else
                act(Last, L("Свойства"), [this] { showProperties(); });
        }
    }
    nm.exec(&menu, global);
}

// ---------------------------------------------------------------- терминал

bool FolderView::terminalVisible() const
{
    return m_terminal && m_terminal->isVisible();
}

void FolderView::openTerminal(TerminalPanel::Shell shell, bool elevated)
{
    if (!m_terminal) {
        m_terminal = new TerminalPanel(m_splitter);
        m_splitter->addWidget(m_terminal);
        m_splitter->setSizes({qMax(200, height() * 6 / 10), qMax(150, height() * 4 / 10)});
        connect(m_terminal, &TerminalPanel::closeRequested, this, [this] {
            m_terminal->hide();
            focusView();
        });
        connect(m_terminal, &TerminalPanel::syncRequested, this, [this] {
            if (!m_loc.isVirtual())
                m_terminal->cdTo(m_currentPath);
        });
    }
    m_terminal->show();
    m_lastShell = shell;
    m_lastElevated = elevated;
    const QString cwd = m_loc.isVirtual() || m_currentPath.isEmpty() ? QDir::homePath() : m_currentPath;
    m_terminal->startShell(shell, elevated, cwd);
}

void FolderView::toggleTerminal()
{
    if (m_terminal && m_terminal->isVisible()) {
        m_terminal->hide();
        focusView();
        return;
    }
    if (m_terminal && m_terminal->terminal()->isRunning()) {
        m_terminal->show();
        m_terminal->terminal()->setFocus();
        return;
    }
    if (canOpenSsh())
        openSshTerminal();
    else
        openTerminal(m_lastShell, m_lastElevated);
}

bool FolderView::canOpenSsh() const
{
    return m_loc.kind == VLocation::Remote && m_loc.scheme == u"sftp";
}

void FolderView::openSshTerminal()
{
    if (!canOpenSsh())
        return;
    const ConnectionProfile p = ConnectionStore::instance()->get(m_loc.root.mid(m_loc.root.indexOf(QStringLiteral("://")) + 3));
    if (p.id.isEmpty())
        return;
    QStringList args;
    if (p.port > 0 && p.port != 22)
        args << QStringLiteral("-p") << QString::number(p.port);
    if (!p.keyPath.isEmpty() && !p.keyPath.endsWith(QStringLiteral(".ppk"), Qt::CaseInsensitive))
        args << QStringLiteral("-i") << QDir::toNativeSeparators(p.keyPath);
    args << QStringLiteral("-t") << (p.user.isEmpty() ? p.host : p.user + u'@' + p.host);
    // Сразу в текущую папку
    if (m_loc.inner != u"/")
        args << QStringLiteral("cd '%1' && exec $SHELL -l").arg(QString(m_loc.inner).replace(u'\'', QStringLiteral("'\\''")));
    if (!m_terminal)
        openTerminal(m_lastShell, false); // создаёт панель
    m_terminal->show();
    m_terminal->startSsh(QStringLiteral("SSH: ") + p.displayName(), args);
}

// ---------------------------------------------------------------- строка состояния

QString FolderView::itemsText() const
{
    if (m_loc.isVirtual() && !m_searchActive) {
        if (m_virtualModel->loading())
            return L("Загрузка…");
        if (!m_loadError.isEmpty())
            return L("Ошибка: %1").arg(m_loadError);
        QString kind = m_loc.kind == VLocation::Archive ? L("Архив") : VfsManager::instance()->rootTitle(m_loc);
        if (m_session && !m_session->writable())
            kind += L(" · только чтение");
        return L("Элементов: %1").arg(humanCount(m_virtualModel->rowCount())) + QStringLiteral("   ·   ") + kind;
    }
    if (!m_searchActive && m_fsModel->isLoading() && m_fsModel->totalCount() == 0)
        return L("Загрузка…");
    const int count = m_searchActive ? m_searchModel->rowCount() : m_fsModel->totalCount();
    return L("Элементов: %1").arg(humanCount(count));
}

QString FolderView::selectionText() const
{
    QAbstractItemView *v = currentView();
    if (!v || !v->selectionModel())
        return QString();
    const QModelIndexList rows = v->selectionModel()->selectedRows(0);
    if (rows.isEmpty())
        return QString();
    qint64 total = 0;
    bool onlyFiles = true;
    for (const QModelIndex &i : rows) {
        if (isDirAt(i)) {
            onlyFiles = false;
            continue;
        }
        if (i.model() == m_searchModel)
            total += m_searchModel->fileSize(i.row());
        else if (i.model() == m_virtualModel)
            total += m_virtualModel->entry(i.row()).size;
        else
            total += m_fsModel->size(i);
    }
    if (onlyFiles)
        return L("Выбрано: %1 (%2)").arg(rows.size()).arg(QLocale::system().formattedDataSize(total));
    return L("Выбрано: %1").arg(rows.size());
}

// ---------------------------------------------------------------- перетаскивание

namespace {
QStringList dropSources(const QMimeData *md)
{
    if (md->hasFormat(QString::fromLatin1(VirtualModel::kMime)))
        return QString::fromUtf8(md->data(QString::fromLatin1(VirtualModel::kMime))).split(u'\n', Qt::SkipEmptyParts);
    QStringList out;
    for (const QUrl &u : md->urls()) {
        if (u.isLocalFile())
            out << u.toLocalFile();
    }
    return out;
}
} // namespace

bool FolderView::handleDragMove(QDropEvent *e, const QString &target)
{
    const QStringList src = dropSources(e->mimeData());
    if (src.isEmpty() || target.isEmpty()) {
        e->ignore();
        return false;
    }
    const VLocation tl = parseLocation(target);
    if (tl.kind == VLocation::Archive) {
        e->ignore(); // в архив не пишем
        return false;
    }
    if (tl.kind == VLocation::Remote) {
        VfsSession *s = VfsManager::instance()->existing(tl.root);
        if (s && !s->writable()) {
            e->ignore();
            return false;
        }
    }
    // По умолчанию — перемещение (в том числе между панелями), Ctrl — копирование.
    Qt::DropAction action = Qt::MoveAction;
    if (e->modifiers() & Qt::ControlModifier)
        action = Qt::CopyAction;
    if (!(e->possibleActions() & action))
        action = (e->possibleActions() & Qt::CopyAction) ? Qt::CopyAction : Qt::MoveAction;

    const Qt::CaseSensitivity cs = tl.isVirtual() ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const QString t = tl.isVirtual() ? target : QFileInfo(target).absoluteFilePath();
    bool allSame = true;
    for (const QString &p : src) {
        const QString abs = parseLocation(p).isVirtual() ? p : QFileInfo(p).absoluteFilePath();
        if (abs.compare(t, cs) == 0) {
            e->ignore(); // папку в саму себя
            return false;
        }
        if (parentPath(abs).compare(t, cs) != 0)
            allSame = false;
    }
    if (allSame && action == Qt::MoveAction) {
        e->ignore(); // перемещение в ту же папку ничего не делает
        return false;
    }
    e->setDropAction(action);
    e->accept();
    return true;
}

void FolderView::handleDrop(QDropEvent *e, const QString &target)
{
    if (!handleDragMove(e, target))
        return;
    const QStringList src = dropSources(e->mimeData());
    const bool move = e->dropAction() == Qt::MoveAction;
    // Источнику сообщаем «ничего не сделано», чтобы Qt/Проводник не удаляли файлы второй раз.
    e->setDropAction(Qt::IgnoreAction);
    e->accept();
    if (src.isEmpty())
        return;
    QPointer<FolderView> guard(this);
    QTimer::singleShot(0, this, [guard, src, target, move] {
        if (!guard)
            return;
        Transfers::copyOrMove(guard, src, target, move, [guard](const QStringList &touched) {
            if (guard)
                emit guard->filesChanged(touched);
        });
    });
}

// ---------------------------------------------------------------- события

bool FolderView::eventFilter(QObject *obj, QEvent *e)
{
    if (obj == m_searchEdit && e->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(e);
        if (ke->key() == Qt::Key_Escape) {
            if (m_searchActive || !m_searchEdit->text().isEmpty())
                exitSearch(true);
            focusView();
            return true;
        }
        if (ke->key() == Qt::Key_Down) {
            QAbstractItemView *v = currentView();
            v->setFocus();
            if (!v->currentIndex().isValid() && v->model()->rowCount(v->rootIndex()) > 0)
                v->setCurrentIndex(v->model()->index(0, 0, v->rootIndex()));
            return true;
        }
    }

    if (qobject_cast<QAbstractItemView *>(obj) && e->type() == QEvent::KeyPress
        && static_cast<QKeyEvent *>(e)->matches(QKeySequence::SelectAll)) {
        selectAllItems();
        return true;
    }
    // Del / Shift+Del прямо в списке: не зависим от того, какую вкладку окно считает активной
    // и не перехватил ли клавишу кто-то ещё (на Windows сочетание окна могло не срабатывать)
    if (qobject_cast<QAbstractItemView *>(obj) && (e->type() == QEvent::ShortcutOverride || e->type() == QEvent::KeyPress)) {
        auto *ke = static_cast<QKeyEvent *>(e);
        const Qt::KeyboardModifiers mods = ke->modifiers() & ~Qt::KeypadModifier;
        if (ke->key() == Qt::Key_Delete && (mods == Qt::NoModifier || mods == Qt::ShiftModifier)) {
            if (e->type() == QEvent::ShortcutOverride) {
                e->accept(); // клавиша придёт сюда, а не в сочетание окна
                return true;
            }
            if (!ke->isAutoRepeat() && !selectedPaths().isEmpty())
                deleteSelected(mods == Qt::ShiftModifier);
            return true;
        }
    }
    if (qobject_cast<QAbstractItemView *>(obj) && e->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(e);
        if (ke->key() == Qt::Key_Backspace) { // во время переименования фокус у редактора
            goUp();
            return true;
        }
    }

    QWidget *viewport = qobject_cast<QWidget *>(obj);
    QAbstractItemView *owner = viewport ? qobject_cast<QAbstractItemView *>(viewport->parentWidget()) : nullptr;
    if (owner && owner->viewport() == viewport) {
        switch (e->type()) {
        case QEvent::MouseButtonPress: {
            auto *me = static_cast<QMouseEvent *>(e);
            if (me->button() == Qt::BackButton) {
                goBack();
                return true;
            }
            if (me->button() == Qt::ForwardButton) {
                goForward();
                return true;
            }
            if (me->button() == Qt::MiddleButton) {
                const QModelIndex idx = owner->indexAt(me->position().toPoint());
                if (idx.isValid() && (isDirAt(idx) || (isArchiveFileName(pathAt(idx)) && !isVirtualItem(pathAt(idx))))) {
                    emit openInNewTab(pathAt(idx));
                    return true;
                }
            }
            break;
        }
        case QEvent::Wheel: {
            auto *we = static_cast<QWheelEvent *>(e);
            if (we->modifiers() & Qt::ControlModifier) {
                const int dir = we->angleDelta().y() > 0 ? 1 : -1;
                const int m = qBound(0, int(m_viewMode) + dir, int(ExtraLargeIcons));
                if (m != int(m_viewMode)) {
                    setViewMode(ViewMode(m));
                    emit statusChanged();
                }
                return true;
            }
            break;
        }
        case QEvent::DragEnter:
        case QEvent::DragMove:
        case QEvent::Drop: {
            auto *de = static_cast<QDropEvent *>(e);
            const QModelIndex idx = owner->indexAt(de->position().toPoint());
            QString target;
            if (idx.isValid() && isDirAt(idx))
                target = pathAt(idx);
            else if (!m_searchActive)
                target = m_currentPath;
            if (e->type() == QEvent::Drop) {
                handleDrop(de, target);
            } else {
                handleDragMove(de, target);
                // Вход принимаем всегда, иначе не придут события над вложенными папками.
                if (e->type() == QEvent::DragEnter && (de->mimeData()->hasUrls() || de->mimeData()->hasFormat(QString::fromLatin1(VirtualModel::kMime))))
                    de->accept();
            }
            return true;
        }
        default:
            break;
        }
    }
    return QWidget::eventFilter(obj, e);
}
