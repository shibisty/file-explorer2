#include "addressbar.h"

#include "i18n.h"
#include "iconcache.h"
#include "vfsmanager.h"

#include <QAbstractItemView>
#include <QCompleter>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QStackedWidget>
#include <QStorageInfo>
#include <QStyle>
#include <QToolButton>

namespace {
QString thisPc()
{
    return L("Этот компьютер");
}
}

AddressBar::AddressBar(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("AddressBar"));
    auto *outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    m_stack = new QStackedWidget(this);
    outer->addWidget(m_stack);

    // Страница с «хлебными крошками»
    auto *frame = new QLineEdit(this); // рамка как у поля ввода
    frame->setReadOnly(true);
    frame->setFocusPolicy(Qt::NoFocus);
    frame->setCursor(Qt::IBeamCursor);
    frame->installEventFilter(this);
    m_crumbArea = frame;
    m_crumbLayout = new QHBoxLayout(frame);
    m_crumbLayout->setContentsMargins(2, 0, 2, 0);
    m_crumbLayout->setSpacing(0);
    m_overflow = new QToolButton(frame);
    m_overflow->setText(QStringLiteral("«"));
    m_overflow->setAutoRaise(true);
    m_overflow->setPopupMode(QToolButton::InstantPopup);
    m_overflow->setMenu(new QMenu(m_overflow));
    m_overflow->setStyleSheet(QStringLiteral("QToolButton::menu-indicator{image:none;}"));
    m_stack->addWidget(frame);

    // Страница ввода пути
    m_edit = new QLineEdit(this);
    m_edit->installEventFilter(this);
    auto *completerModel = new QFileSystemModel(this);
    completerModel->setOptions(QFileSystemModel::DontWatchForChanges);
    completerModel->setFilter(QDir::AllDirs | QDir::NoDotAndDotDot | QDir::Drives);
    completerModel->setRootPath(QString());
    auto *completer = new QCompleter(completerModel, this);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    m_edit->setCompleter(completer);
    connect(m_edit, &QLineEdit::returnPressed, this, [this] { finishEditing(true); });
    m_stack->addWidget(m_edit);

    setPath(QString());
}

QString AddressBar::displayName(const QString &path)
{
    if (path.isEmpty())
        return thisPc();
    QFileInfo fi(path);
    if (fi.isRoot()) {
#ifdef Q_OS_WIN
        const QString drive = path.left(2);
        QStorageInfo si(path);
        QString label = si.isValid() ? si.name() : QString();
        if (label.isEmpty())
            label = L("Локальный диск");
        return QStringLiteral("%1 (%2)").arg(label, drive);
#else
        return QStringLiteral("/");
#endif
    }
    const QString name = fi.fileName();
    return name.isEmpty() ? QDir::toNativeSeparators(path) : name;
}

