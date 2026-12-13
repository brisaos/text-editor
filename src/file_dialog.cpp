#include "file_dialog.hpp"

#include "font_manager.hpp"
#include "i18n_local.hpp"
#include "theme.hpp"

#include <dirent.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace editor {

namespace {

bool pt_in_rect(gfx::Rect r, int32_t x, int32_t y) {
    return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

inline char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

int ascii_icmp(const char *a, const char *b) {
    while (*a && *b) {
        char ca = ascii_lower(*a);
        char cb = ascii_lower(*b);
        if (ca != cb) {
            return static_cast<int>(static_cast<unsigned char>(ca)) -
                   static_cast<int>(static_cast<unsigned char>(cb));
        }
        a++;
        b++;
    }
    return static_cast<int>(static_cast<unsigned char>(*a)) -
           static_cast<int>(static_cast<unsigned char>(*b));
}

bool is_existing_dir(const char *path) {
    if (!path || !path[0]) {
        return false;
    }
    struct stat st {};
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

ui::String join_path(const char *dir, const char *name) {
    if (!dir || !dir[0]) {
        return ui::String(name ? name : "");
    }
    if (!name || !name[0]) {
        return ui::String(dir);
    }
    if (name[0] == '/') {
        return ui::String(name);
    }
    size_t dlen = strlen(dir);
    if (dlen == 1 && dir[0] == '/') {
        return ui::String::format("/%s", name);
    }
    if (dir[dlen - 1] == '/') {
        return ui::String::format("%s%s", dir, name);
    }
    return ui::String::format("%s/%s", dir, name);
}

ui::String parent_dir_of(const char *dir) {
    if (!dir || !dir[0] || strcmp(dir, "/") == 0) {
        return ui::String("/");
    }
    ui::String s(dir);
    while (s.size() > 1 && s[s.size() - 1] == '/') {
        s.erase(s.size() - 1, 1);
    }
    const char *slash = strrchr(s.c_str(), '/');
    if (!slash || slash == s.c_str()) {
        return ui::String("/");
    }
    return ui::String(s.c_str(), static_cast<size_t>(slash - s.c_str()));
}

void sort_entries(ui::Vec<FilePickerDialog::Entry> &vec, size_t start_idx) {
    for (size_t i = start_idx + 1; i < vec.size(); i++) {
        FilePickerDialog::Entry key = ui::move(vec[i]);
        size_t j = i;
        while (j > start_idx) {
            const FilePickerDialog::Entry &prev = vec[j - 1];
            bool prev_after = false;
            if (prev.is_dir != key.is_dir) {
                prev_after = !prev.is_dir && key.is_dir;
            } else {
                prev_after = ascii_icmp(prev.name.c_str(), key.name.c_str()) > 0;
            }
            if (!prev_after) {
                break;
            }
            vec[j] = ui::move(vec[j - 1]);
            j--;
        }
        vec[j] = ui::move(key);
    }
}

bool parse_pos_num(const char *s, size_t len, size_t *out) {
    if (!s || len == 0 || !out) {
        return false;
    }
    size_t v = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return false;
        }
        size_t d = static_cast<size_t>(s[i] - '0');
        if (v > (static_cast<size_t>(-1) - d) / 10u) {
            return false;
        }
        v = v * 10u + d;
    }
    if (v == 0) {
        return false;
    }
    *out = v;
    return true;
}

} // namespace

/* ---------------- InfoBanner ---------------- */

InfoBanner::InfoBanner()
    : shown_(false), kind_(InfoBannerKind::Info), action_btn_(nullptr), dismiss_btn_(nullptr) {
    set_visible(false);

    action_btn_ = new ui::Button("", ui::ButtonVariant::Accent);
    action_btn_->set_visible(false);
    action_btn_->on_click = [this]() {
        ui::Callback<void()> cb = action_cb_;
        hide();
        if (cb) {
            cb();
        }
    };
    add_child(action_btn_);

    dismiss_btn_ = new ui::Button(tr("editor.banner.dismiss_btn"), ui::ButtonVariant::Subtle);
    dismiss_btn_->on_click = [this]() {
        hide();
        if (on_dismiss) {
            on_dismiss();
        }
    };
    add_child(dismiss_btn_);
}

void InfoBanner::show(InfoBannerKind kind, const char *message, const char *action_label,
                      ui::Callback<void()> on_action) {
    shown_ = true;
    kind_ = kind;
    message_ = message ? message : "";
    action_cb_ = ui::move(on_action);
    if (action_label && action_label[0]) {
        action_btn_->set_label(action_label);
        action_btn_->set_visible(true);
    } else {
        action_btn_->set_visible(false);
    }
    dismiss_btn_->set_label(tr("editor.banner.dismiss_btn"));
    set_visible(true);
    invalidate_layout();
    invalidate();
}

