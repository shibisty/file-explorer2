// FTP / FTPS (явный TLS) поверх QTcpSocket / QSslSocket. Работает в потоке сессии,
// все операции блокирующие (waitFor*).
#include "providers.h"

#include "i18n.h"

#include <QDateTime>
#include <QFile>
#include <QRegularExpression>
#include <QSslSocket>
#include <QTcpSocket>
#include <QTimeZone>

#include <memory>

namespace {

class FtpProvider : public Provider
{
public:
    FtpProvider(const ConnectionProfile &p, bool tls)
        : m_p(p), m_tls(tls) {}

    bool writable() const override { return true; }

    bool open(QString *err) override
    {
        m_ctrl = std::make_unique<QSslSocket>();
        const int port = m_p.port > 0 ? m_p.port : 21;
        m_ctrl->connectToHost(m_p.host, quint16(port));
        if (!m_ctrl->waitForConnected(15000))
            return fail(err, L("Не удалось подключиться к %1:%2 — %3").arg(m_p.host).arg(port).arg(m_ctrl->errorString()));
        if (readReply() != 220)
            return fail(err, L("Сервер не готов: %1").arg(m_last));
        if (m_tls) {
            if (command("AUTH TLS") != 234)
                return fail(err, L("Сервер не поддерживает TLS: %1").arg(m_last));
            m_ctrl->startClientEncryption();
            if (!m_ctrl->waitForEncrypted(15000))
                return fail(err, L("Ошибка TLS: %1").arg(m_ctrl->errorString()));
        }
        const QString user = m_p.user.isEmpty() ? QStringLiteral("anonymous") : m_p.user;
        int c = command("USER " + user.toUtf8());
        if (c == 331)
            c = command("PASS " + (m_p.user.isEmpty() ? QByteArray("anonymous@") : m_p.password.toUtf8()));
        if (c != 230 && c != 202)
            return fail(err, L("Вход не выполнен: %1").arg(m_last));
        if (m_tls) {
            command("PBSZ 0");
            if (command("PROT P") != 200)
                return fail(err, L("Сервер не включил шифрование данных: %1").arg(m_last));
        }
        command("OPTS UTF8 ON");
        command("TYPE I");
        if (command("FEAT") == 211)
            m_mlsd = m_last.contains(QStringLiteral("MLSD"), Qt::CaseInsensitive);
        return true;
    }

    void close() override
    {
        if (m_ctrl && m_ctrl->state() == QAbstractSocket::ConnectedState) {
            command("QUIT");
            m_ctrl->disconnectFromHost();
        }
    }

    bool list(const QString &path, QVector<VEntry> &out, QString *err) override
    {
        out.clear();
        QByteArray data;
        const QByteArray p = enc(path);
        bool ok = false;
        if (m_mlsd)
            ok = transfer("MLSD " + p, &data, nullptr, nullptr, err);
        if (!ok) {
            if (command("CWD " + p) / 100 != 2)
                return fail(err, L("Папка недоступна: %1").arg(m_last));
            if (!transfer("LIST -a", &data, nullptr, nullptr, err) && !transfer("LIST", &data, nullptr, nullptr, err))
                return false;
            parseList(data, out);
            return true;
        }
        for (const QByteArray &rawLine : data.split('\n')) {
            const QString line = QString::fromUtf8(rawLine).trimmed();
            const int sp = line.indexOf(u' ');
            if (sp < 0)
                continue;
            VEntry e;
            e.name = line.mid(sp + 1);
            bool skip = false;
            for (const QString &fact : line.left(sp).split(u';', Qt::SkipEmptyParts)) {
                const int eq = fact.indexOf(u'=');
                const QString k = fact.left(eq).toLower();
                const QString v = fact.mid(eq + 1);
                if (k == u"type") {
                    const QString t = v.toLower();
                    if (t == u"cdir" || t == u"pdir")
                        skip = true;
                    e.isDir = t == u"dir";
                } else if (k == u"size") {
                    e.size = v.toLongLong();
                } else if (k == u"modify") {
                    QDateTime dt = QDateTime::fromString(v.left(14), QStringLiteral("yyyyMMddHHmmss"));
                    dt.setTimeZone(QTimeZone::utc());
                    e.mtime = dt.isValid() ? dt.toMSecsSinceEpoch() : 0;
                }
            }
            if (!skip && e.name != u"." && e.name != u"..")
                out << e;
        }
        return true;
    }

