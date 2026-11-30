#include "historydialog.h"

#include "appsettings.h"
#include "connections.h"
#include "fileops.h"
#include "history.h"
#include "i18n.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QStandardPaths>
#include <QStringDecoder>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTreeWidget>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

namespace {

QString human(qint64 bytes) { return QLocale::system().formattedDataSize(bytes); }

QComboBox *budgetCombo(QWidget *parent, int current)
{
    auto *c = new QComboBox(parent);
    for (const auto &b : History::budgetChoices())
        c->addItem(b.second, b.first);
    int i = c->findData(current);
    if (i < 0) {
        c->addItem(L("раз в %1 с").arg(current), current);
        i = c->count() - 1;
    }
    c->setCurrentIndex(i);
    return c;
}

QTemporaryDir &tempDir()
{
    static QTemporaryDir d;
    return d;
}

bool looksText(const QString &file)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 5 * 1024 * 1024)
        return false;
    return !f.read(8192).contains('\0');
}

QStringList readLines(const QString &file)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QByteArray data = f.readAll();
    QStringDecoder utf8(QStringDecoder::Utf8);
    QString s = utf8.decode(data);
    if (utf8.hasError())
        s = QStringDecoder(QStringDecoder::System).decode(data);
    s.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    return s.split(u'\n');
}

// Построчное сравнение: общие начало и конец отбрасываются, середина — LCS
QString diffHtml(const QStringList &a, const QStringList &b)
{
    int pre = 0;
    while (pre < a.size() && pre < b.size() && a.at(pre) == b.at(pre))
        ++pre;
    int suf = 0;
    while (suf < a.size() - pre && suf < b.size() - pre && a.at(a.size() - 1 - suf) == b.at(b.size() - 1 - suf))
        ++suf;
    const int n = int(a.size()) - pre - suf, m = int(b.size()) - pre - suf;
    struct Op { char kind; QString text; int la, lb; };
    QVector<Op> ops;
    for (int i = 0; i < pre; ++i)
        ops.append({' ', a.at(i), i + 1, i + 1});
    if (qint64(n) * qint64(m) > 30000000) {
        return L("<p>Слишком много отличий для построчного сравнения (%1 и %2 строк). Откройте обе версии рядом.</p>").arg(n).arg(m);
    }
    QVector<QVector<int>> lcs(n + 1, QVector<int>(m + 1, 0));
    for (int i = n - 1; i >= 0; --i)
        for (int j = m - 1; j >= 0; --j)
            lcs[i][j] = a.at(pre + i) == b.at(pre + j) ? lcs[i + 1][j + 1] + 1 : qMax(lcs[i + 1][j], lcs[i][j + 1]);
    int i = 0, j = 0;
    while (i < n || j < m) {
        if (i < n && j < m && a.at(pre + i) == b.at(pre + j)) {
            ops.append({' ', a.at(pre + i), pre + i + 1, pre + j + 1});
            ++i;
            ++j;
        } else if (j < m && (i == n || lcs[i][j + 1] > lcs[i + 1][j])) {
            ops.append({'+', b.at(pre + j), 0, pre + j + 1});
            ++j;
        } else {
            ops.append({'-', a.at(pre + i), pre + i + 1, 0});
            ++i;
        }
    }
    for (int k = 0; k < suf; ++k)
        ops.append({' ', a.at(a.size() - suf + k), int(a.size()) - suf + k + 1, int(b.size()) - suf + k + 1});

    // Показываем изменения и по 3 строки вокруг
    QVector<bool> show(ops.size(), false);
    int changes = 0;
    for (int k = 0; k < ops.size(); ++k) {
        if (ops.at(k).kind != ' ') {
            ++changes;
            for (int d = qMax(0, k - 3); d <= qMin(int(ops.size()) - 1, k + 3); ++d)
                show[d] = true;
        }
    }
    if (changes == 0)
        return L("<p>Содержимое одинаковое.</p>");
    QString html = QStringLiteral("<table cellspacing=0 cellpadding=1 style='font-family:monospace; white-space:pre'>");
    bool gap = false;
    for (int k = 0; k < ops.size(); ++k) {
        if (!show.at(k)) {
            if (!gap)
                html += QStringLiteral("<tr><td colspan=3 style='color:gray'>⋯</td></tr>");
            gap = true;
            continue;
        }
        gap = false;
        const Op &o = ops.at(k);
        const QString bg = o.kind == '+' ? QStringLiteral("background-color:rgba(46,160,67,0.22)")
                          : o.kind == '-' ? QStringLiteral("background-color:rgba(248,81,73,0.22)")
                                          : QString();
        html += QStringLiteral("<tr style='%1'><td style='color:gray' align=right>%2&nbsp;</td><td style='color:gray' align=right>%3&nbsp;</td><td>%4 %5</td></tr>")
                    .arg(bg, o.la ? QString::number(o.la) : QString(), o.lb ? QString::number(o.lb) : QString(), QString(QChar(o.kind == ' ' ? u' ' : QChar::fromLatin1(o.kind))),
                         o.text.toHtmlEscaped());
    }
    html += QStringLiteral("</table>");
    return html;
}

} // namespace

