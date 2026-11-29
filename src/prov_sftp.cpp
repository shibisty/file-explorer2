// SFTP на libssh2 (та же библиотека, что в ssh-editor). Без libssh2 сборка проходит, а подключение
// SFTP сообщает, что не поддерживается.
#include "providers.h"

#include "i18n.h"
#include "vfsmanager.h"

#ifdef HAVE_LIBSSH2

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

#include <libssh2.h>
#include <libssh2_sftp.h>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
using socket_t = SOCKET;
static void closeSock(socket_t s) { closesocket(s); }
static const socket_t kBadSocket = INVALID_SOCKET;
#else
#  include <netdb.h>
#  include <sys/socket.h>
#  include <unistd.h>
using socket_t = int;
static void closeSock(socket_t s) { ::close(s); }
static const socket_t kBadSocket = -1;
#endif

namespace {

thread_local QByteArray t_kbdPassword;

void kbdCallback(const char *, int, const char *, int, int numPrompts, const LIBSSH2_USERAUTH_KBDINT_PROMPT *,
                 LIBSSH2_USERAUTH_KBDINT_RESPONSE *responses, void **)
{
    for (int i = 0; i < numPrompts; ++i) {
        // Память освобождает libssh2 своим free()
        responses[i].text = static_cast<char *>(malloc(size_t(t_kbdPassword.size()) + 1));
        memcpy(responses[i].text, t_kbdPassword.constData(), size_t(t_kbdPassword.size()) + 1);
        responses[i].length = unsigned(t_kbdPassword.size());
    }
}

class SftpProvider : public Provider
{
public:
    explicit SftpProvider(const ConnectionProfile &p)
        : m_p(p) {}
    ~SftpProvider() override { disconnect(); }

    bool writable() const override { return true; }

    bool open(QString *err) override
    {
        static bool inited = [] {
#ifdef _WIN32
            WSADATA wsa;
            WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
            return libssh2_init(0) == 0;
        }();
        Q_UNUSED(inited)

        const int port = m_p.port > 0 ? m_p.port : 22;
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo *res = nullptr;
        if (getaddrinfo(m_p.host.toUtf8().constData(), QByteArray::number(port).constData(), &hints, &res) != 0 || !res)
            return fail(err, L("Не удалось найти сервер %1").arg(m_p.host));
        for (addrinfo *a = res; a; a = a->ai_next) {
            m_sock = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (m_sock == kBadSocket)
                continue;
            if (::connect(m_sock, a->ai_addr, int(a->ai_addrlen)) == 0)
                break;
            closeSock(m_sock);
            m_sock = kBadSocket;
        }
        freeaddrinfo(res);
        if (m_sock == kBadSocket)
            return fail(err, L("Не удалось подключиться к %1:%2").arg(m_p.host).arg(port));

        m_session = libssh2_session_init();
        libssh2_session_set_blocking(m_session, 1);
        libssh2_session_set_timeout(m_session, 30000);
        if (libssh2_session_handshake(m_session, m_sock) != 0)
            return sshFail(err, L("Ошибка SSH-рукопожатия"));

        if (!checkHostKey(err))
            return false;

        const QByteArray user = m_p.user.toUtf8();
        int rc = -1;
        if (!m_p.keyPath.isEmpty()) {
            const QString key = prepareKey(m_p.keyPath, err);
            if (key.isEmpty())
                return false;
            const QByteArray priv = QFile::encodeName(key);
            const QByteArray pub = QFile::encodeName(key + QStringLiteral(".pub"));
            const QByteArray pass = m_p.password.toUtf8();
            rc = libssh2_userauth_publickey_fromfile(m_session, user.constData(),
                                                     QFile::exists(key + QStringLiteral(".pub")) ? pub.constData() : nullptr,
                                                     priv.constData(), pass.isEmpty() ? nullptr : pass.constData());
        } else {
            const QByteArray pass = m_p.password.toUtf8();
            const char *methods = libssh2_userauth_list(m_session, user.constData(), unsigned(user.size()));
            const QByteArray list = methods ? QByteArray(methods) : QByteArray("password");
            if (list.contains("password"))
                rc = libssh2_userauth_password(m_session, user.constData(), pass.constData());
            if (rc != 0 && list.contains("keyboard-interactive")) {
                t_kbdPassword = pass;
                rc = libssh2_userauth_keyboard_interactive(m_session, user.constData(), &kbdCallback);
                t_kbdPassword.clear();
            }
        }
        if (rc != 0)
            return sshFail(err, L("Вход не выполнен"));

        m_sftp = libssh2_sftp_init(m_session);
        if (!m_sftp)
            return sshFail(err, L("Сервер не поддерживает SFTP"));
        return true;
    }

