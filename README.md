# Explorer 2.0 (C++ / Qt 6)

A Windows Explorer–style file manager built around fast search in the open folder. It adds split panes,
archives, remote storage, a terminal and an embedded browser, and otherwise looks and behaves like the
regular Explorer.

**Features at a glance**

- Instant search by name, mask, regex, type, size and date, including inside archives.
- Workspaces, each with up to 4 panes and their own tabs, switched from a taskbar-like dock.
- Tabs, panes and whole workspaces can be dragged into another pane, another window or a new window.
- Drag between panes to move files; hold Ctrl to copy.
- The full Windows context menu, including third-party items such as 7-Zip.
- Archives open like ordinary folders.
- Connections to SFTP/SSH, FTP/FTPS, S3, Dropbox, Google Drive, OneDrive, Box, GitHub, GitLab and Bitbucket.
- Built-in CMD/PowerShell terminal, with or without administrator rights.
- Programs page: everything installed, grouped by meaning (games, browsers, 3D, databases…), launched in one click.
- Games page: Steam, GOG, Epic Games, Ubisoft Connect and EA app games in one place.
- One-click local web server for any folder, opened in the browser with live reload.
- "Who is using this file?": processes holding a file or folder open, with end process / close handle.
- Embedded Chromium browser (WebView2) with extensions and your own web apps.
- AI chat that sees the open folder and works with files (Claude, OpenAI, Ollama, LM Studio…).
- MCP server: Claude Desktop, Claude Code, Cursor and other AI clients get the same file tools.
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
| ![Dark theme](_example/09-dark-theme.png) | ![Dragging a tab](_example/10-tab-drag.png) |
| Dark theme with desktop icons (Breeze Dark) and the folder menu | Dragging a tab to a pane edge creates a new pane |
| ![Workspaces](_example/11-workspaces.png) | ![Programs and games](_example/12-programs-games.png) |
| Workspaces: square tiles bottom left, bottom right, right top and right bottom | Programs by group and games from launchers |
| ![Who is using a file](_example/13-who-uses.png) | ![AI chat](_example/14-ai-chat.png) |
| "Who is using this file?" with the watch log | AI chat next to the folder: it lists the folder with a tool |
| ![AI and MCP settings](_example/15-ai-mcp-settings.png) | ![Accessibility](_example/16-accessibility.png) |
| Settings: model, permissions, MCP server and ready-made client configs | The "Extra large" accessibility preset |

## Building

**Script:** run `build.bat`.

- It expects Qt in `C:\Qt\6.11.1\mingw_64` and MinGW 13.1 in `C:\Qt\Tools`.
- For another Qt version, run `set QTDIR=C:\Qt\<version>\mingw_64` first.
- The ready-to-run program with all DLLs ends up in `dist\explorer2.exe`.

**Microsoft Store (MSIX):** run `build-store.ps1` (or `build-store.bat`).

- It builds a Release version and collects the package with all DLLs and tile icons.
- It produces `dist-store\Explorer2_<version>_x64.msixupload` for Partner Center.
- `-Sign -Install` installs the package on this PC for testing; `-Wack` runs the certification kit.
- Identity, publisher and version are set in `packaging/msix/store.config.json`.
- Details are in [packaging/msix/README.md](packaging/msix/README.md).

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

## Programs

**Programs** (Ctrl+Shift+P) opens a tab with everything installed on the computer, sorted into groups:

- games;
- browsers;
- 3D & CAD;
- databases;
- development;
- graphics & photo;
- video & music;
- documents;
- communication;
- system & utilities;
- other.

**Where the list comes from:**

- **Windows** — the Start menu's "All apps" list (`shell:AppsFolder`): ordinary programs and Microsoft Store apps,
  with their own icons. Uninstallers, readme files and web links are left out.
- **Linux** — `.desktop` launchers: system, user, Flatpak and Snap.
- **macOS** — `/Applications`.

**How groups are chosen:** a program is placed by its name, then its path and, on Linux, the categories from its
`.desktop` file.

**Using it:**

- Click a tile to start the program; search by name at the top.
- **Drag a tile to another group** to re-sort it your way. Right-click for "Run as administrator" (Windows),
  "Open file location", "Group ▸" and "Hide". Your groups and hidden programs are kept in `settings.ini`
  (`[appCategories]`, `apps/hidden`).

