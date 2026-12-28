# YALTE Feature Roadmap

## Completed engineering optimizations

- [x] Row-diff rendering with cached terminal rows
- [x] Style-run rendering with sweep line processing
- [x] Keyword hash tables instead of linear keyword scans
- [x] Incremental syntax suffix reuse
- [x] Syntax dirty-line hint to skip unchanged prefix hashing
- [x] Partial highlight-span sorting instead of full-layer re-sort
- [x] Cached bracket matching
- [x] Compact highlight spans and cached per-line span ranges
- [x] Streaming file loading
- [x] C compiler preprocessor angle-header highlighting fix
- [x] Shared config option parser used by yalte.ini and :set
- [x] Refactored pane controls and Vim-style explorer/bottom navigation
- [x] Upgraded defaults: F4 view cycle, F6 pane focus, F7/F8 pane resize, Ctrl+T new tab, Ctrl+R redo, Ctrl+PgUp/PgDn tab switching
- [x] Improved tab strip (shortcut indices, dirty state styling) and bordered dropdown menus
- [x] Mouse-drag and keyboard pane resizing
- [x] Dropdown menus overlay without hiding surrounding editor content
- [x] Memory usage reduction: packed inline line storage, tighter cache growth, render-cache trim on tab close
- [x] Layered `.yalte` config and state paths (project, $YALTE_HOME, ~/.yalte)
- [x] Persistent command/search history in user `.yalte/history/`
- [x] `:config paths` and `:config reload` commands

## Current memory budget

- Empty file with one tab: **3.5 MB**.

## Full IDE features

### LSP client

- [x] Async nonblocking LSP requests and notifications (poll-based)
- [x] Edit debouncing for document sync
- [x] Request cancellation for superseded interactive requests
- [x] Diagnostics in Problems panel, gutter severity markers, and status
- [x] Completion popup
- [x] Live autocomplete while typing (configurable in `config.ini` / UI Config Editor)
- [x] Hover information
- [x] Signature help
- [x] Go to definition
- [x] Go to declaration
- [x] Go to type definition
- [x] Go to implementation
- [x] Find references
- [x] Rename symbol
- [x] Code actions / quick fixes
- [x] Document formatting
- [x] Document symbols
- [x] Workspace symbols
- [x] Semantic tokens
- [x] Outline sidebar view with LSP document symbols, nested symbols, navigation, and jump-to-symbol
- [x] Call hierarchy (incoming/outgoing calls)
- [x] Multiple language servers
- [x] Per-project LSP configuration (`.yalte/config.ini` `lsp.<language>`)
- [x] Built-in default server settings for common LSPs
- [x] Completion prefix filtering/replacement (fixes duplicated prefixes like `#incinclude`)
- [x] Bounded LSP transport buffers and lightweight completion undo

### Project and file workflow

- [x] Project sidebar / file tree
- [x] Sidebar explorer with left/right placement and configurable width
- [x] Keyboard/mouse explorer navigation, expand/collapse, and file opening
- [x] Collapsible bottom split panel with Problems, Terminal, and Output tabs
- [x] Explorer view tabs: Files, working Git view, working LSP Outline view
- [x] Explorer view switching via keys, mouse, menu, and :set
- [x] Project-wide search (recursive picker, Enter jumps to match)
- [x] Project-wide replace (dirty tabs skipped, clean tabs reloaded)
- [x] Fuzzy file picker with recursive project scan and preview (existing LSP symbol pickers remain available)
- [x] Recent files picker (`recent.ini`)
- [x] Per-project session restore (tabs, cursors, split panes, `.yalte/sessions/session-<hash>.session`)
- [x] Workspace state persistence (open files, cursors, layout)
- [x] Editor area split panes for multiple side-by-side views (`:vsplit`, `:only`, `:focus-other`, mouse focus)
- [x] Persisted pane sizes across sessions
- [x] Project menu (`Alt+P`): Find/Replace in Files, Recent Files
- [x] Pane management (split/focus/close, explorer side/size, bottom size, persisted layout)

