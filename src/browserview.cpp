#include "browserview.h"

#include "i18n.h"
#include "uiutil.h"
#include "webapps.h"

#include <QApplication>
#include <QClipboard>
#include <QKeyEvent>
#include <QPixmap>
#include <QSet>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeDatabase>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include "appsettings.h"
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

// ================================================================ общее для всех платформ

namespace {

QHash<QString, QString> &tokenToPath()
{
    static QHash<QString, QString> h;
    return h;
}

std::function<QString()> &dirProvider()
{
    static std::function<QString()> f;
    return f;
}

QString uniquePath(const QString &dir, QString name)
{
    static const QString bad = QStringLiteral("<>:\"/\\|?*");
    for (QChar &c : name) {
        if (bad.contains(c) || c.unicode() < 32)
            c = u'_';
    }
    name = name.trimmed();
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String(".."))
        name = QStringLiteral("download");
    QDir d(dir);
    QString path = d.filePath(name);
    if (!QFileInfo::exists(path))
        return path;
    const QFileInfo fi(name);
    const QString base = fi.completeBaseName();
    const QString ext = fi.suffix().isEmpty() ? QString() : QStringLiteral(".") + fi.suffix();
    for (int n = 2;; ++n) {
        path = d.filePath(QStringLiteral("%1 (%2)%3").arg(base).arg(n).arg(ext));
        if (!QFileInfo::exists(path))
            return path;
    }
}

bool bridgeAllowed(const QString &origin)
{
    const QUrl u(origin);
    if (u.scheme() != QLatin1String("https"))
        return false;
    const QString h = u.host().toLower();
    return h.endsWith(QLatin1String(".apps.explorer.example")) || h == WebApps::startHost();
}

// Мост: внедряется в каждую страницу, но включается только на наших хостах
const char kBridgeJs[] = R"JS((() => {
  if (!window.chrome || !chrome.webview || window.explorer) return;
  const h = location.hostname;
  if (location.protocol !== 'https:' || !(h.endsWith('.apps.explorer.example') || h === 'start.explorer.example')) return;
  let seq = 0; const wait = new Map();
  chrome.webview.addEventListener('message', e => {
    const m = e.data; if (!m || !m.__explorer) return;
    const p = wait.get(m.id); if (!p) return; wait.delete(m.id);
    m.error ? p.reject(new Error(m.error)) : p.resolve(m.result);
  });
  const call = (method, params) => new Promise((resolve, reject) => {
    const id = ++seq; wait.set(id, {resolve, reject});
    chrome.webview.postMessage({__explorer: 1, id, method, params: params || {}});
  });
  const toBase64 = async data => {
    if (!(data instanceof Blob)) data = new Blob([data]);
    const url = await new Promise((res, rej) => { const r = new FileReader(); r.onload = () => res(r.result); r.onerror = () => rej(r.error); r.readAsDataURL(data); });
    return url.slice(url.indexOf(',') + 1);
  };
  window.explorer = Object.freeze({
    version: 1,
    getFile: () => call('getFile'),
    openFile: opts => call('openFile', opts),
    saveFile: async (data, opts) => call('saveFile', Object.assign({}, opts, {data: await toBase64(data)})),
    saveAs: async (data, opts) => call('saveAs', Object.assign({}, opts, {data: await toBase64(data)})),
    notify: text => call('notify', {text: String(text)}),
    navigate: url => call('navigate', {url: String(url)}),
  });
  window.dispatchEvent(new Event('explorerready'));
})();)JS";

