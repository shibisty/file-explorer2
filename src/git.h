#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QVector>

#include <functional>

class QIcon;

// Работа с локальными git-репозиториями через git.exe (Git for Windows / git в PATH).
//  • Статус папок-репозиториев — в фоне и с кэшем: цвет папки в списке показывает,
//    есть ли незакоммиченные изменения, конфликты или неотправленные коммиты.
//  • Просмотр: изменения, история, коммиты и файлы в них (gitdialog.h).
namespace Git {

QString executable();          // путь к git или пусто
bool available();
bool isRepoRoot(const QString &dir);          // в папке есть .git (папка или файл — worktree/подмодуль)
QString repoRootOf(const QString &path);      // ближайший корень вверх по дереву или пусто

struct FileChange
{
    QString path;      // относительно корня, с '/'
    QString origPath;  // при переименовании
    QChar index = u'.';    // X: в индексе (staged)
    QChar worktree = u'.'; // Y: в рабочей папке
    bool untracked = false;
    bool conflict = false;
};

struct Status
{
    bool valid = false;
    QString error;
    QString branch;          // пусто — detached HEAD
    QString head;            // короткий хеш
    QString upstream;
    int ahead = 0, behind = 0;
    QVector<FileChange> files;
    int staged = 0, modified = 0, untracked = 0, conflicts = 0;
    QDateTime when;

    enum State { Unknown, Clean, Dirty, Conflict, Unpushed };
    State state() const;
    QString summary() const;  // «main · 3 изменения · ↑2»
};

// Запуск git в фоне: done(вывод, ошибки, код выхода)
void run(const QString &repo, const QStringList &args, QObject *context,
         std::function<void(const QByteArray &out, const QByteArray &err, int code)> done);

// Кэш статусов репозиториев (обновляется по запросу, не чаще раза в несколько секунд)
class StatusCache : public QObject
{
    Q_OBJECT
public:
    static StatusCache *instance();
    // Есть свежий — вернёт его; нет или устарел — запросит в фоне (сигнал changed)
    Status get(const QString &repo, bool refreshIfOld = true);
    void refresh(const QString &repo);

signals:
    void changed(const QString &repo);

private:
    explicit StatusCache(QObject *parent = nullptr);
    void pump();
    QHash<QString, Status> m_cache;
    QStringList m_queue;
    QSet<QString> m_running;
};

Status parseStatus(const QByteArray &porcelainV2z);

// Значок папки-репозитория: цвет по Status::State и метка в углу
QIcon decorateIcon(const QIcon &base, int state);

} // namespace Git
