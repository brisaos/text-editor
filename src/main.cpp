#include "a11y.hpp"
#include "app.hpp"
#include "config.hpp"
#include "editor_app.hpp"
#include "file_io.hpp"
#include "i18n_local.hpp"
#include "theme.hpp"

#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

ui::String default_sandbox_dir() {
    const char *xdg = getenv("XDG_CACHE_HOME");
    if (xdg && xdg[0] == '/') {
        return ui::String::format("%s/brisa-editor-sandbox", xdg);
    }
    const char *home = getenv("HOME");
    if (home && home[0] == '/') {
        return ui::String::format("%s/.cache/brisa-editor-sandbox", home);
    }
    ui::String dir = ui::String::format("/tmp/brisa-editor-sandbox-%u",
                                        static_cast<unsigned>(getuid()));
    mkdir(dir.c_str(), 0700);
    return dir;
}

struct CliOptions {
    bool has_theme = false;
    ui::ThemeMode theme = ui::ThemeMode::Light;
    bool has_accent = false;
    gfx::Color accent = ui::DEFAULT_ACCENT_LIGHT;
    const char *lang = nullptr;
    bool has_text_scale = false;
    float text_scale = 1.0f;
    bool has_width = false;
    int32_t width = 920;
    bool has_height = false;
    int32_t height = 640;
    bool maximized = false;
    bool readonly = false;
    bool has_wrap = false;
    bool wrap = false;
    size_t line = 0;
    size_t col = 0;
    const char *sandbox_dir = nullptr;
    bool force_no_sandbox = false;
    bool verbose = false;
    ui::Vec<const char *> files;
};

void print_usage() {
    printf("Usage: editor [options] [file[:line[:col]] ...]\n"
           "Options:\n"
           "  --line N           Initial 1-based cursor line\n"
           "  --col N            Initial 1-based cursor column\n"
           "  --readonly         Open files in read-only mode\n"
           "  --wrap / --no-wrap Override initial word wrap setting\n"
           "  --theme light|dark|hc\n"
           "  --accent RRGGBB    Accent color hex override\n"
           "  --lang en|es       Interface language\n"
           "  --text-scale F     Accessibility text scale (0.75-2.50)\n"
           "  --width W          Initial window width\n"
           "  --height H         Initial window height\n"
           "  --maximized        Start maximized\n"
           "  --sandbox DIR      Isolate config and default open directory in DIR\n"
           "  --no-sandbox       Disable automatic host sandbox protection\n"
           "  -v                 Verbose startup and exit logs\n"
           "  -h, --help         Show this help message\n");
}

} // namespace

