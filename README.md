# Explorer 2.0 (C++ / Qt 6)

A Windows Explorer–style file manager built around fast search in the open folder. It adds split panes,
archives, remote storage, a terminal and an embedded browser, and otherwise looks and behaves like the
regular Explorer.

**Features at a glance**

- Instant search by name, mask, regex, type, size and date, including inside archives.
- Up to 4 panes, each with its own tabs.
- Drag between panes to move files; hold Ctrl to copy.
- The full Windows context menu, including third-party items such as 7-Zip.
- Archives open like ordinary folders.
- Connections to SFTP/SSH, FTP/FTPS, S3, Dropbox, Google Drive, OneDrive, Box, GitHub, GitLab and Bitbucket.
- Built-in CMD/PowerShell terminal, with or without administrator rights.
- Embedded Chromium browser (WebView2) with extensions and your own web apps.
- Russian/English interface, light/dark theme.

## Screenshots

Captured from the Linux build: the Windows-only parts (shell menu items, the WebView2 page) are not shown.

| | |
|---|---|
| ![Main window](_example/01-main.png) | ![Search, including inside archives](_example/02-search.png) |
| Main window | Search `*.jpg *.png`, including inside zip and tar.gz |
| ![Two panes](_example/03-panes.png) | ![Archive as a folder](_example/04-archive.png) |
| Two panes: details + thumbnails | A zip archive opened as a folder |
| ![Context menu](_example/05-context-menu.png) | ![Terminal](_example/06-terminal.png) |
| File menu with "Open in 3D Viewer" (web app) | Terminal panel in the current folder |
| ![New connection](_example/07-connection.png) | ![Settings](_example/08-settings.png) |
| SFTP connection | Settings: language, theme, browser |
| ![Dark theme](_example/09-dark-theme.png) | |
| Dark theme | |

## Building

**Script:** run `build.bat`.

- It expects Qt in `C:\Qt\6.11.1\mingw_64` and MinGW 13.1 in `C:\Qt\Tools`.
- For another Qt version, run `set QTDIR=C:\Qt\<version>\mingw_64` first.
- The ready-to-run program with all DLLs ends up in `dist\explorer2.exe`.

**Qt Creator:**

1. File → Open File or Project → `CMakeLists.txt`.
2. Choose the *Desktop Qt 6.11.1 MinGW 64-bit* kit and Release.
3. Run.

**Requirements:**

- Qt 6.4 or newer. The Windows 11 dark theme needs Qt 6.8+.
- A C++17 compiler (MinGW or MSVC).
- The program also builds and runs on Linux, where the browser is a placeholder.

**SFTP** uses libssh2, the same build as ssh-editor:

- libssh2: `C:\Qt\6.11.1\mingw_64\lib\libssh2.dll.a`.
- OpenSSL: `C:\msys64\mingw64`.
- CMake finds them and copies the DLLs (libssh2, libcrypto, libssl, zlib) next to the exe.
- Without libssh2 the program still builds, but SFTP is unavailable.

**Archives** open through an installed 7-Zip, which is recommended (zip, 7z, rar, iso, cab…). Without it, the
program falls back to the `tar.exe` built into Windows 10/11 (zip, tar.gz and others).

**Browser:**

- The repository includes `WebView2Loader.dll`, signed by Microsoft. CMake copies it next to the exe.
- The page engine is the Microsoft Edge WebView2 Runtime, which ships with Windows 10/11.
- If it is missing, download it from https://go.microsoft.com/fwlink/p/?LinkId=2124703.

## Search

Each tab has its own search box to the right of the address bar; open it with Ctrl+F, F3 or Ctrl+E.

- Search runs as you type, and results appear as soon as they are found.
- Esc closes the results; F1 opens the syntax help.

| Query | Finds |
|---|---|
| `report` | name contains "report" (case-insensitive) |
| `"my file"` | a phrase with a space |
| `*.jpg` | wildcard mask (`?` matches one character) |
| `*.jpg *.png` or `*.jpg;*.png` | any of the masks |
| `IMG_????.*` | mask over the whole name |
| `re:^IMG_\d{4}` or `/^IMG_\d{4}/` | regular expression on the name |
| `ext:jpg,png` | by extension |
| `type:image` | image, video, audio, doc, archive, code, exe, font, folder, file |
| `size:>10mb`, `size:1mb..50mb` | by size; also empty, tiny, small, medium, large, huge |
| `date:today`, `date:week`, `date:>2025-01-01`, `date:2024` | by modification date |
| `-tmp`, `-*.bak` | exclude |