void AddressBar::setPath(const QString &path, const QString &suffixLabel)
{
    m_path = path;
    m_suffix = suffixLabel;
    m_crumbs.clear();

    const VLocation loc = parseLocation(path);
    if (loc.kind == VLocation::Remote) {
        m_crumbs << Crumb{loc.root + QStringLiteral("/"), VfsManager::instance()->rootTitle(loc), IconCache::iconForScheme(loc.scheme)};
        QString acc = loc.root;
        for (const QString &part : loc.inner.split(u'/', Qt::SkipEmptyParts)) {
            acc += u'/' + part;
            m_crumbs << Crumb{acc, part, QIcon()};
        }
        rebuild();
        m_edit->setText(VfsManager::instance()->displayPath(path).isEmpty() ? path : loc.scheme + QStringLiteral("://") + VfsManager::instance()->displayPath(path));
        if (m_stack->currentIndex() == 1 && !m_edit->hasFocus())
            m_stack->setCurrentIndex(0);
        return;
    }
#ifdef Q_OS_WIN
    m_crumbs << Crumb{QString(), thisPc(), QIcon()};
#endif
    if (!path.isEmpty()) {
        QString p = QDir::fromNativeSeparators(path);
        QString root;
        QString rest;
        if (p.startsWith(QStringLiteral("//"))) {
            const int a = p.indexOf(u'/', 2);
            const int b = a < 0 ? -1 : p.indexOf(u'/', a + 1);
            root = b < 0 ? p : p.left(b);
            rest = b < 0 ? QString() : p.mid(b + 1);
            m_crumbs << Crumb{root, QDir::toNativeSeparators(root), QIcon()};
        } else if (p.size() >= 2 && p[1] == u':') {
            root = p.left(2) + u'/';
            rest = p.mid(3);
            m_crumbs << Crumb{root, displayName(root), QIcon()};
        } else {
            root = QStringLiteral("/");
            rest = p.mid(1);
            m_crumbs << Crumb{root, QStringLiteral("/"), QIcon()};
        }
        QString acc = root;
        for (const QString &part : rest.split(u'/', Qt::SkipEmptyParts)) {
            if (!acc.endsWith(u'/'))
                acc += u'/';
            acc += part;
            // Архив отмечаем его значком: дальше идут папки внутри архива
            const bool archive = loc.kind == VLocation::Archive && acc == loc.root;
            m_crumbs << Crumb{acc, part, archive ? IconCache::archiveIcon() : QIcon()};
        }
    }
    rebuild();
    m_edit->setText(path.isEmpty() ? thisPc() : QDir::toNativeSeparators(path));
    if (m_stack->currentIndex() == 1 && !m_edit->hasFocus())
        m_stack->setCurrentIndex(0);
}

void AddressBar::rebuild()
{
    for (QWidget *w : std::as_const(m_crumbWidgets))
    {
        w->hide();
        w->deleteLater();
    }
    m_crumbWidgets.clear();
    while (QLayoutItem *it = m_crumbLayout->takeAt(0)) {
        delete it;
    }
    m_crumbLayout->addWidget(m_overflow);

    for (int i = 0; i < m_crumbs.size(); ++i) {
        const Crumb c = m_crumbs[i];
        auto *btn = new QToolButton(m_crumbArea);
        btn->setAutoRaise(true);
        btn->setText(c.label);
        if (!c.icon.isNull()) {
            btn->setIcon(c.icon);
            btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            btn->setToolTip(L("Архив: %1").arg(QDir::toNativeSeparators(c.path)));
        }
        btn->setToolTip(c.path.isEmpty() ? thisPc() : c.path.contains(QStringLiteral("://")) ? VfsManager::instance()->displayPath(c.path) : QDir::toNativeSeparators(c.path));
        btn->setFocusPolicy(Qt::NoFocus);
        connect(btn, &QToolButton::clicked, this, [this, c] { emit pathRequested(c.path); });

        auto *sep = new QToolButton(m_crumbArea);
        sep->setAutoRaise(true);
        sep->setText(QStringLiteral("›"));
        sep->setFocusPolicy(Qt::NoFocus);
        sep->setToolTip(L("Вложенные папки"));
        connect(sep, &QToolButton::clicked, this, [this, sep, c] { showSubdirMenu(sep, c.path); });

        m_crumbLayout->addWidget(btn);
        m_crumbLayout->addWidget(sep);
        m_crumbWidgets << btn << sep;
    }
    if (!m_suffix.isEmpty()) {
        auto *lbl = new QLabel(QStringLiteral("  ") + m_suffix, m_crumbArea);
        m_crumbLayout->addWidget(lbl);
        m_crumbWidgets << lbl;
    }
    m_crumbLayout->addStretch(1);
    relayout();
}

