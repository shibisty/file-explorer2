#include "whousesdialog.h"

#include "i18n.h"
#include "iconcache.h"
#include "uiutil.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSplitter>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <memory>

namespace {
QString userKey(const FileUser &u)
{
    return QStringLiteral("%1|%2|%3").arg(u.pid).arg(u.kind).arg(u.path.toLower());
}

QIcon exeIcon(const QString &exe)
{
    static QFileIconProvider provider;
    return exe.isEmpty() ? qApp->style()->standardIcon(QStyle::SP_ComputerIcon) : provider.icon(QFileInfo(exe));
}
} // namespace

WhoUsesDialog::WhoUsesDialog(const QString &path, QWidget *parent)
    : QDialog(parent)
    , m_path(path)
{
    setAttribute(Qt::WA_DeleteOnClose);
    const QFileInfo fi(path);
    setWindowTitle(L("Кто использует «%1»").arg(fi.fileName().isEmpty() ? path : fi.fileName()));
    resize(860, 460);

    auto *lay = new QVBoxLayout(this);
    auto *head = new QHBoxLayout;
    auto *icon = new QLabel(this);
    icon->setPixmap(QFileIconProvider().icon(fi).pixmap(32, 32));
    head->addWidget(icon);
    auto *title = new QLabel(QStringLiteral("<b>%1</b><br><span style='opacity:.7'>%2</span>")
                                 .arg(fi.fileName().toHtmlEscaped(), QDir::toNativeSeparators(fi.absoluteFilePath()).toHtmlEscaped()),
                             this);
    title->setTextInteractionFlags(Qt::TextSelectableByMouse);
    head->addWidget(title, 1);
    lay->addLayout(head);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    lay->addWidget(m_status);

    auto *split = new QSplitter(Qt::Vertical, this);
    m_list = new QTreeWidget(split);
    m_list->setRootIsDecorated(false);
    m_list->setAlternatingRowColors(true);
    m_list->setHeaderLabels({L("Процесс"), QStringLiteral("PID"), L("Как"), fi.isDir() ? L("Что открыто") : L("Файл"), L("Программа")});
    m_list->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(4, QHeaderView::Interactive);
    m_list->header()->resizeSection(4, 260);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_log = new QPlainTextEdit(split);
    m_log->setReadOnly(true);
    m_log->setPlaceholderText(L("Журнал слежения: кто открыл и закрыл файл, пока окно открыто"));
    m_log->hide();
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 1);
    lay->addWidget(split, 1);

    auto *buttons = new QHBoxLayout;
    m_refresh = new QPushButton(glyphIcon(0xE72C, QStyle::SP_BrowserReload), L("Обновить"), this);
    m_watch = new QPushButton(L("Следить"), this);
    m_watch->setCheckable(true);
    m_watch->setToolTip(L("Проверять каждые 2 секунды и записывать в журнал, кто открыл и закрыл"));
    m_kill = new QPushButton(L("Завершить процесс"), this);
    m_closeHandle = new QPushButton(L("Закрыть дескриптор"), this);
    m_closeHandle->setToolTip(L("Освободить файл, не завершая программу. Программа может работать неправильно или потерять данные."));
    m_openExe = new QPushButton(L("Папка программы"), this);
    m_admin = new QPushButton(style()->standardIcon(QStyle::SP_VistaShield), L("С правами администратора"), this);
    m_admin->setToolTip(L("Проверить ещё раз с правами администратора — видны процессы всех пользователей и служб"));
    auto *close = new QPushButton(L("Закрыть"), this);
    for (QPushButton *b : {m_refresh, m_watch, m_kill, m_closeHandle, m_openExe, m_admin})
        buttons->addWidget(b);
    buttons->addStretch(1);
    buttons->addWidget(close);
    lay->addLayout(buttons);

    m_timer = new QTimer(this);
    m_timer->setInterval(2000);
    connect(m_timer, &QTimer::timeout, this, [this] { refresh(); });
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    connect(m_refresh, &QPushButton::clicked, this, [this] { refresh(); });
    connect(m_admin, &QPushButton::clicked, this, [this] { refresh(true); });
    connect(m_watch, &QPushButton::toggled, this, [this](bool on) {
        m_log->setVisible(on);
        if (on) {
            log(L("Слежение включено"));
            m_timer->start();
        } else {
            m_timer->stop();
        }
    });
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, &WhoUsesDialog::updateButtons);
    connect(m_kill, &QPushButton::clicked, this, [this] {
        const FileUser *u = selected();
        if (!u)
            return;
        if (QMessageBox::warning(this, windowTitle(),
                                 L("Завершить «%1» (PID %2)? Несохранённые данные в этой программе будут потеряны.").arg(u->process).arg(u->pid),
                                 QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
            != QMessageBox::Yes)
            return;
        QString err;
        if (!FileUsage::terminate(u->pid, true, &err))
            QMessageBox::warning(this, windowTitle(), err);
        QTimer::singleShot(600, this, [this] { refresh(m_elevatedResult); });
    });
    connect(m_closeHandle, &QPushButton::clicked, this, [this] {
        const FileUser *u = selected();
        if (!u || u->kind != FileUser::Handle)
            return;
        if (QMessageBox::warning(this, windowTitle(),
                                 L("Закрыть дескриптор файла в «%1»? Программа не узнает об этом: она может работать неправильно, "
                                   "упасть или потерять данные. Надёжнее закрыть файл в самой программе.").arg(u->process),
                                 QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
            != QMessageBox::Yes)
            return;
        QString err;
        if (!FileUsage::closeHandle(u->pid, u->handle, &err))
            QMessageBox::warning(this, windowTitle(), err);
        QTimer::singleShot(300, this, [this] { refresh(m_elevatedResult); });
    });
    connect(m_openExe, &QPushButton::clicked, this, [this] {
        if (const FileUser *u = selected(); u && !u->exe.isEmpty())
            emit openFolderRequested(QFileInfo(u->exe).absolutePath());
    });
    connect(m_list, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        const FileUser *u = selected();
        if (!u)
            return;
        QMenu menu(this);
        menu.addAction(L("Копировать"), this, [u] {
            QApplication::clipboard()->setText(QStringLiteral("%1\t%2\t%3\t%4").arg(u->process).arg(u->pid).arg(QDir::toNativeSeparators(u->path),
                                                                                                                QDir::toNativeSeparators(u->exe)));
        });
        menu.addAction(m_openExe->text(), m_openExe, &QPushButton::click)->setEnabled(m_openExe->isEnabled());
        menu.addSeparator();
        menu.addAction(m_closeHandle->text(), m_closeHandle, &QPushButton::click)->setEnabled(m_closeHandle->isEnabled());
        menu.addAction(m_kill->text(), m_kill, &QPushButton::click)->setEnabled(m_kill->isEnabled());
        menu.exec(m_list->viewport()->mapToGlobal(pos));
    });

#ifndef Q_OS_WIN
    m_closeHandle->hide();
#endif
    updateButtons();
    refresh();
}

