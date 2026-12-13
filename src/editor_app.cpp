#include "editor_app.hpp"

#include "a11y.hpp"
#include "i18n_local.hpp"

#include <errno.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <unistd.h>

namespace editor {

namespace {

const char *basename_of(const char *path) {
    if (!path || !path[0]) {
        return "";
    }
    const char *slash = strrchr(path, '/');
    return (slash && slash[1] != '\0') ? (slash + 1) : path;
}

ui::String dirname_of(const char *path) {
    if (!path || !path[0]) {
        return ui::String();
    }
    const char *slash = strrchr(path, '/');
    if (!slash) {
        return ui::String(".");
    }
    if (slash == path) {
        return ui::String("/");
    }
    return ui::String(path, static_cast<size_t>(slash - path));
}

ui::String canonicalize_path(const char *path) {
    if (!path || !path[0]) {
        return ui::String();
    }
    char resolved[PATH_MAX];
    if (realpath(path, resolved) != nullptr) {
        return ui::String(resolved);
    }
    return ui::String(path);
}

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

char *trim_inplace(char *s) {
    if (!s) return s;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' ||
                       s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
    return s;
}

} // namespace

/* Root vertical shell container that renders Mica backdrop behind top chrome. */
class EditorApp::RootShell : public ui::Widget {
  public:
    TabStrip *tabs = nullptr;
    ui::MenuBar *menubar = nullptr;
    InfoBanner *banner = nullptr;
    FindBar *find_bar = nullptr;
    EditorView *view = nullptr;
    StatusBar *status_bar = nullptr;

    ui::Size measure(ui::Size available) override {
        measured_size_ = available;
        return measured_size_;
    }

    void arrange(gfx::Rect bounds) override {
        Widget::arrange(bounds);
        int32_t y = bounds.y;
        int32_t w = bounds.w;
        int32_t bottom = bounds.y + bounds.h;

        if (tabs && tabs->visible()) {
            int32_t h = TabStrip::STRIP_HEIGHT;
            tabs->arrange(gfx::Rect{bounds.x, y, w, h});
            y += h;
        }
        if (menubar && menubar->visible()) {
            int32_t h = 30;
            menubar->arrange(gfx::Rect{bounds.x, y, w, h});
            y += h;
        }
        if (banner && banner->visible()) {
            int32_t h = banner->measure(ui::Size{w, bottom - y}).h;
            banner->arrange(gfx::Rect{bounds.x, y, w, h});
            y += h;
        }
        if (find_bar && find_bar->visible()) {
            int32_t h = find_bar->measure(ui::Size{w, bottom - y}).h;
            find_bar->arrange(gfx::Rect{bounds.x, y, w, h});
            y += h;
        }

        int32_t status_h = 0;
        if (status_bar && status_bar->visible()) {
            status_h = StatusBar::BAR_HEIGHT;
            status_bar->arrange(gfx::Rect{bounds.x, bottom - status_h, w, status_h});
        }
        if (view) {
            int32_t vh = ui::max<int32_t>(0, (bottom - status_h) - y);
            view->arrange(gfx::Rect{bounds.x, y, w, vh});
        }
    }

