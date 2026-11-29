#pragma once

#include <QObject>
#include <QStringList>

#include <memory>

// Процесс в псевдотерминале.
//   Windows: ConPTY (Windows 10 1809+). С правами администратора — через повышенный
//            процесс-посредник (тот же exe с ключом --pty-helper), связь по именованным каналам.
//   Linux/macOS: forkpty.
class PtyProcess : public QObject
{
    Q_OBJECT
public:
    explicit PtyProcess(QObject *parent = nullptr);
    ~PtyProcess() override;

    bool start(const QString &program, const QStringList &args, const QString &cwd, int cols, int rows,
               bool elevated, QString *err);
    void write(const QByteArray &data);
    void resize(int cols, int rows);
    void terminate();
    bool isRunning() const;

    static bool elevationSupported();

signals:
    void output(const QByteArray &data);
    void finished(int exitCode);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// Точка входа процесса-посредника (вызывается из main при ключе --pty-helper).
int runPtyHelper(int argc, char *argv[]);