void InfoBanner::hide() {
    if (!shown_) {
        return;
    }
    shown_ = false;
    set_visible(false);
    action_cb_.reset();
    invalidate_layout();
    invalidate();
}

ui::Size InfoBanner::measure(ui::Size available) {
    int32_t w = (available.w > 0 && available.w < 100000) ? available.w : 640;
    if (!shown_ || !visible_) {
        measured_size_ = ui::Size{w, 0};
        return measured_size_;
    }
    measured_size_ = apply_constraints(ui::Size{w, BANNER_HEIGHT});
    return measured_size_;
}

void InfoBanner::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);
    if (!shown_ || bounds.w <= 0 || bounds.h <= 0) {
        return;
    }
    int32_t btn_h = 26;
    int32_t btn_y = bounds.y + (bounds.h - btn_h) / 2;
    int32_t rx = bounds.x + bounds.w - 10;

    int32_t dis_w = 82;
    rx -= dis_w;
    dismiss_btn_->arrange(gfx::Rect{rx, btn_y, dis_w, btn_h});

    if (action_btn_->visible()) {
        int32_t act_w = 84;
        rx -= (6 + act_w);
        action_btn_->arrange(gfx::Rect{rx, btn_y, act_w, btn_h});
    }
}

void InfoBanner::paint(ui::PaintContext &ctx) {
    if (!shown_ || !visible_ || bounds_.w <= 0 || bounds_.h <= 0) {
        return;
    }
    const ui::ThemeTokens &t = ui::active_theme();
    gfx::Color accent = (kind_ == InfoBannerKind::Error)
                            ? t.danger
                            : (kind_ == InfoBannerKind::Warning ? t.warning : t.accent);
    gfx::Color bg = (t.mode == ui::ThemeMode::HighContrast)
                        ? t.card_bg
                        : gfx::Color::rgba(accent.r, accent.g, accent.b, 30);

    ctx.fill_rect(bounds_, t.layer_bg);
    ctx.fill_rect(bounds_, bg);
    ctx.fill_rect(gfx::Rect{bounds_.x, bounds_.y, 4, bounds_.h}, accent);
    ctx.fill_rect(gfx::Rect{bounds_.x, bounds_.y + bounds_.h - 1, bounds_.w, 1}, t.divider);

    const gfx::Font *f = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());
    int32_t fh = f ? ui::phys_to_logical(f->line_height(), ctx.scale_120()) : 14;
    int32_t right_limit = action_btn_->visible() ? action_btn_->bounds().x : dismiss_btn_->bounds().x;
    int32_t text_w = ui::max<int32_t>(0, right_limit - (bounds_.x + 14) - 8);
    if (f && text_w > 8 &&
        ctx.push_clip(gfx::Rect{bounds_.x + 14, bounds_.y, text_w, bounds_.h})) {
        ctx.draw_text_len(*f, bounds_.x + 14, bounds_.y + (bounds_.h - fh) / 2, message_.c_str(),
                          message_.size(), t.text_primary);
        ctx.pop_clip();
    }
    paint_children(ctx);
}

/* ---------------- UnsavedDialog ---------------- */

UnsavedDialog::UnsavedDialog()
    : open_host_(nullptr), card_rect_{0, 0, 0, 0}, open_(false), save_btn_(nullptr),
      dont_save_btn_(nullptr), cancel_btn_(nullptr) {
    set_visible(false);

    save_btn_ = new ui::Button("Save", ui::ButtonVariant::Accent);
    save_btn_->on_click = [this]() { close(UnsavedChoice::Save); };
    add_child(save_btn_);

    dont_save_btn_ = new ui::Button("Don't Save", ui::ButtonVariant::Standard);
    dont_save_btn_->on_click = [this]() { close(UnsavedChoice::DontSave); };
    add_child(dont_save_btn_);

    cancel_btn_ = new ui::Button("Cancel", ui::ButtonVariant::Subtle);
    cancel_btn_->on_click = [this]() { close(UnsavedChoice::Cancel); };
    add_child(cancel_btn_);
}

UnsavedDialog::~UnsavedDialog() {
    if (open_ && open_host_) {
        open_ = false;
        open_host_->remove_overlay(this);
        open_host_ = nullptr;
    }
}

