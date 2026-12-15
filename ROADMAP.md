# Brisa Notepad (`text-editor`) — Roadmap & Architecture Plan

Native lightweight text and code-friendly editor for **BrisaOS** (OS Roadmap task **11.4**), built with `libui.a` and static `musl-gcc` (`-std=c++17 -fno-exceptions -fno-rtti`).

- **Display name:** `Brisa Notepad` (`Bloc de notas`)
- **Repository folder:** `brisa-apps/text-editor`
- **Binary / App ID:** `/bin/editor` (`id = editor`, Wayland `app_id = org.brisa.editor`)
- **Design goals:** Windows 11 Notepad-inspired Fluent UI (Mica window backdrop, tabs, inline Find/Replace bar, Light / Dark / High Contrast, HiDPI), instant startup, smooth editing on multi-megabyte files (logs, configs, source files), atomic zero-data-loss file saving, full keyboard accessibility, bilingual (`en`/`es`) UI, and minimal RAM / ~0% idle CPU.

---

## 1. Architecture & Performance Principles

1. **Gap Buffer + Incremental Line Index (`O(1)` typing, `O(log N)` line lookup):**
   - While single-line UI inputs (Find, Replace, Go to Line, Save As filename) reuse `ui::TextBox` / `ui::TextDocument` directly from `libui.a`, each open editor document uses a dedicated UTF-8 **Gap Buffer** paired with a compact `ui::Vec<uint32_t> line_starts_` table.
   - Local typing/deletion around the caret is `O(1)` amortized without shifting the entire file, and mapping byte offsets <-> `(line, column)` on a 50,000-line `/var/log/kern.log` is `O(log N)`.
2. **Virtualized Viewport Painting (`O(visible_lines)`):**
   - No `ui::Widget` allocation per line. `EditorView` shapes, highlights, and paints only the lines intersecting the visible viewport clip rectangle (~30–60 lines per frame), keeping scrolling at 60 fps regardless of file length.
3. **Zero-Data-Loss File I/O:**
   - Saves write to a sibling temporary file (`.<name>.brisa-tmp`), copy original permissions (`st_mode`), `fsync()`, and atomically `rename()` over the target (with direct-write fallback only for symlinks, `/tmp` special nodes, or cross-device constraints) so disk-full or power loss never truncates an existing file.
   - Binary files (containing NUL bytes) open safely in **Read-Only** mode with an inline notice banner so accidental `F4` edits in `explorer` never corrupt ELF binaries or images.
4. **~0% Idle CPU:**
   - Zero background polling timers. External file changes (`st_mtime` / `st_size`) are checked lazily on window focus (`Window::on_focus(true)`) or explicit reload (`Ctrl+R`). Caret blink runs only while the window is focused and pauses after idle timeout.
5. **Seamless BrisaOS & Explorer Integration:**
   - Installing `share/apps/editor.app` with `id = editor` and `exec = /bin/editor %f` automatically powers `Brisa Files` (`explorer`) `F4` **Edit** (`assoc.find_by_id("editor")`) as well as double-click / `Enter` on `text/plain` extensions (`.txt`, `.md`, `.conf`, `.log`, `.lang`, `.ini`, `.c`, `.h`, `.cpp`, `.hpp`, `.json`, `.xml`, `.yaml`, `Makefile`, etc.).
6. **Safe Host Preview (`--sandbox`):**
   - Running `make run-app APP=text-editor` (or `APP=editor`) on host Wayland (WSLg/Linux) isolates preferences and default file-picker paths inside `os/build/app-sandbox` so host `~/.config` files are untouched unless `--no-sandbox` is passed.

---

## 2. Repository & Module Layout

