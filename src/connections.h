#pragma once

#include <QDialog>
#include <QHash>
#include <QObject>
#include <QVector>

// Сохранённое подключение. Поля общие для всех типов, каждый тип берёт нужные:
//   sftp/ftp/ftps: host, port, user, password, keyPath (sftp), remoteDir
//   s3:            host = endpoint (пусто — AWS), region, user = Access Key, password = Secret Key,
//                  remoteDir = бакет (пусто — список бакетов), pathStyle
//   dropbox/gdrive/onedrive/box: clientId (+ clientSecret для Google и Box), токены — после входа
//   github/gitlab/bitbucket: password = токен (необязательно), user = имя для Bitbucket,
//                  host — свой сервер GitLab (пусто — gitlab.com)
struct ConnectionProfile
{
    QString id;
    QString type;
    QString name;
    QString host;
    int port = 0;
    QString user;
    QString password; // пароль / секрет / токен — хранится зашифрованным
    QString keyPath;
    QString remoteDir;
    QString region;
    bool pathStyle = false;
    QString clientId;
    QString clientSecret;  // хранится зашифрованным
    QString refreshToken;  // хранится зашифрованным
    QString accessToken;   // хранится зашифрованным
    qint64 tokenExpiry = 0; // мс от эпохи
    QString hostKey;       // отпечаток ключа SSH-сервера (доверие при первом подключении)

    bool isOAuth() const;
    int defaultPort() const;
    QString displayName() const;
};

class ConnectionStore : public QObject
{
    Q_OBJECT
public:
    static ConnectionStore *instance();

    QVector<ConnectionProfile> all() const { return m_list; }
    bool contains(const QString &id) const;
    ConnectionProfile get(const QString &id) const;
    void put(const ConnectionProfile &p); // добавить или обновить
    void remove(const QString &id);
    static QString newId();

signals:
    void changed();

private:
    ConnectionStore();
    void load();
    void save();
    QVector<ConnectionProfile> m_list;
};

// Окно создания/изменения подключения.
class ConnectionDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ConnectionDialog(const ConnectionProfile &profile, QWidget *parent = nullptr);
    ~ConnectionDialog() override;
    ConnectionProfile profile() const;

private:
    void updateFields();
    struct Ui;
    Ui *d;
    ConnectionProfile m_profile;
};

// Шифрование секретов: на Windows — DPAPI (только этот пользователь на этом компьютере).
QByteArray protectSecret(const QString &plain);
QString unprotectSecret(const QByteArray &data);
