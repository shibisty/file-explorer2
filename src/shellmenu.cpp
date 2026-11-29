#include "shellmenu.h"

#include <QDir>
#include <QGuiApplication>
#include <QImage>
#include <QPixmap>
#include <QWidget>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <shellapi.h> // SEE_MASK_*: CMIC_MASK_UNICODE ссылается на них, а WIN32_LEAN_AND_MEAN их убирает
#  include <shlobj.h>
#  include <shobjidl.h>
#  ifndef SEE_MASK_UNICODE
#    define SEE_MASK_UNICODE 0x00004000
#  endif
#  ifndef SEE_MASK_PTINVOKE
#    define SEE_MASK_PTINVOKE 0x20000000
#  endif
#  ifndef SEE_MASK_NOASYNC
#    define SEE_MASK_NOASYNC 0x00000100
#  endif

namespace {
constexpr UINT kFirst = 1;
constexpr UINT kLast = 0x7FFF;
} // namespace

struct ShellMenu::Impl
{
    QWidget *owner = nullptr;
    IContextMenu *cm = nullptr;
    IContextMenu2 *cm2 = nullptr;
    IContextMenu3 *cm3 = nullptr;
    HMENU menu = nullptr;
    QList<Item> items;
    bool comInit = false;

    HWND hwnd() const { return owner ? reinterpret_cast<HWND>(owner->window()->winId()) : nullptr; }

    void release()
    {
        if (cm3) cm3->Release();
        if (cm2) cm2->Release();
        if (cm) cm->Release();
        cm = nullptr;
        cm2 = nullptr;
        cm3 = nullptr;
        if (menu)
            DestroyMenu(menu);
        menu = nullptr;
        items.clear();
    }

    QString verbOf(UINT id)
    {
        if (id < kFirst || id > kLast)
            return {};
        wchar_t buf[256] = {};
        if (SUCCEEDED(cm->GetCommandString(id - kFirst, GCS_VERBW, nullptr, reinterpret_cast<LPSTR>(buf), 255)))
            return QString::fromWCharArray(buf).toLower();
        return {};
    }

    void initSubmenu(HMENU sub, int index)
    {
        // Динамические подменю («Отправить», «Открыть с помощью», «Создать») заполняются по этому сообщению
        LRESULT res = 0;
        if (cm3)
            cm3->HandleMenuMsg2(WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(sub), MAKELPARAM(index, FALSE), &res);
        else if (cm2)
            cm2->HandleMenuMsg(WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(sub), MAKELPARAM(index, FALSE));
    }

    QList<Item> convert(HMENU m, int depth)
    {
        QList<Item> out;
        const int count = GetMenuItemCount(m);
        for (int i = 0; i < count; ++i) {
            MENUITEMINFOW mii{};
            mii.cbSize = sizeof(mii);
            mii.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_STRING | MIIM_BITMAP;
            if (!GetMenuItemInfoW(m, UINT(i), TRUE, &mii))
                continue;
            Item it;
            if (mii.fType & MFT_SEPARATOR) {
                it.separator = true;
                out << it;
                continue;
            }
            if (mii.cch > 0) {
                std::wstring text(mii.cch + 1, L'\0');
                mii.dwTypeData = text.data();
                mii.cch += 1;
                if (GetMenuItemInfoW(m, UINT(i), TRUE, &mii))
                    it.text = QString::fromWCharArray(text.c_str());
            }
            it.id = int(mii.wID);
            it.isDefault = mii.fState & MFS_DEFAULT;
            it.enabled = !(mii.fState & (MFS_DISABLED | MFS_GRAYED));
            it.checked = mii.fState & MFS_CHECKED;
            if (mii.hSubMenu) {
                initSubmenu(mii.hSubMenu, i);
                if (depth < 4)
                    it.children = convert(mii.hSubMenu, depth + 1);
            } else {
                it.verb = verbOf(mii.wID);
            }
            if (it.text.isEmpty() && (mii.fType & MFT_OWNERDRAW)) {
                // Владелец рисует сам — берём подсказку как подпись
                wchar_t buf[256] = {};
                if (mii.wID >= kFirst && mii.wID <= kLast
                    && SUCCEEDED(cm->GetCommandString(mii.wID - kFirst, GCS_HELPTEXTW, nullptr, reinterpret_cast<LPSTR>(buf), 255)))
                    it.text = QString::fromWCharArray(buf);
            }
            const quintptr bmp = reinterpret_cast<quintptr>(mii.hbmpItem);
            if (bmp > 11 && mii.hbmpItem != HBMMENU_CALLBACK) {
                const QImage img = QImage::fromHBITMAP(mii.hbmpItem);
                if (!img.isNull())
                    it.icon = QIcon(QPixmap::fromImage(img));
            }
            if (it.text.isEmpty() && it.children.isEmpty())
                continue;
            if (mii.hSubMenu && it.children.isEmpty())
                continue; // пустое подменю
            out << it;
        }
        // Без двойных и крайних разделителей
        QList<Item> clean;
        for (const Item &it : std::as_const(out)) {
            if (it.separator && (clean.isEmpty() || clean.last().separator))
                continue;
            clean << it;
        }
        while (!clean.isEmpty() && clean.last().separator)
            clean.removeLast();
        return clean;
    }