    void paint(ui::PaintContext &ctx) override {
        const ui::ThemeTokens &t = ui::active_theme();
        ui::draw_mica_backdrop(ctx.canvas(), ctx.to_phys_rect(bounds_), t);
        if (menubar && menubar->visible()) {
            ctx.fill_rect(menubar->bounds(), t.layer_bg);
            ctx.fill_rect(gfx::Rect{menubar->bounds().x,
                                    menubar->bounds().y + menubar->bounds().h - 1,
                                    menubar->bounds().w, 1},
                          t.divider);
        }
        paint_children(ctx);
    }
};

/* ---------------- Static Parsing Helpers ---------------- */

bool EditorApp::parse_theme_mode(const char *s, ui::ThemeMode *out) {
    if (!s || !out) {
        return false;
    }
    if (strcmp(s, "light") == 0 || strcmp(s, "Light") == 0) {
        *out = ui::ThemeMode::Light;
        return true;
    }
    if (strcmp(s, "dark") == 0 || strcmp(s, "Dark") == 0) {
        *out = ui::ThemeMode::Dark;
        return true;
    }
    if (strcmp(s, "hc") == 0 || strcmp(s, "high-contrast") == 0 ||
        strcmp(s, "high_contrast") == 0 || strcmp(s, "HighContrast") == 0) {
        *out = ui::ThemeMode::HighContrast;
        return true;
    }
    return false;
}

const char *EditorApp::theme_mode_name(ui::ThemeMode mode) {
    switch (mode) {
    case ui::ThemeMode::Dark:
        return "dark";
    case ui::ThemeMode::HighContrast:
        return "hc";
    case ui::ThemeMode::Light:
    default:
        return "light";
    }
}

bool EditorApp::parse_hex_color(const char *s, gfx::Color *out) {
    if (!s || !out) {
        return false;
    }
    if (*s == '#') {
        s++;
    }
    if (strlen(s) != 6) {
        return false;
    }
    int d[6];
    for (int i = 0; i < 6; i++) {
        d[i] = hex_digit(s[i]);
        if (d[i] < 0) {
            return false;
        }
    }
    *out = gfx::Color::rgb(static_cast<uint8_t>((d[0] << 4) | d[1]),
                           static_cast<uint8_t>((d[2] << 4) | d[3]),
                           static_cast<uint8_t>((d[4] << 4) | d[5]));
    return true;
}

/* ---------------- EditorApp Lifecycle ---------------- */

EditorApp::EditorApp()
    : loop_(nullptr), root_(nullptr), tab_strip_(nullptr), menu_bar_(nullptr),
      info_banner_(nullptr), find_bar_(nullptr), view_(nullptr), status_bar_(nullptr),
      active_tab_(-1), quitting_sequence_(false), cli_lock_theme_(false), cli_lock_accent_(false),
      cli_lock_lang_(false), cli_lock_scale_(false), inotify_fd_(-1), inotify_wd_(-1),
      inotify_watch_id_(0) {
    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (rt && rt[0] == '/') {
        runtime_dir_ = rt;
    }
}

EditorApp::~EditorApp() {
    shutdown();
    for (size_t i = 0; i < tabs_.size(); i++) {
        delete tabs_[i];
    }
    tabs_.clear();
}

void EditorApp::set_cli_locks(bool lock_theme, bool lock_accent, bool lock_lang, bool lock_scale) {
    cli_lock_theme_ = lock_theme;
    cli_lock_accent_ = lock_accent;
    cli_lock_lang_ = lock_lang;
    cli_lock_scale_ = lock_scale;
}

void EditorApp::init(ui::EventLoop *loop, bool enable_live_sync) {
    loop_ = loop;

    root_ = new RootShell();
    tab_strip_ = new TabStrip();
    menu_bar_ = new ui::MenuBar();
    info_banner_ = new InfoBanner();
    find_bar_ = new FindBar();
    view_ = new EditorView();
    status_bar_ = new StatusBar();

    root_->tabs = tab_strip_;
    root_->menubar = menu_bar_;
    root_->banner = info_banner_;
    root_->find_bar = find_bar_;
    root_->view = view_;
    root_->status_bar = status_bar_;

    root_->add_child(tab_strip_);
    root_->add_child(menu_bar_);
    root_->add_child(info_banner_);
    root_->add_child(find_bar_);
    root_->add_child(view_);
    root_->add_child(status_bar_);

    host_.set_root(root_, true);

    /* Apply persisted EditorConfig preferences to EditorView and StatusBar. */
    view_->set_event_loop(loop_);
    view_->set_word_wrap(config_.word_wrap());
    view_->set_show_line_numbers(config_.line_numbers());
    view_->set_syntax_highlighting(config_.syntax_highlighting());
    view_->set_use_monospace(config_.use_monospace());
    view_->set_insert_spaces(config_.insert_spaces());
    view_->set_tab_width(config_.tab_width());
    view_->set_zoom_percent(config_.zoom_percent());
    status_bar_->set_visible(config_.status_bar());

    if (config_.is_sandboxed()) {
        file_picker_.set_sandbox_dir(config_.sandbox_dir().c_str());
    }

    /* Wire TabStrip callbacks. */
    tab_strip_->on_select = [this](int32_t idx) { switch_tab(idx); };
    tab_strip_->on_close = [this](int32_t idx) { request_close_tab(idx); };
    tab_strip_->on_new_tab = [this]() { new_tab(); };

    /* Wire EditorView callbacks. */
    view_->on_document_changed = [this]() {
        status_bar_->clear_notice();
        sync_tab_strip();
        sync_status_bar();
        sync_window_title();
        if (find_bar_->is_open()) {
            sync_search_state(false);
        }
    };
    view_->on_caret_changed = [this]() {
        sync_status_bar();
        if (find_bar_->is_open()) {
            sync_search_state(false);
        }
    };
    view_->on_zoom_changed = [this](int32_t z) {
        config_.set_zoom_percent(z);
        sync_status_bar();
    };
    view_->on_word_wrap_changed = [this](bool wrap) {
        config_.set_word_wrap(wrap);
        build_menu_bar();
    };
    view_->on_line_numbers_changed = [this](bool show) {
        config_.set_line_numbers(show);
        build_menu_bar();
    };
    view_->on_readonly_blocked = [this]() {
        status_bar_->set_notice(tr("editor.notice.readonly"), true);
    };

    /* Wire FindBar callbacks. */
    find_bar_->on_query_changed = [this]() {
        last_search_query_ = find_bar_->query();
        last_search_opts_ = find_bar_->options();
        sync_search_state(true);
    };
    find_bar_->on_find_next = [this]() { find_next(); };
    find_bar_->on_find_prev = [this]() { find_prev(); };
    find_bar_->on_replace = [this]() { replace_current(); };
    find_bar_->on_replace_all = [this]() { replace_all(); };
    find_bar_->on_close = [this]() {
        view_->clear_search_highlight();
        host_.mark_layout_dirty();
        host_.set_focus(view_, false);
    };

    /* Wire StatusBar clickable pills. */
    status_bar_->on_cursor_click = [this]() { open_goto_line(); };
    status_bar_->on_zoom_click = [this]() { view_->zoom_reset(); };
    status_bar_->on_eol_click = [this]() { toggle_active_eol(); };
    status_bar_->on_syntax_click = [this]() { cycle_active_syntax(); };

    /* Wire InfoBanner dismissal. */
    info_banner_->on_dismiss = [this]() {
        DocumentTab *tab = active_tab();
        if (tab) {
            if (tab->buffer.encoding() == Encoding::BinaryReadOnly) {
                tab->binary_banner_dismissed = true;
            } else if (tab->buffer.encoding() == Encoding::Latin1Lossy) {
                tab->latin1_banner_dismissed = true;
            } else {
                tab->disk_change_dismissed = true;
            }
        }
        host_.mark_layout_dirty();
    };

    build_menu_bar();

    if (tabs_.empty()) {
        new_tab();
    }

    if (enable_live_sync) {
        apply_runtime_os_settings();
        start_live_sync();
    }
}

void EditorApp::shutdown() {
    stop_live_sync();
    if (view_) {
        view_->set_event_loop(nullptr);
    }
    file_picker_.close();
    goto_dialog_.close();
    unsaved_dialog_.close(UnsavedChoice::Cancel);
    config_.save();
}

void EditorApp::build_menu_bar() {
    if (!root_ || !menu_bar_) {
        return;
    }
    /* Replace MenuBar cleanly so updated localized titles and checkmarks rebuild atomically. */
    root_->remove_child(menu_bar_);
    delete menu_bar_;
    menu_bar_ = new ui::MenuBar();
    root_->menubar = menu_bar_;
    root_->insert_child(1, menu_bar_);

    int32_t m_file = menu_bar_->add_menu(tr("editor.menu.file"));
    menu_bar_->add_menu_item(
        m_file, ui::MenuItem::action(tr("editor.file.new_tab"), [this]() { new_tab(); }, "Ctrl+N"));
    menu_bar_->add_menu_item(m_file, ui::MenuItem::action(
                                         tr("editor.file.open"), [this]() { open_file_dialog(); },
                                         "Ctrl+O"));
    menu_bar_->add_menu_item(m_file, ui::MenuItem::sep());
    menu_bar_->add_menu_item(m_file, ui::MenuItem::action(
                                         tr("editor.file.save"),
                                         [this]() { save_active_tab(false); }, "Ctrl+S"));
    menu_bar_->add_menu_item(m_file, ui::MenuItem::action(
                                         tr("editor.file.save_as"),
                                         [this]() { save_active_tab(true); }, "Ctrl+Shift+S"));
    menu_bar_->add_menu_item(m_file, ui::MenuItem::action(
                                         tr("editor.file.save_all"), [this]() { save_all_tabs(); },
                                         "Ctrl+Alt+S"));
    menu_bar_->add_menu_item(m_file, ui::MenuItem::action(
                                         tr("editor.file.reload"), [this]() { reload_active_tab(); },
                                         "Ctrl+R"));
    menu_bar_->add_menu_item(m_file, ui::MenuItem::sep());

    const ui::Vec<ui::String> &recents = config_.recent_files();
    if (!recents.empty()) {
        size_t shown = ui::min<size_t>(recents.size(), 5u);
        for (size_t i = 0; i < shown; i++) {
            ui::String path = recents[i];
            const char *name = basename_of(path.c_str());
            menu_bar_->add_menu_item(
                m_file, ui::MenuItem::action(name, [this, path]() { open_file(path.c_str()); }));
        }
        menu_bar_->add_menu_item(m_file, ui::MenuItem::sep());
    }

    menu_bar_->add_menu_item(m_file, ui::MenuItem::action(
                                         tr("editor.file.close_tab"),
                                         [this]() { request_close_tab(active_tab_); }, "Ctrl+W"));
    menu_bar_->add_menu_item(m_file, ui::MenuItem::action(
                                         tr("editor.file.exit"), [this]() { request_quit(); },
                                         "Alt+F4"));

    int32_t m_edit = menu_bar_->add_menu(tr("editor.menu.edit"));
    menu_bar_->add_menu_item(
        m_edit, ui::MenuItem::action(tr("editor.edit.undo"), [this]() { view_->undo(); }, "Ctrl+Z"));
    menu_bar_->add_menu_item(
        m_edit, ui::MenuItem::action(tr("editor.edit.redo"), [this]() { view_->redo(); }, "Ctrl+Y"));
    menu_bar_->add_menu_item(m_edit, ui::MenuItem::sep());
    menu_bar_->add_menu_item(
        m_edit, ui::MenuItem::action(tr("editor.edit.cut"), [this]() { view_->cut(); }, "Ctrl+X"));
    menu_bar_->add_menu_item(
        m_edit, ui::MenuItem::action(tr("editor.edit.copy"), [this]() { view_->copy(); }, "Ctrl+C"));
    menu_bar_->add_menu_item(
        m_edit,
        ui::MenuItem::action(tr("editor.edit.paste"), [this]() { view_->paste(); }, "Ctrl+V"));
    menu_bar_->add_menu_item(m_edit, ui::MenuItem::action(
                                         tr("editor.edit.select_all"),
                                         [this]() { view_->select_all(); }, "Ctrl+A"));
    menu_bar_->add_menu_item(m_edit, ui::MenuItem::sep());
    menu_bar_->add_menu_item(m_edit, ui::MenuItem::action(
                                         tr("editor.edit.find"), [this]() { open_find(false); },
                                         "Ctrl+F"));
    menu_bar_->add_menu_item(m_edit, ui::MenuItem::action(
                                         tr("editor.edit.replace"), [this]() { open_find(true); },
                                         "Ctrl+H"));
    menu_bar_->add_menu_item(m_edit, ui::MenuItem::action(
                                         tr("editor.edit.goto_line"),
                                         [this]() { open_goto_line(); }, "Ctrl+G"));
    menu_bar_->add_menu_item(m_edit, ui::MenuItem::action(
                                         tr("editor.edit.insert_time_date"),
                                         [this]() { view_->insert_timestamp(); }, "F5"));

    auto check_label = [](bool on, const char *key) -> ui::String {
        return ui::String::format("%s %s", on ? "[x]" : "[ ]", tr(key));
    };

    int32_t m_view = menu_bar_->add_menu(tr("editor.menu.view"));
    menu_bar_->add_menu_item(
        m_view, ui::MenuItem::action(check_label(view_->word_wrap(), "editor.view.word_wrap").c_str(),
                                     [this]() { toggle_word_wrap(); }, "Alt+Z"));
    menu_bar_->add_menu_item(
        m_view,
        ui::MenuItem::action(check_label(view_->show_line_numbers(), "editor.view.line_numbers").c_str(),
                             [this]() { toggle_line_numbers(); }, "Ctrl+Shift+L"));
    menu_bar_->add_menu_item(
        m_view,
        ui::MenuItem::action(check_label(view_->syntax_highlighting(), "editor.view.syntax").c_str(),
                             [this]() { toggle_syntax_highlighting(); }));
    menu_bar_->add_menu_item(
        m_view,
        ui::MenuItem::action(
            check_label(view_->use_monospace(), "editor.view.font_mono").c_str(),
            [this]() { toggle_monospace_font(); }));
    menu_bar_->add_menu_item(
        m_view,
        ui::MenuItem::action(
            check_label(status_bar_->visible(), "editor.view.status_bar").c_str(),
            [this]() { toggle_status_bar(); }));
    menu_bar_->add_menu_item(m_view, ui::MenuItem::sep());
    menu_bar_->add_menu_item(m_view, ui::MenuItem::action(
                                         tr("editor.view.zoom_in"), [this]() { view_->zoom_in(); },
                                         "Ctrl++"));
    menu_bar_->add_menu_item(m_view, ui::MenuItem::action(
                                         tr("editor.view.zoom_out"),
                                         [this]() { view_->zoom_out(); }, "Ctrl+-"));
    menu_bar_->add_menu_item(m_view, ui::MenuItem::action(
                                         tr("editor.view.zoom_reset"),
                                         [this]() { view_->zoom_reset(); }, "Ctrl+0"));

    host_.mark_layout_dirty();
}

DocumentTab *EditorApp::active_tab() const {
    if (active_tab_ < 0 || static_cast<size_t>(active_tab_) >= tabs_.size()) {
        return nullptr;
    }
    return tabs_[static_cast<size_t>(active_tab_)];
}

DocumentTab *EditorApp::tab_at(size_t index) const {
    return (index < tabs_.size()) ? tabs_[index] : nullptr;
}

ui::String EditorApp::display_name_for(const DocumentTab &tab) const {
    if (!tab.file_path.empty()) {
        return ui::String(basename_of(tab.file_path.c_str()));
    }
    return ui::String(tr("editor.app.untitled"));
}

ui::String EditorApp::initial_picker_dir() const {
    DocumentTab *tab = active_tab();
    if (tab && !tab->file_path.empty()) {
        ui::String dir = dirname_of(tab->file_path.c_str());
        if (!dir.empty()) {
            return dir;
        }
    }
    return config_.default_open_dir();
}

void EditorApp::sync_tab_strip() {
    if (!tab_strip_) {
        return;
    }
    ui::Vec<TabStripItem> items;
    items.reserve(tabs_.size());
    for (size_t i = 0; i < tabs_.size(); i++) {
        const DocumentTab *t = tabs_[i];
        TabStripItem item;
        item.title = display_name_for(*t);
        item.tooltip = !t->file_path.empty() ? t->file_path : item.title;
        item.dirty = t->buffer.is_dirty();
        item.read_only = t->buffer.read_only();
        items.push_back(ui::move(item));
    }
    tab_strip_->set_tabs(items, active_tab_);
}

void EditorApp::sync_status_bar() {
    if (!status_bar_ || !view_) {
        return;
    }
    DocumentTab *tab = active_tab();
    if (!tab) {
        return;
    }
    LineCol lc = tab->buffer.line_col_from_offset(tab->buffer.caret());
    StatusInfo info;
    info.line = lc.line + 1;
    info.column = lc.col_chars + 1;
    info.selection_chars = tab->buffer.has_selection() ? tab->buffer.selection_length_chars() : 0u;
    info.total_lines = tab->buffer.line_count();
    info.total_bytes = tab->buffer.size();
    info.zoom_percent = view_->zoom_percent();
    info.eol_style = tab->buffer.eol_style();
    info.encoding = tab->buffer.encoding();
    info.syntax_mode = tab->syntax_mode;
    info.read_only = tab->buffer.read_only();
    status_bar_->set_info(info);
}

void EditorApp::sync_banner_for_active_tab() {
    if (!info_banner_) {
        return;
    }
    DocumentTab *tab = active_tab();
    if (!tab) {
        info_banner_->hide();
        return;
    }
    if (tab->buffer.encoding() == Encoding::BinaryReadOnly && !tab->binary_banner_dismissed) {
        info_banner_->show(InfoBannerKind::Warning, tr("editor.banner.binary_readonly"));
        host_.mark_layout_dirty();
        return;
    }
    if (tab->buffer.encoding() == Encoding::Latin1Lossy && !tab->latin1_banner_dismissed) {
        info_banner_->show(InfoBannerKind::Warning, tr("editor.banner.latin1_warning"));
        host_.mark_layout_dirty();
        return;
    }
    info_banner_->hide();
    host_.mark_layout_dirty();
}

ui::String EditorApp::window_title() const {
    DocumentTab *tab = active_tab();
    if (!tab) {
        return ui::String(tr("editor.app.name"));
    }
    ui::String name = display_name_for(*tab);
    return ui::String::format("%s%s - %s", tab->buffer.is_dirty() ? "* " : "", name.c_str(),
                              tr("editor.app.name"));
}

void EditorApp::sync_window_title() {
    if (on_title_changed) {
        ui::String title = window_title();
        on_title_changed(title.c_str());
    }
}

/* ---------------- Tab Operations ---------------- */

int32_t EditorApp::new_tab() {
    DocumentTab *prev = active_tab();
    if (prev && view_) {
        prev->scroll_x = view_->scroll_x();
        prev->scroll_y = view_->scroll_y();
    }
    DocumentTab *tab = new DocumentTab();
    tabs_.push_back(tab);
    int32_t idx = static_cast<int32_t>(tabs_.size()) - 1;
    switch_tab(idx);
    return idx;
}

void EditorApp::switch_tab(int32_t index) {
    if (tabs_.empty()) {
        active_tab_ = -1;
        if (view_) view_->set_document(nullptr);
        return;
    }
    int32_t clamped = ui::clamp<int32_t>(index, 0, static_cast<int32_t>(tabs_.size()) - 1);
    DocumentTab *prev = active_tab();
    if (prev && view_ && clamped != active_tab_) {
        prev->scroll_x = view_->scroll_x();
        prev->scroll_y = view_->scroll_y();
    }

    active_tab_ = clamped;
    DocumentTab *cur = active_tab();
    if (view_ && cur) {
        view_->set_document(&cur->buffer);
        view_->set_syntax_mode(cur->syntax_mode);
        view_->set_scroll(cur->scroll_x, cur->scroll_y);
        if (find_bar_) {
            find_bar_->set_read_only(cur->buffer.read_only());
        }
        host_.set_focus(view_, false);
    }

    sync_tab_strip();
    sync_status_bar();
    sync_banner_for_active_tab();
    check_active_tab_disk_change();
    sync_window_title();
    if (find_bar_ && find_bar_->is_open()) {
        sync_search_state(false);
    }
}

void EditorApp::next_tab(int32_t delta) {
    if (tabs_.size() <= 1) {
        return;
    }
    int32_t n = static_cast<int32_t>(tabs_.size());
    int32_t next = ((active_tab_ + delta) % n + n) % n;
    switch_tab(next);
}

bool EditorApp::open_file(const char *path, size_t line_1based, size_t col_1based,
                          bool force_readonly) {
    if (!path || !path[0]) {
        return false;
    }
    ui::String canon = canonicalize_path(path);

    /* Deduplicate: activate already-open tab if the same canonical file is open. */
    for (size_t i = 0; i < tabs_.size(); i++) {
        if ((!tabs_[i]->canonical_path.empty() && tabs_[i]->canonical_path == canon) ||
            (!tabs_[i]->file_path.empty() && tabs_[i]->file_path == path)) {
            switch_tab(static_cast<int32_t>(i));
            if (line_1based > 0) {
                size_t l0 = line_1based - 1;
                size_t c0 = (col_1based > 0) ? (col_1based - 1) : 0u;
                tabs_[i]->buffer.set_caret(tabs_[i]->buffer.offset_from_line_col(l0, c0), false);
                view_->center_caret_in_view();
                sync_status_bar();
            }
            return true;
        }
    }

    /* Reuse the single blank untitled tab if present; otherwise open a new tab. */
    DocumentTab *target = nullptr;
    int32_t target_idx = -1;
    if (tabs_.size() == 1 && tabs_[0]->file_path.empty() && tabs_[0]->buffer.empty() &&
        !tabs_[0]->buffer.is_dirty()) {
        target = tabs_[0];
        target_idx = 0;
    } else {
        target = new DocumentTab();
        tabs_.push_back(target);
        target_idx = static_cast<int32_t>(tabs_.size()) - 1;
    }

    FileLoadResult res = load_file_into_buffer(path, &target->buffer);
    if (!res.ok && !res.not_found) {
        if (target_idx == static_cast<int32_t>(tabs_.size()) - 1 && tabs_.size() > 1) {
            delete tabs_.back();
            tabs_.pop_back();
        }
        ui::String err = tr_fmt("editor.notice.open_failed", basename_of(path),
                                res.error_message.c_str());
        status_bar_->set_notice(err.c_str(), true);
        return false;
    }

    target->file_path = path;
    target->canonical_path = canon;
    target->disk_stamp = res.stamp;
    target->disk_change_dismissed = false;
    target->binary_banner_dismissed = false;
    target->latin1_banner_dismissed = false;

    if (res.not_found) {
        target->buffer.set_text("", 0, true);
        target->buffer.set_read_only(force_readonly);
        target->syntax_mode = detect_syntax_mode(path, nullptr);
    } else {
        if (force_readonly) {
            target->buffer.set_read_only(true);
        }
        ui::String first_line = target->buffer.line_text(0);
        target->syntax_mode = detect_syntax_mode(path, first_line.c_str());
        config_.add_recent_file(canon.c_str());
        config_.save();
        build_menu_bar();
    }

    switch_tab(target_idx);
    if (line_1based > 0) {
        size_t l0 = line_1based - 1;
        size_t c0 = (col_1based > 0) ? (col_1based - 1) : 0u;
        target->buffer.set_caret(target->buffer.offset_from_line_col(l0, c0), false);
        view_->center_caret_in_view();
        sync_status_bar();
    }
    return true;
}

void EditorApp::save_tab_index(int32_t index, bool force_save_as, ui::Callback<void(bool)> done) {
    if (index < 0 || static_cast<size_t>(index) >= tabs_.size()) {
        if (done) done(false);
        return;
    }
    DocumentTab *tab = tabs_[static_cast<size_t>(index)];
    if (tab->buffer.read_only() && !force_save_as) {
        status_bar_->set_notice(tr("editor.notice.readonly"), true);
        if (done) done(false);
        return;
    }
    if (force_save_as || tab->file_path.empty()) {
        ui::String init_dir = initial_picker_dir();
        ui::String init_name =
            !tab->file_path.empty() ? ui::String(basename_of(tab->file_path.c_str()))
                                    : ui::String("untitled.txt");
        file_picker_.show(&host_, FilePickerMode::SaveAs, init_dir.c_str(), init_name.c_str(),
                          [this, index, done](const ui::String &chosen) {
                              if (index < 0 || static_cast<size_t>(index) >= tabs_.size()) {
                                  if (done) done(false);
                                  return;
                              }
                              DocumentTab *t = tabs_[static_cast<size_t>(index)];
                              t->file_path = chosen;
                              t->canonical_path = canonicalize_path(chosen.c_str());
                              if (t->buffer.encoding() == Encoding::Latin1Lossy) {
                                  t->buffer.set_encoding(Encoding::Utf8);
                              }
                              t->buffer.set_read_only(false);
                              ui::String fl = t->buffer.line_text(0);
                              t->syntax_mode = detect_syntax_mode(chosen.c_str(), fl.c_str());
                              save_tab_index(index, false, done);
                          });
        return;
    }

    FileSaveResult res = save_buffer_to_file(tab->file_path.c_str(), tab->buffer);
    if (!res.ok) {
        ui::String err = tr_fmt("editor.notice.save_failed", basename_of(tab->file_path.c_str()),
                                res.error_message.c_str());
        status_bar_->set_notice(err.c_str(), true);
        if (done) done(false);
        return;
    }

    tab->buffer.mark_saved();
    tab->disk_stamp = res.stamp;
    tab->canonical_path = canonicalize_path(tab->file_path.c_str());
    tab->disk_change_dismissed = false;
    config_.add_recent_file(tab->canonical_path.c_str());
    config_.save();

    if (index == active_tab_ && view_) {
        view_->set_syntax_mode(tab->syntax_mode);
    }
    build_menu_bar();
    sync_tab_strip();
    sync_status_bar();
    sync_banner_for_active_tab();
    sync_window_title();
    ui::String msg = tr_fmt("editor.notice.saved", basename_of(tab->file_path.c_str()));
    status_bar_->set_notice(msg.c_str(), false);
    if (done) done(true);
}

void EditorApp::save_active_tab(bool force_save_as) {
    save_tab_index(active_tab_, force_save_as, nullptr);
}

void EditorApp::save_all_tabs() {
    for (size_t i = 0; i < tabs_.size(); i++) {
        if (tabs_[i]->buffer.is_dirty() && !tabs_[i]->file_path.empty() &&
            !tabs_[i]->buffer.read_only()) {
            save_tab_index(static_cast<int32_t>(i), false, nullptr);
        }
    }
}

void EditorApp::reload_active_tab() {
    DocumentTab *tab = active_tab();
    if (!tab || tab->file_path.empty()) {
        return;
    }
    size_t prev_line = tab->buffer.line_from_offset(tab->buffer.caret());
    FileLoadResult res = load_file_into_buffer(tab->file_path.c_str(), &tab->buffer);
    if (!res.ok) {
        ui::String err = tr_fmt("editor.notice.open_failed", basename_of(tab->file_path.c_str()),
                                res.error_message.c_str());
        status_bar_->set_notice(err.c_str(), true);
        return;
    }
    tab->disk_stamp = res.stamp;
    tab->disk_change_dismissed = false;
    tab->buffer.set_caret(tab->buffer.offset_from_line_col(prev_line, 0), false);
    view_->set_document(&tab->buffer);
    view_->center_caret_in_view();
    sync_tab_strip();
    sync_status_bar();
    sync_banner_for_active_tab();
    sync_window_title();
    ui::String msg = tr_fmt("editor.notice.reloaded", basename_of(tab->file_path.c_str()));
    status_bar_->set_notice(msg.c_str(), false);
}

void EditorApp::close_tab_immediate(int32_t index) {
    if (index < 0 || static_cast<size_t>(index) >= tabs_.size()) {
        return;
    }
    DocumentTab *victim = tabs_[static_cast<size_t>(index)];
    tabs_.erase(static_cast<size_t>(index));
    delete victim;

    if (tabs_.empty()) {
        active_tab_ = -1;
        if (quitting_sequence_) {
            config_.save();
            if (on_request_quit) on_request_quit();
            return;
        }
        new_tab();
        return;
    }
    int32_t next_idx = ui::min<int32_t>(index, static_cast<int32_t>(tabs_.size()) - 1);
    active_tab_ = -1;
    switch_tab(next_idx);
}

void EditorApp::request_close_tab(int32_t index) {
    if (index < 0 || static_cast<size_t>(index) >= tabs_.size()) {
        return;
    }
    DocumentTab *tab = tabs_[static_cast<size_t>(index)];
    if (!tab->buffer.is_dirty()) {
        close_tab_immediate(index);
        return;
    }
    switch_tab(index);
    ui::String name = display_name_for(*tab);
    unsaved_dialog_.show(&host_, name.c_str(), [this, index](UnsavedChoice ch) {
        if (ch == UnsavedChoice::Cancel) {
            return;
        }
        if (ch == UnsavedChoice::DontSave) {
            close_tab_immediate(index);
            return;
        }
        save_tab_index(index, false, [this, index](bool saved) {
            if (saved) {
                close_tab_immediate(index);
            }
        });
    });
}

void EditorApp::continue_quit_sequence() {
    for (size_t i = 0; i < tabs_.size(); i++) {
        if (tabs_[i]->buffer.is_dirty()) {
            int32_t idx = static_cast<int32_t>(i);
            switch_tab(idx);
            ui::String name = display_name_for(*tabs_[i]);
            unsaved_dialog_.show(&host_, name.c_str(), [this, idx](UnsavedChoice ch) {
                if (ch == UnsavedChoice::Cancel) {
                    quitting_sequence_ = false;
                    return;
                }
                if (ch == UnsavedChoice::DontSave) {
                    tabs_[static_cast<size_t>(idx)]->buffer.mark_saved();
                    continue_quit_sequence();
                    return;
                }
                save_tab_index(idx, false, [this](bool saved) {
                    if (saved) {
                        continue_quit_sequence();
                    } else {
                        quitting_sequence_ = false;
                    }
                });
            });
            return;
        }
    }
    quitting_sequence_ = false;
    config_.save();
    if (on_request_quit) {
        on_request_quit();
    }
}

bool EditorApp::request_quit() {
    for (size_t i = 0; i < tabs_.size(); i++) {
        if (tabs_[i]->buffer.is_dirty()) {
            quitting_sequence_ = true;
            continue_quit_sequence();
            return false;
        }
    }
    config_.save();
    if (on_request_quit) {
        on_request_quit();
    }
    return true;
}

/* ---------------- Search, Modals & View Toggles ---------------- */

void EditorApp::open_file_dialog() {
    ui::String dir = initial_picker_dir();
    file_picker_.show(&host_, FilePickerMode::Open, dir.c_str(), "",
                      [this](const ui::String &chosen) { open_file(chosen.c_str()); });
}

void EditorApp::open_save_as_dialog() {
    save_active_tab(true);
}

void EditorApp::open_find(bool with_replace) {
    DocumentTab *tab = active_tab();
    ui::String prefill;
    if (tab && tab->buffer.has_selection()) {
        ui::String sel = tab->buffer.selected_text();
        if (sel.size() <= 128 && sel.find("\n") == ui::String::NPOS) {
            prefill = ui::move(sel);
        }
    }
    find_bar_->set_read_only(tab ? tab->buffer.read_only() : false);
    find_bar_->open(with_replace, prefill.empty() ? nullptr : prefill.c_str());
    host_.mark_layout_dirty();
}

void EditorApp::sync_search_state(bool jump_if_needed) {
    DocumentTab *tab = active_tab();
    if (!tab || !view_ || !find_bar_) {
        return;
    }
    const ui::String &q = find_bar_->query();
    SearchOptions opts = find_bar_->options();
    view_->set_search_highlight(q.c_str(), opts);

    if (jump_if_needed && !q.empty()) {
        SearchMatch m;
        size_t start = tab->buffer.sel_start();
        if (SearchEngine::find_next(tab->buffer, q.c_str(), start, opts, &m)) {
            tab->buffer.set_selection(m.start, m.end);
            view_->ensure_caret_visible();
            sync_status_bar();
        }
    }
    MatchSummary sum = SearchEngine::summarize_matches(
        tab->buffer, q.c_str(), tab->buffer.sel_start(), tab->buffer.sel_end(), opts);
    find_bar_->set_match_summary(sum);
}

void EditorApp::find_next() {
    DocumentTab *tab = active_tab();
    if (!tab || !view_) {
        return;
    }
    const ui::String &q = find_bar_->is_open() ? find_bar_->query() : last_search_query_;
    SearchOptions opts = find_bar_->is_open() ? find_bar_->options() : last_search_opts_;
    if (q.empty()) {
        open_find(false);
        return;
    }
    SearchMatch m;
    if (SearchEngine::find_next(tab->buffer, q.c_str(), tab->buffer.sel_end(), opts, &m)) {
        tab->buffer.set_selection(m.start, m.end);
        view_->center_caret_in_view();
        sync_status_bar();
    }
    if (find_bar_->is_open()) {
        MatchSummary sum = SearchEngine::summarize_matches(
            tab->buffer, q.c_str(), tab->buffer.sel_start(), tab->buffer.sel_end(), opts);
        find_bar_->set_match_summary(sum);
    }
}

void EditorApp::find_prev() {
    DocumentTab *tab = active_tab();
    if (!tab || !view_) {
        return;
    }
    const ui::String &q = find_bar_->is_open() ? find_bar_->query() : last_search_query_;
    SearchOptions opts = find_bar_->is_open() ? find_bar_->options() : last_search_opts_;
    if (q.empty()) {
        open_find(false);
        return;
    }
    SearchMatch m;
    if (SearchEngine::find_prev(tab->buffer, q.c_str(), tab->buffer.sel_start(), opts, &m)) {
        tab->buffer.set_selection(m.start, m.end);
        view_->center_caret_in_view();
        sync_status_bar();
    }
    if (find_bar_->is_open()) {
        MatchSummary sum = SearchEngine::summarize_matches(
            tab->buffer, q.c_str(), tab->buffer.sel_start(), tab->buffer.sel_end(), opts);
        find_bar_->set_match_summary(sum);
    }
}

void EditorApp::replace_current() {
    DocumentTab *tab = active_tab();
    if (!tab || !view_ || !find_bar_) {
        return;
    }
    if (tab->buffer.read_only()) {
        status_bar_->set_notice(tr("editor.notice.readonly"), true);
        return;
    }
    const ui::String &q = find_bar_->query();
    const ui::String &r = find_bar_->replacement();
    SearchOptions opts = find_bar_->options();
    if (q.empty()) {
        return;
    }
    if (!SearchEngine::replace_current(&tab->buffer, q.c_str(), r.c_str(), opts)) {
        find_next();
        return;
    }
    view_->center_caret_in_view();
    sync_tab_strip();
    sync_status_bar();
    sync_window_title();
    sync_search_state(false);
}

void EditorApp::replace_all() {
    DocumentTab *tab = active_tab();
    if (!tab || !view_ || !find_bar_) {
        return;
    }
    if (tab->buffer.read_only()) {
        status_bar_->set_notice(tr("editor.notice.readonly"), true);
        return;
    }
    const ui::String &q = find_bar_->query();
    const ui::String &r = find_bar_->replacement();
    SearchOptions opts = find_bar_->options();
    if (q.empty()) {
        return;
    }
    size_t count = SearchEngine::replace_all(&tab->buffer, q.c_str(), r.c_str(), opts);
    if (count > 0) {
        view_->ensure_caret_visible();
        view_->invalidate();
        sync_tab_strip();
        sync_status_bar();
        sync_window_title();
        sync_search_state(false);
        if (count == 1u) {
            status_bar_->set_notice(tr("editor.find.replaced_one"), false);
        } else {
            char nbuf[32];
            snprintf(nbuf, sizeof(nbuf), "%zu", count);
            ui::String msg = tr_fmt("editor.find.replaced_many", nbuf);
            status_bar_->set_notice(msg.c_str(), false);
        }
    }
}

void EditorApp::open_goto_line() {
    DocumentTab *tab = active_tab();
    if (!tab || !view_) {
        return;
    }
    size_t cur = tab->buffer.line_from_offset(tab->buffer.caret()) + 1;
    goto_dialog_.show(&host_, cur, tab->buffer.line_count(), [this](size_t line, size_t col) {
        DocumentTab *t = active_tab();
        if (!t || !view_) {
            return;
        }
        size_t l0 = (line > 0) ? (line - 1) : 0u;
        size_t c0 = (col > 0) ? (col - 1) : 0u;
        t->buffer.set_caret(t->buffer.offset_from_line_col(l0, c0), false);
        view_->center_caret_in_view();
        sync_status_bar();
        host_.set_focus(view_, false);
    });
}

void EditorApp::toggle_word_wrap() {
    view_->set_word_wrap(!view_->word_wrap());
}

void EditorApp::toggle_line_numbers() {
    view_->set_show_line_numbers(!view_->show_line_numbers());
}

void EditorApp::toggle_syntax_highlighting() {
    bool next = !view_->syntax_highlighting();
    view_->set_syntax_highlighting(next);
    config_.set_syntax_highlighting(next);
    build_menu_bar();
}

void EditorApp::toggle_monospace_font() {
    bool next = !view_->use_monospace();
    view_->set_use_monospace(next);
    config_.set_use_monospace(next);
    build_menu_bar();
}

void EditorApp::toggle_status_bar() {
    bool next = !status_bar_->visible();
    status_bar_->set_visible(next);
    config_.set_status_bar(next);
    host_.mark_layout_dirty();
    build_menu_bar();
}

void EditorApp::toggle_active_eol() {
    DocumentTab *tab = active_tab();
    if (!tab || tab->buffer.read_only()) {
        return;
    }
    tab->buffer.set_eol_style(tab->buffer.eol_style() == EolStyle::LF ? EolStyle::CRLF
                                                                      : EolStyle::LF);
    sync_tab_strip();
    sync_status_bar();
    sync_window_title();
}

void EditorApp::cycle_active_syntax() {
    DocumentTab *tab = active_tab();
    if (!tab || !view_) {
        return;
    }
    tab->syntax_mode = next_syntax_mode(tab->syntax_mode);
    view_->set_syntax_mode(tab->syntax_mode);
    sync_status_bar();
}

/* ---------------- Window & Input Handling ---------------- */

void EditorApp::handle_resize(int32_t width, int32_t height) {
    if (width > 0 && height > 0) {
        config_.set_window_width(width);
        config_.set_window_height(height);
        host_.layout(width, height);
    }
}

void EditorApp::handle_window_focus(bool focused) {
    if (focused) {
        check_active_tab_disk_change();
    }
}

void EditorApp::check_active_tab_disk_change() {
    DocumentTab *tab = active_tab();
    if (!tab || tab->file_path.empty() || !tab->disk_stamp.valid || tab->disk_change_dismissed) {
        return;
    }
    DiskChangeState st = check_external_change(tab->file_path.c_str(), tab->disk_stamp);
    if (st == DiskChangeState::Modified) {
        ui::String msg = tr_fmt(tab->buffer.is_dirty() ? "editor.banner.disk_changed_dirty"
                                                       : "editor.banner.disk_changed",
                                basename_of(tab->file_path.c_str()));
        info_banner_->show(InfoBannerKind::Warning, msg.c_str(), tr("editor.banner.reload_btn"),
                           [this]() { reload_active_tab(); });
        host_.mark_layout_dirty();
    }
}

bool EditorApp::handle_global_key(const ui::KeyEvent &ev) {
    if (ev.kind != ui::KeyEventKind::Down) {
        return false;
    }
    /* Never hijack shortcuts while a modal overlay (FilePicker / GoToLine / Unsaved / Menu) is active. */
    if (host_.has_modal_overlay()) {
        return false;
    }

    bool ctrl = (ev.modifiers & ui::MOD_CTRL) != 0;
    bool shift = (ev.modifiers & ui::MOD_SHIFT) != 0;
    bool alt = (ev.modifiers & ui::MOD_ALT) != 0;

    if (alt && !ctrl && ev.keycode == KEY_F4) {
        request_quit();
        return true;
    }
    if (ev.keycode == KEY_ESC && find_bar_ && find_bar_->is_open()) {
        find_bar_->close();
        return true;
    }
    if (ev.keycode == KEY_F3 && !ctrl && !alt) {
        if (shift) {
            find_prev();
        } else {
            find_next();
        }
        return true;
    }

    if (ctrl && alt && ev.keycode == KEY_S) {
        save_all_tabs();
        return true;
    }

    if (ctrl && !alt) {
        switch (ev.keycode) {
        case KEY_N:
        case KEY_T:
            new_tab();
            return true;
        case KEY_O:
            open_file_dialog();
            return true;
        case KEY_S:
            save_active_tab(shift);
            return true;
        case KEY_R:
            reload_active_tab();
            return true;
        case KEY_W:
            request_close_tab(active_tab_);
            return true;
        case KEY_Q:
            request_quit();
            return true;
        case KEY_F:
            open_find(false);
            return true;
        case KEY_H:
            open_find(true);
            return true;
        case KEY_G:
            open_goto_line();
            return true;
        case KEY_TAB:
            next_tab(shift ? -1 : 1);
            return true;
        case KEY_1:
        case KEY_2:
        case KEY_3:
        case KEY_4:
        case KEY_5:
        case KEY_6:
        case KEY_7:
        case KEY_8:
        case KEY_9: {
            int32_t idx = static_cast<int32_t>(ev.keycode - KEY_1);
            if (static_cast<size_t>(idx) < tabs_.size()) {
                switch_tab(idx);
            }
            return true;
        }
        default:
            break;
        }
    }

    return false;
}

void EditorApp::refresh_locale() {
    if (find_bar_) {
        find_bar_->refresh_locale();
    }
    build_menu_bar();
    sync_tab_strip();
    sync_status_bar();
    sync_window_title();
    host_.invalidate_all();
}

/* ---------------- Live OS Theme & Locale Sync ---------------- */

void EditorApp::apply_runtime_os_settings() {
    if (runtime_dir_.empty()) {
        return;
    }
    bool changed = false;

    /* 1. Read theme.conf (theme + accent). */
    ui::String theme_path = ui::String::format("%s/theme.conf", runtime_dir_.c_str());
    FILE *tf = fopen(theme_path.c_str(), "r");
    if (tf) {
        char line[256];
        while (fgets(line, sizeof(line), tf) != nullptr) {
            char *s = trim_inplace(line);
            char *eq = strchr(s, '=');
            if (!eq) continue;
            *eq = '\0';
            char *k = trim_inplace(s);
            char *v = trim_inplace(eq + 1);
            if (!cli_lock_theme_ && strcmp(k, "theme") == 0) {
                ui::ThemeMode mode = ui::ThemeMode::Light;
                if (parse_theme_mode(v, &mode) && mode != ui::active_theme_mode()) {
                    ui::set_theme(mode);
                    changed = true;
                }
            } else if (!cli_lock_accent_ && strcmp(k, "accent") == 0) {
                gfx::Color c = ui::DEFAULT_ACCENT_LIGHT;
                if (parse_hex_color(v, &c)) {
                    ui::set_accent_color(c);
                    changed = true;
                }
            }
        }
        fclose(tf);
    }

    /* 2. Read brisa-settings.conf (locale + text scale). */
    ui::String sc_path = ui::String::format("%s/brisa-settings.conf", runtime_dir_.c_str());
    FILE *sf = fopen(sc_path.c_str(), "r");
    if (sf) {
        char line[256];
        while (fgets(line, sizeof(line), sf) != nullptr) {
            char *s = trim_inplace(line);
            char *eq = strchr(s, '=');
            if (!eq) continue;
            *eq = '\0';
            char *k = trim_inplace(s);
            char *v = trim_inplace(eq + 1);
            if (!cli_lock_lang_ && strcmp(k, "locale.lang") == 0 && v[0] != '\0') {
                if (strcmp(v, current_locale()) != 0) {
                    set_locale(v);
                    refresh_locale();
                    changed = true;
                }
            } else if (!cli_lock_scale_ && strcmp(k, "a11y.text_scale") == 0) {
                float sc = strtof(v, nullptr);
                if (sc >= 0.75f && sc <= 2.5f) {
                    ui::a11y().set_text_scale(sc);
                    changed = true;
                }
            }
        }
        fclose(sf);
    }

    if (changed) {
        host_.mark_layout_dirty();
        host_.invalidate_all();
    }
}

void EditorApp::start_live_sync() {
    if (!loop_ || runtime_dir_.empty() || inotify_fd_ >= 0) {
        return;
    }
    inotify_fd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inotify_fd_ < 0) {
        return;
    }
    inotify_wd_ = inotify_add_watch(inotify_fd_, runtime_dir_.c_str(),
                                    IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE);
    if (inotify_wd_ < 0) {
        close(inotify_fd_);
        inotify_fd_ = -1;
        return;
    }
    inotify_watch_id_ = loop_->add_fd(inotify_fd_, POLLIN, [this](short) { on_inotify_readable(); });
}

