# Microsoft Store package (MSIX)

`build-store.ps1` in the repository root builds Explorer 2 as an MSIX package for the Microsoft Store.

## What you need

- **Qt from the Qt Online Installer:** Qt 6 for MinGW 64-bit, plus `Tools\mingw*_64`, `Tools\CMake_64` and
  `Tools\Ninja`.
- **The Windows 10/11 SDK:** `makeappx`, `makepri` and `signtool`. To check the package before uploading, also
  install the App Certification Kit component.
- **OpenSSL DLLs:** `libcrypto-3-x64.dll` and `libssl-3-x64.dll`, which CMake finds next to `libssh2` (see the
  CMake warning if it does not).

## One-time setup in Partner Center

1. Reserve the app name.
2. Open **Product identity**. Copy **Package/Identity/Name**, **Package/Identity/Publisher** and
   **Package/Properties/PublisherDisplayName** into `packaging/msix/store.config.json`.
3. Set `version` in `store.config.json`, or pass `-Version`. The Store requires the format `a.b.c.0`, and each
   upload must have a higher version than the last one.

## Commands

```powershell
.\build-store.ps1                        # build, package: dist-store\Explorer2_<ver>_x64.msixupload
.\build-store.ps1 -Version 2.1.0.0       # with a specific version
.\build-store.ps1 -Sign -Install         # test install on this PC (self-signed certificate)
.\build-store.ps1 -NoBuild -Sign -Install
.\build-store.ps1 -Wack                  # also run the Windows App Certification Kit
```

`build-store.bat` runs the same script without changing the PowerShell execution policy.

**Test install**

- The first `-Sign` creates a certificate whose subject matches `publisher` and asks for administrator rights
  once, to add it to **Local Machine > Trusted People**. After that, the package installs like a Store app.
- Uninstall it from **Settings > Apps** before installing the Store version.

## What goes into the package

| | |
|---|---|
| `explorer2.exe` | Release build; the file version comes from `store.config.json` |
| Qt | `windeployqt --release --compiler-runtime`, no translations, no software OpenGL |
| MinGW runtime | `libgcc_s_seh-1.dll`, `libstdc++-6.dll`, `libwinpthread-1.dll` |
| `WebView2Loader.dll` | the built-in browser (the WebView2 runtime comes with Windows 11) |
| `libssh2.dll`, `libcrypto-3-x64.dll`, `libssl-3-x64.dll` | SFTP |
| `Assets\*` | tiles and icons at scale 100/200, taskbar sizes 16–256 (`resources.pri`) |

## Manifest

- **Full-trust desktop app:** `runFullTrust`, plus `internetClient`.
- **`allowElevation`** (restricted capability): used by "Who is using this file → as administrator", the
  terminal "as administrator" and running programs as administrator. When you submit, justify it in Partner
  Center like this: *"The file manager can relaunch its own helper elevated, only on explicit user request, to
  list processes that lock a file and to open an administrator terminal."* To submit without it, set
  `"allowElevation": false`. Those commands will then show a UAC error in the Store build.
- **App execution alias `explorer2.exe`:**
  - typing `explorer2` in a terminal opens the app;
  - MCP clients start `explorer2 --mcp`; Settings → AI → "For Claude Desktop" puts the alias path into the
    config automatically;
  - the "as administrator" commands also launch through the alias.

## Behaviour inside the package

- **Settings, history and caches:** in `%LOCALAPPDATA%`, which Windows redirects to the package's private
  folder. The portable `settings.ini` next to the exe is not used, because the install folder is read-only.
- **`explorer2.log`:** goes next to `settings.ini`.
- **Updates:** come from the Store.
