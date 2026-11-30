#include "launcherpage.h"

#include "i18n.h"
#include "uiutil.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyle>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>
#include <memory>

namespace {

// Раскладка «потоком»: плитки слева направо с переносом строк
class FlowLayout : public QLayout
{
public:
    explicit FlowLayout(QWidget *parent, int spacing = 6) : QLayout(parent) { setSpacing(spacing); setContentsMargins(0, 0, 0, 0); }
    ~FlowLayout() override
    {
        while (QLayoutItem *i = takeAt(0))
            delete i;
    }
    void addItem(QLayoutItem *item) override { m_items << item; }
    int count() const override { return int(m_items.size()); }
    QLayoutItem *itemAt(int i) const override { return m_items.value(i); }
    QLayoutItem *takeAt(int i) override { return i >= 0 && i < m_items.size() ? m_items.takeAt(i) : nullptr; }
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override { return doLayout(QRect(0, 0, w, 0), true); }
    void setGeometry(const QRect &r) override
    {
        QLayout::setGeometry(r);
        doLayout(r, false);
    }
    QSize sizeHint() const override { return minimumSize(); }
    QSize minimumSize() const override
    {
        QSize s;
        for (QLayoutItem *i : m_items)
            s = s.expandedTo(i->minimumSize());
        return s;
    }

private:
    int doLayout(const QRect &r, bool test) const
    {
        int x = r.x(), y = r.y(), line = 0;
        for (QLayoutItem *i : m_items) {
            if (i->widget() && !i->widget()->isVisibleTo(parentWidget()))
                continue;
            const QSize sz = i->sizeHint();
            if (x + sz.width() > r.right() + 1 && line > 0) {
                x = r.x();
                y += line + spacing();
                line = 0;
            }
            if (!test)
                i->setGeometry(QRect(QPoint(x, y), sz));
            x += sz.width() + spacing();
            line = qMax(line, sz.height());
        }
        return y + line - r.y();
    }
    QList<QLayoutItem *> m_items;
};

constexpr const char *kAppMime = "application/x-explorer2-app";

// Плитка программы: значок и название, щелчок — запуск, перетаскивание — в другую группу
class AppTile : public QToolButton
{
public:
    AppTile(const AppEntry &app, const QIcon &icon, bool hidden, QWidget *parent)
        : QToolButton(parent), m_id(app.id)
    {
        setIcon(icon);
        setIconSize(QSize(36, 36));
        setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        setAutoRaise(true);
        setFixedSize(104, 82);
        setFocusPolicy(Qt::NoFocus);
        const QString t = fontMetrics().elidedText(app.name, Qt::ElideRight, 96);
        setText(t);
        setToolTip(app.name + (app.path.isEmpty() ? QString() : QStringLiteral("\n") + QDir::toNativeSeparators(app.path)));
        if (hidden) {
            // скрытая (видна при «Показать скрытые») — бледный значок
            setIcon(QIcon(icon.pixmap(36, 36, QIcon::Disabled)));
            setToolTip(toolTip() + QStringLiteral("\n") + L("Скрыто"));
        }
    }

protected:
    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton)
            m_press = e->position().toPoint();
        QToolButton::mousePressEvent(e);
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        if ((e->buttons() & Qt::LeftButton) && (e->position().toPoint() - m_press).manhattanLength() > QApplication::startDragDistance()) {
            setDown(false);
            auto *mime = new QMimeData;
            mime->setData(QString::fromLatin1(kAppMime), m_id.toUtf8());
            auto *drag = new QDrag(this);
            drag->setMimeData(mime);
            drag->setPixmap(icon().pixmap(36, 36));
            drag->exec(Qt::MoveAction);
            return;
        }
        QToolButton::mouseMoveEvent(e);
    }

private:
    QString m_id;
    QPoint m_press;
};