void UnsavedDialog::show(ui::WidgetHost *host, const char *document_name,
                         ui::Callback<void(UnsavedChoice)> on_choice) {
    if (!host || open_) {
        return;
    }
    title_ = tr("editor.dialog.unsaved_title");
    message_ = tr_fmt("editor.dialog.unsaved_msg",
                      (document_name && document_name[0]) ? document_name
                                                          : tr("editor.app.untitled"));
    save_btn_->set_label(tr("editor.dialog.save_btn"));
    dont_save_btn_->set_label(tr("editor.dialog.dont_save_btn"));
    cancel_btn_->set_label(tr("editor.dialog.cancel_btn"));
    choice_cb_ = ui::move(on_choice);
    open_host_ = host;
    open_ = true;
    set_visible(true);
    open_host_->push_overlay(this, true);
    open_host_->set_focus(save_btn_, true);
}

void UnsavedDialog::close(UnsavedChoice choice) {
    if (!open_) {
        return;
    }
    open_ = false;
    set_visible(false);
    ui::WidgetHost *h = open_host_;
    open_host_ = nullptr;
    ui::Callback<void(UnsavedChoice)> cb = ui::move(choice_cb_);
    if (h) {
        h->remove_overlay(this);
    }
    if (cb) {
        cb(choice);
    }
}

ui::Size UnsavedDialog::measure(ui::Size available) {
    measured_size_ = available;
    return measured_size_;
}

void UnsavedDialog::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);
    int32_t cw = ui::min<int32_t>(420, ui::max<int32_t>(300, bounds.w - 40));
    int32_t ch = 166;
    card_rect_ = gfx::Rect{bounds.x + (bounds.w - cw) / 2, bounds.y + (bounds.h - ch) / 2, cw, ch};

    int32_t btn_y = card_rect_.y + card_rect_.h - 48;
    int32_t btn_h = 32;
    int32_t rx = card_rect_.x + card_rect_.w - 20;

    int32_t cancel_w = 88;
    rx -= cancel_w;
    cancel_btn_->arrange(gfx::Rect{rx, btn_y, cancel_w, btn_h});

    int32_t dont_w = 108;
    rx -= (8 + dont_w);
    dont_save_btn_->arrange(gfx::Rect{rx, btn_y, dont_w, btn_h});

    int32_t save_w = 96;
    rx -= (8 + save_w);
    save_btn_->arrange(gfx::Rect{rx, btn_y, save_w, btn_h});
}

void UnsavedDialog::paint(ui::PaintContext &ctx) {
    if (!open_) {
        return;
    }
    const ui::ThemeTokens &t = ui::active_theme();
    ctx.fill_rect(bounds_, t.dialog_scrim);
    ui::draw_elevation_shadow(ctx.canvas(), ctx.to_phys_rect(card_rect_),
                              ctx.to_phys(t.radius_overlay), 4);
    ui::draw_acrylic_surface(ctx.canvas(), ctx.to_phys_rect(card_rect_),
                             ctx.to_phys(t.radius_overlay), t);

    const gfx::Font *ft = ui::fonts().get_style(ui::TextStyle::Subtitle, ctx.scale_120());
    const gfx::Font *fb = ui::fonts().get_style(ui::TextStyle::Body, ctx.scale_120());
    if (ft) {
        ctx.draw_text(*ft, card_rect_.x + 20, card_rect_.y + 18, title_.c_str(), t.text_primary);
    }
    if (fb) {
        gfx::TextOptions opts;
        opts.max_width = ctx.to_phys(ui::max<int32_t>(80, card_rect_.w - 40));
        ctx.draw_text(*fb, card_rect_.x + 20, card_rect_.y + 52, message_.c_str(),
                      t.text_secondary, opts);
    }
    paint_children(ctx);
}

ui::Widget *UnsavedDialog::hit_test(int32_t x, int32_t y) {
    if (!open_) {
        return nullptr;
    }
    ui::Widget *child = hit_test_children(x, y);
    return child ? child : this;
}

bool UnsavedDialog::on_pointer(const ui::PointerEvent &ev) {
    if (!open_) {
        return false;
    }
    if (ev.kind == ui::PointerEventKind::Down && !pt_in_rect(card_rect_, ev.x, ev.y)) {
        close(UnsavedChoice::Cancel);
    }
    return true;
}

bool UnsavedDialog::on_key(const ui::KeyEvent &ev) {
    if (!open_ || ev.kind != ui::KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_ESC) {
        close(UnsavedChoice::Cancel);
        return true;
    }
    if (ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER) {
        close(UnsavedChoice::Save);
        return true;
    }
    return true;
}

/* ---------------- GoToLineDialog ---------------- */