[[maybe_unused]] QString startPageHtml()
{
    const QString dark = currentThemeSetting();
    QString apps;
    for (const WebApp &a : WebApps::apps()) {
        apps += QStringLiteral("<a class=tile href=\"%1\"><b>%2</b><span>%3</span></a>")
                    .arg(a.startUrl().toHtmlEscaped(), a.name.toHtmlEscaped(), a.types.join(QStringLiteral(", ")).toHtmlEscaped());
    }
    QString exts;
    for (const BrowserExtension &e : WebApps::extensions()) {
        if (e.id.isEmpty() || !e.enabled)
            continue;
        const QString page = !e.popup.isEmpty() ? e.popup : e.options;
        if (page.isEmpty())
            continue;
        exts += QStringLiteral("<a class=tile href=\"chrome-extension://%1/%2\"><b>%3</b><span>%4</span></a>")
                    .arg(e.id, page.toHtmlEscaped(), e.name.toHtmlEscaped(), e.version.toHtmlEscaped());
    }
    const QString search = QString::fromUtf8(QJsonDocument(QJsonArray{WebApps::searchUrl()}).toJson(QJsonDocument::Compact));
    QString html = QStringLiteral(R"(<!doctype html><html lang="%1"><head><meta charset="utf-8"><title>%2</title>
<meta name="color-scheme" content="%3">
<style>
body{font-family:"Segoe UI",system-ui,sans-serif;margin:0;padding:8vh 6vw;background:Canvas;color:CanvasText}
form{display:flex;max-width:680px;margin:0 auto 40px}
input{flex:1;font-size:17px;padding:12px 16px;border-radius:24px;border:1px solid #8886;background:Field;color:FieldText;outline:none}
input:focus{border-color:Highlight}
h2{font-size:15px;font-weight:600;opacity:.75;max-width:900px;margin:28px auto 10px}
.grid{display:flex;flex-wrap:wrap;gap:12px;max-width:900px;margin:0 auto}
.tile{display:flex;flex-direction:column;gap:4px;width:200px;padding:14px 16px;border-radius:10px;border:1px solid #8884;text-decoration:none;color:inherit}
.tile:hover{border-color:Highlight}
.tile span{font-size:12px;opacity:.65}
.empty{max-width:900px;margin:0 auto;font-size:13px;opacity:.6}
</style></head><body>
<form id=f><input id=q autofocus placeholder="%4"></form>
<h2>%5</h2>%6
<h2>%7</h2>%8
<script>const t=@@SEARCH@@[0];f.onsubmit=e=>{e.preventDefault();const v=q.value.trim();if(!v)return;
location.href=/^[a-z][\w+.-]*:\/\//i.test(v)?v:(/^[\w-]+(\.[\w-]+)+(\/|$)/.test(v)?'https://'+v:t.replace('%'+'1',encodeURIComponent(v)));};</script>
</body></html>)");
    const auto grid = [](const QString &items, const QString &empty) {
        return items.isEmpty() ? QStringLiteral("<div class=empty>%1</div>").arg(empty.toHtmlEscaped())
                               : QStringLiteral("<div class=grid>%1</div>").arg(items);
    };
    html = html.arg(I18n::code(I18n::language()), L("Новая вкладка").toHtmlEscaped(),
                    dark == QLatin1String("dark") ? QStringLiteral("dark") : dark == QLatin1String("light") ? QStringLiteral("light") : QStringLiteral("light dark"),
                    L("Поиск или адрес сайта").toHtmlEscaped(), L("Веб-приложения").toHtmlEscaped(),
                    grid(apps, L("Добавьте свои веб-приложения в Настройках → Браузер.")), L("Расширения").toHtmlEscaped(),
                    grid(exts, L("Распакованные расширения подключаются в Настройках → Браузер.")));
    // шаблон поиска содержит %1 — подставляем после arg()
    return html.replace(QLatin1String("@@SEARCH@@"), search);
}

QJsonObject fileInfoJson(const QString &path)
{
    const QFileInfo fi(path);
    return QJsonObject{{QStringLiteral("name"), fi.fileName()},
                       {QStringLiteral("path"), QDir::toNativeSeparators(fi.absoluteFilePath())},
                       {QStringLiteral("url"), BrowserView::fileUrl(fi.absoluteFilePath())},
                       {QStringLiteral("size"), double(fi.size())},
                       {QStringLiteral("type"), QMimeDatabase().mimeTypeForFile(fi).name()}};
}

} // namespace

QString Browser::registerFile(const QString &localPath)
{
    const QString abs = QFileInfo(localPath).absoluteFilePath();
    auto &h = tokenToPath();
    for (auto it = h.cbegin(); it != h.cend(); ++it) {
        if (it.value() == abs)
            return it.key();
    }
    const QString token = QUuid::createUuid().toString(QUuid::Id128).left(20);
    h.insert(token, abs);
    return token;
}

QString Browser::fileForToken(const QString &token)
{
    return tokenToPath().value(token);
}

void Browser::setDownloadDirProvider(std::function<QString()> f)
{
    dirProvider() = std::move(f);
}

QString Browser::downloadDir()
{
    if (dirProvider()) {
        const QString d = dirProvider()();
        if (!d.isEmpty() && QFileInfo(d).isDir() && QFileInfo(d).isWritable())
            return d;
    }
    return QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
}

Browser::Events *Browser::events()
{
    static Events *e = new Events;
    return e;
}

QString BrowserView::fileUrl(const QString &localPath)
{
    const QString token = Browser::registerFile(localPath);
    return QStringLiteral("https://%1/%2/%3")
        .arg(WebApps::filesHost(), token, QString::fromLatin1(QUrl::toPercentEncoding(QFileInfo(localPath).fileName())));
}

QString BrowserView::viewUrlFor(const QString &localPath)
{
    return QUrl::fromLocalFile(QFileInfo(localPath).absoluteFilePath()).toString(QUrl::FullyEncoded);
}

QString BrowserView::appUrlFor(const WebApp &app, const QString &localPath)
{
    return app.startUrl() + QStringLiteral("?file=") + QString::fromLatin1(QUrl::toPercentEncoding(fileUrl(localPath)))
           + QStringLiteral("&name=") + QString::fromLatin1(QUrl::toPercentEncoding(QFileInfo(localPath).fileName()));
}

QString BrowserView::startPageUrl()
{
    return QStringLiteral("https://%1/").arg(WebApps::startHost());
}

// ================================================================ Windows: WebView2

#ifdef Q_OS_WIN

#include <windows.h>
#include <objbase.h>
#include <shlwapi.h>

#include <atomic>

#include "webview2_min.h"

using namespace wv2;

namespace {

template <class T>
class Com
{
public:
    Com() = default;
    Com(std::nullptr_t) {}
    Com(const Com &o) : p(o.p) { if (p) p->AddRef(); }
    Com(Com &&o) noexcept : p(o.p) { o.p = nullptr; }
    ~Com() { reset(); }
    Com &operator=(Com o) noexcept { std::swap(p, o.p); return *this; }
    static Com attach(T *raw) { Com c; c.p = raw; return c; }
    static Com borrow(void *raw)
    {
        Com c;
        c.p = static_cast<T *>(raw);
        if (c.p)
            c.p->AddRef();
        return c;
    }
    void reset()
    {
        if (p) {
            T *t = p;
            p = nullptr;
            t->Release();
        }
    }
    T *get() const { return p; }
    T *operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
    void **out() { reset(); return reinterpret_cast<void **>(&p); }
    T **pp() { reset(); return &p; }
    template <class U>
    Com<U> as(const IID &iid) const
    {
        Com<U> r;
        if (p)
            p->QueryInterface(iid, r.out());
        return r;
    }

private:
    T *p = nullptr;
};

// Обработчик COM-события/завершения на основе лямбды (WRL в MinGW нет)
template <class I, class... A>
class Callback final : public I
{
public:
    Callback(const IID &iid, std::function<HRESULT(A...)> f) : m_iid(iid), m_f(std::move(f)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (IsEqualIID(riid, m_iid) || IsEqualIID(riid, IID_IUnknown)) {
            *ppv = static_cast<I *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG r = --m_ref;
        if (r == 0)
            delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(A... a) override { return m_f ? m_f(a...) : S_OK; }

private:
    std::atomic<ULONG> m_ref{1};
    IID m_iid;
    std::function<HRESULT(A...)> m_f;
};

template <class I, class... A, class F>
Com<I> callback(const IID &iid, F &&f)
{
    return Com<I>::attach(new Callback<I, A...>(iid, std::function<HRESULT(A...)>(std::forward<F>(f))));
}

#define WV_EVENT(I, ...) callback<I, void *, void *>(IID_##I, __VA_ARGS__)
#define WV_DONE(I, ...) callback<I, HRESULT, void *>(IID_##I, __VA_ARGS__)
#define WV_DONE0(I, ...) callback<I, HRESULT>(IID_##I, __VA_ARGS__)

std::wstring W(const QString &s) { return s.toStdWString(); }

template <class F>
QString wstr(F &&getter)
{
    LPWSTR s = nullptr;
    if (SUCCEEDED(getter(&s)) && s) {
        const QString r = QString::fromWCharArray(s);
        CoTaskMemFree(s);
        return r;
    }
    return {};
}

QString hrText(HRESULT hr)
{
    wchar_t *buf = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, DWORD(hr), 0,
                   reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
    QString text = buf ? QString::fromWCharArray(buf).trimmed() : QString();
    if (buf)
        LocalFree(buf);
    return QStringLiteral("0x%1 %2").arg(quint32(hr), 8, 16, QLatin1Char('0')).arg(text).trimmed();
}

QByteArray readStream(IStream *s)
{
    QByteArray out;
    if (!s)
        return out;
    LARGE_INTEGER zero{};
    s->Seek(zero, STREAM_SEEK_SET, nullptr);
    char buf[65536];
    ULONG n = 0;
    while (SUCCEEDED(s->Read(buf, sizeof buf, &n)) && n > 0)
        out.append(buf, int(n));
    return out;
}

// Параметры окружения: язык и включённые расширения
class EnvOptions final : public ICoreWebView2EnvironmentOptions, public ICoreWebView2EnvironmentOptions6
{
public:
    explicit EnvOptions(const QString &lang) : m_lang(W(lang)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICoreWebView2EnvironmentOptions))
            *ppv = static_cast<ICoreWebView2EnvironmentOptions *>(this);
        else if (IsEqualIID(riid, IID_ICoreWebView2EnvironmentOptions6))
            *ppv = static_cast<ICoreWebView2EnvironmentOptions6 *>(this);
        else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG r = --m_ref;
        if (r == 0)
            delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE AdditionalBrowserArguments(LPWSTR *v) override { return dup(m_args, v); }
    HRESULT STDMETHODCALLTYPE SetAdditionalBrowserArguments(LPCWSTR v) override { m_args = v ? v : L""; return S_OK; }
    HRESULT STDMETHODCALLTYPE Language(LPWSTR *v) override { return dup(m_lang, v); }
    HRESULT STDMETHODCALLTYPE SetLanguage(LPCWSTR v) override { m_lang = v ? v : L""; return S_OK; }
    HRESULT STDMETHODCALLTYPE TargetCompatibleBrowserVersion(LPWSTR *v) override { return dup(m_target, v); }
    HRESULT STDMETHODCALLTYPE SetTargetCompatibleBrowserVersion(LPCWSTR v) override { m_target = v ? v : L""; return S_OK; }
    HRESULT STDMETHODCALLTYPE AllowSingleSignOnUsingOSPrimaryAccount(BOOL *v) override { if (!v) return E_POINTER; *v = TRUE; return S_OK; }
    HRESULT STDMETHODCALLTYPE SetAllowSingleSignOnUsingOSPrimaryAccount(BOOL) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE AreBrowserExtensionsEnabled(BOOL *v) override { if (!v) return E_POINTER; *v = TRUE; return S_OK; }
    HRESULT STDMETHODCALLTYPE SetAreBrowserExtensionsEnabled(BOOL) override { return S_OK; }

private:
    static HRESULT dup(const std::wstring &s, LPWSTR *out)
    {
        if (!out)
            return E_POINTER;
        const size_t bytes = (s.size() + 1) * sizeof(wchar_t);
        *out = static_cast<LPWSTR>(CoTaskMemAlloc(bytes));
        if (!*out)
            return E_OUTOFMEMORY;
        memcpy(*out, s.c_str(), bytes);
        return S_OK;
    }
    std::atomic<ULONG> m_ref{1};
    std::wstring m_lang, m_args;
    // Минимальная версия среды: расширения появились в 1.0.2210.55 (Edge 120)
    std::wstring m_target = L"120.0.2210.55";
};

using CreateEnvFn = HRESULT(STDAPICALLTYPE *)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions *,
                                              ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *);
using VersionFn = HRESULT(STDAPICALLTYPE *)(PCWSTR, LPWSTR *);

// Одно окружение WebView2 на процесс: общий профиль, куки и расширения
class Engine
{
public:
    static Engine &get()
    {
        static Engine e;
        return e;
    }

    bool loadLoader(QString *err)
    {
        if (m_create)
            return true;
        if (!m_loader) {
            const QString local = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("WebView2Loader.dll"));
            m_loader = LoadLibraryW(W(QDir::toNativeSeparators(local)).c_str());
            if (!m_loader)
                m_loader = LoadLibraryW(L"WebView2Loader.dll");
        }
        if (!m_loader) {
            if (err)
                *err = L("Не найден WebView2Loader.dll рядом с программой.");
            return false;
        }
        m_create = reinterpret_cast<CreateEnvFn>(reinterpret_cast<void *>(GetProcAddress(m_loader, "CreateCoreWebView2EnvironmentWithOptions")));
        m_version = reinterpret_cast<VersionFn>(reinterpret_cast<void *>(GetProcAddress(m_loader, "GetAvailableCoreWebView2BrowserVersionString")));
        if (!m_create && err)
            *err = L("WebView2Loader.dll повреждён.");
        return m_create != nullptr;
    }

    // Фиксированная версия среды рядом с программой (необязательно)
    QString browserFolder() const
    {
        const QString dir = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("webview2-runtime"));
        return QFileInfo::exists(QDir(dir).filePath(QStringLiteral("msedgewebview2.exe"))) ? QDir::toNativeSeparators(dir) : QString();
    }

    QString runtimeVersion()
    {
        if (!loadLoader(nullptr) || !m_version)
            return {};
        const std::wstring folder = W(browserFolder());
        return wstr([&](LPWSTR *s) { return m_version(folder.empty() ? nullptr : folder.c_str(), s); });
    }

    void withEnvironment(std::function<void(HRESULT, ICoreWebView2Environment *, const QString &)> f)
    {
        if (m_env || m_failed) {
            f(m_hr, m_env.get(), m_error);
            return;
        }
        m_waiting.push_back(std::move(f));
        if (m_creating)
            return;
        m_creating = true;
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); // Qt уже инициализировал OLE — вернёт S_FALSE
        QString err;
        if (!loadLoader(&err)) {
            finish(E_FAIL, nullptr, err);
            return;
        }
        if (runtimeVersion().isEmpty()) {
            finish(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), nullptr,
                   L("Не установлена среда Microsoft Edge WebView2 Runtime. Скачайте её: https://go.microsoft.com/fwlink/p/?LinkId=2124703"));
            return;
        }
        const QString userData = QDir::toNativeSeparators(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/WebView2"));
        QDir().mkpath(userData);
        auto *opts = new EnvOptions(I18n::code(I18n::language()));
        auto handler = WV_DONE(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, [this](HRESULT hr, void *env) -> HRESULT {
            finish(hr, static_cast<ICoreWebView2Environment *>(env), FAILED(hr) ? hrText(hr) : QString());
            return S_OK;
        });
        const std::wstring folder = W(browserFolder());
        const HRESULT hr = m_create(folder.empty() ? nullptr : folder.c_str(), W(userData).c_str(), opts, handler.get());
        opts->Release();
        if (FAILED(hr))
            finish(hr, nullptr, hrText(hr));
    }

    void addView(BrowserView *v, const Com<ICoreWebView2Profile> &profile)
    {
        prune();
        m_views.push_back({QPointer<BrowserView>(v), profile});
        applyScheme(profile);
        if (!m_synced || m_syncPending) {
            m_synced = true;
            syncExtensions(QString());
        }
    }

    void removeView(BrowserView *v)
    {
        for (auto it = m_views.begin(); it != m_views.end();) {
            if (!it->view || it->view == v)
                it = m_views.erase(it);
            else
                ++it;
        }
    }

    QList<BrowserView *> views()
    {
        prune();
        QList<BrowserView *> out;
        for (const auto &e : m_views)
            out << e.view.data();
        return out;
    }

    void applyScheme(const Com<ICoreWebView2Profile> &p)
    {
        if (!p)
            return;
        const QString t = currentThemeSetting();
        p->SetPreferredColorScheme(t == QLatin1String("dark") ? COREWEBVIEW2_PREFERRED_COLOR_SCHEME_DARK
                                   : t == QLatin1String("light") ? COREWEBVIEW2_PREFERRED_COLOR_SCHEME_LIGHT
                                                                 : COREWEBVIEW2_PREFERRED_COLOR_SCHEME_AUTO);
    }
    void applySchemeAll()
    {
        prune();
        for (const auto &e : m_views)
            applyScheme(e.profile);
    }

    // Расширения из настроек → в профиль WebView2 (добавить, включить/выключить, удалить)
    void syncExtensions(const QString &reloadPath)
    {
        prune();
        Com<ICoreWebView2Profile7> p7;
        for (const auto &e : m_views) {
            p7 = e.profile.as<ICoreWebView2Profile7>(IID_ICoreWebView2Profile7);
            if (p7)
                break;
        }
        if (!p7) {
            m_syncPending = true;
            if (!m_views.empty()) {
                m_syncPending = false;
                emit Browser::events()->extensionError(QString(), L("Эта версия WebView2 Runtime не поддерживает расширения — обновите Microsoft Edge WebView2."));
            }
            return;
        }
        m_syncPending = false;
        p7->GetBrowserExtensions(WV_DONE(ICoreWebView2ProfileGetBrowserExtensionsCompletedHandler, [this, p7, reloadPath](HRESULT hr, void *raw) -> HRESULT {
            if (FAILED(hr) || !raw) {
                emit Browser::events()->extensionError(QString(), hrText(hr));
                return S_OK;
            }
            auto list = Com<ICoreWebView2BrowserExtensionList>::borrow(raw);
            QHash<QString, Com<ICoreWebView2BrowserExtension>> installed;
            UINT32 n = 0;
            list->Count(&n);
            for (UINT32 i = 0; i < n; ++i) {
                Com<ICoreWebView2BrowserExtension> e;
                if (SUCCEEDED(list->GetValueAtIndex(i, e.out())) && e)
                    installed.insert(wstr([&](LPWSTR *s) { return e->Id(s); }), e);
            }
            const QVector<BrowserExtension> desired = WebApps::extensions();
            QStringList known = AppSettings().value(QStringLiteral("browser/extKnownIds")).toStringList();
            QSet<QString> wanted;
            for (const BrowserExtension &d : desired) {
                if (!d.id.isEmpty())
                    wanted.insert(d.id);
            }
            // удалённые из списка — убрать из профиля (только те, что ставили мы)
            for (auto it = installed.begin(); it != installed.end(); ++it) {
                if (known.contains(it.key()) && !wanted.contains(it.key())) {
                    it.value()->Remove(WV_DONE0(ICoreWebView2BrowserExtensionRemoveCompletedHandler, [](HRESULT) -> HRESULT {
                        emit Browser::events()->extensionsChanged();
                        return S_OK;
                    }).get());
                    known.removeAll(it.key());
                }
            }
            AppSettings().setValue(QStringLiteral("browser/extKnownIds"), known);
            for (const BrowserExtension &d : desired) {
                const auto it = d.id.isEmpty() ? installed.end() : installed.find(d.id);
                const bool reload = !reloadPath.isEmpty() && QDir::cleanPath(d.path).compare(QDir::cleanPath(reloadPath), Qt::CaseInsensitive) == 0;
                if (it == installed.end()) {
                    add(p7, d);
                } else if (reload) {
                    it.value()->Remove(WV_DONE0(ICoreWebView2BrowserExtensionRemoveCompletedHandler, [this, p7, d](HRESULT) -> HRESULT {
                        add(p7, d);
                        return S_OK;
                    }).get());
                } else {
                    BOOL en = TRUE;
                    it.value()->IsEnabled(&en);
                    if (bool(en) != d.enabled)
                        it.value()->Enable(d.enabled ? TRUE : FALSE, WV_DONE0(ICoreWebView2BrowserExtensionEnableCompletedHandler, [](HRESULT) -> HRESULT {
                            emit Browser::events()->extensionsChanged();
                            return S_OK;
                        }).get());
                }
            }
            emit Browser::events()->extensionsChanged();
            return S_OK;
        }).get());
    }

private:
    struct ViewEntry
    {
        QPointer<BrowserView> view;
        Com<ICoreWebView2Profile> profile;
    };

    void add(Com<ICoreWebView2Profile7> p7, const BrowserExtension &d)
    {
        p7->AddBrowserExtension(W(QDir::toNativeSeparators(d.path)).c_str(),
                                WV_DONE(ICoreWebView2ProfileAddBrowserExtensionCompletedHandler, [d](HRESULT hr, void *raw) -> HRESULT {
                                    if (FAILED(hr) || !raw) {
                                        emit Browser::events()->extensionError(d.path, hrText(hr));
                                        return S_OK;
                                    }
                                    auto e = Com<ICoreWebView2BrowserExtension>::borrow(raw);
                                    const QString id = wstr([&](LPWSTR *s) { return e->Id(s); });
                                    QVector<BrowserExtension> list = WebApps::extensions();
                                    for (BrowserExtension &x : list) {
                                        if (QDir::cleanPath(x.path).compare(QDir::cleanPath(d.path), Qt::CaseInsensitive) == 0)
                                            x.id = id;
                                    }
                                    WebApps::setExtensions(list);
                                    AppSettings s;
                                    QStringList known = s.value(QStringLiteral("browser/extKnownIds")).toStringList();
                                    if (!known.contains(id))
                                        known << id;
                                    s.setValue(QStringLiteral("browser/extKnownIds"), known);
                                    if (!d.enabled)
                                        e->Enable(FALSE, WV_DONE0(ICoreWebView2BrowserExtensionEnableCompletedHandler, [](HRESULT) -> HRESULT { return S_OK; }).get());
                                    emit Browser::events()->extensionsChanged();
                                    return S_OK;
                                }).get());
    }

    void finish(HRESULT hr, ICoreWebView2Environment *env, const QString &err)
    {
        m_creating = false;
        m_hr = hr;
        m_error = err;
        if (env && SUCCEEDED(hr))
            m_env = Com<ICoreWebView2Environment>::borrow(env);
        else
            m_failed = true;
        auto waiting = std::move(m_waiting);
        m_waiting.clear();
        for (auto &f : waiting)
            f(m_hr, m_env.get(), m_error);
    }

    void prune()
    {
        for (auto it = m_views.begin(); it != m_views.end();) {
            if (!it->view)
                it = m_views.erase(it);
            else
                ++it;
        }
    }

    HMODULE m_loader = nullptr;
    CreateEnvFn m_create = nullptr;
    VersionFn m_version = nullptr;
    Com<ICoreWebView2Environment> m_env;
    HRESULT m_hr = S_OK;
    QString m_error;
    bool m_creating = false, m_failed = false;
    bool m_synced = false, m_syncPending = false;
    std::vector<std::function<void(HRESULT, ICoreWebView2Environment *, const QString &)>> m_waiting;
    std::vector<ViewEntry> m_views;
};

} // namespace

