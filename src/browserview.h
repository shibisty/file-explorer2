#pragma once

#include <QIcon>
#include <QObject>
#include <QPointer>
#include <QWidget>

#include <functional>
#include <memory>

class QLineEdit;
class QToolButton;
class QLabel;
struct WebApp;

// Встроенный браузер на Microsoft Edge WebView2 (Chromium: H.264/AAC, PDF, WASM,
// расширения Manifest V3). Вкладка панели наравне с папками.
//
// Мост для своих веб-приложений (хосты *.apps.explorer.example):
//   await explorer.getFile()               -> {name, url, path, size} | null
//   await explorer.saveFile(data, {name})  -> {path}  (data: ArrayBuffer|Blob|string)
//   await explorer.saveAs(data, {name})    -> {path} | null
//   await explorer.openFile({types:"glb,stl"}) -> {name, url, path} | null
//   explorer.notify(text)
// Файл читается обычным fetch(file.url).
class BrowserView : public QWidget
{
    Q_OBJECT
public:
    enum class Mode { Tab, Popup };
    explicit BrowserView(const QString &url = QString(), QWidget *parent = nullptr, Mode mode = Mode::Tab);
    ~BrowserView() override;

    QString url() const;
    QString title() const;
    QIcon icon() const;
    bool isLoading() const;

    void navigate(const QString &urlOrText);
    void goBack();
    void goForward();
    void reload();
    void stop();
    void focusAddress();
    void focusPage();
    void openDevTools();
    void reapplySettings(); // веб-приложения (виртуальные хосты) после смены настроек
    void parkNative();      // перед переносом в другую панель/окно: окно страницы — во временного родителя

    // Файл, с которым работает страница (мост getFile/saveFile)
    void setBoundFile(const QString &path);
    QString boundFile() const;

    // Выполнить JS на странице, результат — JSON (для будущего MCP-сервера)
    void runScript(const QString &js, std::function<void(bool ok, const QString &json)> done = {});

    // Ссылки для открытия файлов
    static QString viewUrlFor(const QString &localPath);                 // просмотр во вкладке
    static QString appUrlFor(const WebApp &app, const QString &localPath); // в веб-приложении
    static QString fileUrl(const QString &localPath);                    // https://files.explorer.example/<токен>/<имя>
    static QString startPageUrl();

    // Окно-всплывашка расширения (popup.html) рядом с кнопкой
    static void showPopup(QWidget *anchor, const QString &url, const QString &title);

    struct Pending; // запрос window.open, который станет этой вкладкой

signals:
    void titleChanged(const QString &title);
    void iconChanged();
    void urlChanged(const QString &url);
    void loadingChanged(bool loading);
    void newViewRequested(BrowserView *view); // window.open / ссылка в новой вкладке — готовая вкладка
    void closeRequested();
    void newTabRequested();
    void nextTabRequested(int step);
    void settingsRequested();
    void activated();
    void message(const QString &text);
    void downloadFinished(const QString &path);

protected:
    bool eventFilter(QObject *obj, QEvent *e) override;

private:
    BrowserView(Pending *pending, QWidget *parent);
    void buildUi();
    void updateButtons();
    void showMoreMenu();
    void showExtensionsMenu();
    void handleBridge(const QString &origin, const QString &json);
    void reply(int id, const QJsonValue &result, const QString &error = QString());

    struct Impl;
    friend struct Impl;
    std::unique_ptr<Impl> d;
    Mode m_mode = Mode::Tab;
    QWidget *m_toolbar = nullptr;
    QLineEdit *m_address = nullptr;
    QToolButton *m_back = nullptr, *m_forward = nullptr, *m_reload = nullptr, *m_ext = nullptr, *m_more = nullptr;
    QWidget *m_host = nullptr;
    QLabel *m_placeholder = nullptr;
    QString m_url, m_title, m_boundFile;
    QIcon m_icon;
    bool m_loading = false;
    bool m_canBack = false, m_canForward = false;
    QPointer<QWidget> m_watchedWindow;
};

// Общие функции встроенного браузера
namespace Browser {
QString runtimeVersion();               // пусто — WebView2 Runtime не установлен
bool isSupported();                     // false вне Windows
void setDownloadDirProvider(std::function<QString()> f);
QString downloadDir();
void applyColorScheme();                // после смены темы
void applySettings();                   // расширения и веб-приложения из настроек — во все вкладки
void reloadExtension(const QString &path);
QString registerFile(const QString &localPath);  // токен
QString fileForToken(const QString &token);

class Events : public QObject
{
    Q_OBJECT
signals:
    void extensionsChanged();
    void extensionError(const QString &path, const QString &text);
};
Events *events();
} // namespace Browser