void AddressBar::relayout()
{
    const int pairs = m_crumbs.size();
    if (pairs == 0)
        return;
    const int suffixW = m_suffix.isEmpty() ? 0 : m_crumbWidgets.last()->sizeHint().width();
    const int avail = m_crumbArea->width() - m_overflow->sizeHint().width() - suffixW - 24;
    int used = 0;
    int firstVisible = pairs - 1;
    for (int i = pairs - 1; i >= 0; --i) {
        const int w = m_crumbWidgets[2 * i]->sizeHint().width() + m_crumbWidgets[2 * i + 1]->sizeHint().width();
        if (used + w > avail && i != pairs - 1)
            break;
        used += w;
        firstVisible = i;
    }
    QMenu *menu = m_overflow->menu();
    menu->clear();
    for (int i = 0; i < pairs; ++i) {
        const bool vis = i >= firstVisible;
        m_crumbWidgets[2 * i]->setVisible(vis);
        m_crumbWidgets[2 * i + 1]->setVisible(vis);
        if (!vis) {
            const Crumb c = m_crumbs[i];
            menu->addAction(c.label, this, [this, c] { emit pathRequested(c.path); });
        }
    }
    m_overflow->setVisible(firstVisible > 0);
}

void AddressBar::showSubdirMenu(QToolButton *button, const QString &path)
{
    QMenu menu;
    const VLocation loc = parseLocation(path);
    if (loc.isVirtual()) {
        QVector<VEntry> entries;
        VfsSession *s = VfsManager::instance()->existing(loc.root);
        if (s && s->cached(loc.inner, &entries)) {
            for (const VEntry &e : std::as_const(entries)) {
                if (!e.isDir)
                    continue;
                VLocation child = loc;
                child.inner = vJoin(loc.inner, e.name);
                const QString p = child.full();
                menu.addAction(style()->standardIcon(QStyle::SP_DirIcon), e.name, this, [this, p] { emit pathRequested(p); });
            }
        }
        if (menu.isEmpty())
            menu.addAction(L("(нет вложенных папок)"))->setEnabled(false);
        menu.exec(button->mapToGlobal(QPoint(0, button->height())));
        return;
    }
    QFileInfoList dirs;
    if (path.isEmpty())
        dirs = QDir::drives();
    else
        dirs = QDir(path).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
    int n = 0;
    for (const QFileInfo &fi : dirs) {
        const QString p = fi.absoluteFilePath();
        const QString label = path.isEmpty() ? displayName(p) : fi.fileName();
        menu.addAction(style()->standardIcon(path.isEmpty() ? QStyle::SP_DriveHDIcon : QStyle::SP_DirIcon), label,
                       this, [this, p] { emit pathRequested(p); });
        if (++n > 300) {
            menu.addAction(QStringLiteral("…"))->setEnabled(false);
            break;
        }
    }
    if (menu.isEmpty())
        menu.addAction(L("(нет вложенных папок)"))->setEnabled(false);
    menu.exec(button->mapToGlobal(QPoint(0, button->height())));
}

void AddressBar::startEditing()
{
    const VLocation loc = parseLocation(m_path);
    if (loc.kind == VLocation::Remote)
        m_edit->setText(loc.scheme + QStringLiteral("://") + VfsManager::instance()->displayPath(m_path));
    else
        m_edit->setText(m_path.isEmpty() ? QString() : QDir::toNativeSeparators(m_path));
    m_stack->setCurrentIndex(1);
    m_edit->setFocus();
    m_edit->selectAll();
}

void AddressBar::finishEditing(bool accept)
{
    const QString text = m_edit->text().trimmed();
    m_stack->setCurrentIndex(0);
    if (accept)
        emit pathRequested(text == thisPc() ? QString() : text);
}

void AddressBar::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    relayout();
}

bool AddressBar::eventFilter(QObject *obj, QEvent *e)
{
    if (obj == m_crumbArea && e->type() == QEvent::MouseButtonPress) {
        startEditing();
        return true;
    }
    if (obj == m_crumbArea && e->type() == QEvent::Resize)
        relayout();
    if (obj == m_edit) {
        if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(e)->key() == Qt::Key_Escape) {
            finishEditing(false);
            return true;
        }
        if (e->type() == QEvent::FocusOut) {
            auto *c = m_edit->completer();
            if (!(c && c->popup() && c->popup()->isVisible()))
                m_stack->setCurrentIndex(0);
        }
    }
    return QWidget::eventFilter(obj, e);
}