struct BrowserView::Pending
{
    Com<ICoreWebView2NewWindowRequestedEventArgs> args;
    Com<ICoreWebView2Deferral> deferral;
};

struct BrowserView::Impl
{
    BrowserView *q;
    std::unique_ptr<Pending> pending;
    Com<ICoreWebView2Environment> env;
    Com<ICoreWebView2Controller> ctl;
    Com<ICoreWebView2> web;
    QString initialUrl;
    bool started = false;
    QStringList mappedHosts;
    std::vector<std::function<void()>> whenReady;
    QWidget *fullscreen = nullptr;
    bool wasMaximized = false;
    bool parked = false;

    explicit Impl(BrowserView *view) : q(view) {}

    QWidget *parentWidget() const { return fullscreen ? fullscreen : q->m_host; }

    void resize()
    {
        if (!ctl)
            return;
        QWidget *w = parentWidget();
        const qreal dpr = w->devicePixelRatioF();
        RECT r{0, 0, LONG(qRound(w->width() * dpr)), LONG(qRound(w->height() * dpr))};
        ctl->SetBounds(r);
    }

    void start()
    {
        if (started)
            return;
        started = true;
        QPointer<BrowserView> self(q);
        Engine::get().withEnvironment([self](HRESULT hr, ICoreWebView2Environment *e, const QString &err) {
            if (!self)
                return;
            Impl *d = self->d.get();
            if (FAILED(hr) || !e) {
                d->fail(err.isEmpty() ? hrText(hr) : err);
                return;
            }
            d->env = Com<ICoreWebView2Environment>::borrow(e);
            const HWND hwnd = reinterpret_cast<HWND>(self->m_host->winId());
            const HRESULT h2 = e->CreateCoreWebView2Controller(
                hwnd, WV_DONE(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, [self](HRESULT hr, void *raw) -> HRESULT {
                          auto c = Com<ICoreWebView2Controller>::borrow(raw);
                          if (!self) {
                              if (c)
                                  c->Close();
                              return S_OK;
                          }
                          if (FAILED(hr) || !c) {
                              self->d->fail(hrText(hr));
                              return S_OK;
                          }
                          self->d->ctl = c;
                          self->d->setup();
                          return S_OK;
                      }).get());
            if (FAILED(h2))
                d->fail(hrText(h2));
        });
    }