// ================================================================ включение истории

bool HistoryUi::askTrack(QWidget *parent, const QString &path)
{
    QDialog dlg(parent);
    dlg.setWindowTitle(L("Писать историю изменений"));
    auto *lay = new QVBoxLayout(&dlg);
    auto *head = new QLabel(L("<b>%1</b><br>Сейчас в историю запишется копия файла («оригинал»), дальше — только изменившиеся части. "
                              "Историю можно смотреть, восстанавливать назад и вперёд, сравнивать версии.")
                                .arg(QFileInfo(path).fileName().toHtmlEscaped()),
                            &dlg);
    head->setWordWrap(true);
    lay->addWidget(head);
    auto *form = new QFormLayout;
    QComboBox *budget = budgetCombo(&dlg, History::defaultBudget());
    form->addRow(L("Снимать версию:"), budget);
    lay->addLayout(form);
    auto *where = new QLabel(L("Куда писать историю:"), &dlg);
    lay->addWidget(where);
    auto *local = new QCheckBox(L("Хранилище Проводника на этом компьютере"), &dlg);
    local->setChecked(true);
    local->setEnabled(false);
    local->setToolTip(QDir::toNativeSeparators(History::instance()->storeDir()));
    lay->addWidget(local);
    QList<QPair<QCheckBox *, QString>> dests;
    for (const History::Destination &d : History::instance()->destinations()) {
        auto *cb = new QCheckBox(L("и копию — в «%1»").arg(d.name), &dlg);
        cb->setChecked(AppSettings().value(QStringLiteral("history/useDest/") + d.id, true).toBool());
        lay->addWidget(cb);
        dests.append({cb, d.id});
    }
    if (dests.isEmpty()) {
        auto *hint = new QLabel(L("Другие места (папку облака, SFTP, Google Drive…) можно добавить в Настройки → История версий."), &dlg);
        hint->setWordWrap(true);
        hint->setEnabled(false);
        lay->addWidget(hint);
    }
    auto *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    box->button(QDialogButtonBox::Ok)->setText(L("Начать"));
    QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(box);
    if (dlg.exec() != QDialog::Accepted)
        return false;
    QStringList chosen;
    for (const auto &d : std::as_const(dests)) {
        AppSettings().setValue(QStringLiteral("history/useDest/") + d.second, d.first->isChecked());
        if (d.first->isChecked())
            chosen << d.second;
    }
    History::instance()->track(path, budget->currentData().toInt(), chosen);
    return true;
}

void HistoryUi::showHistory(QWidget *parent, const QString &path)
{
    auto *dlg = new HistoryDialog(path, parent);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->show();
}

// ================================================================ окно истории