// Группа: заголовок и плитки; принимает перетаскиваемые плитки
class Section : public QWidget
{
public:
    Section(const QString &key, std::function<void(const QString &id, const QString &key)> onDrop, QWidget *parent)
        : QWidget(parent), m_key(key), m_onDrop(std::move(onDrop))
    {
        setAcceptDrops(true);
    }

protected:
    void dragEnterEvent(QDragEnterEvent *e) override
    {
        if (e->mimeData()->hasFormat(QString::fromLatin1(kAppMime))) {
            e->acceptProposedAction();
            m_hot = true;
            update();
        }
    }
    void dragLeaveEvent(QDragLeaveEvent *) override
    {
        m_hot = false;
        update();
    }
    void dropEvent(QDropEvent *e) override
    {
        m_hot = false;
        update();
        const QString id = QString::fromUtf8(e->mimeData()->data(QString::fromLatin1(kAppMime)));
        e->acceptProposedAction();
        const QString key = m_key;
        auto cb = m_onDrop;
        QTimer::singleShot(0, [cb, id, key] { cb(id, key); }); // после завершения перетаскивания
    }
    void paintEvent(QPaintEvent *) override
    {
        if (!m_hot)
            return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor c = accentColor();
        c.setAlphaF(0.12);
        p.setBrush(c);
        p.setPen(QPen(accentColor(), 1, Qt::DashLine));
        p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 8, 8);
    }

private:
    QString m_key;
    std::function<void(const QString &, const QString &)> m_onDrop;
    bool m_hot = false;
};

QWidget *sectionHeader(const QIcon &icon, const QString &title, int count, QWidget *parent)
{
    auto *w = new QWidget(parent);
    auto *l = new QHBoxLayout(w);
    l->setContentsMargins(0, 8, 0, 2);
    auto *ic = new QLabel(w);
    ic->setPixmap(icon.pixmap(18, 18));
    auto *t = new QLabel(QStringLiteral("<b>%1</b> <span style='opacity:.6'>%2</span>").arg(title.toHtmlEscaped()).arg(count), w);
    QFont f = t->font();
    f.setPointSizeF(f.pointSizeF() * 1.12);
    t->setFont(f);
    l->addWidget(ic);
    l->addWidget(t);
    l->addStretch(1);
    return w;
}

QWidget *pageTop(const QString &title, QWidget *parent, QVBoxLayout *&outer)
{
    outer = new QVBoxLayout(parent);
    outer->setContentsMargins(16, 12, 16, 0);
    outer->setSpacing(8);
    auto *bar = new QWidget(parent);
    auto *h = new QHBoxLayout(bar);
    h->setContentsMargins(0, 0, 0, 0);
    auto *t = new QLabel(title, bar);
    QFont f = t->font();
    f.setPointSizeF(f.pointSizeF() * 1.6);
    f.setBold(true);
    t->setFont(f);
    h->addWidget(t);
    h->addSpacing(16);
    outer->addWidget(bar);
    return bar;
}

// Общий кэш: сканирование не повторяется при каждом открытии вкладки
QVector<AppEntry> &appsCache()
{
    static QVector<AppEntry> v;
    return v;
}
bool &appsScanned()
{
    static bool b = false;
    return b;
}
QVector<GameEntry> &gamesCache()
{
    static QVector<GameEntry> v;
    return v;
}
bool &gamesScanned()
{
    static bool b = false;
    return b;
}

template <class T, class Fn, class Done>
void runInThread(QObject *ctx, Fn fn, Done done)
{
    auto result = std::make_shared<T>();
    QThread *t = QThread::create([result, fn] { *result = fn(); });
    QPointer<QObject> guard(ctx);
    QObject::connect(t, &QThread::finished, qApp, [t, result, guard, done] {
        t->deleteLater();
        done(*result, guard.data());
    });
    t->start();
}

} // namespace

// ================================================================ Программы

AppsPage::AppsPage(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("AppsPage"));
    QVBoxLayout *outer = nullptr;
    QWidget *bar = pageTop(L("Программы"), this, outer);
    auto *h = static_cast<QHBoxLayout *>(bar->layout());
    m_search = new QLineEdit(bar);
    m_search->setPlaceholderText(L("Найти программу"));
    m_search->setClearButtonEnabled(true);
    m_search->setMinimumWidth(160);
    m_search->setMaximumWidth(320);
    h->addWidget(m_search, 1);
    m_showHidden = new QCheckBox(L("Показать скрытые"), bar);
    h->addWidget(m_showHidden);
    auto *refresh = new QToolButton(bar);
    refresh->setIcon(glyphIcon(0xE72C, QStyle::SP_BrowserReload));
    refresh->setToolTip(L("Обновить список"));
    refresh->setAutoRaise(true);
    h->addWidget(refresh);
    h->addStretch(1);
    m_status = new QLabel(bar);
    m_status->setEnabled(false);
    h->addWidget(m_status);

    auto *hint = new QLabel(L("Щелчок — запустить. Плитку можно перетащить в другую группу; правая кнопка — запуск от имени администратора, расположение, группа, скрыть."), this);
    hint->setEnabled(false);
    hint->setWordWrap(true);
    outer->addWidget(hint);

    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    outer->addWidget(m_scroll, 1);

    connect(m_search, &QLineEdit::textChanged, this, &AppsPage::rebuild);
    connect(m_showHidden, &QCheckBox::toggled, this, &AppsPage::rebuild);
    connect(refresh, &QToolButton::clicked, this, [this] {
        appsScanned() = false;
        rescan();
    });
    if (appsScanned())
        rebuild();
    else
        rescan();
}