int main(int argc, char **argv) {
    CliOptions opts;
    bool end_of_flags = false;

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (!end_of_flags && strcmp(arg, "--") == 0) {
            end_of_flags = true;
            continue;
        }
        if (!end_of_flags && arg[0] == '-' && arg[1] != '\0') {
            if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
                print_usage();
                return 0;
            } else if (strcmp(arg, "--theme") == 0 && i + 1 < argc) {
                if (!editor::EditorApp::parse_theme_mode(argv[++i], &opts.theme)) {
                    fprintf(stderr, "[ERR] editor: invalid theme '%s'\n", argv[i]);
                    return 1;
                }
                opts.has_theme = true;
            } else if (strcmp(arg, "--accent") == 0 && i + 1 < argc) {
                if (!editor::EditorApp::parse_hex_color(argv[++i], &opts.accent)) {
                    fprintf(stderr, "[ERR] editor: invalid accent color '%s'\n", argv[i]);
                    return 1;
                }
                opts.has_accent = true;
            } else if (strcmp(arg, "--lang") == 0 && i + 1 < argc) {
                opts.lang = argv[++i];
            } else if (strcmp(arg, "--text-scale") == 0 && i + 1 < argc) {
                opts.text_scale = strtof(argv[++i], nullptr);
                opts.has_text_scale = true;
            } else if (strcmp(arg, "--width") == 0 && i + 1 < argc) {
                opts.width = ui::clamp(atoi(argv[++i]), editor::EditorConfig::MIN_WINDOW_WIDTH,
                                       editor::EditorConfig::MAX_WINDOW_WIDTH);
                opts.has_width = true;
            } else if (strcmp(arg, "--height") == 0 && i + 1 < argc) {
                opts.height = ui::clamp(atoi(argv[++i]), editor::EditorConfig::MIN_WINDOW_HEIGHT,
                                        editor::EditorConfig::MAX_WINDOW_HEIGHT);
                opts.has_height = true;
            } else if (strcmp(arg, "--line") == 0 && i + 1 < argc) {
                long v = strtol(argv[++i], nullptr, 10);
                if (v > 0) opts.line = static_cast<size_t>(v);
            } else if (strcmp(arg, "--col") == 0 && i + 1 < argc) {
                long v = strtol(argv[++i], nullptr, 10);
                if (v > 0) opts.col = static_cast<size_t>(v);
            } else if (strcmp(arg, "--maximized") == 0) {
                opts.maximized = true;
            } else if (strcmp(arg, "--readonly") == 0) {
                opts.readonly = true;
            } else if (strcmp(arg, "--wrap") == 0) {
                opts.has_wrap = true;
                opts.wrap = true;
            } else if (strcmp(arg, "--no-wrap") == 0) {
                opts.has_wrap = true;
                opts.wrap = false;
            } else if (strcmp(arg, "--sandbox") == 0 && i + 1 < argc) {
                opts.sandbox_dir = argv[++i];
            } else if (strcmp(arg, "--no-sandbox") == 0) {
                opts.force_no_sandbox = true;
            } else if (strcmp(arg, "-v") == 0) {
                opts.verbose = true;
            } else {
                fprintf(stderr, "[ERR] editor: unknown option '%s'\n", arg);
                print_usage();
                return 1;
            }
        } else {
            opts.files.push_back(arg);
        }
    }

    editor::EditorApp eapp;

    /* Protect host ~/.config automatically unless running inside real BrisaOS. */
    if (opts.sandbox_dir && opts.sandbox_dir[0]) {
        eapp.config().set_sandbox_dir(opts.sandbox_dir);
    } else if (!opts.force_no_sandbox && !editor::EditorConfig::is_brisa_os_runtime()) {
        ui::String sb = default_sandbox_dir();
        eapp.config().set_sandbox_dir(sb.c_str());
        if (opts.verbose) {
            printf("[INIT] editor: host runtime detected, sandboxing config to %s\n",
                   eapp.config().sandbox_dir().c_str());
        }
    }

    eapp.config().load();
    if (opts.has_wrap) {
        eapp.config().set_word_wrap(opts.wrap);
    }

    /* Apply explicit CLI theme, accent, language, and accessibility overrides. */
    if (opts.has_theme) {
        if (opts.theme == ui::ThemeMode::HighContrast) {
            ui::set_theme(ui::ThemeMode::Light);
            ui::a11y().set_high_contrast(true);
        } else {
            ui::set_theme(opts.theme);
        }
    } else {
        ui::set_theme(ui::ThemeMode::Light);
    }
    if (opts.has_accent) {
        ui::set_accent_color(opts.accent);
    }
    if (opts.lang && opts.lang[0]) {
        editor::set_locale(opts.lang);
    }
    if (opts.has_text_scale) {
        ui::a11y().set_text_scale(opts.text_scale);
    }
    eapp.set_cli_locks(opts.has_theme, opts.has_accent, opts.lang != nullptr, opts.has_text_scale);

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigprocmask(SIG_BLOCK, &mask, nullptr);
    int sig_fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);

    ui::App app;
    if (!app.connect()) {
        fprintf(stderr, "[ERR] editor: failed to connect to Wayland compositor\n");
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }

    uint64_t sig_watch = 0;
    if (sig_fd >= 0) {
        sig_watch = app.loop().add_fd(sig_fd, POLLIN, [&app, sig_fd](short) {
            struct signalfd_siginfo info;
            while (read(sig_fd, &info, sizeof(info)) == static_cast<ssize_t>(sizeof(info))) {
                if (info.ssi_signo == SIGINT || info.ssi_signo == SIGTERM) {
                    app.quit(0);
                }
            }
        });
    }

    int32_t win_w = opts.has_width ? opts.width : eapp.config().window_width();
    int32_t win_h = opts.has_height ? opts.height : eapp.config().window_height();

    ui::WindowOptions wopts;
    wopts.title = editor::tr("editor.app.name");
    wopts.app_id = "org.brisa.editor";
    wopts.width = win_w;
    wopts.height = win_h;
    wopts.min_width = editor::EditorConfig::MIN_WINDOW_WIDTH;
    wopts.min_height = editor::EditorConfig::MIN_WINDOW_HEIGHT;

    ui::Window *win = app.create_window(wopts);
    if (!win) {
        fprintf(stderr, "[ERR] editor: failed to create window\n");
        if (sig_watch != 0) app.loop().remove_fd(sig_watch);
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }
    if (opts.maximized) {
        win->set_maximized(true);
    }

    eapp.init(&app.loop(), true);
    eapp.host().attach_window(win);
    eapp.on_request_quit = [&app]() { app.quit(0); };
    eapp.on_title_changed = [win](const char *title) { win->set_title(title); };

    /* Open positional files (supporting file[:line[:col]] syntax). */
    for (size_t i = 0; i < opts.files.size(); i++) {
        ui::String path;
        size_t fline = 0;
        size_t fcol = 0;
        editor::parse_path_line_col(opts.files[i], &path, &fline, &fcol);
        if (i == 0) {
            if (fline == 0 && opts.line > 0) fline = opts.line;
            if (fcol == 0 && opts.col > 0) fcol = opts.col;
        }
        eapp.open_file(path.c_str(), fline, fcol, opts.readonly);
    }
    win->set_title(eapp.window_title().c_str());

    win->on_resize = [&eapp](const ui::ResizeEvent &ev) {
        eapp.handle_resize(ev.width, ev.height);
        eapp.host().invalidate_all();
    };
    win->on_focus = [&eapp](bool focused) { eapp.handle_window_focus(focused); };
    win->on_key = [&eapp](const ui::KeyEvent &ev) {
        if (eapp.handle_global_key(ev)) {
            return;
        }
        eapp.host().dispatch_key(ev);
    };
    win->on_close_request = [&eapp]() { return eapp.request_quit(); };
    win->on_close = [&app]() { app.quit(0); };

    bool ready_printed = false;
    win->on_frame = [win, &eapp, &ready_printed]() {
        if (!ready_printed && win->configured()) {
            ready_printed = true;
            uint32_t sc = (win->scale_120() * 100u + 60u) / 120u;
            printf("[READY] editor theme=%s lang=%s tabs=%zu size=%dx%d phys=%dx%d scale=%u%% "
                   "sandbox=%d\n",
                   editor::EditorApp::theme_mode_name(ui::active_theme_mode()),
                   editor::current_locale(), eapp.tab_count(), win->width(), win->height(),
                   win->phys_width(), win->phys_height(), static_cast<unsigned>(sc),
                   eapp.config().is_sandboxed() ? 1 : 0);
            fflush(stdout);
        }
    };

    if (opts.verbose) {
        printf("[OK] editor: started (pid=%d)\n", static_cast<int>(getpid()));
        fflush(stdout);
    }

    int rc = app.run();

    if (sig_watch != 0) {
        app.loop().remove_fd(sig_watch);
    }
    if (sig_fd >= 0) {
        close(sig_fd);
    }
    eapp.shutdown();
    app.destroy_window(win);

    if (opts.verbose) {
        printf("[OK] editor: exiting (rc=%d)\n", rc);
        fflush(stdout);
    }
    return rc;
}