HistoryDialog::HistoryDialog(const QString &path, QWidget *parent)
    : QDialog(parent)
    , m_path(path)
{
    setWindowTitle(L("История версий — %1").arg(QFileInfo(path).fileName()));
    resize(820, 520);
    auto *lay = new QVBoxLayout(this);
    m_info = new QLabel(this);
    m_info->setWordWrap(true);
    m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lay->addWidget(m_info);

    m_list = new QTreeWidget(this);
    m_list->setRootIsDecorated(false);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setHeaderLabels({L("Версия"), L("Время"), L("Размер"), L("Изменилось"), L("Занимает"), L("Пометка")});
    m_list->header()->setStretchLastSection(true);
    m_list->setAlternatingRowColors(true);
    lay->addWidget(m_list, 1);

    auto *buttons = new QHBoxLayout;
    auto *now = new QPushButton(L("Снять версию сейчас"), this);
    m_restore = new QPushButton(L("Восстановить"), this);
    m_restore->setToolTip(L("Записать выбранную версию в файл. Текущее состояние сначала сохранится как версия — вернуться можно в любую сторону."));
    m_copy = new QPushButton(L("Сохранить копию рядом"), this);
    m_compare = new QPushButton(L("Сравнить"), this);
    m_compare->setToolTip(L("Одна выбранная версия — с текущим файлом, две — между собой"));
    buttons->addWidget(now);
    buttons->addStretch(1);
    buttons->addWidget(m_compare);
    buttons->addWidget(m_copy);
    buttons->addWidget(m_restore);
    lay->addLayout(buttons);

    auto *bottom = new QHBoxLayout;
    bottom->addWidget(new QLabel(L("Снимать версию:"), this));
    m_budget = budgetCombo(this, History::instance()->trackedInfo(path).budgetSec);
    bottom->addWidget(m_budget);
    bottom->addStretch(1);
    auto *stop = new QPushButton(L("Перестать писать историю"), this);
    bottom->addWidget(stop);
    auto *closeBtn = new QPushButton(L("Закрыть"), this);
    bottom->addWidget(closeBtn);
    lay->addLayout(bottom);

    connect(closeBtn, &QPushButton::clicked, this, &QDialog::close);
    connect(now, &QPushButton::clicked, this, [this] { History::instance()->snapshotNow(m_path, L("Вручную")); });
    connect(m_restore, &QPushButton::clicked, this, &HistoryDialog::restoreSelected);
    connect(m_copy, &QPushButton::clicked, this, &HistoryDialog::saveCopy);
    connect(m_compare, &QPushButton::clicked, this, &HistoryDialog::compare);
    connect(m_list, &QTreeWidget::itemDoubleClicked, this, [this] { compare(); });
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, [this] {
        const int n = int(selectedVersions().size());
        m_restore->setEnabled(n == 1);
        m_copy->setEnabled(n >= 1);
        m_compare->setEnabled(n == 1 || n == 2);
    });
    connect(m_budget, &QComboBox::currentIndexChanged, this, [this] { History::instance()->setBudget(m_path, m_budget->currentData().toInt()); });
    connect(stop, &QPushButton::clicked, this, [this] {
        QMessageBox box(QMessageBox::Question, L("Перестать писать историю"),
                        L("Перестать писать историю «%1»?").arg(QFileInfo(m_path).fileName()), QMessageBox::NoButton, this);
        QPushButton *keep = box.addButton(L("Остановить, историю оставить"), QMessageBox::AcceptRole);
        QPushButton *drop = box.addButton(L("Остановить и удалить историю"), QMessageBox::DestructiveRole);
        box.addButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() == keep || box.clickedButton() == drop) {
            History::instance()->untrack(m_path, box.clickedButton() == drop);
            close();
        }
    });
    connect(History::instance(), &History::versionAdded, this, [this](const QString &p) {
        if (QDir::cleanPath(p) == QDir::cleanPath(m_path))
            reload();
    });
    reload();
    emit m_list->itemSelectionChanged();
}

void HistoryDialog::reload()
{
    const QVector<History::Version> vs = History::instance()->versions(m_path);
    m_list->clear();
    qint64 total = 0;
    for (int i = int(vs.size()) - 1; i >= 0; --i) {
        const History::Version &v = vs.at(i);
        total += v.packBytes;
        auto *it = new QTreeWidgetItem(m_list);
        it->setText(0, QString::number(v.n));
        it->setData(0, Qt::UserRole, v.n);
        it->setText(1, QLocale::system().toString(v.time, QLocale::ShortFormat));
        it->setText(2, human(v.size));
        it->setText(3, v.n == 1 ? L("весь файл") : QStringLiteral("%1 · %2/%3").arg(human(v.newBytes)).arg(v.newChunks).arg(v.chunks));
        it->setToolTip(3, L("Новых данных и новых частей из всех частей версии"));
        it->setText(4, human(v.packBytes));
        it->setText(5, v.note);
        it->setTextAlignment(0, Qt::AlignRight | Qt::AlignVCenter);
        it->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        it->setTextAlignment(4, Qt::AlignRight | Qt::AlignVCenter);
    }
    for (int c = 0; c < 5; ++c)
        m_list->resizeColumnToContents(c);
    const History::Tracked t = History::instance()->trackedInfo(m_path);
    QStringList where{L("хранилище Проводника")};
    for (const History::Destination &d : History::instance()->destinations()) {
        if (t.destinations.contains(d.id))
            where << d.name;
    }
    m_info->setText(L("<b>%1</b><br>Версий: %2 · история занимает %3 · пишется в: %4")
                        .arg(QDir::toNativeSeparators(m_path).toHtmlEscaped())
                        .arg(vs.size())
                        .arg(human(total))
                        .arg(where.join(QStringLiteral(", ")).toHtmlEscaped()));
}