```text
brisa-apps/text-editor/
├── .gitattributes              # LF line endings for Makefile and *.lang
├── .gitignore                  # ignores build/
├── Makefile                    # all, install, unit-test, check (-fanalyzer), clean
├── README.md                   # usage, features, CLI options, shortcuts
├── ROADMAP.md                  # this architecture & milestone plan
├── share/
│   ├── apps/
│   │   └── editor.app          # id=editor, app_id=org.brisa.editor, exec=/bin/editor %f
│   └── locale/
│       ├── en.lang             # English string catalog
│       └── es.lang             # Spanish string catalog
├── src/
│   ├── i18n_local.hpp/.cpp     # bilingual en/es lookup with fallback
│   ├── config.hpp/.cpp         # atomic INI ~/.config/brisa/editor.conf + recent files + sandbox
│   ├── buffer.hpp/.cpp         # GapBuffer, LineIndex, UTF-8/BOM/EOL, Undo/Redo journal
│   ├── file_io.hpp/.cpp        # load, encoding/binary sniff, atomic save, mtime disk-change check
│   ├── search.hpp/.cpp         # forward/backward UTF-8 search (case/whole-word) & Replace All
│   ├── syntax.hpp/.cpp         # zero-alloc visible-line lexer (Plain, C/C++, Shell, INI/Conf, MD, JSON)
│   ├── editor_view.hpp/.cpp    # virtualized canvas widget: gutter, wrap, selection, IME, zoom, scroll
│   ├── tab_strip.hpp/.cpp      # Fluent multi-tab bar with dirty indicator (•), +, close, overflow
│   ├── find_bar.hpp/.cpp       # non-modal docked Find & Replace bar (Ctrl+F / Ctrl+H)
│   ├── file_dialog.hpp/.cpp    # native Fluent Open / Save As modal picker + Go-to-Line + Unsaved modal
│   ├── status_bar.hpp/.cpp     # Ln/Col, selection count, Zoom %, LF/CRLF, Encoding, Syntax mode
│   ├── editor_app.hpp/.cpp     # multi-tab session coordinator, MenuBar, commands, shortcuts
│   └── main.cpp                # CLI parsing (file[:line[:col]], flags), Wayland Window & live sync
└── tests/
    └── test_editor.cpp         # unit tests + 50k-line stress + Light/Dark/HC/HiDPI canvas tests
```

### Surgical `os/` Touchpoints (Stage 5)
- **`os/src/ui/app.hpp` & `app.cpp`:** Optional `Callback<bool()> on_close_request` on `ui::Window` (4 lines, 100% backward-compatible) allowing an app to veto `closed_ = true` on `xdg_toplevel::close` / CSD close click so the *Save / Don't Save / Cancel* modal renders interactively before quitting.
- **`os/scripts/run-app.sh`:** Auto-sandbox hook for `editor` when launched on host Wayland without `--no-sandbox`.
- **`os/src/desktop/taskbar.cpp` & `alt_tab.cpp`:** Add `"editor"` / `"notepad"` icon fallback (`"file"`) alongside `"explorer"` and `"settings"`.
- **`os/scripts/test-editor.sh` & `os/Makefile`:** Headless QEMU integration + screenshot verification test, plus documentation in `os/docs/16-apps.md` and `os/ROADMAP.md` (**11.4**).

---

## 3. Core Subsystem Specifications

### 3.1 Document Buffer, Encoding & Undo (`buffer.*`, `file_io.*`)
- **Gap Buffer:** Single byte buffer `char *buf_` with `[0, gap_start)` prefix and `[gap_end, capacity)` suffix. Moving the gap to `caret` before typing makes consecutive insertions/backspaces `O(1)` with zero heap churn.
- **Line Index (`line_starts_`):** Stores logical byte offsets of every line start (`line_starts_[0] == 0`). Updated incrementally on single-edit splices (`\n` inserted/deleted shifts subsequent entries; local typing without `\n` adjusts only lines after the edit or via lazy delta).
- **Encoding & Line Endings:**
  - Detects **UTF-8**, **UTF-8 with BOM** (`EF BB BF`), and **Latin-1 / raw invalid byte fallback** (converts invalid sequences to `U+FFFD` on load and marks encoding state clearly so saving requires confirmation or explicit Save As, preventing silent corruption).
  - Detects **Binary files** (`\0` byte within first 8 KiB): opens read-only with safe hex/dot placeholder rendering for control bytes and an inline warning banner.
  - Normalizes `\r\n` (`CRLF`) and lone `\r` to `\n` in memory while recording the file's original `EolStyle` (`LF` default for new files; `CRLF` preserved on existing DOS/Windows files; clickable toggle in Status Bar).
- **Undo / Redo Journal:**
  - Unbounded/capped byte-budget journal (e.g. 4 MiB edit history cap instead of fixed 128 ops) with typing/backspace coalescing (merges consecutive character edits within 600 ms on the same line, breaking on whitespace/newline/navigation) and **compound group transactions** (`begin_group()` / `end_group()`) so `Replace All` and multi-line `Tab` / `Shift+Tab` undo in a single `Ctrl+Z`.
  - Tracks `saved_revision_` so undoing back to the last saved state clears the tab's dirty (`•`) indicator accurately.