    void fail(const QString &text)
    {
        if (pending) {
            pending->deferral->Complete();
            pending.reset();
        }
        q->m_placeholder->setText(L("Встроенный браузер недоступен.") + QStringLiteral("\n\n") + text);
        q->m_placeholder->show();
        emit q->message(text);
    }

    void mapHosts()
    {
        auto w3 = web.as<ICoreWebView2_3>(IID_ICoreWebView2_3);
        if (!w3)
            return;
        for (const QString &h : std::as_const(mappedHosts))
            w3->ClearVirtualHostNameToFolderMapping(W(h).c_str());
        mappedHosts.clear();
        for (const WebApp &a : WebApps::apps()) {
            if (!QFileInfo(a.folder).isDir())
                continue;
            if (SUCCEEDED(w3->SetVirtualHostNameToFolderMapping(W(a.host()).c_str(), W(QDir::toNativeSeparators(a.folder)).c_str(),
                                                                COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW)))
                mappedHosts << a.host();
        }
    }

    void setup()
    {
        QPointer<BrowserView> self(q);
        ctl->CoreWebView2(web.out());
        if (!web) {
            fail(L("Не удалось создать страницу."));
            return;
        }
        Com<ICoreWebView2Settings> s;
        if (SUCCEEDED(web->Settings(s.out())) && s) {
            s->SetAreDevToolsEnabled(TRUE);
            s->SetIsStatusBarEnabled(TRUE);
            s->SetIsZoomControlEnabled(TRUE);
            s->SetAreDefaultContextMenusEnabled(TRUE);
            s->SetIsWebMessageEnabled(TRUE);
            s->SetAreHostObjectsAllowed(FALSE);
        }
        resize();
        ctl->SetIsVisible(q->m_host->isVisible() ? TRUE : FALSE);
        mapHosts();

        web->AddWebResourceRequestedFilter(W(QStringLiteral("https://%1/*").arg(WebApps::filesHost())).c_str(), COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
        web->AddWebResourceRequestedFilter(W(QStringLiteral("https://%1/*").arg(WebApps::startHost())).c_str(), COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
        web->AddScriptToExecuteOnDocumentCreated(W(QString::fromUtf8(kBridgeJs)).c_str(), nullptr);

        int64_t t = 0;

        web->add_SourceChanged(WV_EVENT(ICoreWebView2SourceChangedEventHandler, [self](void *, void *) -> HRESULT {
                                   if (!self)
                                       return S_OK;
                                   self->m_url = wstr([&](LPWSTR *s) { return self->d->web->Source(s); });
                                   self->updateButtons();
                                   emit self->urlChanged(self->m_url);
                                   return S_OK;
                               }).get(), &t);
        web->add_HistoryChanged(WV_EVENT(ICoreWebView2HistoryChangedEventHandler, [self](void *, void *) -> HRESULT {
                                    if (!self)
                                        return S_OK;
                                    BOOL b = FALSE, f = FALSE;
                                    self->d->web->CanGoBack(&b);
                                    self->d->web->CanGoForward(&f);
                                    self->m_canBack = b;
                                    self->m_canForward = f;
                                    self->updateButtons();
                                    return S_OK;
                                }).get(), &t);
        web->add_NavigationStarting(WV_EVENT(ICoreWebView2NavigationStartingEventHandler, [self](void *, void *) -> HRESULT {
                                        if (self) {
                                            self->m_loading = true;
                                            self->updateButtons();
                                            emit self->loadingChanged(true);
                                        }
                                        return S_OK;
                                    }).get(), &t);
        web->add_NavigationCompleted(WV_EVENT(ICoreWebView2NavigationCompletedEventHandler, [self](void *, void *) -> HRESULT {
                                         if (self) {
                                             self->m_loading = false;
                                             self->updateButtons();
                                             emit self->loadingChanged(false);
                                         }
                                         return S_OK;
                                     }).get(), &t);
        web->add_DocumentTitleChanged(WV_EVENT(ICoreWebView2DocumentTitleChangedEventHandler, [self](void *, void *) -> HRESULT {
                                          if (!self)
                                              return S_OK;
                                          self->m_title = wstr([&](LPWSTR *s) { return self->d->web->DocumentTitle(s); });
                                          emit self->titleChanged(self->title());
                                          return S_OK;
                                      }).get(), &t);
        if (auto w15 = web.as<ICoreWebView2_15>(IID_ICoreWebView2_15)) {
            w15->add_FaviconChanged(WV_EVENT(ICoreWebView2FaviconChangedEventHandler, [self, w15](void *, void *) -> HRESULT {
                                        if (!self)
                                            return S_OK;
                                        w15->GetFavicon(COREWEBVIEW2_FAVICON_IMAGE_FORMAT_PNG,
                                                        WV_DONE(ICoreWebView2GetFaviconCompletedHandler, [self](HRESULT hr, void *stream) -> HRESULT {
                                                            if (!self || FAILED(hr))
                                                                return S_OK;
                                                            QPixmap pm;
                                                            pm.loadFromData(readStream(static_cast<IStream *>(stream)));
                                                            self->m_icon = pm.isNull() ? QIcon() : QIcon(pm);
                                                            emit self->iconChanged();
                                                            return S_OK;
                                                        }).get());
                                        return S_OK;
                                    }).get(), &t);
        }
        web->add_NewWindowRequested(WV_EVENT(ICoreWebView2NewWindowRequestedEventHandler, [self](void *, void *raw) -> HRESULT {
                                        if (!self)
                                            return S_OK;
                                        auto *p = new Pending;
                                        p->args = Com<ICoreWebView2NewWindowRequestedEventArgs>::borrow(raw);
                                        p->args->GetDeferral(p->deferral.out());
                                        auto *v = new BrowserView(p, nullptr);
                                        emit self->newViewRequested(v);
                                        if (!v->parentWidget()) // никто не взял — откроем окном
                                            v->show();
                                        return S_OK;
                                    }).get(), &t);
        web->add_WindowCloseRequested(WV_EVENT(ICoreWebView2WindowCloseRequestedEventHandler, [self](void *, void *) -> HRESULT {
                                          if (self)
                                              QTimer::singleShot(0, self, [self] { emit self->closeRequested(); });
                                          return S_OK;
                                      }).get(), &t);
        web->add_WebMessageReceived(WV_EVENT(ICoreWebView2WebMessageReceivedEventHandler, [self](void *, void *raw) -> HRESULT {
                                        if (!self)
                                            return S_OK;
                                        auto a = Com<ICoreWebView2WebMessageReceivedEventArgs>::borrow(raw);
                                        const QString origin = wstr([&](LPWSTR *s) { return a->Source(s); });
                                        const QString json = wstr([&](LPWSTR *s) { return a->WebMessageAsJson(s); });
                                        QTimer::singleShot(0, self, [self, origin, json] { self->handleBridge(origin, json); });
                                        return S_OK;
                                    }).get(), &t);
        web->add_WebResourceRequested(WV_EVENT(ICoreWebView2WebResourceRequestedEventHandler, [self](void *, void *raw) -> HRESULT {
                                          if (!self)
                                              return S_OK;
                                          self->d->serve(Com<ICoreWebView2WebResourceRequestedEventArgs>::borrow(raw));
                                          return S_OK;
                                      }).get(), &t);
        web->add_ContainsFullScreenElementChanged(WV_EVENT(ICoreWebView2ContainsFullScreenElementChangedEventHandler, [self](void *, void *) -> HRESULT {
                                                      if (self) {
                                                          BOOL fs = FALSE;
                                                          self->d->web->ContainsFullScreenElement(&fs);
                                                          QTimer::singleShot(0, self, [self, fs] { self->d->setFullScreen(fs); });
                                                      }
                                                      return S_OK;
                                                  }).get(), &t);
        web->add_ProcessFailed(WV_EVENT(ICoreWebView2ProcessFailedEventHandler, [self](void *, void *) -> HRESULT {
                                   if (self)
                                       emit self->message(L("Процесс страницы завершился с ошибкой — обновите страницу (F5)."));
                                   return S_OK;
                               }).get(), &t);
        if (auto w4 = web.as<ICoreWebView2_4>(IID_ICoreWebView2_4)) {
            w4->add_DownloadStarting(WV_EVENT(ICoreWebView2DownloadStartingEventHandler, [self](void *, void *raw) -> HRESULT {
                                         if (self)
                                             self->d->download(Com<ICoreWebView2DownloadStartingEventArgs>::borrow(raw));
                                         return S_OK;
                                     }).get(), &t);
        }
        ctl->add_AcceleratorKeyPressed(WV_EVENT(ICoreWebView2AcceleratorKeyPressedEventHandler, [self](void *, void *raw) -> HRESULT {
                                           if (self)
                                               self->d->accelerator(Com<ICoreWebView2AcceleratorKeyPressedEventArgs>::borrow(raw));
                                           return S_OK;
                                       }).get(), &t);
        ctl->add_GotFocus(WV_EVENT(ICoreWebView2FocusChangedEventHandler, [self](void *, void *) -> HRESULT {
                              if (self)
                                  QTimer::singleShot(0, self, [self] { emit self->activated(); });
                              return S_OK;
                          }).get(), &t);

        Com<ICoreWebView2Profile> profile;
        if (auto w13 = web.as<ICoreWebView2_13>(IID_ICoreWebView2_13))
            w13->Profile(profile.out());
        Engine::get().addView(q, profile);

        if (pending) {
            pending->args->SetNewWindow(web.get());
            pending->deferral->Complete();
            pending.reset();
        } else {
            navigate(initialUrl);
        }
        auto ready = std::move(whenReady);
        whenReady.clear();
        for (auto &f : ready)
            f();
    }

    void navigate(const QString &url)
    {
        if (!web) {
            initialUrl = url;
            return;
        }
        const HRESULT hr = web->Navigate(W(url.isEmpty() ? BrowserView::startPageUrl() : url).c_str());
        if (FAILED(hr))
            emit q->message(L("Не удалось открыть адрес: %1").arg(hrText(hr)));
    }

    void serve(const Com<ICoreWebView2WebResourceRequestedEventArgs> &args)
    {
        Com<ICoreWebView2WebResourceRequest> req;
        if (FAILED(args->Request(req.out())) || !req || !env)
            return;
        const QUrl u(wstr([&](LPWSTR *s) { return req->Uri(s); }));
        Com<IStream> stream;
        int status = 404;
        QString reason = QStringLiteral("Not Found");
        QString type = QStringLiteral("text/plain; charset=utf-8");
        if (u.host() == WebApps::startHost()) {
            const QByteArray html = startPageHtml().toUtf8();
            stream = Com<IStream>::attach(SHCreateMemStream(reinterpret_cast<const BYTE *>(html.constData()), UINT(html.size())));
            status = 200;
            reason = QStringLiteral("OK");
            type = QStringLiteral("text/html; charset=utf-8");
        } else if (u.host() == WebApps::filesHost()) {
            const QString token = u.path().section(u'/', 1, 1);
            const QString path = Browser::fileForToken(token);
            if (!path.isEmpty() && QFileInfo(path).isFile()) {
                IStream *raw = nullptr;
                if (SUCCEEDED(SHCreateStreamOnFileEx(W(QDir::toNativeSeparators(path)).c_str(), STGM_READ | STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL,
                                                     FALSE, nullptr, &raw))) {
                    stream = Com<IStream>::attach(raw);
                    status = 200;
                    reason = QStringLiteral("OK");
                    type = QMimeDatabase().mimeTypeForFile(path).name();
                }
            }
        } else {
            return;
        }
        const QString headers = QStringLiteral("Content-Type: %1\r\nAccess-Control-Allow-Origin: *\r\nCache-Control: no-store").arg(type);
        Com<ICoreWebView2WebResourceResponse> resp;
        if (SUCCEEDED(env->CreateWebResourceResponse(stream.get(), status, W(reason).c_str(), W(headers).c_str(), resp.out())) && resp)
            args->SetResponse(resp.get());
    }

    void download(const Com<ICoreWebView2DownloadStartingEventArgs> &args)
    {
        QPointer<BrowserView> self(q);
        const QString suggested = wstr([&](LPWSTR *s) { return args->ResultFilePath(s); });
        const QString name = QFileInfo(QDir::fromNativeSeparators(suggested)).fileName();
        Com<ICoreWebView2DownloadOperation> op;
        if (SUCCEEDED(args->DownloadOperation(op.out())) && op) {
            int64_t t = 0;
            op->add_StateChanged(WV_EVENT(ICoreWebView2StateChangedEventHandler, [self](void *sender, void *) -> HRESULT {
                                     auto o = Com<ICoreWebView2DownloadOperation>::borrow(sender);
                                     COREWEBVIEW2_DOWNLOAD_STATE st = COREWEBVIEW2_DOWNLOAD_STATE_IN_PROGRESS;
                                     o->State(&st);
                                     if (!self)
                                         return S_OK;
                                     if (st == COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED) {
                                         const QString path = QDir::fromNativeSeparators(wstr([&](LPWSTR *s) { return o->ResultFilePath(s); }));
                                         emit self->downloadFinished(path);
                                         emit self->message(L("Скачано: %1").arg(QDir::toNativeSeparators(path)));
                                     } else if (st == COREWEBVIEW2_DOWNLOAD_STATE_INTERRUPTED) {
                                         emit self->message(L("Загрузка прервана"));
                                     }
                                     return S_OK;
                                 }).get(), &t);
        }
        const QString mode = WebApps::downloadMode();
        if (mode == QLatin1String("downloads"))
            return;
        const QString dir = Browser::downloadDir();
        if (mode == QLatin1String("ask")) {
            Com<ICoreWebView2Deferral> def;
            args->GetDeferral(def.out());
            QTimer::singleShot(0, q, [self, args, def, dir, name] {
                const QString f = self ? QFileDialog::getSaveFileName(self, L("Сохранить файл"), uniquePath(dir, name)) : QString();
                if (f.isEmpty())
                    args->SetCancel(TRUE);
                else
                    args->SetResultFilePath(W(QDir::toNativeSeparators(f)).c_str());
                if (def)
                    def->Complete();
            });
            return;
        }
        args->SetResultFilePath(W(QDir::toNativeSeparators(uniquePath(dir, name))).c_str());
    }

    void accelerator(const Com<ICoreWebView2AcceleratorKeyPressedEventArgs> &a)
    {
        COREWEBVIEW2_KEY_EVENT_KIND kind = COREWEBVIEW2_KEY_EVENT_KIND_KEY_UP;
        a->KeyEventKind(&kind);
        if (kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN && kind != COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN)
            return;
        UINT32 vk = 0;
        a->VirtualKey(&vk);
        const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0, alt = GetKeyState(VK_MENU) < 0;
        QPointer<BrowserView> self(q);
        std::function<void()> act;
        if (ctrl && !alt) {
            switch (vk) {
            case 'T': act = [self] { emit self->newTabRequested(); }; break;
            case 'W': case VK_F4: act = [self] { emit self->closeRequested(); }; break;
            case VK_TAB: act = [self, shift] { emit self->nextTabRequested(shift ? -1 : 1); }; break;
            case 'L': act = [self] { self->focusAddress(); }; break;
            default: break;
            }
        } else if ((vk == VK_F6 && !ctrl) || (alt && !ctrl && vk == 'D')) {
            act = [self] { self->focusAddress(); };
        }
        if (act) {
            a->SetHandled(TRUE);
            QTimer::singleShot(0, q, [self, act] {
                if (self)
                    act();
            });
        }
    }

    // Полноэкранное видео: переносим WebView2 в отдельное окно на весь экран
    void setFullScreen(bool on)
    {
        if (!ctl || on == (fullscreen != nullptr))
            return;
        if (on) {
            fullscreen = new QWidget(nullptr, Qt::Window | Qt::FramelessWindowHint);
            fullscreen->setAttribute(Qt::WA_NativeWindow);
            fullscreen->setWindowTitle(q->title());
            fullscreen->installEventFilter(q);
            if (QScreen *sc = q->screen())
                fullscreen->setGeometry(sc->geometry());
            fullscreen->showFullScreen();
            ctl->SetParentWindow(reinterpret_cast<HWND>(fullscreen->winId()));
        } else {
            QWidget *w = fullscreen;
            fullscreen = nullptr;
            ctl->SetParentWindow(reinterpret_cast<HWND>(q->m_host->winId()));
            w->removeEventFilter(q);
            w->deleteLater();
        }
        resize();
        ctl->SetIsVisible(TRUE);
        ctl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    }
};

QString Browser::runtimeVersion() { return Engine::get().runtimeVersion(); }
bool Browser::isSupported() { return true; }
void Browser::applyColorScheme() { Engine::get().applySchemeAll(); }
void Browser::applySettings()
{
    for (BrowserView *v : Engine::get().views())
        v->reapplySettings();
    Engine::get().syncExtensions(QString());
}
void Browser::reloadExtension(const QString &path) { Engine::get().syncExtensions(path); }

#else // ================================================================ прочие ОС

struct BrowserView::Pending
{
};
struct BrowserView::Impl
{
    explicit Impl(BrowserView *) {}
    std::unique_ptr<Pending> pending;
    QString initialUrl;
    bool started = false;
};

QString Browser::runtimeVersion() { return {}; }
bool Browser::isSupported() { return false; }
void Browser::applyColorScheme() {}
void Browser::applySettings() {}
void Browser::reloadExtension(const QString &) {}

#endif

// ================================================================ BrowserView

BrowserView::BrowserView(const QString &url, QWidget *parent, Mode mode)
    : QWidget(parent)
    , d(std::make_unique<Impl>(this))
    , m_mode(mode)
{
    buildUi();
    d->initialUrl = url.isEmpty() ? (WebApps::homePage().isEmpty() ? startPageUrl() : WebApps::urlFromInput(WebApps::homePage())) : url;
    m_url = d->initialUrl;
    if (m_url != startPageUrl() && m_address)
        m_address->setText(m_url);
}

BrowserView::BrowserView(Pending *pending, QWidget *parent)
    : QWidget(parent)
    , d(std::make_unique<Impl>(this))
{
    d->pending.reset(pending);
    buildUi();
}

BrowserView::~BrowserView()
{
#ifdef Q_OS_WIN
    Engine::get().removeView(this);
    if (d->pending && d->pending->deferral)
        d->pending->deferral->Complete();
    if (d->fullscreen)
        delete d->fullscreen;
    if (d->ctl)
        d->ctl->Close();
#endif
}

void BrowserView::buildUi()
{
    setObjectName(QString()); // вкладки браузера не схлопываются, как «Настройки»
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);

    if (m_mode == Mode::Tab) {
        m_toolbar = new QWidget(this);
        auto *tl = new QHBoxLayout(m_toolbar);
        tl->setContentsMargins(4, 3, 4, 3);
        tl->setSpacing(2);
        const auto button = [this, tl](ushort glyph, QStyle::StandardPixmap fb, const QString &tip) {
            auto *b = new QToolButton(m_toolbar);
            b->setIcon(glyphIcon(glyph, fb));
            b->setToolTip(tip);
            b->setAutoRaise(true);
            b->setFocusPolicy(Qt::NoFocus);
            tl->addWidget(b);
            return b;
        };
        m_back = button(0xE72B, QStyle::SP_ArrowBack, L("Назад (Alt+←)"));
        m_forward = button(0xE72A, QStyle::SP_ArrowForward, L("Вперёд (Alt+→)"));
        m_reload = button(0xE72C, QStyle::SP_BrowserReload, L("Обновить (F5)"));
        connect(m_back, &QToolButton::clicked, this, &BrowserView::goBack);
        connect(m_forward, &QToolButton::clicked, this, &BrowserView::goForward);
        connect(m_reload, &QToolButton::clicked, this, [this] { m_loading ? stop() : reload(); });

        m_address = new QLineEdit(m_toolbar);
        m_address->setPlaceholderText(L("Поиск или адрес сайта"));
        m_address->setClearButtonEnabled(true);
        tl->addWidget(m_address, 1);
        connect(m_address, &QLineEdit::returnPressed, this, [this] {
            navigate(m_address->text());
            focusPage();
        });

        m_ext = button(0xEA86, QStyle::SP_FileDialogContentsView, L("Расширения и веб-приложения"));
        connect(m_ext, &QToolButton::clicked, this, &BrowserView::showExtensionsMenu);
        m_more = button(0xE712, QStyle::SP_ToolBarHorizontalExtensionButton, L("Ещё"));
        connect(m_more, &QToolButton::clicked, this, &BrowserView::showMoreMenu);
        lay->addWidget(m_toolbar);
    }

    m_host = new QWidget(this);
    // Только сам хост — «родное» окно. Панели, области и вкладки вокруг должны остаться
    // обычными виджетами Qt: иначе в Windows ломаются захват мыши и перенос вкладок.
    setAttribute(Qt::WA_DontCreateNativeAncestors);
    m_host->setAttribute(Qt::WA_DontCreateNativeAncestors);
    m_host->setAttribute(Qt::WA_NativeWindow);
    m_host->setFocusPolicy(Qt::StrongFocus);
    m_host->installEventFilter(this);
    auto *hl = new QVBoxLayout(m_host);
    m_placeholder = new QLabel(m_host);
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setWordWrap(true);
    m_placeholder->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
    hl->addWidget(m_placeholder);
#ifdef Q_OS_WIN
    m_placeholder->hide();
#else
    m_placeholder->setText(L("Встроенный браузер работает в Windows через Microsoft Edge WebView2.") + QStringLiteral("\n\n")
                           + L("Здесь адрес откроется в системном браузере."));
    auto *ext = new QPushButton(L("Открыть в системном браузере"), m_host);
    connect(ext, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl(m_url)); });
    hl->addWidget(ext, 0, Qt::AlignHCenter | Qt::AlignTop);
    hl->addStretch(1);