    bool finish(bool extended)
    {
        cm->QueryInterface(IID_IContextMenu2, reinterpret_cast<void **>(&cm2));
        cm->QueryInterface(IID_IContextMenu3, reinterpret_cast<void **>(&cm3));
        menu = CreatePopupMenu();
        UINT flags = CMF_NORMAL | CMF_CANRENAME;
        if (extended)
            flags |= CMF_EXTENDEDVERBS;
        if (FAILED(cm->QueryContextMenu(menu, 0, kFirst, kLast, flags)))
            return false;
        items = convert(menu, 0);
        return true;
    }
};

ShellMenu::ShellMenu(QWidget *owner)
    : d(new Impl)
{
    d->owner = owner;
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    d->comInit = SUCCEEDED(hr);
}

ShellMenu::~ShellMenu()
{
    d->release();
    if (d->comInit)
        CoUninitialize();
}

bool ShellMenu::loadForItems(const QStringList &paths, bool extended)
{
    d->release();
    if (paths.isEmpty())
        return false;
    std::vector<PIDLIST_ABSOLUTE> pidls;
    for (const QString &p : paths) {
        PIDLIST_ABSOLUTE pidl = nullptr;
        const std::wstring w = QDir::toNativeSeparators(p).toStdWString();
        if (SUCCEEDED(SHParseDisplayName(w.c_str(), nullptr, &pidl, 0, nullptr)) && pidl)
            pidls.push_back(pidl);
    }
    bool ok = false;
    if (!pidls.empty()) {
        IShellFolder *parent = nullptr;
        PCUITEMID_CHILD first = nullptr;
        if (SUCCEEDED(SHBindToParent(pidls[0], IID_IShellFolder, reinterpret_cast<void **>(&parent), &first))) {
            std::vector<PCUITEMID_CHILD> children;
            for (PIDLIST_ABSOLUTE pidl : pidls)
                children.push_back(ILFindLastID(pidl));
            if (SUCCEEDED(parent->GetUIObjectOf(d->hwnd(), UINT(children.size()), children.data(), IID_IContextMenu, nullptr,
                                                reinterpret_cast<void **>(&d->cm)))
                && d->cm)
                ok = d->finish(extended);
            parent->Release();
        }
    }
    for (PIDLIST_ABSOLUTE pidl : pidls)
        CoTaskMemFree(pidl);
    return ok;
}

bool ShellMenu::loadForBackground(const QString &folder, bool extended)
{
    d->release();
    PIDLIST_ABSOLUTE pidl = nullptr;
    const std::wstring w = QDir::toNativeSeparators(folder).toStdWString();
    if (FAILED(SHParseDisplayName(w.c_str(), nullptr, &pidl, 0, nullptr)) || !pidl)
        return false;
    bool ok = false;
    IShellFolder *sf = nullptr;
    if (SUCCEEDED(SHBindToObject(nullptr, pidl, nullptr, IID_IShellFolder, reinterpret_cast<void **>(&sf))) && sf) {
        if (SUCCEEDED(sf->CreateViewObject(d->hwnd(), IID_IContextMenu, reinterpret_cast<void **>(&d->cm))) && d->cm)
            ok = d->finish(extended);
        sf->Release();
    }
    CoTaskMemFree(pidl);
    return ok;
}

QList<ShellMenu::Item> ShellMenu::items() const
{
    return d->items;
}

void ShellMenu::invoke(int id, const QPoint &globalPos, const QString &directory)
{
    if (!d->cm || id < int(kFirst))
        return;
    CMINVOKECOMMANDINFOEX ici{};
    ici.cbSize = sizeof(ici);
    ici.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
    if (QGuiApplication::keyboardModifiers() & Qt::ControlModifier)
        ici.fMask |= CMIC_MASK_CONTROL_DOWN;
    if (QGuiApplication::keyboardModifiers() & Qt::ShiftModifier)
        ici.fMask |= CMIC_MASK_SHIFT_DOWN;
    ici.hwnd = d->hwnd();
    ici.lpVerb = MAKEINTRESOURCEA(id - int(kFirst));
    ici.lpVerbW = MAKEINTRESOURCEW(id - int(kFirst));
    ici.nShow = SW_SHOWNORMAL;
    ici.ptInvoke = POINT{globalPos.x(), globalPos.y()};
    const std::wstring dir = QDir::toNativeSeparators(directory).toStdWString();
    if (!directory.isEmpty())
        ici.lpDirectoryW = dir.c_str();
    d->cm->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&ici));
}

#else

struct ShellMenu::Impl
{
};

ShellMenu::ShellMenu(QWidget *)
    : d(new Impl)
{
}
ShellMenu::~ShellMenu() = default;
bool ShellMenu::loadForItems(const QStringList &, bool) { return false; }
bool ShellMenu::loadForBackground(const QString &, bool) { return false; }
QList<ShellMenu::Item> ShellMenu::items() const { return {}; }
void ShellMenu::invoke(int, const QPoint &, const QString &) {}

#endif