## Games

**Games** (Ctrl+Shift+G) collects installed games from the launchers into one tab, with a filter by launcher:

| Launcher | Where the program looks | How it starts a game |
|---|---|---|
| Steam | `libraryfolders.vdf` and `appmanifest_*.acf` in every library; covers from Steam's cache | `steam://rungameid/<id>` |
| GOG | registry `GOG.com\Games` | the game's exe |
| Epic Games | `ProgramData\Epic\EpicGamesLauncher\Data\Manifests\*.item` | `com.epicgames.launcher://apps/…?action=launch` |
| Ubisoft Connect | registry `Ubisoft\Launcher\Installs` | `uplay://launch/<id>/0` |
| EA app | installed-programs entries published by Electronic Arts | the game's exe; the EA app picks it up |

- Steam games show their library cover; the others show the game's icon.
- Redistributables, Proton, runtimes, DLC and engines are left out.
- Click to play. Right-click for "Open game folder" (opens in a tab), "Open in <launcher>" and "Hide".
- On Linux only Steam is scanned, including the Flatpak version.

## Who is using a file

Right-click a file or folder (or empty space in a folder) and choose **Who is using this file? / folder?** to see
which processes hold it right now. This is the "what is open" part of C:\fileDetector, rewritten natively: no
Python, no ETW, no driver.

**Where the answer comes from (Windows):**

- **Restart Manager** — what Windows itself uses for "The file is open in …", with friendly names and services.
- **Handles of all processes** — open files and folders, including a process whose working folder is inside
  the folder. Named-pipe handles are skipped, so the scan does not hang.
- **Loaded modules** — for `.dll` / `.exe` files, and for programs running from the folder.

On Linux the same comes from `/proc/<pid>/fd`, `maps` and `cwd`.

For a folder, files inside it count too, so you can see what keeps it from being deleted.

**In the window:**

- **Refresh.**
- **Watch** — checks every 2 seconds and logs who opened and closed the file.
- **End process** — asks first. If that needs rights you lack, it runs `taskkill` through a UAC prompt.
- **Close handle** (Windows) — releases the file without ending the program, after a warning that the program may
  misbehave.
- **Program folder** — opens the program's folder in a tab.
- **As administrator** — repeats the check elevated (`explorer2 --who-uses`), so processes of other users and
  services become visible.

**Limits:** files opened and closed between checks are not seen, and nothing records who used a file in the past.
fileDetector's live READ/WRITE tracing through ETW is not included.

## AI chat

Open it with **AI** on the toolbar (Ctrl+Shift+A), or right-click files or a folder and choose **Ask AI about this**.
The chat opens in a second pane if there is one, so the folder stays in view.

**What the AI can do**

- It sees the folder open in the active pane and the selected files.
- It uses tools to work with the real file system: list folders, read text files, search by name or text inside
  files, file details, who is using a file, list installed programs, open a folder or file in Explorer 2.
- It can make changes: write a text file, create a folder, copy, move, rename, delete (to the recycle bin by
  default), open with the system app, start a program, start a local web server.

**Changes need your permission**

Each change shows a bar in the chat with **Allow**, **Allow everything in this chat** and **Decline**. In
Settings → AI you can choose instead:

- read-only (change tools are not offered to the model at all);
- ask before every change (default);
- allow everything without asking.

**Attaching files**

Drag files onto the chat, or use **Ask AI about this**:

- Images (PNG, JPEG, GIF, WebP; BMP/TIFF are converted, large ones are scaled down) are sent to the model as
  pictures.
- Text files up to 200 KB are sent as text.
- Anything else is sent as a path, and the model reads it with its tools.

Chats are saved in `chats/` next to `settings.ini`; the history button reopens them, and a chat tab comes back
after a restart.

**Models**

| Service | Address | Key |
|---|---|---|
| Claude (Anthropic Messages API) | `https://api.anthropic.com` | required |
| OpenAI | `https://api.openai.com/v1` | required |
| OpenRouter | `https://openrouter.ai/api/v1` | required |
| Ollama | `http://localhost:11434/v1` | not needed |
| LM Studio | `http://localhost:1234/v1` | not needed |