#endif
    lay->addWidget(m_host, 1);
    updateButtons();
}

QString BrowserView::url() const { return m_url; }

QString BrowserView::title() const
{
    if (!m_title.isEmpty())
        return m_title;
    if (m_url.isEmpty() || m_url == startPageUrl())
        return L("Новая вкладка");
    const QUrl u(m_url);
    return u.host().isEmpty() ? u.fileName() : u.host();
}

QIcon BrowserView::icon() const
{
    return m_icon.isNull() ? glyphIcon(0xE774, QStyle::SP_DriveNetIcon) : m_icon;
}

bool BrowserView::isLoading() const { return m_loading; }

void BrowserView::navigate(const QString &urlOrText)
{
    const QString url = urlOrText.trimmed().isEmpty() ? startPageUrl() : WebApps::urlFromInput(urlOrText);
#ifdef Q_OS_WIN
    d->navigate(url);
#else
    m_url = url;
    m_title.clear();
    m_title = title();
    emit urlChanged(m_url);
    emit titleChanged(m_title);
#endif
    if (m_address && !m_address->hasFocus())
        m_address->setText(url == startPageUrl() ? QString() : url);
}

void BrowserView::goBack()
{
#ifdef Q_OS_WIN
    if (d->web)
        d->web->GoBack();
#endif
}