### Editor power features

- [x] Language-aware auto-indent
- [x] Auto-pairs
- [x] Surround editing
- [x] Multiple cursors (basic insert/edit with add/clear actions)
- [x] Comment/uncomment toggle
- [x] Regex search and replace with capture groups (`:rs` / `:%rs`)
- [x] Snippets (organized `snippets/` system folder + `.yalte/snippets` overrides, placeholders, `.snippet` highlighting, Tab/F9 expansion)
- [x] Word completion (buffer identifiers, `F9`)
- [x] Code folding (brace and indentation blocks, `za`, hidden folded lines)
- [x] `%` bracket jump
- [x] Scrolloff margin (configurable)
- [x] Tab close via middle-click, move-tab actions, improved dirty indicators

### Build and run integration

- [x] Run build/test commands in an output pane (`:build`, `:run`, `:test`, `:task`)
- [x] Parse compiler errors and jump to source locations (`:errors` picker)
- [x] Formatter integration (`formatter.<lang> = command`, `:format` / Format Document action; falls back to LSP format when configured)
- [x] Linter integration (`linter.<lang> = command`, `:lint` / Lint File action; parses problems into Problems/errors)
- [x] Basic task runner with live Output panel and stop command
- [x] Configurable run configurations (`task.<name> = command` in `.yalte/config.ini`)
- [x] DAP debugger support (stdio DAP client, `dap.<lang> = command`, `:debug start|stop|continue|next|stepin|stepout`)
- [x] Breakpoints (`:break` / Debug Toggle Breakpoint; synced to adapter, `:breaks` list)
- [x] Variable/watch inspector (`:debug vars` / Debug: Variables shows scoped variables in Output)
- [x] Call stack view (`:debug stack` / Debug: Call Stack shows frames in Output)

### Git integration

- [x] Git status in status bar and file tree
- [x] Git view in sidebar with changed files and status codes
- [x] Gutter change markers (`+` added, `~` modified)
- [x] Basic diff view in Output panel (`:git diff`)
- [x] Stage and unstage files (individual and all; hunk-level remains future)
- [x] Commit prompt
- [x] Branch indicator in status bar
- [x] Quick branch switching via branch picker / `:git checkout`
- [x] Merge conflict resolver mode (`:conflicts`, ours/theirs/both/delete, next/prev, undoable)

### Terminal integration

- [x] Embedded terminal pane (real PTY shell, VT-style screen grid, UTF-8/wide chars, terminal query responses for fish/prompts, SGR 16/256/truecolor foreground/background + bold/dim/italic/underline/reverse/strike, cursor movement/erase/alternate screen, visible cursor, scrollback, paste, resize)
- [x] Multiple terminal sessions (up to 8; `:terminal new|next|prev|close`, Project menu)
- [x] Run selected text or commands in terminal (`:terminal run [cmd]`, Run Selection action, bracketed paste, scrollback PgUp/PgDn and mouse wheel)

### UX and configuration