- **Load list** asks the service for its models.
- The default Claude model is `claude-sonnet-5-5`.
- Local models must support tool calling.
- On Windows the key is stored encrypted with DPAPI.

## MCP server

Explorer 2 runs a Model Context Protocol server, so external AI clients get the same tools as the chat. With
**Allow** in Explorer 2, a client can do the same changes the chat can.

- **Address:** `http://127.0.0.1:39217/mcp` (or the next free port). It listens only on this computer.
- **Access key:** required as `Authorization: Bearer <key>`. `Origin` and `Host` are checked against DNS
  rebinding.
- **Protocol versions:** the current stateless revision `2026-07-28` (with `server/discover`) and the earlier
  `initialize`-based revisions `2025-11-25` … `2024-11-05`.
- **Permissions:** set separately from the chat. Confirmations appear as a window in Explorer 2.

Settings → AI has buttons that copy ready-made configuration:

- **For Claude Desktop:** a `claude_desktop_config.json` snippet. Claude Desktop starts `explorer2.exe --mcp`
  itself. That stdio bridge forwards to the running Explorer 2, and starts it minimized if it is closed.

  ```json
  { "mcpServers": { "explorer2": { "command": "C:\\…\\explorer2.exe", "args": ["--mcp"] } } }
  ```

- **For Claude Code:**

  ```
  claude mcp add --transport http explorer2 http://127.0.0.1:39217/mcp --header "Authorization: Bearer <key>"
  ```

- **JSON (HTTP):** an `mcpServers` entry with `type: http`, the URL and the header, for Cursor, `.mcp.json` and
  similar clients.

**New key** invalidates the old one, so update your clients afterwards.

## Local web server

To start a web server for a folder, right-click the folder (or empty space inside it) and choose **Web server ▸**:

- start and open in the built-in browser, or in the system browser;
- copy the address;
- stop.

For an `.html` file there is the same submenu, which opens that file through the server.

**What the server does:**

- Serves on `http://127.0.0.1:8080/`, or the next free port. It listens only on this computer.
- Serves `index.html` for a folder, or a file list if there is none.
- Sends correct MIME types (`.js`, `.mjs`, `.wasm`, `.json`, `.svg`, `.glb`…).
- Supports Range requests, so video seeking works.
- Does not let requests reach outside the folder.
- **Live reload:** pages reload by themselves when files in the folder change (`node_modules` and `.git` are
  ignored).

Running servers appear in the status bar; from there you can open, copy the address, open the folder or stop.

## Version history of a file

Right-click a file and choose **Keep change history…** to give that file its own version history.

**What happens when you turn it on**

- A copy of the file goes into the history first, as version 1 ("Original").
- After that, each version stores only the parts that changed. The file is split into chunks by content
  (FastCDC), each chunk is identified by its BLAKE2b-256 hash, and new chunks are compressed with zlib.
  For example, changing 100 bytes in a 5 MB file stores one 16 KB chunk.
- A version is not created when the content is the same as the previous one.

**Budget**

You choose how often to save a version: after every change (at most every 10 s), or at most once a minute,
5 minutes, 15 minutes, an hour, 6 hours or a day. Changes in between are merged into one version. A file that
is still being written is retried a few seconds later, so a version never mixes two states.

**History window** (right-click → **Version history…**)

- **Restore:** writes a version back into the file. The current state is saved as a version first, so you can
  go backward and forward.
- **Save a copy next to it:** writes the version as "name (version N).ext".
- **Compare:** one selected version against the current file, or two versions against each other. Text files
  get a line-by-line diff; for other files you can open both versions.
- You can also save a version now, change the budget, or stop keeping history (keeping or deleting it).

**Where the history goes**

- There is always the Explorer storage on this computer. Its folder can be changed in **Settings → Version
  history**, and the existing history moves with it.
- You can add more places:
  - any folder, for example a Google Drive, OneDrive or Dropbox folder on this computer, or a network folder;
  - any Explorer connection (SFTP, FTP, S3, Google Drive, Dropbox…) with a folder on it.
- After each version, the new pack and `manifest.json` are copied there. If a copy fails, it is retried with
  the next version.

**Storage format**