void AppsPage::rescan()
{
    if (m_scanning)
        return;
    m_scanning = true;
    m_status->setText(L("Поиск установленных программ…"));
    runInThread<QVector<AppEntry>>(this, [] { return AppCatalog::scanApps(); }, [](const QVector<AppEntry> &apps, QObject *ctx) {
        appsCache() = apps;
        appsScanned() = true;
        if (auto *self = qobject_cast<AppsPage *>(ctx)) {
            self->m_scanning = false;
            self->m_icons.clear();
            self->rebuild();
        }
    });
}

QIcon AppsPage::iconFor(const AppEntry &app)
{
    auto it = m_icons.constFind(app.id);
    if (it != m_icons.constEnd())
        return *it;
    QIcon icon;
    if (!app.icon.isNull())
        icon = QIcon(QPixmap::fromImage(app.icon));
    else if (!app.iconName.isEmpty())
        icon = QIcon::fromTheme(app.iconName);
    if (icon.isNull())
        icon = QIcon::fromTheme(QStringLiteral("application-x-executable"), style()->standardIcon(QStyle::SP_DesktopIcon));
    m_icons.insert(app.id, icon);
    return icon;
}

QString AppsPage::categoryOf(const AppEntry &app) const
{
    const QString o = AppCatalog::categoryOverride(app.id);
    return o.isEmpty() ? app.category : o;
}

void AppsPage::rebuild()
{
    const QVector<AppEntry> &apps = appsCache();
    const QString q = m_search->text().trimmed();
    const bool showHidden = m_showHidden->isChecked();
    const int scrollPos = m_scroll->verticalScrollBar() ? m_scroll->verticalScrollBar()->value() : 0;

    auto *content = new QWidget;
    auto *v = new QVBoxLayout(content);
    v->setContentsMargins(0, 0, 8, 16);
    v->setSpacing(2);
    int shown = 0;
    for (const AppCatalog::Category &c : AppCatalog::categories()) {
        QList<const AppEntry *> list;
        for (const AppEntry &a : apps) {
            const bool hidden = AppCatalog::isHidden(a.id);
            if ((hidden && !showHidden) || categoryOf(a) != c.key)
                continue;
            if (!q.isEmpty() && !a.name.contains(q, Qt::CaseInsensitive))
                continue;
            list << &a;
        }
        if (list.isEmpty() && !q.isEmpty())
            continue;
        QPointer<AppsPage> self(this);
        auto *sec = new Section(c.key, [self](const QString &id, const QString &key) {
            if (!self)
                return;
            AppCatalog::setCategoryOverride(id, key);
            self->rebuild();
        }, content);
        auto *sl = new QVBoxLayout(sec);
        sl->setContentsMargins(6, 0, 6, 6);
        sl->addWidget(sectionHeader(glyphIcon(c.glyph, QStyle::SP_DirIcon), L(c.title.toUtf8().constData()), int(list.size()), sec));
        auto *grid = new QWidget(sec);
        auto *flow = new FlowLayout(grid, 4);
        for (const AppEntry *a : std::as_const(list)) {
            auto *t = new AppTile(*a, iconFor(*a), AppCatalog::isHidden(a->id), grid);
            const AppEntry app = *a;
            connect(t, &QToolButton::clicked, this, [this, app] {
                QString err;
                if (AppCatalog::launchApp(app, false, &err))
                    emit message(L("Запущено: %1").arg(app.name));
                else
                    emit message(err);
            });
            t->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(t, &QWidget::customContextMenuRequested, this, [this, t, app](const QPoint &pos) { showMenu(app, t->mapToGlobal(pos)); });
            flow->addWidget(t);
        }
        if (list.isEmpty()) {
            auto *empty = new QLabel(L("Перетащите сюда программы"), grid);
            empty->setEnabled(false);
            flow->addWidget(empty);
        }
        sl->addWidget(grid);
        v->addWidget(sec);
        shown += int(list.size());
    }
    v->addStretch(1);
    m_scroll->setWidget(content);
    m_content = content;
    QTimer::singleShot(0, this, [this, scrollPos] { m_scroll->verticalScrollBar()->setValue(scrollPos); });
    m_status->setText(m_scanning ? L("Поиск установленных программ…") : L("Программ: %1").arg(shown));
}