void BrowserView::goForward()
{
#ifdef Q_OS_WIN
    if (d->web)
        d->web->GoForward();
#endif
}

void BrowserView::reload()
{
#ifdef Q_OS_WIN
    if (d->web)
        d->web->Reload();
#endif
}

void BrowserView::stop()
{
#ifdef Q_OS_WIN
    if (d->web)
        d->web->Stop();
#endif
}

void BrowserView::focusAddress()
{
    if (m_address) {
        m_address->setFocus(Qt::ShortcutFocusReason);
        m_address->selectAll();
    }
}

void BrowserView::focusPage()
{
#ifdef Q_OS_WIN
    if (d->ctl) {
        d->ctl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        return;
    }
#endif
    m_host->setFocus();
}

void BrowserView::openDevTools()
{
#ifdef Q_OS_WIN
    if (d->web)
        d->web->OpenDevToolsWindow();
#endif
}

void BrowserView::reapplySettings()
{
#ifdef Q_OS_WIN
    d->mapHosts();
#endif
}

void BrowserView::parkNative()
{
#ifdef Q_OS_WIN
    if (!d->ctl || d->fullscreen)
        return;
    static QWidget *parking = [] {
        auto *w = new QWidget(nullptr, Qt::Tool);
        w->setAttribute(Qt::WA_NativeWindow);
        w->setAttribute(Qt::WA_DontShowOnScreen);
        w->winId();
        return w;
    }();
    d->ctl->SetIsVisible(FALSE);
    d->ctl->SetParentWindow(reinterpret_cast<HWND>(parking->winId()));
    d->parked = true;
#endif
}