Space-separated conditions are combined with AND, and masks with OR:
`*.jpg *.png size:>2mb date:year -thumb`.

The "⋯" menu next to the box has these options:

- search subfolders (on by default);
- match case;
- hidden files;
- search inside archives;
- ready-made filters.

When "This PC" is open, all drives are searched.

### Why it is fast

- **One call per batch of files.** `FindFirstFileExW` with `FindExInfoBasic` and `FIND_FIRST_EX_LARGE_FETCH`
  returns name, size, date and attributes together, with no per-file lookups.
- **Parallel traversal.** Folders are walked by up to 12 threads from a shared queue.
- **Cheap matching.** Masks like `*.jpg`, `abc*` and `*abc*` become suffix, prefix or substring checks with no
  allocations. Other masks use a simple `*`/`?` matcher, and regexes are optimized up front.
- **Batched UI updates.** The UI picks up results every 120 ms, so it stays responsive even with hundreds of
  thousands of matches.
- **No loops, long paths.** Junctions and symlinks are not followed. Long paths (`\\?\`) are supported.

Console benchmark of the engine: `build\explorer2_bench.exe C:\Users "*.jpg"`. It prints the number of matches,
how many objects were scanned and the time taken.

## Panes and tabs

**Panes**

- The view splits into up to **4 panes**.
- **Split** (Ctrl+\\) adds a pane next to the active one.
- The arrow next to Split offers preset layouts: one, two side by side, two stacked, three, four 2 × 2
  (Ctrl+Alt+1…5).
- To close a pane, press Ctrl+Shift+W or close its last tab.

**Tabs**

- Every pane has its own **tabs**. Each tab has its own folder, history, address bar, search and view.
- Ctrl+T opens a new tab, Ctrl+W closes it, and Ctrl+Tab / Ctrl+Shift+Tab switches tabs.
- Double-click empty tab-bar space to open a new tab.
- Middle-click a tab to close it; middle-click a folder to open it in a new tab.
- Drag tabs to reorder them.

**Moving between panes**

- F6 / Shift+F6 moves to the next or previous pane.
- The active pane is outlined. The top command bar, the left tree and the status bar act on it.

**Dragging between panes moves files**; hold Ctrl to copy. You can drop onto:

- empty space, which means the open folder;
- a folder in the list;
- a tab header. Hovering over it with files switches to that tab.

The layout, tabs and each tab's view are saved on exit.

## Context menu

The full Windows menu appears at once, including items added by programs such as 7-Zip, Git, VS Code or
antivirus. There is no "Show more options".

The most important items always stay closest to the cursor:

- When the menu opens downward, "Open", "Open with ►" and "New ►" are at the top.
- Near the bottom of the screen the menu opens upward and the order flips, so they end up at the bottom, next
  to the cursor.
- A menu that does not fit on the screen scrolls.

Rename, Delete, Paste and Copy are handled by the program itself, with the name-conflict dialog. Everything
else goes to the Windows shell.

Shift + right-click shows extended items, as in Explorer. Items from the new Windows 11 menu (IExplorerCommand)
are only served to Windows' own Explorer, so they are not listed.

## Archives as folders

zip, 7z, rar, tar, tar.gz, iso, cab, jar and similar archives open like ordinary folders with a double-click.

- The address bar marks the archive with an icon; the status bar shows "Archive · read-only".
- Inside an archive you can search, copy, drag files out, and open files (they are extracted to a temporary
  folder).
- Regular search from any folder also looks inside archives. You can turn this off in the search "⋯" menu.
- Password-protected archives prompt for the password.

## Name conflicts

When copying, moving, pasting, dragging or uploading to a server, the "Replace or skip files" dialog offers:

- **Replace**;
- **Skip**;
- **Keep both** (the new name becomes "file (2).txt").

A checkbox applies the choice to all conflicts. Copying into the same folder creates "file - copy.txt"
without asking.

## Connections

Click **Connections → Add connection…** on the left, or the **Connection** button:

| Type | What you need |
|---|---|
| SFTP / SSH | host, port, user, password or key (OpenSSH, or .ppk via PuTTY). The server key is confirmed on first login |
| FTP, FTPS | host, user, password (empty means anonymous). FTPS uses explicit TLS |
| S3 | endpoint (empty means AWS), region, access/secret key, bucket (empty lists all buckets). Works with AWS, MinIO, R2, Wasabi… |
| Dropbox, Google Drive, OneDrive, Box | your app's client ID (plus secret for Google/Box). Sign-in goes through the browser. Redirect URI is `http://127.0.0.1:53682/`, or `http://localhost:53682/` for OneDrive |
| GitHub, GitLab, Bitbucket | a token (optional) or a user name. Browse repositories → branches → files, read-only |

A connection opens in a tab like a folder. You can:

- search;
- copy and drag files in both directions;
- create folders, rename and delete (not on git hosts or in archives).

For SFTP there is an **SSH terminal**: use Terminal ▾ or right-click the connection. It runs Windows' ssh.exe
in the current server folder.

Passwords and tokens are stored encrypted with DPAPI.

## Terminal

Press Ctrl+` or click **Terminal** to open a panel below the file list, in the current folder.

- The ▾ arrow picks the shell: CMD, PowerShell (PowerShell 7 if installed), or CMD/PowerShell **as
  administrator** (through a UAC prompt).
- "Go to open folder" runs `cd` to the tab's folder.
- Colors and full-screen programs work.
- Select text with the mouse; right-click copies or pastes, as in the Windows console.
- Ctrl+C copies when there is a selection and interrupts the command otherwise.

## Settings

**Settings** (Ctrl+,) opens a settings tab:

- **Language:** Russian or English (takes effect after a restart).
- **Theme:** follow Windows, light, or dark (applies immediately).
- **Browser:** home page, search engine, download folder, extensions and web apps.

Hidden and system files are always visible.

## Embedded browser (WebView2)

Open a browser tab with **Browser** (Ctrl+Shift+B) or "New browser tab" in the tab menu. It runs Microsoft
Edge WebView2 (Chromium) right inside a pane, next to your folders.

**Media and codecs**

- H.264/AAC video, PDF, WebAssembly and DevTools (F12) all work.
- There are no licensing fees: the codecs come with the WebView2 Runtime installed in Windows.
- To pin a fixed runtime version, put it in a `webview2-runtime` folder next to the exe.

**Profile.** The browser keeps its own profile (cookies, site sign-ins) in
`%LOCALAPPDATA%\Explorer2\Explorer2\WebView2`.

**Address bar and keys**

- The address bar accepts URLs, `C:\...` paths and search queries.
- Ctrl+L, Alt+D or F6 focuses the address bar.
- Ctrl+T, Ctrl+W and Ctrl+Tab work even when the page has focus.
- `window.open` and "open in new tab" create tabs in the same pane. OAuth sign-in pop-ups work.
- Full-screen video moves to its own full-screen window.

**Files and pages**

- **Drag files from the list into a page** (CRM, cloud storage, mail), just as from Windows Explorer.
- **Downloads** go to the folder open in the active pane. In Settings you can switch to the Downloads folder
  or to asking every time.
- **View in a tab** (file menu) shows PDF, video, audio, images, SVG, HTML and text.

**Extensions** (Settings → Browser)

- Add unpacked folders with a `manifest.json` (Manifest V3 or V2).
- Enable or disable each one, and click "Reload" after editing an extension's code.
- Their pop-ups and options pages are under the puzzle button on the browser bar.

**Web apps** (Settings → Browser)

- A folder with your own HTML/JS/WASM app (3D viewer, document editor, translator, OCR) is served at
  `https://<id>.apps.explorer.example/`.
- List the file types it handles, and the file menu gets "Open in …".
- With "Open these files on double-click" checked, those files open in the app directly.
- The app receives `?file=<url>&name=<name>` and reads the file with `fetch(url)`.

On these hosts a bridge object is available:

```js
const f = await explorer.getFile();                 // {name, url, path, size, type} | null
const buf = await (await fetch(f.url)).arrayBuffer();
await explorer.saveFile(blobOrArrayBufferOrText);   // overwrite the opened file
await explorer.saveFile(data, {name: 'out.png'});   // save next to it, never overwriting (out (2).png)
await explorer.saveAs(data, {name: 'doc.docx'});    // "Save as" dialog
await explorer.openFile({types: 'glb,stl'});        // file picker
explorer.notify('Done');                            // status bar message
window.addEventListener('explorerready', () => {}); // fired once the bridge is ready
```

Only files the user opened are served, each behind a random token. Third-party sites do not get the bridge.

**Not yet supported**

- Browser tabs are not restored after a restart.
- Files inside archives or on servers cannot be shown in a browser tab.
- Extensions install only while a browser tab is open; otherwise they install the next time a browser tab opens.

On Linux the browser tab is a placeholder with an "Open in system browser" button.

## Everything else works like Explorer

- **Breadcrumb address bar.**
  - Click a segment to go there; `›` lists its subfolders.
  - Click empty space to type a path. Understands `%USERPROFILE%`, `~` and UNC.
  - Ctrl+L, Alt+D or F4 focuses it.
- **Sidebar:** Quick access, drives and the folder tree on the left.
- **Views:** details, list, and normal, large or huge icons with image thumbnails. Switch with Ctrl+mouse wheel
  or Ctrl+Shift+2…6.
- **File operations.**
  - New folder (Ctrl+Shift+N).
  - Cut, copy and paste share the clipboard with Windows Explorer.
  - F2 renames, Del sends to the Recycle Bin, Shift+Del deletes permanently, Alt+Enter opens Windows
    Properties.
  - Copy, move and delete go through the Windows shell, so you get the native progress window, the Recycle Bin
    and the name-conflict prompt.
- **Drag and drop:** moves by default, copies with Ctrl. This also works to and from servers.
- **Navigation:** Alt+←/→; Backspace or Alt+↑ goes up; mouse side buttons; F5 refreshes.
- **Search results:** "Open file location" and sorting by any column with natural order (file2 < file10).
- **Remembered between sessions:** window size, columns, view, last folder and search options.

## Source files

| Path | Contents |
|---|---|
| `src/searchengine.*` | multithreaded disk traversal |
| `src/searchquery.*` | query parsing and name matching |
| `src/searchmodel.*` | results model |
| `src/mainwindow.*` | main window, commands, pane layout, session saving |
| `src/pane.*` | a pane with tabs (folders, browser, settings) |
| `src/folderview.*` | a folder tab: address, search, views, file operations |
| `src/browserview.*` | browser tab, WebView2 environment, bridge, extensions |
| `src/browsersettings.*`, `src/webapps.*` | browser settings, web apps, extensions |
| `src/vfs*`, `src/virtualmodel.*`, `src/transfers.*` | virtual folders (archives, servers) and transfers between them |
| `src/archive.*` | archives through 7-Zip / tar |
| `src/prov_*.cpp` | FTP, SFTP, S3, cloud storage, git hosts |
| `src/oauth.*`, `src/http.*`, `src/connections.*` | OAuth sign-in, HTTP helper, connection profiles |
| `src/shellmenu.*` | Windows shell context menu |
| `src/pty.*`, `src/terminalwidget.*` | terminal (ConPTY, elevated helper, VT emulator) |
| `src/settingspage.*` | settings tab |
| `src/addressbar.*` | address bar |
| `src/thumbnails.*` | thumbnails and the file-system model |
| `src/fileops.*` | file operations through the Windows shell |
| `src/uiutil.*` | icons and themes |
| `src/i18n*` | Russian/English strings |
| `third_party/webview2/` | `webview2_min.h` (WebView2 SDK interfaces) and Microsoft-signed `WebView2Loader.dll` for x64/x86/arm64 |
| `tools/gen_webview2.py` | generator for `webview2_min.h` |

`webview2_min.h` is generated by `tools/gen_webview2.py` from the `webview2-com-sys` crate (MIT), whose bindings
are built from Microsoft's official winmd.