### 3.2 Virtualized Editor View (`editor_view.*`, `syntax.*`)
- **Layout & Scrolling:**
  - Optional **Line Numbers Gutter** (`Ctrl+Shift+L`, auto-sized width for max line count, current line number highlighted).
  - **Unwrapped mode:** Direct `first_visible_line = scroll_y / line_height`, horizontal scroll `scroll_x` with `Shift+Wheel` and horizontal scrollbar.
  - **Word Wrap mode (`Alt+Z`):** Visual line wrapping at whitespace/UTF-8 codepoint boundaries constrained to viewport width, with cached wrap counts per logical line invalidated on width/font change or line edit.
- **Typography & Zoom:**
  - Default font: `ui::FontRole::Mono` at `14 px` logical; switchable to `ui::FontRole::Regular` (`Sans-Serif`) for prose notes.
  - Independent zoom `50%`–`300%` (`Ctrl+=` / `Ctrl++`, `Ctrl+-`, `Ctrl+0`, `Ctrl+Wheel`), scaling cleanly with Wayland `scale_120` fractional HiDPI and `--text-scale`.
- **Caret, Selection & Editing Ergonomics:**
  - Click, drag-select (with smooth edge auto-scroll), `Shift+Click`, double-click word, triple-click whole line.
  - Smart `Home` (toggles between first non-whitespace column and column `0`), `End`, `Ctrl+Left/Right` (UTF-8 word boundaries), `Ctrl+Up/Down` (scroll without moving caret), `PgUp/PgDn`, `Ctrl+Home/End`.
  - `Tab` / `Shift+Tab`: indents/unindents all lines in a multi-line selection (single Undo group), or inserts configurable `4 spaces` / `\t` tab character.
  - Auto-indent on `Enter`: preserves leading indentation of the previous line.
  - Line operations: `Ctrl+D` duplicate line/selection, `Ctrl+Shift+K` delete line, `Alt+Up` / `Alt+Down` move line(s) up/down, `F5` insert `HH:MM YYYY-MM-DD` timestamp.
  - Full `ui::ImeClient` support (preedit composition text + underline + cursor rect) and right-click `ui::ContextMenu`.
- **Lightweight Visible-Line Syntax Highlighting (`syntax.*`):**
  - Fast state-machine line lexer (tracks only minimal multi-line state: block comment `/* ... */` or raw string) for **Plain Text**, **C / C++**, **Shell (`sh`)**, **INI / `.conf` / `.app` / `.lang`**, **Markdown**, and **JSON**, auto-selected by filename/shebang and toggleable from the View menu or Status Bar.
  - Palette-aware semantic token colors (`comment`, `string`, `keyword`, `number`, `heading/section`) tuned for WCAG contrast in Light, Dark, and High Contrast themes.

### 3.3 Find, Replace & Go to Line (`search.*`, `find_bar.*`)
- **Non-Modal Find/Replace Bar (`find_bar.*`):**
  - Docked cleanly at the top-right / top strip of the active editor pane without stealing document visibility.
  - `Ctrl+F` opens Find mode (prefilled with current selection if single-line); `Ctrl+H` opens Find + Replace mode; `Esc` closes the bar and restores focus to `EditorView`.
  - Options: **Match Case (`Aa`)** and **Whole Word (`ab`)** toggle buttons.
  - Live match counter (`3 of 18` or `0 results`), `Enter` / `F3` (Next), `Shift+Enter` / `Shift+F3` (Previous) with wrap-around indicator.
  - Visible matches in the viewport are tinted with a subtle highlight box; the active match gets a distinct accent border.
  - **Replace** replaces the current match and advances to the next; **Replace All** performs a single-pass buffer splice inside one Undo group (`Replaced N occurrences` shown in the status bar).
- **Go to Line (`Ctrl+G`):**
  - Compact modal accepting `line` or `line:col` (`1`-based), clamping safely to document bounds, moving the caret, and centering the target line in the viewport.

### 3.4 Multi-Tab Shell, File Picker & Modals (`tab_strip.*`, `file_dialog.*`, `editor_app.*`)
- **Multi-Tab Strip (`tab_strip.*`):**
  - Windows 11 Notepad-style rounded top tabs with title (`filename` or `Untitled`), unsaved dot (`•`), close button (`×`), `+` New Tab button, middle-click close, and horizontal scroll/overflow arrows when many files are open.
  - Opening an already-open canonical file path (`realpath`) activates its existing tab (and jumps to `:line:col` if specified) instead of opening a duplicate buffer.
- **In-App Fluent File Open / Save As Modal (`file_dialog.*`):**
  - Self-contained modal dialog built on `libui` (`Quick Access` rail: *Home*, *Root*, *Tmp*, *Media*; clickable directory path + `..` parent navigation; sorted directory/file list with extension filter *Text files / All files*; filename `ui::TextBox` for Save As; overwrite confirmation prompt; New Folder button).