void BrowserView::setBoundFile(const QString &path) { m_boundFile = path; }
QString BrowserView::boundFile() const { return m_boundFile; }

void BrowserView::runScript(const QString &js, std::function<void(bool, const QString &)> done)
{
#ifdef Q_OS_WIN
    if (!d->web) {
        d->whenReady.push_back([this, js, done] { runScript(js, done); });
        return;
    }
    QPointer<BrowserView> self(this);
    d->web->ExecuteScript(W(js).c_str(), callback<ICoreWebView2ExecuteScriptCompletedHandler, HRESULT, LPCWSTR>(
                                             IID_ICoreWebView2ExecuteScriptCompletedHandler, [self, done](HRESULT hr, LPCWSTR json) -> HRESULT {
                                                 if (self && done)
                                                     done(SUCCEEDED(hr), json ? QString::fromWCharArray(json) : QString());
                                                 return S_OK;
                                             }).get());
#else
    Q_UNUSED(js)
    if (done)
        done(false, QString());
#endif
}

void BrowserView::updateButtons()
{
    if (!m_toolbar)
        return;
    m_back->setEnabled(m_canBack);
    m_forward->setEnabled(m_canForward);
    m_reload->setIcon(m_loading ? glyphIcon(0xE711, QStyle::SP_BrowserStop) : glyphIcon(0xE72C, QStyle::SP_BrowserReload));
    m_reload->setToolTip(m_loading ? L("Остановить (Esc)") : L("Обновить (F5)"));
    if (!m_address->hasFocus())
        m_address->setText(m_url == startPageUrl() ? QString() : m_url);
}

bool BrowserView::eventFilter(QObject *obj, QEvent *e)
{
#ifdef Q_OS_WIN
    if (obj == m_host) {
        switch (e->type()) {
        case QEvent::Show:
            d->start();
            if (d->ctl && d->parked) {
                // вернулись из переноса: новое окно-родитель
                d->parked = false;
                d->ctl->SetParentWindow(reinterpret_cast<HWND>(m_host->winId()));
            }
            if (d->ctl)
                d->ctl->SetIsVisible(TRUE);
            // перемещение окна — WebView2 должен знать, где рисовать всплывающие элементы
            if (window() != m_watchedWindow) {
                if (m_watchedWindow)
                    m_watchedWindow->removeEventFilter(this);
                m_watchedWindow = window();
                m_watchedWindow->installEventFilter(this);
            }
            d->resize();
            break;
        case QEvent::Hide:
            if (d->ctl && !d->fullscreen)
                d->ctl->SetIsVisible(FALSE);
            break;
        case QEvent::Resize:
            if (!d->fullscreen)
                d->resize();
            break;
        case QEvent::WinIdChange:
            if (d->ctl && !d->fullscreen && !d->parked)
                d->ctl->SetParentWindow(reinterpret_cast<HWND>(m_host->winId()));
            break;
        case QEvent::FocusIn:
            focusPage();
            break;
        default:
            break;
        }
    } else if (obj == m_watchedWindow) {
        if ((e->type() == QEvent::Move || e->type() == QEvent::Resize) && d->ctl)
            d->ctl->NotifyParentWindowPositionChanged();
    } else if (d->fullscreen && obj == d->fullscreen) {
        if (e->type() == QEvent::Resize)
            d->resize();
        else if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(e)->key() == Qt::Key_Escape)
            runScript(QStringLiteral("document.exitFullscreen && document.exitFullscreen()"));
    }
#else
    Q_UNUSED(obj)
    Q_UNUSED(e)
#endif
    return QWidget::eventFilter(obj, e);
}

void BrowserView::showExtensionsMenu()
{
    QMenu menu(this);
    const QVector<BrowserExtension> exts = WebApps::extensions();
    bool any = false;
    for (const BrowserExtension &e : exts) {
        if (!e.enabled)
            continue;
        any = true;
        if (e.id.isEmpty()) {
            menu.addAction(e.icon(), e.name + QStringLiteral(" — ") + L("ещё не установлено"))->setEnabled(false);
            continue;
        }
        const QString base = QStringLiteral("chrome-extension://%1/").arg(e.id);
        if (!e.popup.isEmpty() && e.options.isEmpty()) {
            menu.addAction(e.icon(), e.name, this, [this, base, e] { showPopup(m_ext, base + e.popup, e.name); });
            continue;
        }
        QMenu *sub = menu.addMenu(e.icon(), e.name);
        if (!e.popup.isEmpty())
            sub->addAction(L("Открыть"), this, [this, base, e] { showPopup(m_ext, base + e.popup, e.name); });
        if (!e.options.isEmpty())
            sub->addAction(L("Параметры расширения"), this, [this, base, e] { navigate(base + e.options); });
        if (e.popup.isEmpty() && e.options.isEmpty())
            sub->addAction(L("Нет своих страниц"))->setEnabled(false);
    }
    if (!any)
        menu.addAction(L("Расширения не подключены"))->setEnabled(false);

    const QVector<WebApp> apps = WebApps::apps();
    if (!apps.isEmpty()) {
        menu.addSection(L("Веб-приложения"));
        for (const WebApp &a : apps)
            menu.addAction(glyphIcon(0xE71D, QStyle::SP_FileIcon), a.name, this, [this, a] { navigate(a.startUrl()); });
    }
    menu.addSeparator();
    menu.addAction(glyphIcon(0xE713, QStyle::SP_FileDialogDetailedView), L("Управление расширениями и приложениями…"), this,
                   [this] { emit settingsRequested(); });
    menu.exec(m_ext->mapToGlobal(QPoint(0, m_ext->height())));
}

