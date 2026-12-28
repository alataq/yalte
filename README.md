# YALTE

**YALTE** is a lightweight terminal IDE written in C23. The TUI has no external dependencies; the GUI is a GTK 3 window using Cairo that hosts the exact same TUI engine.

Current version: **1.0** — licensed under the **Apache License, Version 2.0**.

## Features

### Frontends

- `yalte-tui` — full terminal IDE (Vim-inspired modes, menus, mouse support, truecolor).
- `yalte-gui` — GTK 3 window with Cairo cell rendering, running the same `yalte-tui` engine via a PTY for 1:1 feature parity. Supports native window controls, fullscreen/maximize/minimize shortcuts, cursor themes, and font-size hot reload.
- `yalte` — launcher: terminal/TTY sessions and CLI flags use `yalte-tui`; graphical non-TTY sessions use `yalte-gui` when available; missing display/GUI forces TUI.
- Folder integration: pass a directory (`yalte .`, `yalte /path/to/project`, or `yalte-tui <dir>`) to open it in the project explorer; `make install` registers `inode/directory` so file managers (Nautilus, Dolphin, Thunar, Caja, Nemo, PCManFM, etc.) can open folders directly with YALTE via "Open With".
- Window shortcuts: `Alt+F11` fullscreen, `Alt+F10` maximize/restore, `Alt+F9` minimize.

### Editing

- INSERT and NORMAL modes; Vim-style navigation (`h/j/k/l`, `gg/G`, `w/b`, `%`, `:<line>`).
- Selection with keyboard/mouse drag; auto-scroll while drag-selecting at edges.
- Undo/redo with bounded history (`undo_limit`), multi-cursor editing, duplicate/delete/move/indent lines.
- Auto-indent and auto-pairs, comment toggle (`gc`), surround (`S`), word completion (`F9`).
- Snippets: system `snippets/` folder and `.yalte/snippets/` overrides, `$0`/`$1`/`${1:default}` placeholders, `.snippet` highlighting, `:snippet`, `gs`, Tab stops.
- Search and replace: `/`, `:s/old/new/g`, `:%s/old/new/g`, regex `:rs/pat/repl/g` / `:%rs/...`.
- Wildcard/word wrap (`Alt+Z` or `Ctrl+Shift+Z`, `:wrap [on|off]`, View → Toggle Word Wrap).
- Code folding (`za`, `:fold`, View → Toggle Fold).
- Large-file fast/read-only modes and lazy viewport syntax highlighting.

### Project and workspace

- File explorer with Files / Git / Outline views, left/right placement, resizable panes, Nerd Font icons (`nerd_font = on`).
- Welcome screen on startup when no files are open, with quick-start instructions and recent files; stays until a file is opened. Open a folder from it with `Ctrl+Shift+O` / `Alt+O`, `:cd <dir>`, or File → Open Folder.
- Quick Open (`Ctrl+P`) fuzzy picker with preview; recent files; project-wide find/replace.
- Per-project sessions (tabs, cursors, split panes, pane layout) saved under `~/.yalte/sessions/`; explicit file opens do not restore stale session layout.
- Bookmarks (`Alt+B`, `Alt+K`/`:bookmarks`) and jump list (`Alt+J`/`:jumps`).
- Split panes (`:vsplit`, `:only`, `:focus-other`, draggable divider, persisted ratio).
- Tab behavior: tab bar toggle, tab width, tab wrap, close/move actions, middle-click close.

### LSP client

- Nonblocking JSON-RPC client built in; disabled by default (`lsp = off`), toggle with `:lsp`, `Alt+L`, LSP menu, or `:set lsp=on`.
- Diagnostics in Problems panel and gutter; live completion popup; hover; signature help; definition/declaration/type/implementation/references; rename; code actions; formatting; document/workspace symbols; semantic tokens; incoming/outgoing call hierarchy.
- Per-language server overrides: `lsp.python = pyright-langserver --stdio`, `lsp.c = clangd`, etc. Common servers auto-detected when installed.

### Git integration