- One file per version, so the history syncs well to clouds:
  - `files/<id>/manifest.json`: the version list (time, size, hash, note, chunker parameters);
  - `files/<id>/packs/<n>.pack`: the new chunks of version n, plus the full list of chunks of that version;
  - `tracked.json`: tracked files and their budgets.
- Chunk size is chosen once per file from its size (average 16 KB for files up to 64 MB, larger for bigger
  files).
- The history is recorded while Explorer 2 is running. Changes made while it is closed become one version at
  the next start.

## Git repositories

A folder that contains `.git` (a regular repository, a worktree or a submodule) is recognised without opening it. Its folder icon, in the file list and in the navigation tree, is tinted by the state of the repository:

| Colour | Meaning |
|---|---|
| green | everything is committed |
| orange | there are uncommitted changes (modified, staged or new files) |
| red | merge conflicts |
| blue | committed, but there are commits not pushed to the upstream branch |
| grey dot | the state is still being checked |

The tooltip shows the branch and the counts (`git: main · changes: 3 · ↑2`). The state is read in the background with `git status --porcelain=v2` (at most three git processes at a time, with no console windows and no optional locks, so it doesn't get in the way of an IDE), is cached, and is refreshed about every 20 seconds while the folder is on screen.

Right-click such a folder (or a file or the empty area inside a repository) → **Git**:

- **View git (changes)** — what is not committed: conflicts, staged, modified and new files, each with its colour diff. Double-click opens the file.
- **Commit history** — the log, 200 commits at a time (more loads when you scroll to the end), filtered by branch (current, all, or any local/remote branch) and by text in the commit messages. Selecting a commit shows its message, author, date, parents and changed files; selecting a file shows what changed in it. A file at that commit can be opened or saved next to the original as `name (abcd1234).ext`.
- **Git history of this file/folder** — the same log limited to that path (`--follow`, so renames are tracked).

Needs `git` on PATH or Git for Windows in its usual place (`Program Files\Git`, `%LOCALAPPDATA%\Programs\Git`, scoop). Without git the folders look normal and the menu says that git is missing.

## Large folders

The file list uses its own folder model instead of `QFileSystemModel`.

**Reading and paging**

- The folder is read in the background in one pass (names, sizes, dates) and sorted there.
- The view receives rows in pages of 400, and scrolling down loads the next page.
- Icons, file types and thumbnails are computed only for the rows on screen. Icons and types are cached per
  extension; programs, shortcuts and icon files get their own.
- **Select all** (Ctrl+A) still selects every item in the folder, and the status bar shows the full count.

**Cache**

- A folder you opened before is shown instantly from the cache, in memory or `filelists.bin` in the cache
  folder (the last 64 folders with up to 30 000 items each).
- A fresh listing is then read in the background and applied as a diff: new items appear in place, deleted
  ones disappear, changed sizes and dates update. Scrolling, selection and an open rename stay as they are.

**Startup and changes on disk**

- Tabs in the background do not read their folders until you open them, so restoring many tabs at startup
  does not load the disk.
- The open folder is watched. Copying thousands of files causes one re-read (after a short pause), not
  thousands.
- Names sort naturally (`file2` before `file10`), folders first, the same way on every system.

## Navigation panel

- **Collapse to icons:** the arrow at the top collapses the panel to a narrow strip of icons (the same places
  as in Quick access, at workspace-tile size). The icons stay clickable. Dragging the panel almost to zero width
  also collapses it, so it never disappears completely. The arrow on the strip expands it again.
- **Heights:** the handle between Quick access and the folder tree sets how much height each one gets.
  Heights, the collapsed state and the width are saved in `settings.ini`.
- **Folder tree without horizontal scrolling:**
  - each level is indented half as much as usual;
  - the tree shifts left as you scroll, so the shallowest visible level always starts at the left edge;
    scrolling back up restores the indent;
  - when there are more levels than fit in the width, the indent stops growing, and the extra depth is shown
    by a tinted row background and small bars on the left;
  - the arrow next to a folder expands or collapses it without opening the folder.
- **Lazy loading with a cache:**
  - a branch is read from disk only when you expand it (or open a folder inside it);
  - lists of subfolders are cached with the folder's modification date, so a folder you expanded before and
    that has not changed opens instantly, even after a restart; the date is checked in the background;
  - expanded folders are watched, so a change on disk updates only that branch, and expanded branches stay
    expanded;
  - the arrow is shown only for folders that have subfolders (checked in the background, like Explorer);
  - the cache is `dircache.bin` in the program's cache folder (`%LOCALAPPDATA%\Explorer2\cache` on
    Windows) and keeps the 30 000 most recently used folders.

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