    bool download(const QString &path, const QString &localFile, const Progress &progress, QString *err) override
    {
        QFile f(localFile);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return fail(err, L("Не удалось создать %1").arg(localFile));
        const bool ok = transfer("RETR " + enc(path), nullptr, &f, nullptr, err, progress);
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
        return transfer("STOR " + enc(path), nullptr, nullptr, &f, err, progress);
    }

    bool mkdir(const QString &path, QString *err) override
    {
        return command("MKD " + enc(path)) == 257 || fail(err, m_last);
    }

    bool remove(const QString &path, bool isDir, QString *err) override
    {
        return command((isDir ? "RMD " : "DELE ") + enc(path)) / 100 == 2 || fail(err, m_last);
    }

    bool rename(const QString &from, const QString &to, QString *err) override
    {
        if (command("RNFR " + enc(from)) != 350)
            return fail(err, m_last);
        return command("RNTO " + enc(to)) / 100 == 2 || fail(err, m_last);
    }

private:
    static QByteArray enc(const QString &path) { return path.toUtf8(); }

    bool fail(QString *err, const QString &msg)
    {
        if (err)
            *err = msg.trimmed();
        return false;
    }

    int readReply()
    {
        m_last.clear();
        QString code;
        for (;;) {
            while (!m_ctrl->canReadLine()) {
                if (!m_ctrl->waitForReadyRead(30000)) {
                    m_last = L("Сервер не отвечает");
                    return 0;
                }
            }
            const QString line = QString::fromUtf8(m_ctrl->readLine()).trimmed();
            m_last += line + u'\n';
            if (line.size() >= 3 && line[0].isDigit()) {
                if (code.isEmpty())
                    code = line.left(3);
                if (line.left(3) == code && (line.size() == 3 || line[3] == u' '))
                    return code.toInt();
            }
        }
    }

    int command(const QByteArray &cmd)
    {
        if (!m_ctrl || m_ctrl->state() != QAbstractSocket::ConnectedState)
            return 0;
        m_ctrl->write(cmd + "\r\n");
        m_ctrl->flush();
        return readReply();
    }

    std::unique_ptr<QSslSocket> openData(QString *err)
    {
        QString host = m_p.host;
        int port = 0;
        if (command("EPSV") == 229) {
            static const QRegularExpression re(QStringLiteral("\\(\\|\\|\\|(\\d+)\\|\\)"));
            const auto m = re.match(m_last);
            if (m.hasMatch())
                port = m.captured(1).toInt();
        }
        if (port == 0) {
            if (command("PASV") != 227) {
                fail(err, L("Пассивный режим недоступен: %1").arg(m_last));
                return nullptr;
            }
            static const QRegularExpression re(QStringLiteral("(\\d+),(\\d+),(\\d+),(\\d+),(\\d+),(\\d+)"));
            const auto m = re.match(m_last);
            if (!m.hasMatch()) {
                fail(err, m_last);
                return nullptr;
            }
            port = m.captured(5).toInt() * 256 + m.captured(6).toInt();
            // Адрес из ответа часто внутренний (NAT) — подключаемся к тому же хосту.
        }
        auto s = std::make_unique<QSslSocket>();
        s->connectToHost(host, quint16(port));
        if (!s->waitForConnected(15000)) {
            fail(err, L("Не удалось открыть канал данных: %1").arg(s->errorString()));
            return nullptr;
        }
        return s;
    }

    // Передача: в out (буфер), в sink (файл) или из src (файл)
    bool transfer(const QByteArray &cmd, QByteArray *out, QIODevice *sink, QIODevice *src, QString *err,
                  const Progress &progress = nullptr)
    {
        auto data = openData(err);
        if (!data)
            return false;
        const int c = command(cmd);
        if (c != 150 && c != 125)
            return fail(err, m_last);
        if (m_tls) {
            data->startClientEncryption();
            if (!data->waitForEncrypted(15000))
                return fail(err, L("Ошибка TLS канала данных: %1").arg(data->errorString()));
        }
        qint64 done = 0;
        const qint64 total = src ? src->size() : -1;
        bool cancelled = false;
        if (src) {
            QByteArray buf;
            while (!(buf = src->read(256 * 1024)).isEmpty()) {
                data->write(buf);
                while (data->bytesToWrite() > 0) {
                    if (!data->waitForBytesWritten(60000))
                        return fail(err, L("Обрыв при отправке"));
                }
                done += buf.size();
                if (progress && !progress(done, total)) {
                    cancelled = true;
                    break;
                }
            }
            data->disconnectFromHost();
            if (data->state() != QAbstractSocket::UnconnectedState)
                data->waitForDisconnected(30000);
        } else {
            for (;;) {
                if (data->bytesAvailable() == 0 && !data->waitForReadyRead(60000))
                    break; // закрыт сервером или таймаут
                const QByteArray chunk = data->readAll();
                if (out)
                    *out += chunk;
                if (sink)
                    sink->write(chunk);
                done += chunk.size();
                if (progress && !progress(done, -1)) {
                    cancelled = true;
                    break;
                }
            }
        }
        if (cancelled) {
            data->abort();
            command("ABOR");
            readReply();
            return fail(err, L("Отменено"));
        }
        data.reset();
        const int fin = readReply();
        return fin / 100 == 2 || fail(err, m_last);
    }