void AppsPage::showMenu(const AppEntry &app, const QPoint &globalPos)
{
    QMenu menu(this);
    menu.addAction(L("Запустить"), this, [this, app] {
        QString err;
        if (!AppCatalog::launchApp(app, false, &err))
            emit message(err);
    });
#ifdef Q_OS_WIN
    if (!app.path.isEmpty() && QFileInfo::exists(app.path))
        menu.addAction(style()->standardIcon(QStyle::SP_VistaShield), L("Запуск от имени администратора"), this, [this, app] {
            QString err;
            if (!AppCatalog::launchApp(app, true, &err))
                emit message(err);
        });
#endif
    if (!app.path.isEmpty() && QFileInfo::exists(app.path))
        menu.addAction(L("Открыть расположение файла"), this, [this, app] { emit openFolderRequested(QFileInfo(app.path).absolutePath()); });
    menu.addSeparator();
    QMenu *cat = menu.addMenu(L("Группа"));
    const QString cur = categoryOf(app);
    for (const AppCatalog::Category &c : AppCatalog::categories()) {
        QAction *a = cat->addAction(glyphIcon(c.glyph, QStyle::SP_DirIcon), L(c.title.toUtf8().constData()), this, [this, app, key = c.key] {
            AppCatalog::setCategoryOverride(app.id, key == app.category ? QString() : key);
            rebuild();
        });
        a->setCheckable(true);
        a->setChecked(c.key == cur);
    }
    if (!AppCatalog::categoryOverride(app.id).isEmpty()) {
        cat->addSeparator();
        cat->addAction(L("Как определено автоматически"), this, [this, app] {
            AppCatalog::setCategoryOverride(app.id, QString());
            rebuild();
        });
    }
    const bool hidden = AppCatalog::isHidden(app.id);
    menu.addAction(hidden ? L("Показывать") : L("Скрыть"), this, [this, app, hidden] {
        AppCatalog::setHidden(app.id, !hidden);
        rebuild();
    });
    menu.exec(globalPos);
}

// ================================================================ Игры

namespace {

// Карточка игры: обложка (Steam) или значок игры на фоне в цвете лаунчера
class GameTile : public QWidget
{
public:
    GameTile(const GameEntry &g, QWidget *parent) : QWidget(parent), m_game(g)
    {
        setFixedSize(132, 198);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover);
        setToolTip(g.name + QStringLiteral("\n") + AppCatalog::launcherTitle(g.launcher)
                   + (g.installDir.isEmpty() ? QString() : QStringLiteral("\n") + QDir::toNativeSeparators(g.installDir)));
        if (!g.coverPath.isEmpty())
            m_cover = QPixmap(g.coverPath);
        if (!g.icon.isNull())
            m_icon = QPixmap::fromImage(g.icon);
    }
    std::function<void()> onClick;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRectF r = QRectF(rect()).adjusted(2, 2, -2, -2);
        QPainterPath clip;
        clip.addRoundedRect(r, 8, 8);
        p.setClipPath(clip);
        if (!m_cover.isNull()) {
            const QPixmap scaled = m_cover.scaled(r.size().toSize(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            p.drawPixmap(QPointF(r.left() - (scaled.width() - r.width()) / 2, r.top() - (scaled.height() - r.height()) / 2), scaled);
        } else {
            QLinearGradient grad(r.topLeft(), r.bottomRight());
            const QColor c = launcherColor(m_game.launcher);
            grad.setColorAt(0, c.lighter(125));
            grad.setColorAt(1, c.darker(140));
            p.fillRect(r, grad);
            if (!m_icon.isNull()) {
                const int s = 64;
                p.drawPixmap(QRectF(r.center().x() - s / 2.0, r.top() + 36, s, s), m_icon, m_icon.rect());
            }
            // название — у обложек Steam оно уже на картинке
            p.setPen(Qt::white);
            QFont f = font();
            f.setBold(true);
            p.setFont(f);
            p.drawText(r.adjusted(8, 112, -8, -8), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, m_game.name);
        }
        if (underMouse()) {
            p.fillRect(r, QColor(0, 0, 0, 90));
            p.setPen(Qt::white);
            QFont f = font();
            f.setBold(true);
            f.setPointSizeF(f.pointSizeF() * 1.15);
            p.setFont(f);
            p.drawText(r, Qt::AlignCenter, QStringLiteral("▶  ") + L("Играть"));
        }
        p.setClipping(false);
        p.setPen(QPen(underMouse() ? accentColor() : QColor(128, 128, 128, 80), underMouse() ? 2 : 1));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(r, 8, 8);
    }
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint()) && onClick)
            onClick();
    }
    bool event(QEvent *e) override
    {
        if (e->type() == QEvent::HoverEnter || e->type() == QEvent::HoverLeave)
            update();
        return QWidget::event(e);
    }