QList<int> HistoryDialog::selectedVersions() const
{
    QList<int> out;
    for (QTreeWidgetItem *it : m_list->selectedItems())
        out << it->data(0, Qt::UserRole).toInt();
    std::sort(out.begin(), out.end());
    return out;
}

void HistoryDialog::restoreSelected()
{
    const QList<int> sel = selectedVersions();
    if (sel.size() != 1)
        return;
    const int n = sel.first();
    if (QMessageBox::question(this, L("Восстановить версию"),
                              L("Записать версию %1 в «%2»?\n\nТекущее состояние файла сначала сохранится как версия, так что вернуться можно будет в любую сторону.")
                                  .arg(n)
                                  .arg(QFileInfo(m_path).fileName()))
        != QMessageBox::Yes)
        return;
    setEnabled(false);
    QPointer<HistoryDialog> self(this);
    History::instance()->restore(m_path, n, [self, n](bool ok, const QString &err) {
        if (!self)
            return;
        self->setEnabled(true);
        if (!ok)
            QMessageBox::warning(self, L("Восстановить версию"), err);
        self->reload();
        Q_UNUSED(n)
    });
}

void HistoryDialog::saveCopy()
{
    const QFileInfo fi(m_path);
    for (int n : selectedVersions()) {
        const QString base = fi.completeBaseName() + L(" (версия %1)").arg(n);
        const QString name = fi.suffix().isEmpty() ? base : base + u'.' + fi.suffix();
        const QString target = FileOps::uniqueName(fi.absolutePath(), name);
        const QString full = fi.absolutePath() + u'/' + target;
        QPointer<HistoryDialog> self(this);
        History::instance()->exportVersion(m_path, n, full, [self, full](bool ok, const QString &err) {
            if (!self)
                return;
            if (!ok)
                QMessageBox::warning(self, L("Сохранить копию"), err);
            else
                self->m_info->setText(L("Сохранено: %1").arg(QDir::toNativeSeparators(full).toHtmlEscaped()));
        });
    }
}

QString HistoryDialog::tempCopy(int n) const
{
    const QFileInfo fi(m_path);
    const QString base = fi.completeBaseName() + QStringLiteral(" v%1").arg(n);
    return tempDir().path() + u'/' + QUuid::createUuid().toString(QUuid::Id128).left(8) + u'-' + (fi.suffix().isEmpty() ? base : base + u'.' + fi.suffix());
}

void HistoryDialog::compare()
{
    const QList<int> sel = selectedVersions();
    if (sel.isEmpty() || sel.size() > 2)
        return;
    const int a = sel.first();
    const QString fa = tempCopy(a);
    QPointer<HistoryDialog> self(this);
    History::instance()->exportVersion(m_path, a, fa, [self, sel, fa, a](bool ok, const QString &err) {
        if (!self)
            return;
        if (!ok) {
            QMessageBox::warning(self, L("Сравнить"), err);
            return;
        }
        if (sel.size() == 1) {
            self->showDiff(fa, L("версия %1").arg(a), self->m_path, L("текущий файл"));
            return;
        }
        const int b = sel.at(1);
        const QString fb = self->tempCopy(b);
        History::instance()->exportVersion(self->m_path, b, fb, [self, fa, fb, a, b](bool ok2, const QString &err2) {
            if (!self)
                return;
            if (!ok2)
                QMessageBox::warning(self, L("Сравнить"), err2);
            else
                self->showDiff(fa, L("версия %1").arg(a), fb, L("версия %1").arg(b));
        });
    });
}