GoToLineDialog::GoToLineDialog()
    : open_host_(nullptr), card_rect_{0, 0, 0, 0}, open_(false), total_lines_(1), input_(nullptr),
      go_btn_(nullptr), cancel_btn_(nullptr) {
    set_visible(false);

    input_ = new ui::TextBox("");
    input_->on_submit = [this](const ui::String &) { submit(); };
    add_child(input_);

    go_btn_ = new ui::Button("Go", ui::ButtonVariant::Accent);
    go_btn_->on_click = [this]() { submit(); };
    add_child(go_btn_);

    cancel_btn_ = new ui::Button("Cancel", ui::ButtonVariant::Standard);
    cancel_btn_->on_click = [this]() { close(); };
    add_child(cancel_btn_);
}

GoToLineDialog::~GoToLineDialog() {
    if (open_ && open_host_) {
        open_ = false;
        open_host_->remove_overlay(this);
        open_host_ = nullptr;
    }
}

bool GoToLineDialog::parse_line_col_spec(const char *s, size_t *out_line, size_t *out_col) {
    if (!s || !out_line) {
        return false;
    }
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) {
        len--;
    }
    if (len == 0) {
        return false;
    }
    const char *colon = static_cast<const char *>(memchr(s, ':', len));
    if (!colon) {
        size_t ln = 0;
        if (!parse_pos_num(s, len, &ln)) {
            return false;
        }
        *out_line = ln;
        if (out_col) *out_col = 1u;
        return true;
    }
    size_t left_len = static_cast<size_t>(colon - s);
    size_t right_len = len - left_len - 1u;
    size_t ln = 0;
    size_t col = 1u;
    if (!parse_pos_num(s, left_len, &ln) || !parse_pos_num(colon + 1, right_len, &col)) {
        return false;
    }
    *out_line = ln;
    if (out_col) *out_col = col;
    return true;
}

void GoToLineDialog::show(ui::WidgetHost *host, size_t current_line, size_t total_lines,
                          ui::Callback<void(size_t line, size_t col)> on_goto) {
    if (!host || open_) {
        return;
    }
    total_lines_ = ui::max<size_t>(1u, total_lines);
    title_ = tr("editor.dialog.goto_title");
    prompt_ = ui::String::format("%s (1..%zu)", tr("editor.dialog.goto_prompt"), total_lines_);
    go_btn_->set_label(tr("editor.dialog.goto_btn"));
    cancel_btn_->set_label(tr("editor.dialog.cancel_btn"));
    goto_cb_ = ui::move(on_goto);

    char cur_buf[32];
    snprintf(cur_buf, sizeof(cur_buf), "%zu", ui::max<size_t>(1u, current_line));
    input_->set_text(cur_buf);
    input_->select_all();

    open_host_ = host;
    open_ = true;
    set_visible(true);
    open_host_->push_overlay(this, true);
    open_host_->set_focus(input_, true);
}

void GoToLineDialog::close() {
    if (!open_) {
        return;
    }
    open_ = false;
    set_visible(false);
    ui::WidgetHost *h = open_host_;
    open_host_ = nullptr;
    goto_cb_.reset();
    if (h) {
        h->remove_overlay(this);
    }
}

void GoToLineDialog::submit() {
    size_t line = 1u;
    size_t col = 1u;
    if (!parse_line_col_spec(input_->text().c_str(), &line, &col)) {
        return;
    }
    ui::Callback<void(size_t, size_t)> cb = ui::move(goto_cb_);
    close();
    if (cb) {
        cb(line, col);
    }
}

ui::Size GoToLineDialog::measure(ui::Size available) {
    measured_size_ = available;
    return measured_size_;
}

void GoToLineDialog::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);
    int32_t cw = ui::min<int32_t>(360, ui::max<int32_t>(260, bounds.w - 40));
    int32_t ch = 172;
    card_rect_ = gfx::Rect{bounds.x + (bounds.w - cw) / 2, bounds.y + (bounds.h - ch) / 2, cw, ch};

    input_->arrange(gfx::Rect{card_rect_.x + 20, card_rect_.y + 74, card_rect_.w - 40, 32});

    int32_t btn_y = card_rect_.y + card_rect_.h - 46;
    int32_t btn_h = 32;
    int32_t rx = card_rect_.x + card_rect_.w - 20;
    cancel_btn_->arrange(gfx::Rect{rx - 88, btn_y, 88, btn_h});
    go_btn_->arrange(gfx::Rect{rx - 88 - 8 - 84, btn_y, 84, btn_h});
}