void BrowserView::showMoreMenu()
{
    QMenu menu(this);
    menu.addAction(glyphIcon(0xE80F, QStyle::SP_DirHomeIcon), L("Домашняя страница"), this, [this] { navigate(WebApps::homePage()); });
    menu.addAction(glyphIcon(0xE710, QStyle::SP_FileDialogNewFolder), L("Новая вкладка браузера\tCtrl+T"), this, [this] { emit newTabRequested(); });
    menu.addSeparator();
#ifdef Q_OS_WIN
    auto zoom = [this](double f) {
        if (!d->ctl)
            return;
        double z = 1.0;
        d->ctl->ZoomFactor(&z);
        d->ctl->SetZoomFactor(f == 0 ? 1.0 : qBound(0.25, z * f, 5.0));
    };
    menu.addAction(L("Увеличить\tCtrl++"), this, [zoom] { zoom(1.1); });
    menu.addAction(L("Уменьшить\tCtrl+-"), this, [zoom] { zoom(1 / 1.1); });
    menu.addAction(L("Обычный масштаб\tCtrl+0"), this, [zoom] { zoom(0); });
    menu.addSeparator();
    menu.addAction(L("Печать…\tCtrl+P"), this, [this] { runScript(QStringLiteral("window.print()")); });
    menu.addAction(L("Инструменты разработчика\tF12"), this, &BrowserView::openDevTools);
#endif
    menu.addAction(L("Открыть в системном браузере"), this, [this] { QDesktopServices::openUrl(QUrl(m_url)); });
    menu.addAction(L("Копировать адрес"), this, [this] { QGuiApplication::clipboard()->setText(m_url); });
    menu.addSeparator();
    menu.addAction(glyphIcon(0xE713, QStyle::SP_FileDialogDetailedView), L("Настройки браузера"), this, [this] { emit settingsRequested(); });
    menu.exec(m_more->mapToGlobal(QPoint(m_more->width(), m_more->height())) - QPoint(menu.sizeHint().width(), 0));
}

void BrowserView::reply(int id, const QJsonValue &result, const QString &error)
{
    QJsonObject o{{QStringLiteral("__explorer"), 1}, {QStringLiteral("id"), id}};
    if (error.isEmpty())
        o.insert(QStringLiteral("result"), result);
    else
        o.insert(QStringLiteral("error"), error);
#ifdef Q_OS_WIN
    if (d->web)
        d->web->PostWebMessageAsJson(W(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact))).c_str());
#endif
}

void BrowserView::handleBridge(const QString &origin, const QString &json)
{
    if (!bridgeAllowed(origin))
        return;
    const QJsonObject msg = QJsonDocument::fromJson(json.toUtf8()).object();
    if (!msg.value(QStringLiteral("__explorer")).toInt())
        return;
    const int id = msg.value(QStringLiteral("id")).toInt();
    const QString method = msg.value(QStringLiteral("method")).toString();
    const QJsonObject p = msg.value(QStringLiteral("params")).toObject();

    const auto write = [this](const QString &path, const QString &b64) -> QString {
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly))
            return f.errorString();
        f.write(QByteArray::fromBase64(b64.toLatin1()));
        if (!f.commit())
            return f.errorString();
        emit message(L("Сохранено: %1").arg(QDir::toNativeSeparators(path)));
        return {};
    };

    if (method == QLatin1String("getFile")) {
        reply(id, m_boundFile.isEmpty() || !QFileInfo(m_boundFile).isFile() ? QJsonValue() : QJsonValue(fileInfoJson(m_boundFile)));
    } else if (method == QLatin1String("saveFile")) {
        const QString name = p.value(QStringLiteral("name")).toString();
        QString target;
        if (name.isEmpty() && !m_boundFile.isEmpty())
            target = m_boundFile;
        else
            target = uniquePath(m_boundFile.isEmpty() ? Browser::downloadDir() : QFileInfo(m_boundFile).absolutePath(),
                                name.isEmpty() ? QStringLiteral("file") : QFileInfo(name).fileName());
        const QString err = write(target, p.value(QStringLiteral("data")).toString());
        if (err.isEmpty())
            reply(id, QJsonObject{{QStringLiteral("path"), QDir::toNativeSeparators(target)}});
        else
            reply(id, QJsonValue(), err);
    } else if (method == QLatin1String("saveAs")) {
        const QString start = m_boundFile.isEmpty() ? QDir(Browser::downloadDir()).filePath(p.value(QStringLiteral("name")).toString())
                                                    : m_boundFile;
        const QString f = QFileDialog::getSaveFileName(this, L("Сохранить как"), start);
        if (f.isEmpty()) {
            reply(id, QJsonValue());
            return;
        }
        const QString err = write(f, p.value(QStringLiteral("data")).toString());
        if (err.isEmpty()) {
            m_boundFile = f;
            reply(id, QJsonObject{{QStringLiteral("path"), QDir::toNativeSeparators(f)}});
        } else {
            reply(id, QJsonValue(), err);
        }
    } else if (method == QLatin1String("openFile")) {
        QString filter;
        const QStringList types = p.value(QStringLiteral("types")).toString().split(u',', Qt::SkipEmptyParts);
        if (!types.isEmpty()) {
            QStringList masks;
            for (const QString &t : types)
                masks << QStringLiteral("*.") + t.trimmed();
            filter = L("Поддерживаемые файлы (%1)").arg(masks.join(u' ')) + QStringLiteral(";;") + L("Все файлы (*)");
        }
        const QString f = QFileDialog::getOpenFileName(this, L("Открыть файл"),
                                                       m_boundFile.isEmpty() ? Browser::downloadDir() : QFileInfo(m_boundFile).absolutePath(), filter);
        if (f.isEmpty()) {
            reply(id, QJsonValue());
            return;
        }
        m_boundFile = f;
        reply(id, fileInfoJson(f));
    } else if (method == QLatin1String("notify")) {
        emit message(p.value(QStringLiteral("text")).toString().left(500));
        reply(id, true);
    } else if (method == QLatin1String("navigate")) {
        const QUrl u(p.value(QStringLiteral("url")).toString());
        if (u.scheme() == QLatin1String("https") || u.scheme() == QLatin1String("http")) {
            navigate(u.toString());
            reply(id, true);
        } else {
            reply(id, QJsonValue(), QStringLiteral("unsupported url"));
        }
    } else {
        reply(id, QJsonValue(), QStringLiteral("unknown method: ") + method);
    }
}

void BrowserView::showPopup(QWidget *anchor, const QString &url, const QString &title)
{
    auto *w = new QWidget(anchor ? anchor->window() : nullptr, Qt::Tool);
    w->setAttribute(Qt::WA_DeleteOnClose);
    w->setWindowTitle(title);
    auto *lay = new QVBoxLayout(w);
    lay->setContentsMargins(0, 0, 0, 0);
    auto *v = new BrowserView(url, w, Mode::Popup);
    lay->addWidget(v);
    connect(v, &BrowserView::closeRequested, w, &QWidget::close);
    connect(v, &BrowserView::titleChanged, w, [w](const QString &t) {
        if (!t.isEmpty())
            w->setWindowTitle(t);
    });
    connect(v, &BrowserView::newViewRequested, w, [w](BrowserView *nv) {
        auto *win = new QWidget(w->parentWidget(), Qt::Window);
        win->setAttribute(Qt::WA_DeleteOnClose);
        auto *l = new QVBoxLayout(win);
        l->setContentsMargins(0, 0, 0, 0);
        nv->setParent(win);
        l->addWidget(nv);
        connect(nv, &BrowserView::closeRequested, win, &QWidget::close);
        win->resize(900, 700);
        win->show();
    });
    w->resize(420, 600);
    if (anchor) {
        QPoint pos = anchor->mapToGlobal(QPoint(anchor->width(), anchor->height())) - QPoint(w->width(), 0);
        if (QScreen *sc = anchor->screen()) {
            const QRect g = sc->availableGeometry();
            pos.setX(qBound(g.left(), pos.x(), g.right() - w->width()));
            pos.setY(qBound(g.top(), pos.y(), g.bottom() - w->height()));
        }
        w->move(pos);
    }
    w->show();
}