- Status bar branch indicator; Files view status markers; Git view listing changed files/status codes.
- Stage/unstage individual/all; commit prompt; branch picker; `:git diff` into Output; conflict resolver (`:conflicts`, ours/theirs/both/delete, prev/next, undoable).
- Commands: `:git status|refresh|stage [path]|unstage [path]|stage-all|unstage-all|commit <msg>|branches|checkout <branch>|diff`.

### Embedded terminal

- Real PTY shell in the bottom panel’s Terminal tab; up to 8 sessions.
- VT-style screen emulator with UTF-8/wide characters, terminal query responses (fish/prompts), SGR 16/256/24-bit colors and text attributes, cursor movement/erase, alternate screen, scrollback, bracketed paste, and resize.
- `:terminal [new|next|prev|close|run [cmd]]`; Run Selection action; `Esc` leaves terminal focus.

### Build, lint and debug

- Tasks: `:build`, `:run`, `:test`, `:task <name>`, `:stop`, `:output`, `:errors`; configurable `task.<name> = command`.
- Compiler error parsing into the Errors picker, jumps to file/line/column.
- External formatter/linter per language:
  ```ini
  formatter.python = black --quiet
  linter.python = ruff check
  ```
  `:format`, `:lint` (falls back to LSP formatting where enabled).
- DAP debugger client:
  ```ini
  dap.python = python3 -m debugpy.adapter
  ```
  `:debug [start|stop|continue|next|stepin|stepout|stack|vars]`, `:break`, `:breaks`; breakpoints synced; call stack and variables shown in Output.

### UX, configuration and extensibility

- Command Palette (`F11` / `:palette`) listing all actions with filtering; command bar (`Ctrl+Shift+P`) accepts full `:` commands.
- Visual UI Config Editor (`Alt+C` / `:config ui`), saves user or project config; `t` switch target, `s` save, `c`/`p` copy/save to project.
- Themes: default, midnight, forest, amber, ocean, sunset, mono; `colors = auto|truecolor|256|16|off`.
- Locales: project/user `.yalte/locales/<lang>.locale`, sample `.yalte/locales/fr.locale`; `:set locale=fr` (or `locale = fr`).
- True color terminal, OSC52 copy (`osc52 = on`), accessibility (`high_contrast`, `reduced_motion`), GUI font size (`gui_font_size`, hot-reloaded in GUI, also in Config Editor).
- Auto-save modes: `off`, `on_switch`, `after_delay`, `before_build`.
- Config auto-reload watcher for project/user config changes.
- Plugins: shared-library C API in `src/plugin.h`; load from `.yalte/extensions/*.so` and `~/.yalte/extensions/*.so`; `:plugins`.

## Build

Requirements:

- C compiler and `make`.
- TUI only: libc/POSIX; no external libraries.
- GUI: `pkg-config` plus the GTK 3 development package (`gtk+-3.0`): e.g. `libgtk-3-dev` on Debian/Ubuntu, `gtk3-devel` on Fedora/RHEL/openSUSE, `gtk3` on Arch, `gtk+3.0-dev` on Alpine. `make install` refuses to run if it is missing.

```sh
make            # builds yalte, yalte-tui, yalte-gui (GUI if GUI deps available)
make test       # unit + PTY integration tests
make native     # clean rebuild with -march=native -flto
make lto        # clean rebuild with -flto
make install    # PREFIX=/usr/local by default; supports DESTDIR and refreshes menus/icons for GNOME, KDE, XFCE, MATE, Cinnamon, LXDE, LXQt, etc.
make uninstall
```

Run:

```sh
./yalte [file|dir ...]       # launcher: GUI for graphical non-TTY, TUI in terminal
./yalte-tui [file|dir ...]   # force terminal frontend
./yalte-gui [file|dir ...]   # force GTK 3 GUI window
```

Environment: `YALTE_FORCE_TUI=1`, `YALTE_FORCE_GUI=1`, `YALTE_HOME`, `YALTE_CONFIG`, `YALTE_LSP=on|off`, `SHELL`.

## Default shortcuts (selected)