void GoToLineDialog::paint(ui::PaintContext &ctx) {
    if (!open_) {
        return;
    }
    const ui::ThemeTokens &t = ui::active_theme();
    ctx.fill_rect(bounds_, t.dialog_scrim);
    ui::draw_elevation_shadow(ctx.canvas(), ctx.to_phys_rect(card_rect_),
                              ctx.to_phys(t.radius_overlay), 4);
    ui::draw_acrylic_surface(ctx.canvas(), ctx.to_phys_rect(card_rect_),
                             ctx.to_phys(t.radius_overlay), t);

    const gfx::Font *ft = ui::fonts().get_style(ui::TextStyle::Subtitle, ctx.scale_120());
    const gfx::Font *fc = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());
    if (ft) {
        ctx.draw_text(*ft, card_rect_.x + 20, card_rect_.y + 18, title_.c_str(), t.text_primary);
    }
    if (fc) {
        ctx.draw_text(*fc, card_rect_.x + 20, card_rect_.y + 50, prompt_.c_str(),
                      t.text_secondary);
    }
    paint_children(ctx);
}

ui::Widget *GoToLineDialog::hit_test(int32_t x, int32_t y) {
    if (!open_) {
        return nullptr;
    }
    ui::Widget *child = hit_test_children(x, y);
    return child ? child : this;
}

bool GoToLineDialog::on_pointer(const ui::PointerEvent &ev) {
    if (!open_) {
        return false;
    }
    if (ev.kind == ui::PointerEventKind::Down && !pt_in_rect(card_rect_, ev.x, ev.y)) {
        close();
    }
    return true;
}

bool GoToLineDialog::on_key(const ui::KeyEvent &ev) {
    if (!open_ || ev.kind != ui::KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_ESC) {
        close();
        return true;
    }
    if (ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER) {
        submit();
        return true;
    }
    return true;
}

/* ---------------- FilePickerDialog ---------------- */

FilePickerDialog::FilePickerDialog()
    : open_host_(nullptr), card_rect_{0, 0, 0, 0}, open_(false), mode_(FilePickerMode::Open),
      filter_text_only_(false), confirming_overwrite_(false), path_box_(nullptr), up_btn_(nullptr),
      places_list_(nullptr), file_list_(nullptr), filename_box_(nullptr), filter_btn_(nullptr),
      primary_btn_(nullptr), cancel_btn_(nullptr) {
    set_visible(false);

    path_box_ = new ui::TextBox("");
    path_box_->on_submit = [this](const ui::String &p) {
        if (!p.empty()) {
            navigate_to(p.c_str());
        }
    };
    add_child(path_box_);

    up_btn_ = new ui::Button("..", ui::ButtonVariant::Standard);
    up_btn_->on_click = [this]() { navigate_up(); };
    add_child(up_btn_);

    places_list_ = new ui::ListView();
    places_list_->set_row_height(30);
    places_list_->on_select = [this](int32_t idx) {
        if (idx >= 0 && static_cast<size_t>(idx) < place_paths_.size()) {
            navigate_to(place_paths_[static_cast<size_t>(idx)].c_str());
        }
    };
    add_child(places_list_);

    file_list_ = new ui::ListView();
    file_list_->set_row_height(28);
    file_list_->on_select = [this](int32_t idx) {
        if (idx < 0 || static_cast<size_t>(idx) >= entries_.size()) {
            return;
        }
        const Entry &e = entries_[static_cast<size_t>(idx)];
        if (!e.is_dir && !e.is_parent) {
            filename_box_->set_text(e.name.c_str());
            error_msg_.clear();
            invalidate();
        }
    };
    file_list_->on_activate = [this](int32_t idx) {
        if (idx < 0 || static_cast<size_t>(idx) >= entries_.size()) {
            return;
        }
        const Entry &e = entries_[static_cast<size_t>(idx)];
        if (e.is_parent) {
            navigate_up();
        } else if (e.is_dir) {
            ui::String next = join_path(current_dir_.c_str(), e.name.c_str());
            navigate_to(next.c_str());
        } else {
            filename_box_->set_text(e.name.c_str());
            trigger_confirm();
        }
    };
    add_child(file_list_);

    filename_box_ = new ui::TextBox("");
    filename_box_->on_submit = [this](const ui::String &) { trigger_confirm(); };
    add_child(filename_box_);

    filter_btn_ = new ui::Button("", ui::ButtonVariant::Standard);
    filter_btn_->on_click = [this]() { set_filter_text_only(!filter_text_only_); };
    add_child(filter_btn_);

    primary_btn_ = new ui::Button("", ui::ButtonVariant::Accent);
    primary_btn_->on_click = [this]() {
        if (confirming_overwrite_) {
            confirm_overwrite_yes();
        } else {
            trigger_confirm();
        }
    };
    add_child(primary_btn_);

    cancel_btn_ = new ui::Button("", ui::ButtonVariant::Standard);
    cancel_btn_->on_click = [this]() {
        if (confirming_overwrite_) {
            cancel_overwrite();
        } else {
            close();
        }
    };
    add_child(cancel_btn_);
}

FilePickerDialog::~FilePickerDialog() {
    if (open_ && open_host_) {
        open_ = false;
        open_host_->remove_overlay(this);
        open_host_ = nullptr;
    }
}