private:
    static QColor launcherColor(const QString &l)
    {
        if (l == u"steam")
            return QColor(0x1b2838);
        if (l == u"gog")
            return QColor(0x86328a);
        if (l == u"epic")
            return QColor(0x2a2a2a);
        if (l == u"ubisoft")
            return QColor(0x0070ff);
        if (l == u"ea")
            return QColor(0xff4747);
        return QColor(0x444444);
    }
    GameEntry m_game;
    QPixmap m_cover, m_icon;
};

} // namespace

GamesPage::GamesPage(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("GamesPage"));
    QVBoxLayout *outer = nullptr;
    QWidget *bar = pageTop(L("Игры"), this, outer);
    auto *h = static_cast<QHBoxLayout *>(bar->layout());
    m_search = new QLineEdit(bar);
    m_search->setPlaceholderText(L("Найти игру"));
    m_search->setClearButtonEnabled(true);
    m_search->setMinimumWidth(160);
    m_search->setMaximumWidth(280);
    h->addWidget(m_search, 1);
    m_showHidden = new QCheckBox(L("Показать скрытые"), bar);
    h->addWidget(m_showHidden);
    connect(m_showHidden, &QCheckBox::toggled, this, &GamesPage::rebuild);
    auto *refresh = new QToolButton(bar);
    refresh->setIcon(glyphIcon(0xE72C, QStyle::SP_BrowserReload));
    refresh->setToolTip(L("Найти игры заново"));
    refresh->setAutoRaise(true);
    h->addWidget(refresh);
    h->addStretch(1);
    m_status = new QLabel(bar);
    m_status->setEnabled(false);
    h->addWidget(m_status);

    // Фильтр по лаунчеру
    m_filters = new QWidget(this);
    auto *fl = new QHBoxLayout(m_filters);
    fl->setContentsMargins(0, 0, 0, 0);
    fl->setSpacing(4);
    m_filterGroup = new QButtonGroup(this);
    m_filterGroup->setExclusive(true);
    outer->addWidget(m_filters);

    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    outer->addWidget(m_scroll, 1);

    connect(m_search, &QLineEdit::textChanged, this, &GamesPage::rebuild);
    connect(refresh, &QToolButton::clicked, this, [this] {
        gamesScanned() = false;
        rescan();
    });
    if (gamesScanned())
        rebuild();
    else
        rescan();
}

void GamesPage::rescan()
{
    if (m_scanning)
        return;
    m_scanning = true;
    m_status->setText(L("Поиск игр в Steam, GOG, Epic Games, Ubisoft Connect, EA app…"));
    runInThread<QVector<GameEntry>>(this, [] { return AppCatalog::scanGames(); }, [](const QVector<GameEntry> &games, QObject *ctx) {
        gamesCache() = games;
        gamesScanned() = true;
        if (auto *self = qobject_cast<GamesPage *>(ctx)) {
            self->m_scanning = false;
            self->rebuild();
        }
    });
}

