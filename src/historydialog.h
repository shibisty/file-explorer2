#pragma once

#include <QDialog>
#include <QWidget>

class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QTreeWidget;
class QLineEdit;

namespace HistoryUi {
// «Писать историю изменений…»: бюджет и места для копии истории
bool askTrack(QWidget *parent, const QString &path);
// «История версий…»
void showHistory(QWidget *parent, const QString &path);
}

class HistoryDialog : public QDialog
{
    Q_OBJECT
public:
    HistoryDialog(const QString &path, QWidget *parent = nullptr);

private:
    void reload();
    QList<int> selectedVersions() const;
    void restoreSelected();
    void saveCopy();
    void compare();
    void showDiff(const QString &leftFile, const QString &leftTitle, const QString &rightFile, const QString &rightTitle);
    QString tempCopy(int n) const;

    QString m_path;
    QTreeWidget *m_list;
    QLabel *m_info;
    QComboBox *m_budget;
    QPushButton *m_restore, *m_copy, *m_compare;
};

// Раздел «История версий» в настройках
class HistorySettings : public QWidget
{
    Q_OBJECT
public:
    explicit HistorySettings(QWidget *parent = nullptr);

private:
    void fillDestinations();
    void fillTracked();

    QLineEdit *m_store;
    QListWidget *m_dest;
    QTreeWidget *m_tracked;
};