bool FilePickerDialog::is_text_filename(const char *name) {
    if (!name || !name[0]) {
        return false;
    }
    if (ascii_icmp(name, "Makefile") == 0 || ascii_icmp(name, "README") == 0 ||
        ascii_icmp(name, "LICENSE") == 0 || ascii_icmp(name, "fstab") == 0 ||
        ascii_icmp(name, "hosts") == 0 || ascii_icmp(name, "hostname") == 0) {
        return true;
    }
    const char *dot = strrchr(name, '.');
    if (!dot || dot[1] == '\0') {
        return false;
    }
    const char *ext = dot + 1;
    static const char *const kExts[] = {
        "txt",  "md",   "c",    "h",    "cc",   "cpp",  "hpp",  "sh",   "bash",
        "conf", "cfg",  "ini",  "app",  "lang", "log",  "json", "xml",  "yaml",
        "yml",  "toml", "csv",  "mk",   "diff", "patch","rules",
    };
    for (size_t i = 0; i < sizeof(kExts) / sizeof(kExts[0]); i++) {
        if (ascii_icmp(ext, kExts[i]) == 0) {
            return true;
        }
    }
    return false;
}

void FilePickerDialog::rebuild_quick_access() {
    places_list_->clear_items();
    place_paths_.clear();

    auto add_place = [&](const char *label, const char *path, const char *icon) {
        if (!path || !path[0] || !is_existing_dir(path)) {
            return;
        }
        for (size_t i = 0; i < place_paths_.size(); i++) {
            if (place_paths_[i] == path) {
                return;
            }
        }
        places_list_->add_item(label, icon);
        place_paths_.push_back(ui::String(path));
    };

    if (!sandbox_dir_.empty()) {
        add_place("Sandbox", sandbox_dir_.c_str(), "folder");
    }
    const char *home = getenv("HOME");
    if (home && home[0] == '/') {
        add_place(tr("editor.place.home"), home, "home");
    }
    add_place(tr("editor.place.root"), "/", "folder");
    add_place(tr("editor.place.tmp"), "/tmp", "folder");
    add_place(tr("editor.place.media"), "/media", "folder");
}

void FilePickerDialog::populate_entries() {
    entries_.clear();
    file_list_->clear_items();

    if (current_dir_ != "/") {
        Entry up;
        up.name = "..";
        up.is_dir = true;
        up.is_parent = true;
        entries_.push_back(ui::move(up));
    }

    size_t sort_start = entries_.size();
    DIR *d = opendir(current_dir_.c_str());
    if (d) {
        struct dirent *de = nullptr;
        while ((de = readdir(d)) != nullptr) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
                continue;
            }
            ui::String full = join_path(current_dir_.c_str(), de->d_name);
            struct stat st {};
            bool is_d = (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode));
            if (!is_d && filter_text_only_ && !is_text_filename(de->d_name)) {
                continue;
            }
            Entry e;
            e.name = de->d_name;
            e.is_dir = is_d;
            e.is_parent = false;
            entries_.push_back(ui::move(e));
        }
        closedir(d);
    }

    sort_entries(entries_, sort_start);
    for (size_t i = 0; i < entries_.size(); i++) {
        const Entry &e = entries_[i];
        if (e.is_parent) {
            file_list_->add_item("..", "folder");
        } else if (e.is_dir) {
            ui::String lbl = ui::String::format("%s/", e.name.c_str());
            file_list_->add_item(lbl.c_str(), "folder");
        } else {
            file_list_->add_item(e.name.c_str(), "file");
        }
    }
    path_box_->set_text(current_dir_.c_str());
    invalidate();
}

void FilePickerDialog::show(ui::WidgetHost *host, FilePickerMode mode, const char *initial_dir,
                            const char *initial_filename,
                            ui::Callback<void(const ui::String &path)> on_confirm) {
    if (!host || open_) {
        return;
    }
    mode_ = mode;
    confirming_overwrite_ = false;
    pending_overwrite_path_.clear();
    error_msg_.clear();
    confirm_cb_ = ui::move(on_confirm);

    filter_btn_->set_label(
        tr(filter_text_only_ ? "editor.dialog.filter_text" : "editor.dialog.filter_all"));
    primary_btn_->set_label(
        tr(mode_ == FilePickerMode::SaveAs ? "editor.dialog.save_btn" : "editor.dialog.open_btn"));
    cancel_btn_->set_label(tr("editor.dialog.cancel_btn"));
    filename_box_->set_placeholder(tr("editor.dialog.filename_label"));
    filename_box_->set_text(initial_filename ? initial_filename : "");

    rebuild_quick_access();
    if (initial_dir && initial_dir[0] && is_existing_dir(initial_dir)) {
        current_dir_ = initial_dir;
    } else if (!sandbox_dir_.empty() && is_existing_dir(sandbox_dir_.c_str())) {
        current_dir_ = sandbox_dir_;
    } else {
        const char *home = getenv("HOME");
        current_dir_ = (home && is_existing_dir(home)) ? home : "/";
    }
    populate_entries();

    open_host_ = host;
    open_ = true;
    set_visible(true);
    open_host_->push_overlay(this, true);
    if (mode_ == FilePickerMode::SaveAs) {
        filename_box_->select_all();
        open_host_->set_focus(filename_box_, true);
    } else {
        open_host_->set_focus(file_list_, true);
    }
}