**Workspaces and the dock.** A workspace is a separate set of panes (up to 4) with their own tabs and sizes,
like a virtual desktop. The dock at the bottom switches between them:

- **Bottom left** is the main zone. "+" (Ctrl+Alt+N) creates a workspace there.
- **Bottom right**, **right top** and **right bottom** are yours to arrange: drag tiles there from the main zone
  and sort them by meaning. Empty zones take no space and appear as drop areas while a tile is being dragged.
- A tile is a small square in the workspace's color, like an app folder on a phone. Inside are up to four icons
  in a 2×2 grid:
  - with several panes — one cell per pane, laid out like the panes, showing the icon of its open tab;
  - with one pane — the icons of its tabs.
  A badge shows the total number of tabs when not all of them fit. The name and the list of tabs are in the
  tooltip.
- Click a tile to switch; Ctrl+Alt+PgUp/PgDn cycles through workspaces.
- Double-click renames. Right-click offers rename, color, tile position, "Open in new window" and close.
- Drag a tile to reorder it, to another zone or to the dock of another window. Drop it outside the program's
  windows and the workspace opens in a new window.
- Dragging files over a tile switches to that workspace after a moment, as on the Windows taskbar.

**Resizing panes.** Drag the handles between panes; they highlight under the mouse. Sizes are kept per workspace.

**Dragging tabs between panes and windows.** Drag a tab off the tab bar (up or down) and drop it:

- on the tab bar of any pane, in this or another window: the tab goes to that spot;
- in the middle of another pane: the tab goes to the end of its tabs;
- near an edge of a pane: a new pane opens on that side (while there are fewer than 4);
- on a workspace tile in the dock: the tab goes to that workspace (hold it over the tile and the workspace opens,
  so you can drop it into a specific pane);
- outside the program's windows: the tab opens in a new window.

**Dragging a whole pane.** Grab the empty space of a pane's tab row (right of the tabs) and drag. The pane with
all its tabs goes onto another pane, next to a pane edge, onto a workspace tile, or into a new window.

While dragging, the target is highlighted and a label under the cursor shows what will happen. Esc cancels.
This works for folder, browser and settings tabs. A pane that loses its last tab closes; a window that loses
its last tab closes too.

Workspaces, their panes, tabs (folders and browser pages), sizes, colors and tile positions are saved on exit
to `settings.ini`. With several windows open, the session of the window closed last is saved.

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

All settings and the session are stored in one `settings.ini`:

- next to `explorer2.exe` if a `settings.ini` already exists there (portable mode);
- otherwise in `%LOCALAPPDATA%\Explorer2\settings.ini` (Linux: `~/.config/Explorer2/settings.ini`).

On first start, settings from earlier versions (Windows registry) are copied there.

**Settings** (Ctrl+,) opens a settings tab:

- **Language:** Russian or English (takes effect after a restart).
- **Theme:** follow Windows, light, or dark (applies immediately).
- **Accessibility:** interface size, applied immediately (see below).
- **Browser:** home page, search engine, download folder, extensions and web apps.

Hidden and system files are always visible.

**Accessibility**

| Preset | Font | Command bar icons | Tabs | List rows |
|---|---|---|---|---|
| Compact | 100 % | 16 px | style default | 22 px |
| Like Windows Explorer (default) | 110 % | 20 px | 38 px | 30 px |
| Large | 125 % | 24 px | 44 px | 38 px |
| Extra large | 150 % | 32 px | 52 px | 46 px |

- Each preset also sets the icon size in lists and menus, the height of fields and buttons, and the workspace tile size.
- Changing any of these values switches to **Custom sizes**.
- Sizes are applied through a proxy over the system style, so controls keep their native look.

## Embedded browser (WebView2)

Open a browser tab with **Browser** (Ctrl+Shift+B) or "New browser tab" in the tab menu. It runs Microsoft
Edge WebView2 (Chromium) right inside a pane, next to your folders.