- **Unsaved Changes Confirmation & Disk Reload Banner:**
  - Closing a dirty tab (`Ctrl+W`) or exiting with dirty tabs (`Alt+F4` / `Ctrl+Q` / window close) opens a 3-action Fluent modal: **Save** (`Accent`), **Don't Save**, **Cancel** (`Esc`).
  - If an open file changes externally on disk, a slim top infobar offers **Reload** (or warns if the tab also has unsaved local edits) and **Dismiss**.

---

## 4. Keyboard Shortcuts & CLI Contract

### Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+N` / `Ctrl+T` | New untitled tab |
| `Ctrl+O` | Open file dialog |
| `Ctrl+S` / `Ctrl+Shift+S` | Save / Save As |
| `Ctrl+Alt+S` | Save all modified tabs |
| `Ctrl+R` | Reload current file from disk |
| `Ctrl+W` | Close active tab (prompts if unsaved) |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | Next / Previous tab |
| `Ctrl+1`..`Ctrl+9` | Switch to tab `1..9` |
| `Ctrl+Z` / `Ctrl+Y` (`Ctrl+Shift+Z`) | Undo / Redo |
| `Ctrl+X` / `Ctrl+C` / `Ctrl+V` | Cut / Copy / Paste |
| `Ctrl+A` | Select all |
| `Ctrl+F` / `Ctrl+H` | Open Find / Find & Replace bar |
| `F3` / `Shift+F3` | Find Next / Find Previous |
| `Ctrl+G` | Go to Line (`line[:col]`) |
| `Ctrl+D` / `Ctrl+Shift+K` | Duplicate line / Delete line |
| `Alt+Up` / `Alt+Down` | Move current line(s) up / down |
| `Tab` / `Shift+Tab` | Indent / Unindent selection |
| `F5` | Insert current time & date |
| `Alt+Z` | Toggle Word Wrap |
| `Ctrl+Shift+L` | Toggle Line Numbers gutter |
| `Ctrl++` (`Ctrl+=`) / `Ctrl+-` / `Ctrl+0` | Zoom In / Zoom Out / Reset Zoom (`100%`) |
| `Alt+F4` / `Ctrl+Q` | Exit application (prompts if unsaved) |

### CLI Usage

```text
editor [options] [file[:line[:col]] ...]
```

| Option | Description |
| :--- | :--- |
| `file[:line[:col]]` | One or more files to open (creates new file on save if path does not exist; jumps to `line:col` when suffixed) |
| `--line N` / `--col N` | Initial 1-based cursor line / column for the first opened file |
| `--readonly` | Open passed files in read-only mode |
| `--wrap` / `--no-wrap` | Override initial word-wrap state |
| `--theme light\|dark\|hc` | Initial theme (`hc` = High Contrast) |
| `--accent RRGGBB` | Accent color hex override |
| `--lang en\|es` | Interface language (`en` or `es`) |
| `--text-scale N` | Accessibility text scale factor (`0.75`–`2.50`) |
| `--width N` / `--height N` | Initial window size (default `920x640`, min `520x360`) |
| `--maximized` | Start maximized |
| `--sandbox DIR` / `--no-sandbox` | Isolate config and default open directory in `DIR` (auto-enabled on non-BrisaOS host) |
| `-v` | Print `[READY]` and lifecycle diagnostics to stdout/stderr |

---

## 5. Phased Implementation Milestones

### Stage 1 — Repository Scaffold, Gap Buffer, File I/O & Search Core
- [x] **1.1** Initialize `brisa-apps/text-editor` repository scaffold: `.gitignore`, `.gitattributes`, `Makefile` (`all`, `install`, `unit-test`, `check`, `clean`), `share/apps/editor.app`, bilingual `share/locale/{en,es}.lang`, `src/i18n_local.*`, and atomic `src/config.*` (`editor.conf` + recent files + `--sandbox`).
- [x] **1.2** Implement `GapBuffer` + incremental `LineIndex` + compound/coalesced Undo/Redo journal (`src/buffer.*`) with full UTF-8 codepoint/word navigation and `saved_revision_` dirty tracking.
- [x] **1.3** Implement safe file loader & atomic saver (`src/file_io.*`): UTF-8 / UTF-8 BOM / Latin-1 fallback detection, binary NUL read-only guard, `LF`/`CRLF` preservation & conversion, permission-preserving temp+`fsync`+`rename` save, and `stat` external-change detector.
- [x] **1.4** Implement `SearchEngine` (`src/search.*`): forward/backward wrap-around search, case-sensitive & case-insensitive matching, whole-word boundary checks, visible-range match enumeration, and single-Undo-group `replace_all`.
  - *Verify Stage 1:* `make check && make unit-test` passes buffer fuzzing, UTF-8 edge cases, 50,000-line `O(log N)` line-lookup benchmark, atomic save/BOM/CRLF round-trips, and Replace All undo tests.

