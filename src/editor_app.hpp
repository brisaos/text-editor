#ifndef BRISA_EDITOR_APP_HPP
#define BRISA_EDITOR_APP_HPP

#include "base.hpp"
#include "buffer.hpp"
#include "config.hpp"
#include "editor_view.hpp"
#include "file_dialog.hpp"
#include "file_io.hpp"
#include "find_bar.hpp"
#include "loop.hpp"
#include "search.hpp"
#include "status_bar.hpp"
#include "syntax.hpp"
#include "tab_strip.hpp"
#include "theme.hpp"
#include "widget.hpp"
#include "widgets.hpp"

#include <stddef.h>
#include <stdint.h>

namespace editor {

struct DocumentTab {
    TextBuffer buffer;
    ui::String file_path;
    ui::String canonical_path;
    FileStamp disk_stamp;
    SyntaxMode syntax_mode = SyntaxMode::Plain;
    int32_t scroll_x = 0;
    int32_t scroll_y = 0;
    bool disk_change_dismissed = false;
    bool binary_banner_dismissed = false;
    bool latin1_banner_dismissed = false;
};

/* Multi-tab Fluent Brisa Notepad application shell coordinating chrome, modals, and live OS sync. */
class EditorApp {
  public:
    EditorApp();
    ~EditorApp();

    EditorApp(const EditorApp &) = delete;
    EditorApp &operator=(const EditorApp &) = delete;

    /* Initializes widget tree, MenuBar, callbacks, initial tab, and optional live OS sync. */
    void init(ui::EventLoop *loop = nullptr, bool enable_live_sync = true);
    void shutdown();

    EditorConfig &config() { return config_; }
    const EditorConfig &config() const { return config_; }
    ui::WidgetHost &host() { return host_; }
    EditorView *editor_view() const { return view_; }
    TabStrip *tab_strip() const { return tab_strip_; }
    FindBar *find_bar() const { return find_bar_; }
    StatusBar *status_bar() const { return status_bar_; }
    InfoBanner *info_banner() const { return info_banner_; }

    /* CLI theme/locale lock flags (prevents live-sync from overriding explicit CLI flags). */
    void set_cli_locks(bool lock_theme, bool lock_accent, bool lock_lang, bool lock_scale);

    /* Tab & document management. */
    size_t tab_count() const { return tabs_.size(); }
    int32_t active_tab_index() const { return active_tab_; }
    DocumentTab *active_tab() const;
    DocumentTab *tab_at(size_t index) const;

    int32_t new_tab();
    bool open_file(const char *path, size_t line_1based = 0, size_t col_1based = 0,
                   bool force_readonly = false);
    void switch_tab(int32_t index);
    void next_tab(int32_t delta = 1);
    void save_active_tab(bool force_save_as = false);
    void save_all_tabs();
    void reload_active_tab();
    void request_close_tab(int32_t index);

    /* Returns true if app can quit immediately; false if waiting on UnsavedDialog confirmation. */
    bool request_quit();

    /* Dialog & bar triggers. */
    void open_file_dialog();
    void open_save_as_dialog();
    void open_find(bool with_replace);
    void find_next();
    void find_prev();
    void replace_current();
    void replace_all();
    void open_goto_line();
    void toggle_word_wrap();
    void toggle_line_numbers();
    void toggle_syntax_highlighting();
    void toggle_monospace_font();
    void toggle_status_bar();
    void toggle_active_eol();
    void cycle_active_syntax();

    /* Window & OS lifecycle hooks. */
    void handle_resize(int32_t width, int32_t height);
    void handle_window_focus(bool focused);
    bool handle_global_key(const ui::KeyEvent &ev);
    void check_active_tab_disk_change();
    void refresh_locale();
    void apply_runtime_os_settings();
    ui::String window_title() const;

    /* Shared parsing helpers for CLI & runtime theme files. */
    static bool parse_theme_mode(const char *s, ui::ThemeMode *out);
    static const char *theme_mode_name(ui::ThemeMode mode);
    static bool parse_hex_color(const char *s, gfx::Color *out);

    /* Callbacks wired by main.cpp to ui::Window / ui::App. */
    ui::Callback<void()> on_request_quit;
    ui::Callback<void(const char *title)> on_title_changed;

  private:
    class RootShell;

    void build_menu_bar();
    void sync_tab_strip();
    void sync_status_bar();
    void sync_banner_for_active_tab();
    void sync_window_title();
    void sync_search_state(bool jump_if_needed);
    void save_tab_index(int32_t index, bool force_save_as, ui::Callback<void(bool)> done);
    void close_tab_immediate(int32_t index);
    void continue_quit_sequence();
    ui::String display_name_for(const DocumentTab &tab) const;
    ui::String initial_picker_dir() const;
    void start_live_sync();
    void stop_live_sync();
    void on_inotify_readable();

    EditorConfig config_;
    ui::EventLoop *loop_;
    ui::WidgetHost host_;

    RootShell *root_;
    TabStrip *tab_strip_;
    ui::MenuBar *menu_bar_;
    InfoBanner *info_banner_;
    FindBar *find_bar_;
    EditorView *view_;
    StatusBar *status_bar_;

    FilePickerDialog file_picker_;
    GoToLineDialog goto_dialog_;
    UnsavedDialog unsaved_dialog_;

    ui::Vec<DocumentTab *> tabs_;
    int32_t active_tab_;
    bool quitting_sequence_;
    ui::String last_search_query_;
    SearchOptions last_search_opts_;

    /* Runtime OS theme/locale sync via non-blocking inotify (~0% idle CPU). */
    bool cli_lock_theme_;
    bool cli_lock_accent_;
    bool cli_lock_lang_;
    bool cli_lock_scale_;
    ui::String runtime_dir_;
    int inotify_fd_;
    int inotify_wd_;
    uint64_t inotify_watch_id_;
};

} // namespace editor

#endif
