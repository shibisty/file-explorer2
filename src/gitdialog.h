#pragma once

#include <QDialog>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSplitter;
class QTabWidget;
class QTextBrowser;
class QTreeWidget;
class QTreeWidgetItem;

// «Просмотр git»: незакоммиченные изменения (с diff), история коммитов с поиском и
// фильтром по ветке/файлу, файлы и изменения каждого коммита, файл на любой версии.
class GitDialog : public QDialog
{
    Q_OBJECT
public:
    // file — открыть историю конкретного файла (пусто — всего репозитория)
    GitDialog(const QString &repo, const QString &file = QString(), QWidget *parent = nullptr);
    static GitDialog *open(QWidget *parent, const QString &path, const QString &file = QString());

    void showHistoryTab();

signals:
    void openPathRequested(const QString &path);

private:
    void refreshStatus();
    void showChange(QTreeWidgetItem *it);
    void loadBranches();
    void loadLog(bool append);
    void showCommit(QTreeWidgetItem *it);
    void showCommitFile(QTreeWidgetItem *it);
    void saveFileAt(const QString &rev, const QString &path);
    void openFileAt(const QString &rev, const QString &path);
    void setDiff(QTextBrowser *view, const QByteArray &diff, const QString &header = QString());
    QString rel(const QString &abs) const;

    QString m_repo;
    QString m_fileFilter;
    QLabel *m_head;
    QTabWidget *m_tabs;
    // изменения
    QTreeWidget *m_changes;
    QTextBrowser *m_changeDiff;
    // история
    QComboBox *m_branch;
    QLineEdit *m_search;
    QLabel *m_fileLabel;
    QTreeWidget *m_log;
    QTreeWidget *m_commitFiles;
    QTextBrowser *m_commitInfo;
    QTextBrowser *m_commitDiff;
    QPushButton *m_more;
    QString m_currentCommit;
    int m_loaded = 0;
    int m_logGeneration = 0;
};
