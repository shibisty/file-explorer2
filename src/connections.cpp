#include "connections.h"

#include "i18n.h"
#include "vfs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include "appsettings.h"
#include <QSpinBox>
#include <QUuid>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <wincrypt.h>
#endif

// ---------------------------------------------------------------- секреты

QByteArray protectSecret(const QString &plain)
{
    if (plain.isEmpty())
        return {};
    const QByteArray in = plain.toUtf8();
#ifdef Q_OS_WIN
    DATA_BLOB src{DWORD(in.size()), reinterpret_cast<BYTE *>(const_cast<char *>(in.constData()))};
    DATA_BLOB out{};
    if (CryptProtectData(&src, L"Explorer2", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        QByteArray r = "dpapi:" + QByteArray(reinterpret_cast<const char *>(out.pbData), int(out.cbData)).toBase64();
        LocalFree(out.pbData);
        return r;
    }
#endif
    return "b64:" + in.toBase64();
}

QString unprotectSecret(const QByteArray &data)
{
    if (data.startsWith("b64:"))
        return QString::fromUtf8(QByteArray::fromBase64(data.mid(4)));
#ifdef Q_OS_WIN
    if (data.startsWith("dpapi:")) {
        QByteArray raw = QByteArray::fromBase64(data.mid(6));
        DATA_BLOB src{DWORD(raw.size()), reinterpret_cast<BYTE *>(raw.data())};
        DATA_BLOB out{};
        if (CryptUnprotectData(&src, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
            const QString s = QString::fromUtf8(reinterpret_cast<const char *>(out.pbData), int(out.cbData));
            LocalFree(out.pbData);
            return s;
        }
    }
#endif
    return {};
}

// ---------------------------------------------------------------- профиль

bool ConnectionProfile::isOAuth() const
{
    return type == u"dropbox" || type == u"gdrive" || type == u"onedrive" || type == u"box";
}

int ConnectionProfile::defaultPort() const
{
    if (type == u"sftp")
        return 22;
    if (type == u"ftp" || type == u"ftps")
        return 21;
    return 0;
}

QString ConnectionProfile::displayName() const
{
    if (!name.isEmpty())
        return name;
    if (!host.isEmpty())
        return user.isEmpty() ? host : user + u'@' + host;
    for (const ConnectionType &t : connectionTypes()) {
        if (t.id == type)
            return t.name;
    }
    return type;
}

// ---------------------------------------------------------------- хранилище

ConnectionStore *ConnectionStore::instance()
{
    static ConnectionStore *s = new ConnectionStore;
    return s;
}

ConnectionStore::ConnectionStore()
{
    load();
}

QString ConnectionStore::newId()
{
    return QUuid::createUuid().toString(QUuid::Id128).left(10);
}

bool ConnectionStore::contains(const QString &id) const
{
    for (const ConnectionProfile &p : m_list) {
        if (p.id == id)
            return true;
    }
    return false;
}

ConnectionProfile ConnectionStore::get(const QString &id) const
{
    for (const ConnectionProfile &p : m_list) {
        if (p.id == id)
            return p;
    }
    return {};
}

void ConnectionStore::put(const ConnectionProfile &p)
{
    for (ConnectionProfile &q : m_list) {
        if (q.id == p.id) {
            q = p;
            save();
            emit changed();
            return;
        }
    }
    m_list << p;
    save();
    emit changed();
}

void ConnectionStore::remove(const QString &id)
{
    for (int i = 0; i < m_list.size(); ++i) {
        if (m_list[i].id == id) {
            m_list.removeAt(i);
            save();
            emit changed();
            return;
        }
    }
}

void ConnectionStore::load()
{
    AppSettings s;
    const int n = s.beginReadArray(QStringLiteral("connections"));
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        ConnectionProfile p;
        p.id = s.value(QStringLiteral("id")).toString();
        p.type = s.value(QStringLiteral("type")).toString();
        p.name = s.value(QStringLiteral("name")).toString();
        p.host = s.value(QStringLiteral("host")).toString();
        p.port = s.value(QStringLiteral("port")).toInt();
        p.user = s.value(QStringLiteral("user")).toString();
        p.password = unprotectSecret(s.value(QStringLiteral("password")).toByteArray());
        p.keyPath = s.value(QStringLiteral("keyPath")).toString();
        p.remoteDir = s.value(QStringLiteral("remoteDir")).toString();
        p.region = s.value(QStringLiteral("region")).toString();
        p.pathStyle = s.value(QStringLiteral("pathStyle")).toBool();
        p.clientId = s.value(QStringLiteral("clientId")).toString();
        p.clientSecret = unprotectSecret(s.value(QStringLiteral("clientSecret")).toByteArray());
        p.refreshToken = unprotectSecret(s.value(QStringLiteral("refreshToken")).toByteArray());
        p.accessToken = unprotectSecret(s.value(QStringLiteral("accessToken")).toByteArray());
        p.tokenExpiry = s.value(QStringLiteral("tokenExpiry")).toLongLong();
        p.hostKey = s.value(QStringLiteral("hostKey")).toString();
        if (!p.id.isEmpty() && !p.type.isEmpty())
            m_list << p;
    }
    s.endArray();
}

void ConnectionStore::save()
{
    AppSettings s;
    s.remove(QStringLiteral("connections"));
    s.beginWriteArray(QStringLiteral("connections"), m_list.size());
    for (int i = 0; i < m_list.size(); ++i) {
        const ConnectionProfile &p = m_list[i];
        s.setArrayIndex(i);
        s.setValue(QStringLiteral("id"), p.id);
        s.setValue(QStringLiteral("type"), p.type);
        s.setValue(QStringLiteral("name"), p.name);
        s.setValue(QStringLiteral("host"), p.host);
        s.setValue(QStringLiteral("port"), p.port);
        s.setValue(QStringLiteral("user"), p.user);
        s.setValue(QStringLiteral("password"), protectSecret(p.password));
        s.setValue(QStringLiteral("keyPath"), p.keyPath);
        s.setValue(QStringLiteral("remoteDir"), p.remoteDir);
        s.setValue(QStringLiteral("region"), p.region);
        s.setValue(QStringLiteral("pathStyle"), p.pathStyle);
        s.setValue(QStringLiteral("clientId"), p.clientId);
        s.setValue(QStringLiteral("clientSecret"), protectSecret(p.clientSecret));
        s.setValue(QStringLiteral("refreshToken"), protectSecret(p.refreshToken));
        s.setValue(QStringLiteral("accessToken"), protectSecret(p.accessToken));
        s.setValue(QStringLiteral("tokenExpiry"), p.tokenExpiry);
        s.setValue(QStringLiteral("hostKey"), p.hostKey);
    }
    s.endArray();
}

// ---------------------------------------------------------------- диалог

struct ConnectionDialog::Ui
{
    QComboBox *type;
    QFormLayout *form;
    QLineEdit *name, *host, *user, *password, *keyPath, *remoteDir, *region, *clientId, *clientSecret;
    QSpinBox *port;
    QCheckBox *pathStyle;
    QWidget *keyRow;
    QLabel *help;
};

ConnectionDialog::ConnectionDialog(const ConnectionProfile &profile, QWidget *parent)
    : QDialog(parent)
    , d(new Ui)
    , m_profile(profile)
{
    setWindowTitle(profile.id.isEmpty() ? L("Новое подключение") : L("Подключение"));
    setMinimumWidth(520);
    auto *lay = new QVBoxLayout(this);
    d->form = new QFormLayout;
    lay->addLayout(d->form);

    d->type = new QComboBox(this);
    for (const ConnectionType &t : connectionTypes())
        d->type->addItem(t.name, t.id);
    d->type->setCurrentIndex(qMax(0, d->type->findData(profile.type)));
    d->type->setEnabled(profile.id.isEmpty() || profile.type.isEmpty());
    d->form->addRow(L("Тип"), d->type);

    const auto edit = [this](const QString &v) {
        auto *e = new QLineEdit(v, this);
        return e;
    };
    d->name = edit(profile.name);
    d->host = edit(profile.host);
    d->port = new QSpinBox(this);
    d->port->setRange(0, 65535);
    d->port->setSpecialValueText(L("по умолчанию"));
    d->port->setValue(profile.port);
    d->user = edit(profile.user);
    d->password = edit(profile.password);
    d->password->setEchoMode(QLineEdit::Password);
    d->keyPath = edit(profile.keyPath);
    d->remoteDir = edit(profile.remoteDir);
    d->region = edit(profile.region);
    d->clientId = edit(profile.clientId);
    d->clientSecret = edit(profile.clientSecret);
    d->clientSecret->setEchoMode(QLineEdit::Password);
    d->pathStyle = new QCheckBox(L("Адреса вида endpoint/бакет (MinIO и другие свои серверы)"), this);
    d->pathStyle->setChecked(profile.pathStyle);

    d->keyRow = new QWidget(this);
    auto *kl = new QHBoxLayout(d->keyRow);
    kl->setContentsMargins(0, 0, 0, 0);
    kl->addWidget(d->keyPath);
    auto *browse = new QPushButton(L("Обзор…"), d->keyRow);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, L("Закрытый ключ"), QString(),
                                                       L("Ключи (*.pem *.key *.ppk id_*);;Все файлы (*)"));
        if (!f.isEmpty())
            d->keyPath->setText(f);
    });
    kl->addWidget(browse);

    d->form->addRow(L("Название"), d->name);
    d->form->addRow(L("Сервер"), d->host);
    d->form->addRow(L("Порт"), d->port);
    d->form->addRow(L("Пользователь"), d->user);
    d->form->addRow(L("Пароль"), d->password);
    d->form->addRow(L("Закрытый ключ"), d->keyRow);
    d->form->addRow(L("Папка"), d->remoteDir);
    d->form->addRow(L("Регион"), d->region);
    d->form->addRow(QString(), d->pathStyle);
    d->form->addRow(L("Client ID"), d->clientId);
    d->form->addRow(L("Client Secret"), d->clientSecret);

    d->help = new QLabel(this);
    d->help->setWordWrap(true);
    d->help->setTextFormat(Qt::RichText);
    d->help->setOpenExternalLinks(true);
    d->help->setTextInteractionFlags(Qt::TextBrowserInteraction);
    lay->addWidget(d->help);

    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    bb->button(QDialogButtonBox::Ok)->setText(L("Сохранить"));
    bb->button(QDialogButtonBox::Cancel)->setText(L("Отмена"));
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);

    connect(d->type, &QComboBox::currentIndexChanged, this, &ConnectionDialog::updateFields);
    updateFields();
}