void EditorApp::stop_live_sync() {
    if (inotify_watch_id_ != 0 && loop_) {
        loop_->remove_fd(inotify_watch_id_);
        inotify_watch_id_ = 0;
    }
    if (inotify_fd_ >= 0) {
        if (inotify_wd_ >= 0) {
            inotify_rm_watch(inotify_fd_, inotify_wd_);
            inotify_wd_ = -1;
        }
        close(inotify_fd_);
        inotify_fd_ = -1;
    }
}

void EditorApp::on_inotify_readable() {
    if (inotify_fd_ < 0) {
        return;
    }
    alignas(struct inotify_event) char buf[1024];
    bool relevant = false;
    for (;;) {
        ssize_t n = read(inotify_fd_, buf, sizeof(buf));
        if (n <= 0) {
            break;
        }
        ssize_t off = 0;
        while (off < n) {
            const struct inotify_event *ev =
                reinterpret_cast<const struct inotify_event *>(buf + off);
            if (ev->len > 0) {
                if (strcmp(ev->name, "theme.conf") == 0 ||
                    strcmp(ev->name, "brisa-settings.conf") == 0) {
                    relevant = true;
                }
            }
            off += static_cast<ssize_t>(sizeof(struct inotify_event) + ev->len);
        }
    }
    if (relevant) {
        apply_runtime_os_settings();
    }
}

} // namespace editor