- [x] Command palette (`F11` / `:palette`, live filtered search over all actions)
- [x] Configurable keymaps (`key.<action> = <key>` in config, `:set key.<action>=...`, reload/rebind)
- [x] More themes (ocean, sunset) and truecolor (`colors=truecolor`/auto from `TERM` truecolor/direct)
- [x] Per-project config files (`.yalte/config.ini`)
- [x] Automatic config reload watcher (polls project/user config mtime and reloads)
- [x] Symbol outline (Outline sidebar with LSP document symbols)
- [x] Bookmarks (`Alt+B` toggle, `Alt+K`/`:bookmarks`, persistent user `bookmarks.ini`, delete in picker)
- [x] Jump list (`Alt+J`/`:jumps`; records quick open, LSP jumps, line jumps, bookmarks/picker jumps)
- [x] OSC52 clipboard copy support (`osc52 = on`, `:set osc52=on`)
- [x] Enhanced mouse support (click, drag select, shift-click extend, double-click word select, wheel scroll, tab middle-click close, pane drag resizing, terminal scrollback)
- [x] Left click mouse menu (menu bar clicks, dropdown item clicks, clickable tabs/panes/menus)
- [x] Accessibility options (`high_contrast`/`reduced_motion` config + UI Config Editor entries)
- [x] Toggleable Nerd Font icons (`nerd_font = on`, explorer folder/file glyphs)
- [x] Locale support (`.yalte/locales/<lang>.locale` + user locales, UI action/settings/menu/help/messages, locale number formatting, `:set locale=fr`, sample `fr.locale`)
- [x] UI configuration menu (visual Config Editor: layout, tabs, status/panes, colors, editing options)
- [x] Auto-save (off | after_delay | on_switch | before_build; config + UI Config Editor, dirty-tab save timer)
- [x] Settings / config UI menu (live apply + save to user/project `.yalte/config.ini`)
- [x] Enhanced config UI (auto-detects project config target, title shows Project/User, `t` switches target, `s` saves target, `c`/`p` copy/save to project)

### Extensibility

- [x] Shared library C extensions (dynamic `dlopen` plugins in `.yalte/extensions` and user `extensions/`, `yalte_plugin_init` API with message/insert/get path+language/register_command; `:plugins`)
- [x] GUI/TUI variants: `yalte-gui` GTK 3 + Cairo window hosting the exact same YALTE TUI engine with truecolor renderer, full input/mouse/resize forwarding, native window controls, fullscreen/maximize/minimize shortcuts; `yalte-tui` terminal frontend and `yalte` launcher; directory arguments open directly as project folders, with `.desktop` registration for `inode/directory` to support "Open With" from most file managers
- [x] `make install` / `make uninstall`: installs `yalte`, `yalte-tui`, `yalte-gui` (when built), icon, and `.desktop` menu entry (Exec=yalte %F); detects GNOME/KDE/XFCE/MATE/Cinnamon/LXDE/LXQt/Budgie/Pantheon/XDG desktop environments and refreshes desktop/icon caches when tools exist

### Configuration

- [x] Unified option validation for config files and runtime `:set`
- [x] Configurable sidebar position, width, active view, and bottom panel height
- [x] Project `.yalte/config.ini`, `$YALTE_HOME/config.ini`, and `~/.yalte/config.ini` layering
- [x] User history persistence and reserved locales/themes/snippets/extensions folders
- [x] Manual config reload command (`:config reload`)
- [x] Settings editor screen (UI Config Editor, `Alt+C` / `:config ui`)
- [x] Shortcuts editor in config (`key.<action> = <key>`, `:set key.<action>=...`, `:bind <action> <key>`, `:keys` shortcut overlay)
- [x] Tab behavior settings (tab bar, tab width, tab wrap on/off, close/move actions)

### Scale and performance

- [x] Background project indexing (forked scanner feeds quick-open index without blocking UI; `:index` / `:index rebuild`)
- [x] Lazy/viewport syntax highlighting for very large files (`syntax_lazy_lines`, no full-file syntax cache for lazy docs)
- [x] Bounded undo history (`undo_limit` entry cap, byte cap via undo engine, dirty/saved index tracking preserved)
- [x] Configurable memory limits (`memory_limit_mb`, `undo_limit`, `syntax_lazy_lines`, large-file thresholds)
- [x] Optional LTO/native build targets (`make lto`, `make native`)
- [x] Large-file read-only/fast mode (`large_file_mode`, `large_file_lines`, `large_file_mb`; fast disables syntax/LSP, readonly blocks edits)
- [x] Unused features avoid excess RAM (inline packed lines, lazy syntax cache for lazy/large files, undo bounds, background index cleanup, cache trim on tab close)