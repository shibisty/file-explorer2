#pragma once

#include "appcatalog.h"

#include <QHash>
#include <QIcon>
#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QScrollArea;
class QVBoxLayout;
class QButtonGroup;

// Вкладка «Программы»: всё установленное, по смысловым группам (игры, браузеры, 3D,
// базы данных…). Щелчок — запуск; плитку можно перетащить в другую группу.
class AppsPage : public QWidget
{
    Q_OBJECT
public:
    explicit AppsPage(QWidget *parent = nullptr);

signals:
    void openFolderRequested(const QString &path);
    void message(const QString &text);

private:
    void rescan();
    void rebuild();
    void showMenu(const AppEntry &app, const QPoint &globalPos);
    QIcon iconFor(const AppEntry &app);
    QString categoryOf(const AppEntry &app) const;

    QLineEdit *m_search;
    QCheckBox *m_showHidden;
    QLabel *m_status;
    QScrollArea *m_scroll;
    QWidget *m_content = nullptr;
    QHash<QString, QIcon> m_icons;
    bool m_scanning = false;
};

// Вкладка «Игры»: Steam, GOG, Epic Games, Ubisoft Connect, EA app — в одном месте
class GamesPage : public QWidget
{
    Q_OBJECT
public:
    explicit GamesPage(QWidget *parent = nullptr);

signals:
    void openFolderRequested(const QString &path);
    void message(const QString &text);

private:
    void rescan();
    void rebuild();
    void showMenu(const GameEntry &game, const QPoint &globalPos);

    QLineEdit *m_search;
    QCheckBox *m_showHidden;
    QWidget *m_filters;
    QButtonGroup *m_filterGroup;
    QString m_filter; // лаунчер или пусто
    QLabel *m_status;
    QScrollArea *m_scroll;
    QWidget *m_content = nullptr;
    bool m_scanning = false;
};
