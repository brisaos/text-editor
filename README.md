# Brisa Notepad (`text-editor`)

[![CI](https://github.com/brisaos/text-editor/actions/workflows/ci.yml/badge.svg)](https://github.com/brisaos/text-editor/actions/workflows/ci.yml) [![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

Native lightweight text and code-friendly editor for **BrisaOS** (Roadmap task **11.4**), built with `libui.a` and static `musl-gcc`. It pairs a Windows 11 Notepad-inspired Fluent UI (Mica window backdrop, multi-tab strip, docked non-modal Find/Replace bar, Light/Dark/High Contrast, HiDPI) with a fast Gap Buffer engine, atomic zero-data-loss saving, and ~0% idle CPU.

- **Binary:** `/bin/editor`
- **App ID:** `org.brisa.editor` (descriptor: [`share/apps/editor.app`](share/apps/editor.app), `id = editor` — integrates directly with Brisa Files `F4` Edit)
- **Roadmap:** [`ROADMAP.md`](ROADMAP.md)

## Features

- **Fast UTF-8 Buffer Engine:** Movable Gap Buffer + incremental `O(log N)` line index with `O(1)` deferred same-line edit delta, coalesced & compound-group Undo/Redo journal (4 MiB byte budget), and exact save-point (`saved_rev_`) dirty tracking.
- **Zero-Data-Loss File I/O:** Detects **UTF-8**, **UTF-8 BOM**, and invalid/Latin-1 bytes (`U+FFFD` replacement with warning banner), opens binary files safely in **Read-Only** mode, preserves or converts `LF`/`CRLF` line endings, writes atomically via `O_EXCL | O_NOFOLLOW` temp file + `fsync` + `rename` while preserving file permissions and symlinks, and checks for external disk changes lazily on window focus (~0% idle CPU).
- **Virtualized Viewport & Editing Ergonomics:** Paints only visible lines (`O(visible_lines)`), optional dynamic line-number gutter (`Ctrl+Shift+L`), lazy visual **Word Wrap** (`Alt+Z`), tab-stop expansion, zoom (`50%–300%`), smart `Home`, auto-indent on `Enter`, `Tab`/`Shift+Tab` block indent, `Ctrl+D` duplicate, `Ctrl+Shift+K` delete line, `Alt+Up/Down` move lines, `F5` timestamp, right-click `ContextMenu`, edge auto-scroll, and `ui::ImeClient`.
- **Zero-Allocation Syntax Highlighting:** Streaming visible-line lexer for **Plain Text**, **C/C++** (multi-line `/* ... */`), **Shell** (extension + `#!` shebang), **INI / `.conf` / `.app` / `.lang`**, **Markdown** (fenced code blocks), and **JSON**, with WCAG AA+ palettes for Light, Dark, and High Contrast themes.
- **Multi-Tab Fluent Shell & Native Modals:** Rounded tab strip with dirty indicator (`•`), `+`/`×`/middle-click close, deduplicated file opening via `realpath`, `MenuBar` (*File / Edit / View*), docked non-modal **Find & Replace** bar (`Ctrl+F` / `Ctrl+H`, `Aa`, `ab`, single-step Undo for *Replace All*), in-app **Open / Save As** file picker with Quick Access and overwrite confirmation, **Go to Line** (`Ctrl+G`), 3-action **Unsaved Changes** modal (*Save / Don't Save / Cancel*, wired to Wayland `Window::on_close_request`), interactive **Status Bar**, and live `$XDG_RUNTIME_DIR` theme/locale `inotify` sync.
- **Localization:** English (`en`) and Spanish (`es`) via `.lang` catalogs (`share/locale/{en,es}.lang`).

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+N` / `Ctrl+T` | New untitled tab |
| `Ctrl+O` | Open file dialog |
| `Ctrl+S` / `Ctrl+Shift+S` | Save / Save As |
| `Ctrl+Alt+S` | Save all modified named tabs |
| `Ctrl+R` | Reload active file from disk |
| `Ctrl+W` | Close active tab (prompts if unsaved) |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | Next / Previous tab |
| `Ctrl+1`..`Ctrl+9` | Switch to tab `1..9` |
| `Ctrl+Z` / `Ctrl+Y` (`Ctrl+Shift+Z`) | Undo / Redo |
| `Ctrl+X` / `Ctrl+C` / `Ctrl+V` | Cut / Copy / Paste |
| `Ctrl+A` | Select all |
| `Ctrl+F` / `Ctrl+H` | Open Find / Find & Replace bar |
| `F3` / `Shift+F3` | Find Next / Find Previous |
| `Ctrl+G` | Go to Line (`line[:col]`) |
| `Ctrl+D` / `Ctrl+Shift+K` | Duplicate line/selection / Delete line |
| `Alt+Up` / `Alt+Down` | Move current line(s) up / down |
| `Tab` / `Shift+Tab` | Indent / Unindent selection |
| `F5` | Insert current time & date (`HH:MM YYYY-MM-DD`) |
| `Alt+Z` | Toggle Word Wrap |
| `Ctrl+Shift+L` | Toggle Line Numbers gutter |
| `Ctrl++` (`Ctrl+=`) / `Ctrl+-` / `Ctrl+0` | Zoom In / Zoom Out / Reset Zoom (`100%`) |
| `Alt+F4` / `Ctrl+Q` | Exit application (prompts if unsaved) |

## Usage

```text
editor [options] [file[:line[:col]] ...]
```

| Option | Description |
| :--- | :--- |
| `file[:line[:col]]` | Open one or more files (creates new file on save if missing; jumps to 1-based `line:col`) |
| `--line N` / `--col N` | Initial 1-based cursor line / column for the first file |
| `--readonly` | Open passed files in read-only mode |
| `--wrap` / `--no-wrap` | Override initial word-wrap preference |
| `--theme light\|dark\|hc` | Initial theme (`hc` = High Contrast) |
| `--accent RRGGBB` | Accent color hex override |
| `--lang en\|es` | Interface language |
| `--text-scale F` | Accessibility text scale (`0.75`–`2.50`) |
| `--width W` / `--height H` | Initial window size (default `920x640`, min `520x360`) |
| `--maximized` | Start maximized |
| `--sandbox DIR` / `--no-sandbox` | Isolate config and default open directory in `DIR` (auto-enabled on non-BrisaOS hosts) |
| `-v` | Verbose startup and exit diagnostics |

## Build & Test

Requires Linux x86_64 or WSL2 (Ubuntu 24.04 is the reference) and a checkout of [BrisaOS](https://github.com/brisaos/brisaos), which provides the UI toolkit (`libui.a`) and the graphics libraries. The `Makefile` expects it at `../../os`; set `BRISA_OS_DIR=...` to use another path.

```bash
sudo apt-get install -y build-essential musl-tools linux-libc-dev bison bzip2 meson ninja-build pkg-config python3-mako curl git

git clone https://github.com/brisaos/brisaos.git os
git clone https://github.com/brisaos/text-editor.git brisa-apps/text-editor
make -C os build-app APP=text-editor   # builds libui.a, its dependencies and this app
cd brisa-apps/text-editor
```

Then, inside this repository:

```bash
make check          # GCC -fanalyzer static analysis on all sources and tests
make                # static musl-gcc build -> build/editor
make unit-test      # host unit, fuzz, stress, WCAG, and offscreen canvas tests
```

From the BrisaOS repository:

```bash
make run-app APP=editor                   # run directly on host Wayland (WSLg/Linux)
bash scripts/test-editor.sh               # headless QEMU integration & screenshot test
```

## Contributing

See [`CONTRIBUTING.md`](CONTRIBUTING.md). Report security issues privately, as described in [`SECURITY.md`](SECURITY.md).

## License

[MIT](LICENSE). The binary links statically against third-party libraries listed in the BrisaOS [third-party licenses](https://github.com/brisaos/brisaos/blob/main/THIRD_PARTY_LICENSES.md). BrisaOS is an independent project, not affiliated with Microsoft.