**Double-click opens files inside the program.** PDF, images, video, audio, HTML, SVG, text, JSON, CSV
and Markdown open in a tab of the program; everything else goes to the app assigned in Windows. Turn
this off, or list types that should always open in the system app (`mp4, mkv, docx`), in
Settings → Browser → Double-click.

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

## Native look

Icons and windows come from the operating system wherever possible:

- **File, folder and drive icons:**
  - Windows — from the shell, exactly as in Explorer;
  - Linux — from the desktop icon theme by file type.
- **Command icons:**
  - Windows 10/11 — Segoe Fluent Icons / Segoe MDL2 glyphs, the same as Explorer uses. They recolor with the
    light/dark theme.
  - Linux — the desktop icon theme. If the desktop sets none, the first installed of Breeze, Adwaita, Papirus,
    Yaru… is used, and its dark variant in the dark theme. SVG themes need the Qt SVG plugin
    (`qt6-svg-plugins`), which desktop distributions usually have.
  - macOS with Qt 6.7+ — SF Symbols.
  - Otherwise — the standard icons of the Qt style.
- **Network connections** use the Windows shell's network-drive icon.
- **Windows and controls:**
  - Windows 11 — the system style (`windows11`) with rounded menus; on Windows 10 — the system style, and Fusion
    only for the dark theme.
  - Linux — the desktop's Qt style (Breeze, etc.).
  - No style sheets override the system look: the active-pane frame, the pane resize handles and the workspace
    highlight are painted in the system accent color.
- **Title bar:** dark in the dark theme; Windows 11 22H2+ gets the Mica backdrop, like Explorer.
- **File dialogs:** native ones of the OS.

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
| `src/tabdrag.*` | dragging tabs and panes between panes, workspaces and windows |
| `src/workspace.*` | a workspace: panes, splitters, tile summary |
| `src/workspacedock.*` | the dock: workspace tiles and the three zones |
| `src/appsettings.*` | `settings.ini` location and migration |
| `src/appcatalog.*` | installed programs and launcher games: scanning, groups, launching |
| `src/launcherpage.*` | the Programs and Games tabs |
| `src/webserver.*` | the local web server with live reload |
| `src/fileusage.*`, `src/whousesdialog.*` | who is using a file: Restart Manager, handle and module scan; the dialog |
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
| `src/aitools.*` | file tools shared by the AI chat and the MCP server, permissions, confirmations |
| `src/aiclient.*` | streaming clients for the Anthropic Messages API and OpenAI-compatible APIs |
| `src/aichatpage.*` | the AI chat tab: conversation, tool loop, attachments, history |
| `src/aisettings.*` | Settings → AI: model, keys, permissions, MCP server |
| `src/mcpserver.*` | MCP server (Streamable HTTP) and the `--mcp` stdio bridge |
| `src/addressbar.*` | address bar |
| `src/thumbnails.*` | thumbnails and the file-system model |
| `src/fileops.*` | file operations through the Windows shell |
| `src/uiutil.*` | icons and themes |
| `src/navtree.*` | folder tree with shifting indent and depth tint |
| `build-store.ps1`, `packaging/msix/*` | Microsoft Store package: manifest template, store.config.json, tile assets |
| `src/fastcdc.h`, `src/history.*`, `src/historydialog.*` | file version history: FastCDC chunking, packs, budget, restore/compare, copies to other places |
| `src/git.*`, `src/gitdialog.*` | local git repositories: background status cache, tinted folder icons, changes and commit history viewer |
| `src/fsmodel.*`, `src/naturalsort.h` | folder model for the file list: background reading, paging, listing cache |
| `src/dirtreemodel.*`, `src/dircache.*` | lazy folder-tree model and the subfolder cache keyed by modification date |
| `src/uiscale.*`, `src/accessibilitysettings.*` | interface sizes (proxy style) and the Accessibility settings section |
| `src/i18n*` | Russian/English strings |
| `third_party/webview2/` | `webview2_min.h` (WebView2 SDK interfaces) and Microsoft-signed `WebView2Loader.dll` for x64/x86/arm64 |
| `tools/gen_webview2.py` | generator for `webview2_min.h` |

`webview2_min.h` is generated by `tools/gen_webview2.py` from the `webview2-com-sys` crate (MIT), whose bindings
are built from Microsoft's official winmd.