    void parseList(const QByteArray &data, QVector<VEntry> &out)
    {
        // drwxr-xr-x 2 user group 4096 Jan  1 12:00 name   (Unix)
        // 01-01-24  12:00PM       <DIR>          name     (IIS)
        static const QRegularExpression unixRe(QStringLiteral(
            "^([\\-dlbcps])\\S*\\s+\\d+\\s+\\S+\\s+\\S+\\s+(\\d+)\\s+(\\w{3})\\s+(\\d{1,2})\\s+(\\d{1,2}:\\d{2}|\\d{4})\\s(.+)$"));
        static const QRegularExpression dosRe(QStringLiteral(
            "^(\\d{2})-(\\d{2})-(\\d{2,4})\\s+(\\d{1,2}):(\\d{2})(AM|PM)\\s+(<DIR>|\\d+)\\s+(.+)$"));
        static const QStringList months = {QStringLiteral("Jan"), QStringLiteral("Feb"), QStringLiteral("Mar"),
                                           QStringLiteral("Apr"), QStringLiteral("May"), QStringLiteral("Jun"),
                                           QStringLiteral("Jul"), QStringLiteral("Aug"), QStringLiteral("Sep"),
                                           QStringLiteral("Oct"), QStringLiteral("Nov"), QStringLiteral("Dec")};
        for (const QByteArray &raw : data.split('\n')) {
            const QString line = QString::fromUtf8(raw).trimmed();
            VEntry e;
            auto m = unixRe.match(line);
            if (m.hasMatch()) {
                const QString type = m.captured(1);
                e.isDir = type == u"d";
                e.size = m.captured(2).toLongLong();
                e.name = m.captured(6);
                if (type == u"l") {
                    const int arrow = e.name.indexOf(QStringLiteral(" -> "));
                    if (arrow > 0)
                        e.name = e.name.left(arrow);
                }
                const int mon = months.indexOf(m.captured(3)) + 1;
                const QString ty = m.captured(5);
                int year = QDate::currentDate().year();
                QTime t(0, 0);
                if (ty.contains(u':'))
                    t = QTime::fromString(ty, QStringLiteral("H:mm"));
                else
                    year = ty.toInt();
                QDate d(year, qMax(1, mon), m.captured(4).toInt());
                if (ty.contains(u':') && d > QDate::currentDate())
                    d = d.addYears(-1);
                e.mtime = QDateTime(d, t).toMSecsSinceEpoch();
            } else if ((m = dosRe.match(line)).hasMatch()) {
                e.isDir = m.captured(7) == u"<DIR>";
                e.size = e.isDir ? 0 : m.captured(7).toLongLong();
                e.name = m.captured(8);
                int year = m.captured(3).toInt();
                if (year < 100)
                    year += 2000;
                int hour = m.captured(4).toInt() % 12 + (m.captured(6) == u"PM" ? 12 : 0);
                e.mtime = QDateTime(QDate(year, m.captured(1).toInt(), m.captured(2).toInt()), QTime(hour, m.captured(5).toInt()))
                              .toMSecsSinceEpoch();
            } else {
                continue;
            }
            if (e.name != u"." && e.name != u"..")
                out << e;
        }
    }

    ConnectionProfile m_p;
    bool m_tls;
    bool m_mlsd = false;
    std::unique_ptr<QSslSocket> m_ctrl;
    QString m_last;
};

} // namespace

Provider *createFtpProvider(const ConnectionProfile &p, bool tls)
{
    return new FtpProvider(p, tls);
}