ConnectionDialog::~ConnectionDialog()
{
    delete d;
}

void ConnectionDialog::updateFields()
{
    const QString t = d->type->currentData().toString();
    const bool net = t == u"sftp" || t == u"ftp" || t == u"ftps";
    const bool s3 = t == u"s3";
    const bool oauth = t == u"dropbox" || t == u"gdrive" || t == u"onedrive" || t == u"box";
    const bool git = t == u"github" || t == u"gitlab" || t == u"bitbucket";

    const auto show = [this](QWidget *w, bool on, const QString &label = QString()) {
        d->form->setRowVisible(w, on);
        if (on && !label.isEmpty()) {
            if (auto *l = qobject_cast<QLabel *>(d->form->labelForField(w)))
                l->setText(label);
        }
    };
    show(d->host, net || s3 || t == u"gitlab", s3 ? L("Endpoint") : t == u"gitlab" ? L("Сервер GitLab") : L("Сервер"));
    show(d->port, net);
    show(d->user, net || s3 || t == u"bitbucket", s3 ? L("Access Key") : L("Пользователь"));
    show(d->password, net || s3 || git, s3 ? L("Secret Key") : git ? L("Токен доступа") : L("Пароль"));
    show(d->keyRow, t == u"sftp");
    show(d->remoteDir, net || s3, s3 ? L("Бакет") : L("Начальная папка"));
    show(d->region, s3);
    show(d->pathStyle, s3);
    show(d->clientId, oauth, t == u"dropbox" ? L("App key") : L("Client ID"));
    show(d->clientSecret, t == u"gdrive" || t == u"box", L("Client Secret"));

    d->host->setPlaceholderText(s3 ? L("пусто — Amazon S3; иначе https://minio.example.com")
                               : t == u"gitlab" ? QStringLiteral("gitlab.com") : QStringLiteral("example.com"));
    d->region->setPlaceholderText(QStringLiteral("us-east-1"));
    d->remoteDir->setPlaceholderText(s3 ? L("пусто — показать все бакеты") : QStringLiteral("/"));
    d->password->setPlaceholderText(t == u"sftp" ? L("или парольная фраза ключа") : git ? L("необязательно для публичных репозиториев") : QString());

    const QString redirect = t == u"onedrive" ? QStringLiteral("http://localhost:53682/") : QStringLiteral("http://127.0.0.1:53682/");
    QString help;
    if (t == u"sftp")
        help = L("Вход по паролю или по ключу (OpenSSH или .ppk). При первом подключении программа покажет отпечаток ключа сервера и запомнит его.");
    else if (t == u"ftps")
        help = L("Явный TLS (AUTH TLS) на обычном порту 21.");
    else if (s3)
        help = L("Подходит для Amazon S3 и совместимых: MinIO, Cloudflare R2, Wasabi, DigitalOcean Spaces, Яндекс Object Storage.");
    else if (t == u"dropbox")
        help = L("Создайте приложение в <a href='https://www.dropbox.com/developers/apps/create'>Dropbox App Console</a>: Scoped access, Full Dropbox, права files.metadata.read, files.content.read, files.content.write. Redirect URI: <b>%1</b>. Вставьте App key.").arg(redirect);
    else if (t == u"gdrive")
        help = L("В <a href='https://console.cloud.google.com/apis/credentials'>Google Cloud Console</a> включите Google Drive API и создайте OAuth client ID типа <b>Desktop app</b>. Вставьте Client ID и Client Secret.");
    else if (t == u"onedrive")
        help = L("В <a href='https://portal.azure.com/#view/Microsoft_AAD_IAM/ActiveDirectoryMenuBlade/~/RegisteredApps'>Azure Portal</a> зарегистрируйте приложение (личные и рабочие аккаунты), платформа <b>Mobile and desktop applications</b>, Redirect URI: <b>%1</b>, права Files.ReadWrite и offline_access. Вставьте Application (client) ID.").arg(redirect);
    else if (t == u"box")
        help = L("В <a href='https://app.box.com/developers/console'>Box Developer Console</a> создайте Custom App (User Authentication, OAuth 2.0), Redirect URI: <b>%1</b>. Вставьте Client ID и Client Secret.").arg(redirect);
    else if (t == u"github")
        help = L("Без токена доступны публичные репозитории (60 запросов в час). С <a href='https://github.com/settings/tokens'>токеном</a> — ваши репозитории и 5000 запросов в час.");
    else if (t == u"gitlab")
        help = L("Токен: GitLab → Preferences → Access Tokens, право read_api.");
    else if (t == u"bitbucket")
        help = L("Пользователь и App password (Personal settings → App passwords, право Repositories: Read). Без них — только публичные репозитории.");
    if (oauth)
        help += QStringLiteral("<br>") + L("При первом открытии подключения откроется браузер для входа.");
    d->help->setText(help);
    adjustSize();
}

ConnectionProfile ConnectionDialog::profile() const
{
    ConnectionProfile p = m_profile;
    p.type = d->type->currentData().toString();
    if (p.id.isEmpty())
        p.id = ConnectionStore::newId();
    p.name = d->name->text().trimmed();
    p.host = d->host->text().trimmed();
    p.port = d->port->value();
    p.user = d->user->text().trimmed();
    p.password = d->password->text();
    p.keyPath = d->keyPath->text().trimmed();
    p.remoteDir = d->remoteDir->text().trimmed();
    p.region = d->region->text().trimmed();
    p.pathStyle = d->pathStyle->isChecked();
    if (p.clientId != d->clientId->text().trimmed() || p.clientSecret != d->clientSecret->text()) {
        p.refreshToken.clear(); // другое приложение — прежний вход недействителен
        p.accessToken.clear();
        p.tokenExpiry = 0;
    }
    p.clientId = d->clientId->text().trimmed();
    p.clientSecret = d->clientSecret->text();
    if (p.host != m_profile.host || p.port != m_profile.port)
        p.hostKey.clear();
    return p;
}