const FileUser *WhoUsesDialog::selected() const
{
    QTreeWidgetItem *it = m_list->currentItem();
    if (!it)
        return nullptr;
    const int i = it->data(0, Qt::UserRole).toInt();
    return i >= 0 && i < m_users.size() ? &m_users[i] : nullptr;
}

void WhoUsesDialog::updateButtons()
{
    const FileUser *u = selected();
    m_kill->setEnabled(u && u->pid > 4);
    m_closeHandle->setEnabled(u && u->kind == FileUser::Handle && u->handle);
    m_openExe->setEnabled(u && !u->exe.isEmpty());
    m_refresh->setEnabled(!m_busy);
    m_admin->setEnabled(!m_busy);
}

void WhoUsesDialog::log(const QString &line)
{
    m_log->appendPlainText(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss  ")) + line);
}

void WhoUsesDialog::refresh(bool elevated)
{
    if (m_busy)
        return;
    m_busy = true;
    if (m_first || elevated)
        m_status->setText(elevated ? L("Проверка с правами администратора…") : L("Поиск процессов…"));
    updateButtons();
    const QString path = m_path;
    auto result = std::make_shared<FileUsage>();
    auto err = std::make_shared<QString>();
    if (elevated) {
        // UAC и ожидание — без потока: окно подтверждения должно быть поверх нашего
        *result = FileUsage::queryElevated(path, err.get());
        m_busy = false;
        if (!err->isEmpty()) {
            m_status->setText(*err);
            updateButtons();
            return;
        }
        m_elevatedResult = true;
        showResult(*result);
        return;
    }
    const bool keepElevated = m_elevatedResult && m_watch->isChecked();
    QThread *t = QThread::create([result, path] { *result = FileUsage::query(path); });
    QPointer<WhoUsesDialog> self(this);
    connect(t, &QThread::finished, qApp, [t, self, result, keepElevated] {
        t->deleteLater();
        if (!self)
            return;
        self->m_busy = false;
        if (!keepElevated)
            self->m_elevatedResult = false;
        self->showResult(*result);
    });
    t->start();
}

void WhoUsesDialog::showResult(const FileUsage &r)
{
    // Журнал слежения: кто появился и кто ушёл с прошлой проверки
    QSet<QString> now;
    for (const FileUser &u : r.users)
        now.insert(userKey(u));
    if (!m_first && m_watch->isChecked()) {
        for (const FileUser &u : r.users) {
            if (!m_seen.contains(userKey(u)))
                log(L("+ %1 (PID %2) %3: %4").arg(u.process).arg(u.pid).arg(FileUsage::kindText(u.kind), QDir::toNativeSeparators(u.path)));
        }
        for (const FileUser &u : std::as_const(m_users)) {
            if (!now.contains(userKey(u)))
                log(L("− %1 (PID %2) больше не использует %3").arg(u.process).arg(u.pid).arg(QDir::toNativeSeparators(u.path)));
        }
    }
    m_seen = now;
    m_first = false;

    const quint32 selPid = selected() ? selected()->pid : 0;
    m_users = r.users;
    m_list->clear();
    for (int i = 0; i < m_users.size(); ++i) {
        const FileUser &u = m_users[i];
        QString proc = u.process.isEmpty() ? QStringLiteral("PID %1").arg(u.pid) : u.process;
        if (!u.appName.isEmpty() && u.appName.compare(proc, Qt::CaseInsensitive) != 0)
            proc += QStringLiteral(" — ") + u.appName;
        auto *it = new QTreeWidgetItem(m_list, {proc, QString::number(u.pid), FileUsage::kindText(u.kind), QDir::toNativeSeparators(u.path),
                                                QDir::toNativeSeparators(u.exe)});
        it->setIcon(0, exeIcon(u.exe));
        it->setData(0, Qt::UserRole, i);
        it->setToolTip(3, QDir::toNativeSeparators(u.path));
        if (u.pid == selPid && !m_list->currentItem())
            m_list->setCurrentItem(it);
    }

    QSet<quint32> pids;
    for (const FileUser &u : std::as_const(m_users))
        pids.insert(u.pid);
    QString status;
    if (!r.error.isEmpty())
        status = r.error;
    else if (m_users.isEmpty())
        status = QFileInfo(m_path).isDir() ? L("Сейчас папку и файлы в ней никто не использует.") : L("Сейчас файл никто не использует.");
    else
        status = L("Используют процессов: %1.").arg(pids.size());
    if (r.inaccessible > 0 && !r.elevated)
        status += QStringLiteral(" ") + L("Не удалось заглянуть в %1 процессов (службы, программы администратора) — нажмите «С правами администратора».")
                                          .arg(r.inaccessible);
    if (r.elevated)
        status += QStringLiteral(" ") + L("Проверено с правами администратора.");
    m_status->setText(status);
    m_admin->setVisible(!r.elevated && !FileUsage::isElevated());
    updateButtons();
}