void HistoryDialog::showDiff(const QString &leftFile, const QString &leftTitle, const QString &rightFile, const QString &rightTitle)
{
    auto *dlg = new QDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(L("Сравнение: %1 → %2").arg(leftTitle, rightTitle));
    dlg->resize(900, 600);
    auto *lay = new QVBoxLayout(dlg);
    auto *view = new QTextBrowser(dlg);
    lay->addWidget(view, 1);
    const QFileInfo l(leftFile), r(rightFile);
    QString head = QStringLiteral("<p><b>%1</b> (%2) → <b>%3</b> (%4)</p>").arg(leftTitle.toHtmlEscaped(), human(l.size()), rightTitle.toHtmlEscaped(), human(r.size()));
    if (looksText(leftFile) && looksText(rightFile)) {
        view->setHtml(head + diffHtml(readLines(leftFile), readLines(rightFile)));
    } else {
        QString body = L("<p>Файл не текстовый — построчное сравнение недоступно.</p>");
        view->setHtml(head + body);
    }
    auto *buttons = new QHBoxLayout;
    auto *openL = new QPushButton(L("Открыть «%1»").arg(leftTitle), dlg);
    auto *openR = new QPushButton(L("Открыть «%1»").arg(rightTitle), dlg);
    connect(openL, &QPushButton::clicked, dlg, [leftFile] { QDesktopServices::openUrl(QUrl::fromLocalFile(leftFile)); });
    connect(openR, &QPushButton::clicked, dlg, [rightFile] { QDesktopServices::openUrl(QUrl::fromLocalFile(rightFile)); });
    buttons->addWidget(openL);
    buttons->addWidget(openR);
    buttons->addStretch(1);
    auto *close = new QPushButton(L("Закрыть"), dlg);
    connect(close, &QPushButton::clicked, dlg, &QDialog::close);
    buttons->addWidget(close);
    lay->addLayout(buttons);
    dlg->show();
}

// ================================================================ настройки

