#pragma once

#include <QWidget>

// Вкладка «Настройки»: язык интерфейса и тема.
class SettingsPage : public QWidget
{
    Q_OBJECT
public:
    explicit SettingsPage(QWidget *parent = nullptr);

signals:
    void restartRequested();
};