void FilePickerDialog::close() {
    if (!open_) {
        return;
    }
    open_ = false;
    confirming_overwrite_ = false;
    pending_overwrite_path_.clear();
    set_visible(false);
    ui::WidgetHost *h = open_host_;
    open_host_ = nullptr;
    confirm_cb_.reset();
    if (h) {
        h->remove_overlay(this);
    }
}

void FilePickerDialog::set_filter_text_only(bool text_only) {
    if (filter_text_only_ == text_only) {
        return;
    }
    filter_text_only_ = text_only;
    filter_btn_->set_label(
        tr(filter_text_only_ ? "editor.dialog.filter_text" : "editor.dialog.filter_all"));
    if (open_) {
        populate_entries();
    }
}

bool FilePickerDialog::navigate_to(const char *dir) {
    if (!dir || !dir[0] || !is_existing_dir(dir)) {
        error_msg_ = "Directory not found";
        invalidate();
        return false;
    }
    current_dir_ = dir;
    while (current_dir_.size() > 1 && current_dir_[current_dir_.size() - 1] == '/') {
        current_dir_.erase(current_dir_.size() - 1, 1);
    }
    error_msg_.clear();
    confirming_overwrite_ = false;
    populate_entries();
    return true;
}

bool FilePickerDialog::navigate_up() {
    ui::String p = parent_dir_of(current_dir_.c_str());
    return navigate_to(p.c_str());
}

bool FilePickerDialog::create_folder(const char *name) {
    if (!name || !name[0] || strchr(name, '/') != nullptr) {
        return false;
    }
    ui::String full = join_path(current_dir_.c_str(), name);
    if (mkdir(full.c_str(), 0755) != 0) {
        error_msg_ = strerror(errno);
        invalidate();
        return false;
    }
    populate_entries();
    return true;
}

void FilePickerDialog::set_filename(const char *name) {
    filename_box_->set_text(name ? name : "");
}

ui::String FilePickerDialog::resolved_target_path() const {
    const ui::String &fn = filename_box_->text();
    if (fn.empty()) {
        return ui::String();
    }
    return join_path(current_dir_.c_str(), fn.c_str());
}

void FilePickerDialog::finish_confirm(const ui::String &full_path) {
    ui::Callback<void(const ui::String &)> cb = ui::move(confirm_cb_);
    close();
    if (cb) {
        cb(full_path);
    }
}

void FilePickerDialog::trigger_confirm() {
    ui::String target = resolved_target_path();
    if (target.empty()) {
        return;
    }
    struct stat st {};
    bool exists = (stat(target.c_str(), &st) == 0);
    if (exists && S_ISDIR(st.st_mode)) {
        navigate_to(target.c_str());
        filename_box_->set_text("");
        return;
    }

    if (mode_ == FilePickerMode::Open) {
        if (!exists) {
            error_msg_ = strerror(ENOENT);
            invalidate();
            return;
        }
        finish_confirm(target);
        return;
    }

    /* SaveAs: ask for overwrite confirmation if file already exists. */
    if (exists && !confirming_overwrite_) {
        confirming_overwrite_ = true;
        pending_overwrite_path_ = target;
        error_msg_ = tr_fmt("editor.dialog.overwrite_msg", filename_box_->text().c_str());
        invalidate();
        return;
    }
    finish_confirm(target);
}

void FilePickerDialog::confirm_overwrite_yes() {
    if (!confirming_overwrite_ || pending_overwrite_path_.empty()) {
        return;
    }
    ui::String path = pending_overwrite_path_;
    finish_confirm(path);
}

void FilePickerDialog::cancel_overwrite() {
    confirming_overwrite_ = false;
    pending_overwrite_path_.clear();
    error_msg_.clear();
    invalidate();
}

ui::Size FilePickerDialog::measure(ui::Size available) {
    measured_size_ = available;
    return measured_size_;
}

