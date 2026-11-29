#pragma once

#include <QDialog>
#include <QWidget>

#include "webapps.h"

class QTreeWidget;
class QLineEdit;
class QCheckBox;
class QLabel;

// Раздел «Браузер» во вкладке настроек
class BrowserSettings : public QWidget
{
    Q_OBJECT
public:
    explicit BrowserSettings(QWidget *parent = nullptr);

private:
    void reloadExtensions();
    void reloadApps();
    void addExtension();
    void removeExtension();
    void reloadSelectedExtension();
    void editApp(int index);
    void removeApp();

    QTreeWidget *m_exts = nullptr;
    QTreeWidget *m_apps = nullptr;
    QLabel *m_extStatus = nullptr;
    bool m_filling = false;
};

class WebAppDialog : public QDialog
{
    Q_OBJECT
public:
    WebAppDialog(const WebApp &app, QWidget *parent);
    WebApp app() const;

private:
    void accept() override;
    WebApp m_app;
    QLineEdit *m_name, *m_folder, *m_entry, *m_types;
    QCheckBox *m_default;
};