    void close() override { disconnect(); }

    bool list(const QString &path, QVector<VEntry> &out, QString *err) override
    {
        out.clear();
        const QByteArray p = path.toUtf8();
        LIBSSH2_SFTP_HANDLE *h = libssh2_sftp_opendir(m_sftp, p.constData());
        if (!h)
            return sftpFail(err, L("Не удалось открыть папку %1").arg(path));
        char name[2048];
        char longentry[2048];
        LIBSSH2_SFTP_ATTRIBUTES a;
        int rc;
        while ((rc = libssh2_sftp_readdir_ex(h, name, sizeof(name), longentry, sizeof(longentry), &a)) > 0) {
            VEntry e;
            e.name = QString::fromUtf8(name, rc);
            if (e.name == u"." || e.name == u"..")
                continue;
            const bool link = (a.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISLNK(a.permissions);
            if (link) {
                // Ссылка: узнаём, на что указывает
                LIBSSH2_SFTP_ATTRIBUTES t;
                const QByteArray full = vJoin(path, e.name).toUtf8();
                if (libssh2_sftp_stat(m_sftp, full.constData(), &t) == 0)
                    a = t;
            }
            e.isDir = (a.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISDIR(a.permissions);
            e.size = (a.flags & LIBSSH2_SFTP_ATTR_SIZE) ? qint64(a.filesize) : 0;
            e.mtime = (a.flags & LIBSSH2_SFTP_ATTR_ACMODTIME) ? qint64(a.mtime) * 1000 : 0;
            out << e;
        }
        libssh2_sftp_closedir(h);
        return true;
    }

    bool download(const QString &path, const QString &localFile, const Progress &progress, QString *err) override
    {
        const QByteArray p = path.toUtf8();
        LIBSSH2_SFTP_HANDLE *h = libssh2_sftp_open(m_sftp, p.constData(), LIBSSH2_FXF_READ, 0);
        if (!h)
            return sftpFail(err, L("Не удалось открыть %1").arg(path));
        LIBSSH2_SFTP_ATTRIBUTES a;
        qint64 total = libssh2_sftp_fstat(h, &a) == 0 && (a.flags & LIBSSH2_SFTP_ATTR_SIZE) ? qint64(a.filesize) : -1;
        QFile f(localFile);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            libssh2_sftp_close(h);
            return fail(err, L("Не удалось создать %1").arg(localFile));
        }
        QByteArray buf(1 << 20, Qt::Uninitialized);
        qint64 done = 0;
        ssize_t n;
        bool ok = true;
        while ((n = libssh2_sftp_read(h, buf.data(), size_t(buf.size()))) > 0) {
            if (f.write(buf.constData(), n) != n) {
                ok = fail(err, L("Не удалось записать на диск"));
                break;
            }
            done += n;
            if (progress && !progress(done, total)) {
                ok = fail(err, L("Отменено"));
                break;
            }
        }
        if (n < 0 && ok)
            ok = sftpFail(err, L("Ошибка чтения"));
        libssh2_sftp_close(h);
        f.close();
        if (!ok)
            QFile::remove(localFile);
        return ok;
    }

    bool upload(const QString &localFile, const QString &path, const Progress &progress, QString *err) override
    {
        QFile f(localFile);
        if (!f.open(QIODevice::ReadOnly))
            return fail(err, L("Не удалось прочитать %1").arg(localFile));
        const QByteArray p = path.toUtf8();
        LIBSSH2_SFTP_HANDLE *h = libssh2_sftp_open(m_sftp, p.constData(), LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT | LIBSSH2_FXF_TRUNC,
                                                   LIBSSH2_SFTP_S_IRUSR | LIBSSH2_SFTP_S_IWUSR | LIBSSH2_SFTP_S_IRGRP | LIBSSH2_SFTP_S_IROTH);
        if (!h)
            return sftpFail(err, L("Не удалось создать %1 на сервере").arg(path));
        const qint64 total = f.size();
        qint64 done = 0;
        bool ok = true;
        while (ok && !f.atEnd()) {
            const QByteArray chunk = f.read(1 << 20);
            const char *ptr = chunk.constData();
            qint64 left = chunk.size();
            while (left > 0) {
                const ssize_t w = libssh2_sftp_write(h, ptr, size_t(left));
                if (w < 0) {
                    ok = sftpFail(err, L("Ошибка записи"));
                    break;
                }
                ptr += w;
                left -= w;
                done += w;
            }
            if (ok && progress && !progress(done, total))
                ok = fail(err, L("Отменено"));
        }
        libssh2_sftp_close(h);
        return ok;
    }

    bool mkdir(const QString &path, QString *err) override
    {
        const QByteArray p = path.toUtf8();
        if (libssh2_sftp_mkdir(m_sftp, p.constData(), LIBSSH2_SFTP_S_IRWXU | LIBSSH2_SFTP_S_IRGRP | LIBSSH2_SFTP_S_IXGRP
                                                          | LIBSSH2_SFTP_S_IROTH | LIBSSH2_SFTP_S_IXOTH) != 0)
            return sftpFail(err, L("Не удалось создать папку %1").arg(path));
        return true;
    }

    bool remove(const QString &path, bool isDir, QString *err) override
    {
        const QByteArray p = path.toUtf8();
        const int rc = isDir ? libssh2_sftp_rmdir(m_sftp, p.constData()) : libssh2_sftp_unlink(m_sftp, p.constData());
        return rc == 0 || sftpFail(err, L("Не удалось удалить %1").arg(path));
    }

    bool rename(const QString &from, const QString &to, QString *err) override
    {
        const QByteArray a = from.toUtf8(), b = to.toUtf8();
        const int rc = libssh2_sftp_rename_ex(m_sftp, a.constData(), unsigned(a.size()), b.constData(), unsigned(b.size()),
                                              LIBSSH2_SFTP_RENAME_OVERWRITE | LIBSSH2_SFTP_RENAME_ATOMIC | LIBSSH2_SFTP_RENAME_NATIVE);
        return rc == 0 || sftpFail(err, L("Не удалось переименовать"));
    }

    QString initialPath() override
    {
        if (!m_p.remoteDir.isEmpty())
            return m_p.remoteDir.startsWith(u'/') ? m_p.remoteDir : u'/' + m_p.remoteDir;
        char buf[2048];
        const int n = libssh2_sftp_realpath(m_sftp, ".", buf, sizeof(buf));
        return n > 0 ? QString::fromUtf8(buf, n) : QStringLiteral("/");
    }

private:
    bool fail(QString *err, const QString &msg)
    {
        if (err)
            *err = msg;
        return false;
    }

    bool sshFail(QString *err, const QString &ctx)
    {
        char *msg = nullptr;
        int len = 0;
        if (m_session)
            libssh2_session_last_error(m_session, &msg, &len, 0);
        fail(err, msg ? ctx + QStringLiteral(": ") + QString::fromUtf8(msg, len) : ctx);
        disconnect();
        return false;
    }

    bool sftpFail(QString *err, const QString &ctx)
    {
        const unsigned long code = m_sftp ? libssh2_sftp_last_error(m_sftp) : 0;
        QString reason;
        switch (code) {
        case LIBSSH2_FX_NO_SUCH_FILE: reason = L("нет такого файла или папки"); break;
        case LIBSSH2_FX_PERMISSION_DENIED: reason = L("нет доступа"); break;
        case LIBSSH2_FX_FILE_ALREADY_EXISTS: reason = L("уже существует"); break;
        case LIBSSH2_FX_DIR_NOT_EMPTY: reason = L("папка не пуста"); break;
        case LIBSSH2_FX_NO_SPACE_ON_FILESYSTEM:
        case LIBSSH2_FX_QUOTA_EXCEEDED: reason = L("нет места"); break;
        default: {
            char *msg = nullptr;
            int len = 0;
            libssh2_session_last_error(m_session, &msg, &len, 0);
            reason = msg ? QString::fromUtf8(msg, len) : QString::number(code);
        }
        }
        return fail(err, ctx + QStringLiteral(": ") + reason);
    }

    bool checkHostKey(QString *err)
    {
        const char *hash = libssh2_hostkey_hash(m_session, LIBSSH2_HOSTKEY_HASH_SHA256);
        if (!hash)
            return true;
        const QString fp = QStringLiteral("SHA256:")
                           + QString::fromLatin1(QByteArray(hash, 32).toBase64(QByteArray::OmitTrailingEquals));
        if (fp == m_p.hostKey)
            return true;
        const QString server = QStringLiteral("%1:%2").arg(m_p.host).arg(m_p.port > 0 ? m_p.port : 22);
        const QString text = m_p.hostKey.isEmpty()
                                 ? L("Первое подключение к %1.\nОтпечаток ключа сервера:\n%2\n\nДоверять этому серверу?").arg(server, fp)
                                 : L("ВНИМАНИЕ: ключ сервера %1 изменился!\nБыло: %2\nСейчас: %3\n\nЭто может быть подменой сервера. Всё равно подключиться и запомнить новый ключ?")
                                       .arg(server, m_p.hostKey, fp);
        if (!VfsManager::instance()->askYesNo(L("Ключ SSH-сервера"), text)) {
            fail(err, L("Подключение отменено: ключ сервера не подтверждён"));
            disconnect();
            return false;
        }
        m_p.hostKey = fp;
        VfsManager::instance()->saveProfile(m_p);
        return true;
    }

    // .ppk → OpenSSH через puttygen (если установлен PuTTY)
    QString prepareKey(const QString &keyPath, QString *err)
    {
        if (!keyPath.endsWith(QStringLiteral(".ppk"), Qt::CaseInsensitive))
            return keyPath;
        QString puttygen = QStandardPaths::findExecutable(QStringLiteral("puttygen"));
#ifdef _WIN32
        for (const char *c : {"C:/Program Files/PuTTY/puttygen.exe", "C:/Program Files (x86)/PuTTY/puttygen.exe"}) {
            if (puttygen.isEmpty() && QFile::exists(QString::fromLatin1(c)))
                puttygen = QString::fromLatin1(c);
        }
#endif
        if (puttygen.isEmpty()) {
            fail(err, L("Ключ в формате .ppk: установите PuTTY (нужен puttygen) или сохраните ключ в формате OpenSSH."));
            return {};
        }
        m_tmpKey = QDir::temp().filePath(QStringLiteral("explorer2_key_%1").arg(quintptr(this)));
        QProcess proc;
        QStringList args = {keyPath, QStringLiteral("-O"), QStringLiteral("private-openssh"), QStringLiteral("-o"), m_tmpKey};
        if (!m_p.password.isEmpty()) {
            const QString passFile = m_tmpKey + QStringLiteral(".pass");
            QFile pf(passFile);
            if (pf.open(QIODevice::WriteOnly)) {
                pf.write(m_p.password.toUtf8());
                pf.close();
                args << QStringLiteral("--old-passphrase") << passFile;
            }
        }
        proc.start(puttygen, args);
        proc.waitForFinished(15000);
        QFile::remove(m_tmpKey + QStringLiteral(".pass"));
        if (proc.exitCode() != 0 || !QFile::exists(m_tmpKey)) {
            fail(err, L("Не удалось преобразовать ключ .ppk: %1").arg(QString::fromLocal8Bit(proc.readAllStandardError())));
            return {};
        }
        return m_tmpKey;
    }

    void disconnect()
    {
        if (m_sftp) {
            libssh2_sftp_shutdown(m_sftp);
            m_sftp = nullptr;
        }
        if (m_session) {
            libssh2_session_disconnect(m_session, "bye");
            libssh2_session_free(m_session);
            m_session = nullptr;
        }
        if (m_sock != kBadSocket) {
            closeSock(m_sock);
            m_sock = kBadSocket;
        }
        if (!m_tmpKey.isEmpty()) {
            QFile::remove(m_tmpKey);
            m_tmpKey.clear();
        }
    }

    ConnectionProfile m_p;
    socket_t m_sock = kBadSocket;
    LIBSSH2_SESSION *m_session = nullptr;
    LIBSSH2_SFTP *m_sftp = nullptr;
    QString m_tmpKey;
};

} // namespace

Provider *createSftpProvider(const ConnectionProfile &p, QString *)
{
    return new SftpProvider(p);
}

#else

Provider *createSftpProvider(const ConnectionProfile &, QString *err)
{
    if (err)
        *err = L("Программа собрана без libssh2, SFTP недоступен. Установите libssh2 и пересоберите.");
    return nullptr;
}

#endif