void FilePickerDialog::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);
    int32_t cw = ui::min<int32_t>(680, ui::max<int32_t>(440, bounds.w - 40));
    int32_t ch = ui::min<int32_t>(460, ui::max<int32_t>(300, bounds.h - 40));
    card_rect_ = gfx::Rect{bounds.x + (bounds.w - cw) / 2, bounds.y + (bounds.h - ch) / 2, cw, ch};

    int32_t pad = 16;
    int32_t inner_x = card_rect_.x + pad;
    int32_t inner_w = card_rect_.w - pad * 2;

    /* Path bar row below title. */
    int32_t path_y = card_rect_.y + 46;
    int32_t up_w = 38;
    up_btn_->arrange(gfx::Rect{inner_x, path_y, up_w, 30});
    path_box_->arrange(gfx::Rect{inner_x + up_w + 6, path_y, inner_w - up_w - 6, 30});

    /* Footer rows at bottom. */
    int32_t btn_row_y = card_rect_.y + card_rect_.h - 46;
    int32_t fn_row_y = btn_row_y - 38;

    int32_t filter_w = 128;
    filter_btn_->arrange(gfx::Rect{inner_x + inner_w - filter_w, fn_row_y, filter_w, 30});
    filename_box_->arrange(gfx::Rect{inner_x, fn_row_y, inner_w - filter_w - 8, 30});

    int32_t btn_w = 96;
    cancel_btn_->arrange(gfx::Rect{inner_x + inner_w - btn_w, btn_row_y, btn_w, 32});
    primary_btn_->arrange(gfx::Rect{inner_x + inner_w - btn_w * 2 - 8, btn_row_y, btn_w, 32});

    /* Split list body between path bar and filename row. */
    int32_t body_y = path_y + 38;
    int32_t body_h = ui::max<int32_t>(80, fn_row_y - body_y - 10);
    int32_t rail_w = 128;
    places_list_->arrange(gfx::Rect{inner_x, body_y, rail_w, body_h});
    file_list_->arrange(gfx::Rect{inner_x + rail_w + 8, body_y, inner_w - rail_w - 8, body_h});
}

void FilePickerDialog::paint(ui::PaintContext &ctx) {
    if (!open_) {
        return;
    }
    const ui::ThemeTokens &t = ui::active_theme();
    ctx.fill_rect(bounds_, t.dialog_scrim);
    ui::draw_elevation_shadow(ctx.canvas(), ctx.to_phys_rect(card_rect_),
                              ctx.to_phys(t.radius_overlay), 4);
    ui::draw_acrylic_surface(ctx.canvas(), ctx.to_phys_rect(card_rect_),
                             ctx.to_phys(t.radius_overlay), t);

    const gfx::Font *ft = ui::fonts().get_style(ui::TextStyle::Subtitle, ctx.scale_120());
    const gfx::Font *fc = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());
    const char *title = tr(mode_ == FilePickerMode::SaveAs ? "editor.dialog.save_title"
                                                           : "editor.dialog.open_title");
    if (ft) {
        ctx.draw_text(*ft, card_rect_.x + 16, card_rect_.y + 14, title, t.text_primary);
    }

    if (!error_msg_.empty() && fc) {
        int32_t msg_y = card_rect_.y + card_rect_.h - 38;
        int32_t max_w = primary_btn_->bounds().x - (card_rect_.x + 16) - 10;
        if (max_w > 40 &&
            ctx.push_clip(gfx::Rect{card_rect_.x + 16, msg_y - 4, max_w, 26})) {
            gfx::Color c = confirming_overwrite_ ? t.warning : t.danger;
            ctx.draw_text_len(*fc, card_rect_.x + 16, msg_y, error_msg_.c_str(), error_msg_.size(),
                              c);
            ctx.pop_clip();
        }
    }

    paint_children(ctx);
}

ui::Widget *FilePickerDialog::hit_test(int32_t x, int32_t y) {
    if (!open_) {
        return nullptr;
    }
    ui::Widget *child = hit_test_children(x, y);
    return child ? child : this;
}

bool FilePickerDialog::on_pointer(const ui::PointerEvent &ev) {
    if (!open_) {
        return false;
    }
    if (ev.kind == ui::PointerEventKind::Down && !pt_in_rect(card_rect_, ev.x, ev.y)) {
        close();
    }
    return true;
}

bool FilePickerDialog::on_key(const ui::KeyEvent &ev) {
    if (!open_ || ev.kind != ui::KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_ESC) {
        if (confirming_overwrite_) {
            cancel_overwrite();
        } else {
            close();
        }
        return true;
    }
    if (ev.keycode == KEY_BACKSPACE && host_ && host_->focused() == file_list_) {
        navigate_up();
        return true;
    }
    return true;
}

} // namespace editor