HistorySettings::HistorySettings(QWidget *parent)
    : QWidget(parent)
{
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(8);
    auto *note = new QLabel(L("Включается для отдельного файла: правый щелчок → «Писать историю изменений». "
                              "Сначала сохраняется копия файла, дальше — только изменившиеся части (FastCDC), сжатые zlib."),
                            this);
    note->setWordWrap(true);
    note->setEnabled(false);
    lay->addWidget(note);

    auto *form = new QFormLayout;
    auto *storeRow = new QHBoxLayout;
    m_store = new QLineEdit(QDir::toNativeSeparators(History::instance()->storeDir()), this);
    m_store->setReadOnly(true);
    storeRow->addWidget(m_store, 1);
    auto *browse = new QPushButton(L("Изменить…"), this);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, L("Папка хранилища истории"), History::instance()->storeDir());
        if (d.isEmpty())
            return;
        History::instance()->setStoreDir(d);
        m_store->setText(QDir::toNativeSeparators(History::instance()->storeDir()));
    });
    storeRow->addWidget(browse);
    form->addRow(L("Хранилище:"), storeRow);
    QComboBox *budget = budgetCombo(this, History::defaultBudget());
    connect(budget, &QComboBox::currentIndexChanged, this, [budget] { History::setDefaultBudget(budget->currentData().toInt()); });
    form->addRow(L("Снимать версию:"), budget);
    lay->addLayout(form);

    lay->addWidget(new QLabel(L("Куда ещё копировать историю:"), this));
    m_dest = new QListWidget(this);
    m_dest->setMaximumHeight(110);
    lay->addWidget(m_dest);
    auto *destButtons = new QHBoxLayout;
    auto *addFolder = new QPushButton(L("Добавить папку…"), this);
    addFolder->setToolTip(L("Например, папку Google Диска, OneDrive или Dropbox на этом компьютере, или сетевую папку"));
    auto *addConn = new QPushButton(L("Добавить подключение…"), this);
    addConn->setToolTip(L("SFTP, FTP, S3, Google Drive, Dropbox… — из подключений Проводника"));
    auto *removeDest = new QPushButton(L("Убрать"), this);
    destButtons->addWidget(addFolder);
    destButtons->addWidget(addConn);
    destButtons->addStretch(1);
    destButtons->addWidget(removeDest);
    lay->addLayout(destButtons);

    connect(addFolder, &QPushButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, L("Папка для копии истории"));
        if (d.isEmpty())
            return;
        QVector<History::Destination> list = History::instance()->destinations();
        History::Destination dst;
        dst.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        dst.type = QStringLiteral("folder");
        dst.path = d;
        dst.name = QFileInfo(d).fileName().isEmpty() ? QDir::toNativeSeparators(d) : QFileInfo(d).fileName();
        list << dst;
        History::instance()->setDestinations(list);
        fillDestinations();
    });
    connect(addConn, &QPushButton::clicked, this, [this, addConn] {
        QMenu menu(this);
        const QVector<ConnectionProfile> conns = ConnectionStore::instance()->all();
        if (conns.isEmpty())
            menu.addAction(L("Подключений нет — добавьте в боковой панели"))->setEnabled(false);
        for (const ConnectionProfile &p : conns) {
            menu.addAction(p.displayName(), this, [this, p] {
                bool ok = false;
                const QString remote = QInputDialog::getText(this, L("Папка на сервере"), L("Папка для истории на «%1»:").arg(p.displayName()),
                                                             QLineEdit::Normal, p.remoteDir.isEmpty() ? QStringLiteral("/") : p.remoteDir, &ok);
                if (!ok)
                    return;
                QVector<History::Destination> list = History::instance()->destinations();
                History::Destination dst;
                dst.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
                dst.type = QStringLiteral("connection");
                dst.connectionId = p.id;
                dst.path = remote.trimmed();
                dst.name = p.displayName() + QStringLiteral(": ") + (remote.trimmed().isEmpty() ? QStringLiteral("/") : remote.trimmed());
                list << dst;
                History::instance()->setDestinations(list);
                fillDestinations();
            });
        }
        menu.exec(addConn->mapToGlobal(QPoint(0, addConn->height())));
    });
    connect(removeDest, &QPushButton::clicked, this, [this] {
        QListWidgetItem *it = m_dest->currentItem();
        if (!it)
            return;
        const QString id = it->data(Qt::UserRole).toString();
        QVector<History::Destination> list = History::instance()->destinations();
        list.removeIf([&](const History::Destination &d) { return d.id == id; });
        History::instance()->setDestinations(list);
        fillDestinations();
    });

    lay->addWidget(new QLabel(L("Файлы с историей:"), this));
    m_tracked = new QTreeWidget(this);
    m_tracked->setRootIsDecorated(false);
    m_tracked->setHeaderLabels({L("Файл"), L("Версий"), L("Занимает"), L("Снимать")});
    m_tracked->setMinimumHeight(120);
    m_tracked->setMaximumHeight(200);
    lay->addWidget(m_tracked);
    connect(m_tracked, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it) {
        HistoryUi::showHistory(this, it->data(0, Qt::UserRole).toString());
    });
    connect(History::instance(), &History::trackedChanged, this, &HistorySettings::fillTracked);
    fillDestinations();
    fillTracked();
}

void HistorySettings::fillDestinations()
{
    m_dest->clear();
    for (const History::Destination &d : History::instance()->destinations()) {
        auto *it = new QListWidgetItem(d.type == u"folder" ? QStringLiteral("%1 — %2").arg(d.name, QDir::toNativeSeparators(d.path)) : d.name, m_dest);
        it->setData(Qt::UserRole, d.id);
    }
    if (m_dest->count() == 0) {
        auto *it = new QListWidgetItem(L("только хранилище Проводника"), m_dest);
        it->setFlags(Qt::NoItemFlags);
    }
}

void HistorySettings::fillTracked()
{
    m_tracked->clear();
    for (const History::Tracked &t : History::instance()->tracked()) {
        auto *it = new QTreeWidgetItem(m_tracked);
        it->setText(0, QDir::toNativeSeparators(t.path));
        it->setData(0, Qt::UserRole, t.path);
        it->setText(1, QString::number(History::instance()->versions(t.path).size()));
        it->setText(2, human(History::instance()->storedBytes(t.path)));
        QString b = QString::number(t.budgetSec);
        for (const auto &c : History::budgetChoices()) {
            if (c.first == t.budgetSec)
                b = c.second;
        }
        it->setText(3, b);
        if (!QFileInfo::exists(t.path))
            it->setForeground(0, palette().color(QPalette::Disabled, QPalette::Text));
    }
    m_tracked->resizeColumnToContents(0);
}
