#pragma once

#include "fileusage.h"

#include <QDialog>
#include <QSet>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTimer;
class QTreeWidget;

// «Кто использует файл?» — процессы, которые держат файл или папку (из C:\fileDetector).
// Обновить, следить (журнал «открыл/закрыл»), завершить процесс, закрыть дескриптор,
// открыть папку программы, повторить с правами администратора.
class WhoUsesDialog : public QDialog
{
    Q_OBJECT
public:
    explicit WhoUsesDialog(const QString &path, QWidget *parent = nullptr);

signals:
    void openFolderRequested(const QString &path);

private:
    void refresh(bool elevated = false);
    void showResult(const FileUsage &r);
    void updateButtons();
    const FileUser *selected() const;
    void log(const QString &line);

    QString m_path;
    QLabel *m_status;
    QTreeWidget *m_list;
    QPushButton *m_refresh, *m_watch, *m_kill, *m_closeHandle, *m_openExe, *m_admin;
    QPlainTextEdit *m_log;
    QTimer *m_timer;
    QVector<FileUser> m_users;
    QSet<QString> m_seen; // для журнала слежения
    bool m_busy = false;
    bool m_first = true;
    bool m_elevatedResult = false;
};
