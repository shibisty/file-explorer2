#pragma once

#include <QString>
#include <QVector>

// Кто сейчас использует файл или папку (из C:\fileDetector — без Python и ETW).
//  Windows:
//   • Restart Manager — то же, что показывает Проводник в «Файл уже используется»;
//   • дескрипторы всех процессов (NtQuerySystemInformation) — открытые файлы и папки,
//     рабочая папка процесса; без прав администратора — только доступные процессы;
//   • загруженные модули (.dll/.exe и программы, запущенные из папки).
//  Linux: /proc/<pid>/fd, /proc/<pid>/maps, /proc/<pid>/cwd.
// Запрос блокирующий — выполнять в рабочем потоке.

struct FileUser
{
    enum Kind { Handle, Module, RestartManager, WorkDir };
    quint32 pid = 0;
    QString process;   // имя процесса
    QString exe;       // путь к программе
    QString appName;   // понятное имя (Restart Manager: «Блокнот», службы…)
    QString path;      // что именно открыто (для папки — файл внутри неё)
    Kind kind = Handle;
    quint64 handle = 0; // значение дескриптора в том процессе (Handle)
};

struct FileUsage
{
    QVector<FileUser> users;
    bool elevated = false;       // запрос шёл с правами администратора
    int inaccessible = 0;        // процессов, в которые не удалось заглянуть
    QString error;

    static FileUsage query(const QString &path);
    static bool terminate(quint32 pid, bool elevatedFallback, QString *error);
    static bool closeHandle(quint32 pid, quint64 handle, QString *error);
    static bool isElevated();
    // Тот же запрос в отдельном процессе с правами администратора (UAC); результат — JSON
    static FileUsage queryElevated(const QString &path, QString *error);
    static int runHelper(int argc, char **argv); // explorer2 --who-uses <путь> <файл-результат>

    QByteArray toJson() const;
    static FileUsage fromJson(const QByteArray &json);
    static QString kindText(FileUser::Kind k);
};