| Shortcut | Action |
| --- | --- |
| `Ctrl+S` / `Ctrl+W` | Save |
| `Ctrl+Q` | Quit (in GUI closes the window) |
| `Ctrl+Z` / `Ctrl+Y` / `Ctrl+R` | Undo / Redo |
| `Ctrl+O` | Open file |
| `Ctrl+Shift+O` / `Alt+O` | Open folder |
| `Ctrl+P` | Quick Open |
| `F11` / `:palette` | Command Palette |
| `Ctrl+Shift+P` | Command bar |
| `Ctrl+B` / `Ctrl+J` | Toggle explorer / bottom panel |
| `Ctrl+N` / `Ctrl+T` | New tab |
| `Ctrl+Shift+Z` / `Alt+Z` | Toggle word wrap |
| `Alt+C` | Config Editor |
| `Alt+L` | LSP menu |
| `F1` | Help |
| `Alt+F11` / `Alt+F10` / `Alt+F9` | GUI fullscreen / maximize / minimize |

## Configuration

Layered (highest priority last): legacy user config < `~/.yalte/config.ini` < `$YALTE_HOME/config.ini` < project `.yalte/config.ini`; `YALTE_CONFIG` overrides paths.

Example:

```ini
line_numbers = absolute
tab_width = 8
colors = auto
start_mode = insert
theme = ocean
tab_bar = on
mouse = on
auto_indent = on
ignorecase = off
hlsearch = on
wrapscan = on
explorer = off
explorer_position = left
explorer_view = files
explorer_width = 24
bottom_panel = off
bottom_height = 8
lsp = off
lsp_autostart = on
lsp_autocomplete = on
restore_session = on
auto_pairs = off
scrolloff = 1
nerd_font = off
osc52 = off
high_contrast = off
reduced_motion = off
tab_wrap = on
wrap = off
gui_font_size = 11
auto_save = off
auto_save_delay = 2
locale = auto
undo_limit = 500
memory_limit_mb = 0
syntax_lazy_lines = 5000
large_file_mode = fast
large_file_lines = 100000
large_file_mb = 8
key.git_diff = alt+g
```

Storage: project `.yalte/` (config, locales, snippets, extensions, active project sessions), user `~/.yalte/` (config, locales, snippets, extensions, sessions, history, recent.ini, bookmarks.ini).

## Commands

`:help`, `:e <path>`, `:e!`, `:w [path]`, `:w!`, `:wq`, `:wqa`, `:q`, `:q!`, `:qa!`, `:bn`/`:bp`, `:close`, `:vsplit`, `:only`, `:focus-other`, `:fold`, `:comment`, `:surround <char>`, `:complete-word`, `:snippet [name]`, `:s/old/new/g`, `:%s/old/new/g`, `:rs/pat/repl/g`, `:set option=value`, `:config paths|reload|ui|open|edit`, `:cd [dir]`, `:wrap [on|off]`, `:key` bindings via `:set key.<action>=<key>`, `:bind <action> <key>`, `:keys`, `:bookmark(s)`, `:jumps`, `:recent`, `:build`, `:run`, `:test`, `:task <name>`, `:stop`, `:output`, `:errors`, `:format`, `:lint`, `:debug ...`, `:break(s)`, `:git ...`, `:conflicts`, `:terminal ...`, `:lsp ...`, `:index [rebuild]`, `:plugins`, `:palette`, `:locale [lang]`.

## Plugins

```c
#include "plugin.h"
static const yalte_plugin_api_t *api_ref;
static void hello(void *user, const char *arg) {
    (void)user; (void)arg;
    api_ref->insert_text(api_ref->host, "hello from plugin\n");
}
bool yalte_plugin_init(const yalte_plugin_api_t *api) {
    api_ref = api;
    return api->register_command(api->host, "hello", hello, NULL);
}
```

Build with `cc -shared -fPIC -Isrc plugin.c -o hello.so` and place in `.yalte/extensions/` or `~/.yalte/extensions/`.

## License

Copyright 2026 YALTE contributors.

Licensed under the **Apache License, Version 2.0**. See [LICENSE](LICENSE) for the full text.