### Stage 2 — Virtualized `EditorView` & Lightweight Syntax Highlighting
- [x] **2.1** Build `EditorView` (`src/editor_view.*`): virtualized visible-line painting, optional line-number gutter, active-line tint, unwrapped horizontal+vertical scrolling, and lazy visual **Word Wrap** (`Alt+Z`).
- [x] **2.2** Add full mouse & keyboard interaction in `EditorView`: click/drag/double/triple-click selection, edge auto-scroll, smart `Home`, `Tab`/`Shift+Tab` block indent, auto-indent on `Enter`, `Ctrl+D` / `Ctrl+Shift+K` / `Alt+Up/Down`, `F5` timestamp, `Ctrl+Wheel` / `Ctrl+±/0` zoom (`50%–300%`), right-click `ContextMenu`, and `ui::ImeClient`.
- [x] **2.3** Implement zero-allocation visible-line syntax lexer (`src/syntax.*`) for Plain Text, C/C++, Shell, INI/`.conf`/`.app`, Markdown, and JSON with Light/Dark/High Contrast token palettes.
  - *Verify Stage 2:* `make check && make unit-test` passes offscreen `EditorView` layout, hit-testing, word-wrap geometry, indentation, lexer token spans, and HiDPI rendering tests.

### Stage 3 — Multi-Tab Shell, Find/Replace Bar, File Picker & Modals
- [x] **3.1** Build `TabStrip` (`src/tab_strip.*`) and `StatusBar` (`src/status_bar.*`): multi-tab switching, dirty (`•`) indicator, `+` / `×` / middle-click close, clickable `LF`/`CRLF` and syntax mode pills, `Ln/Col`, selection length, and Zoom `%`.
- [x] **3.2** Build docked non-modal `FindBar` (`src/find_bar.*`): `Ctrl+F` / `Ctrl+H` modes, live match counter, `Aa` / `ab` toggles, `F3` / `Shift+F3`, Replace & Replace All, and `Esc` focus return.
- [x] **3.3** Build native Fluent modals (`src/file_dialog.*`): in-app **Open** & **Save As** file picker (Quick Access, breadcrumbs/`..`, extension filter, overwrite confirmation), **Go to Line** (`Ctrl+G`), **Unsaved Changes** (*Save / Don't Save / Cancel*), and external disk-change reload banner.
- [x] **3.4** Assemble `EditorApp` & `main.cpp` (`src/editor_app.*`, `src/main.cpp`): `ui::MenuBar` (*File / Edit / View*), CLI `file[:line[:col]]` parser, deduplicated tab opening, `$XDG_RUNTIME_DIR` live theme/language reload, and `[READY]` diagnostic line.
  - *Verify Stage 3:* `make check && make unit-test` passes full-window Light/Dark/High Contrast/200% HiDPI offscreen render tests, modal workflows, and Spanish (`es`) UI checks; `make run-app APP=editor` runs cleanly on host Wayland.

### Stage 4 — BrisaOS Integration, QEMU Screenshot Tests & Documentation
- [x] **4.1** Add surgical `os/` integration hooks: optional `Window::on_close_request` veto in `os/src/ui/app.{hpp,cpp}`, `editor` icon fallback in `os/src/desktop/{taskbar,alt_tab}.cpp`, and host auto-sandbox in `os/scripts/run-app.sh`.
- [x] **4.2** Add headless QEMU integration & screenshot test (`os/scripts/test-editor.sh`, wired into `os/Makefile` `test`): boots BrisaOS, verifies opening `/etc/fstab` in `/bin/editor` (Light & Dark screenshots), exercises `Ctrl+F` search, edits & saves a file in `/tmp`, tests `explorer` `F4` Edit launch, and verifies clean `Alt+F4` exit.
- [x] **4.3** Write `brisa-apps/text-editor/README.md`, document Brisa Notepad in `os/docs/16-apps.md`, and mark task **11.4** complete in `os/ROADMAP.md`.
  - *Verify Stage 4:* Full `make check && make && make test` in `os/` passes (0 errors, all unit + QEMU boot + screenshot tests green).