void GamesPage::rebuild()
{
    const QVector<GameEntry> &games = gamesCache();
    const QString q = m_search->text().trimmed();
    const QStringList launchers{QStringLiteral("steam"), QStringLiteral("gog"), QStringLiteral("epic"), QStringLiteral("ubisoft"), QStringLiteral("ea")};

    // кнопки-фильтры с числом игр
    QLayout *fl = m_filters->layout();
    while (QLayoutItem *i = fl->takeAt(0)) {
        delete i->widget();
        delete i;
    }
    QHash<QString, int> counts;
    int visibleTotal = 0;
    for (const GameEntry &g : games) {
        if (!AppCatalog::isHidden(g.id)) {
            counts[g.launcher]++;
            ++visibleTotal;
        }
    }
    const auto chip = [this, fl](const QString &key, const QString &text) {
        auto *b = new QToolButton(m_filters);
        b->setText(text);
        b->setCheckable(true);
        b->setAutoRaise(true);
        b->setChecked(m_filter == key);
        m_filterGroup->addButton(b);
        connect(b, &QToolButton::clicked, this, [this, key] {
            m_filter = key;
            rebuild();
        });
        fl->addWidget(b);
    };
    chip(QString(), L("Все (%1)").arg(visibleTotal));
    for (const QString &l : launchers) {
        if (counts.value(l))
            chip(l, QStringLiteral("%1 (%2)").arg(AppCatalog::launcherTitle(l)).arg(counts.value(l)));
    }
    static_cast<QHBoxLayout *>(fl)->addStretch(1);

    auto *content = new QWidget;
    auto *v = new QVBoxLayout(content);
    v->setContentsMargins(0, 0, 8, 16);
    v->setSpacing(4);
    int shown = 0;
    for (const QString &l : launchers) {
        if (!m_filter.isEmpty() && m_filter != l)
            continue;
        QList<const GameEntry *> list;
        for (const GameEntry &g : games) {
            if (g.launcher != l || (AppCatalog::isHidden(g.id) && !m_showHidden->isChecked()))
                continue;
            if (!q.isEmpty() && !g.name.contains(q, Qt::CaseInsensitive))
                continue;
            list << &g;
        }
        if (list.isEmpty())
            continue;
        v->addWidget(sectionHeader(glyphIcon(0xE7FC, QStyle::SP_DirIcon), AppCatalog::launcherTitle(l), int(list.size()), content));
        auto *grid = new QWidget(content);
        auto *flow = new FlowLayout(grid, 10);
        for (const GameEntry *g : std::as_const(list)) {
            auto *t = new GameTile(*g, grid);
            const GameEntry game = *g;
            t->onClick = [this, game] {
                QString err;
                if (AppCatalog::launchGame(game, &err))
                    emit message(L("Запуск: %1").arg(game.name));
                else
                    emit message(err);
            };
            t->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(t, &QWidget::customContextMenuRequested, this, [this, t, game](const QPoint &pos) { showMenu(game, t->mapToGlobal(pos)); });
            flow->addWidget(t);
        }
        v->addWidget(grid);
        shown += int(list.size());
    }
    if (shown == 0 && !m_scanning) {
        auto *empty = new QLabel(q.isEmpty() ? L("Игры не найдены. Поддерживаются Steam, GOG Galaxy, Epic Games, Ubisoft Connect и EA app "
                                                 "(в Linux — Steam). Установите игру в лаунчере и нажмите «Найти игры заново».")
                                             : L("Ничего не найдено"),
                                 content);
        empty->setWordWrap(true);
        empty->setEnabled(false);
        v->addWidget(empty);
    }
    v->addStretch(1);
    m_scroll->setWidget(content);
    m_content = content;
    m_status->setText(m_scanning ? L("Поиск игр…") : L("Игр: %1").arg(shown));
}

void GamesPage::showMenu(const GameEntry &g, const QPoint &globalPos)
{
    QMenu menu(this);
    menu.addAction(QStringLiteral("▶  ") + L("Играть"), this, [this, g] {
        QString err;
        if (!AppCatalog::launchGame(g, &err))
            emit message(err);
    });
    if (!g.installDir.isEmpty() && QFileInfo(g.installDir).isDir())
        menu.addAction(L("Открыть папку игры"), this, [this, g] { emit openFolderRequested(g.installDir); });
    if (!g.storeUri.isEmpty())
        menu.addAction(L("Открыть в %1").arg(AppCatalog::launcherTitle(g.launcher)), this, [g] { QDesktopServices::openUrl(QUrl(g.storeUri)); });
    menu.addSeparator();
    const bool hidden = AppCatalog::isHidden(g.id);
    menu.addAction(hidden ? L("Показывать") : L("Скрыть"), this, [this, g, hidden] {
        AppCatalog::setHidden(g.id, !hidden);
        rebuild();
    });
    menu.exec(globalPos);
}
