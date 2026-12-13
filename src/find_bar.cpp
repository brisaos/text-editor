#include "find_bar.hpp"

#include "i18n_local.hpp"
#include "theme.hpp"

#include <linux/input-event-codes.h>
#include <stdio.h>

namespace editor {

FindBar::FindBar()
    : open_(false), replace_mode_(false), read_only_(false), expand_btn_(nullptr),
      find_box_(nullptr), count_label_(nullptr), case_btn_(nullptr), word_btn_(nullptr),
      prev_btn_(nullptr), next_btn_(nullptr), close_btn_(nullptr), replace_box_(nullptr),
      replace_btn_(nullptr), replace_all_btn_(nullptr) {
    set_visible(false);
    set_accessible_name("Find and Replace");

    expand_btn_ = new ui::Button(">", ui::ButtonVariant::Subtle);
    expand_btn_->on_click = [this]() { set_replace_mode(!replace_mode_); };
    add_child(expand_btn_);

    find_box_ = new ui::TextBox("");
    find_box_->on_change = [this](const ui::String &) {
        if (on_query_changed) {
            on_query_changed();
        }
    };
    find_box_->on_submit = [this](const ui::String &) {
        if (on_find_next) {
            on_find_next();
        }
    };
    add_child(find_box_);

    count_label_ = new ui::Label("", ui::TextStyle::Caption);
    count_label_->set_secondary(true);
    count_label_->set_align(gfx::TextAlign::Center);
    add_child(count_label_);

    case_btn_ = new ui::Button("Aa", ui::ButtonVariant::Standard);
    case_btn_->on_click = [this]() {
        opts_.match_case = !opts_.match_case;
        sync_toggle_styles();
        if (on_query_changed) {
            on_query_changed();
        }
    };
    add_child(case_btn_);

    word_btn_ = new ui::Button("ab", ui::ButtonVariant::Standard);
    word_btn_->on_click = [this]() {
        opts_.whole_word = !opts_.whole_word;
        sync_toggle_styles();
        if (on_query_changed) {
            on_query_changed();
        }
    };
    add_child(word_btn_);

    prev_btn_ = new ui::Button("<", ui::ButtonVariant::Subtle);
    prev_btn_->on_click = [this]() {
        if (on_find_prev) {
            on_find_prev();
        }
    };
    add_child(prev_btn_);

    next_btn_ = new ui::Button(">", ui::ButtonVariant::Subtle);
    next_btn_->on_click = [this]() {
        if (on_find_next) {
            on_find_next();
        }
    };
    add_child(next_btn_);

    close_btn_ = new ui::Button("X", ui::ButtonVariant::Subtle);
    close_btn_->on_click = [this]() { close(); };
    add_child(close_btn_);

    replace_box_ = new ui::TextBox("");
    replace_box_->on_submit = [this](const ui::String &) {
        if (!read_only_ && on_replace) {
            on_replace();
        }
    };
    add_child(replace_box_);

    replace_btn_ = new ui::Button("", ui::ButtonVariant::Standard);
    replace_btn_->on_click = [this]() {
        if (!read_only_ && on_replace) {
            on_replace();
        }
    };
    add_child(replace_btn_);

    replace_all_btn_ = new ui::Button("", ui::ButtonVariant::Standard);
    replace_all_btn_->on_click = [this]() {
        if (!read_only_ && on_replace_all) {
            on_replace_all();
        }
    };
    add_child(replace_all_btn_);

    refresh_locale();
    sync_toggle_styles();
}

void FindBar::refresh_locale() {
    find_box_->set_placeholder(tr("editor.find.placeholder"));
    replace_box_->set_placeholder(tr("editor.find.replace_placeholder"));
    case_btn_->set_tooltip(tr("editor.find.match_case"));
    word_btn_->set_tooltip(tr("editor.find.whole_word"));
    prev_btn_->set_tooltip(tr("editor.find.prev"));
    next_btn_->set_tooltip(tr("editor.find.next"));
    replace_btn_->set_label(tr("editor.find.replace_btn"));
    replace_all_btn_->set_label(tr("editor.find.replace_all_btn"));
    update_count_label();
}

void FindBar::sync_toggle_styles() {
    expand_btn_->set_label(replace_mode_ ? "v" : ">");
    case_btn_->set_variant(opts_.match_case ? ui::ButtonVariant::Accent
                                            : ui::ButtonVariant::Standard);
    word_btn_->set_variant(opts_.whole_word ? ui::ButtonVariant::Accent
                                            : ui::ButtonVariant::Standard);
    replace_box_->set_visible(replace_mode_);
    replace_btn_->set_visible(replace_mode_);
    replace_all_btn_->set_visible(replace_mode_);
    replace_box_->set_enabled(!read_only_);
    replace_btn_->set_enabled(!read_only_);
    replace_all_btn_->set_enabled(!read_only_);
}

void FindBar::update_count_label() {
    if (find_box_->text().empty()) {
        count_label_->set_text("");
        return;
    }
    if (last_summary_.total == 0) {
        count_label_->set_text(tr("editor.find.no_results"));
        return;
    }
    char idx_buf[32];
    char tot_buf[32];
    snprintf(idx_buf, sizeof(idx_buf), "%zu", last_summary_.active_index);
    snprintf(tot_buf, sizeof(tot_buf), last_summary_.capped ? "%zu+" : "%zu", last_summary_.total);
    ui::String txt = tr_fmt("editor.find.count", idx_buf, tot_buf);
    count_label_->set_text(txt.c_str());
}

void FindBar::open(bool with_replace, const char *prefill) {
    open_ = true;
    replace_mode_ = with_replace;
    set_visible(true);
    sync_toggle_styles();

    if (prefill && prefill[0]) {
        find_box_->set_text(prefill);
    }
    find_box_->select_all();
    invalidate_layout();
    invalidate();
    if (host_) {
        host_->set_focus(find_box_, true);
    }
    if (on_query_changed) {
        on_query_changed();
    }
}

void FindBar::close() {
    if (!open_) {
        return;
    }
    open_ = false;
    set_visible(false);
    invalidate_layout();
    invalidate();
    if (on_close) {
        on_close();
    }
}

void FindBar::set_replace_mode(bool enabled) {
    if (replace_mode_ == enabled) {
        return;
    }
    replace_mode_ = enabled;
    sync_toggle_styles();
    invalidate_layout();
    invalidate();
}

void FindBar::set_read_only(bool ro) {
    read_only_ = ro;
    sync_toggle_styles();
    invalidate();
}

void FindBar::set_match_summary(const MatchSummary &summary) {
    last_summary_ = summary;
    update_count_label();
    invalidate();
}

void FindBar::set_options(const SearchOptions &opts) {
    opts_ = opts;
    sync_toggle_styles();
    invalidate();
}

void FindBar::set_query(const char *q) {
    find_box_->set_text(q ? q : "");
}

void FindBar::set_replacement(const char *r) {
    replace_box_->set_text(r ? r : "");
}

ui::Size FindBar::measure(ui::Size available) {
    int32_t w = (available.w > 0 && available.w < 100000) ? available.w : 640;
    if (!open_ || !visible_) {
        measured_size_ = ui::Size{w, 0};
        return measured_size_;
    }
    int32_t h = replace_mode_ ? REPLACE_TOTAL_HEIGHT : FIND_ROW_HEIGHT;
    measured_size_ = apply_constraints(ui::Size{w, h});
    return measured_size_;
}

void FindBar::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);
    if (!open_ || bounds.w <= 0 || bounds.h <= 0) {
        return;
    }

    int32_t pad_x = 10;
    int32_t row1_y = bounds.y + 7;
    int32_t ctrl_h = 30;
    int32_t gap = 6;

    /* Right-side buttons on row 1. */
    int32_t close_w = 28;
    int32_t nav_w = 28;
    int32_t tog_w = 34;
    int32_t count_w = 88;
    int32_t expand_w = 26;

    int32_t rx = bounds.x + bounds.w - pad_x;
    rx -= close_w;
    close_btn_->arrange(gfx::Rect{rx, row1_y, close_w, ctrl_h});
    rx -= (gap + nav_w);
    next_btn_->arrange(gfx::Rect{rx, row1_y, nav_w, ctrl_h});
    rx -= (gap + nav_w);
    prev_btn_->arrange(gfx::Rect{rx, row1_y, nav_w, ctrl_h});
    rx -= (gap + tog_w);
    word_btn_->arrange(gfx::Rect{rx, row1_y, tog_w, ctrl_h});
    rx -= (gap + tog_w);
    case_btn_->arrange(gfx::Rect{rx, row1_y, tog_w, ctrl_h});
    rx -= (gap + count_w);
    count_label_->arrange(gfx::Rect{rx, row1_y, count_w, ctrl_h});

    int32_t lx = bounds.x + pad_x;
    expand_btn_->arrange(gfx::Rect{lx, row1_y, expand_w, ctrl_h});
    lx += expand_w + gap;

    int32_t input_w = ui::max<int32_t>(100, rx - gap - lx);
    find_box_->arrange(gfx::Rect{lx, row1_y, input_w, ctrl_h});

    if (replace_mode_) {
        int32_t row2_y = bounds.y + FIND_ROW_HEIGHT + 4;
        int32_t rep_all_w = 104;
        int32_t rep_w = 88;
        int32_t r2x = bounds.x + bounds.w - pad_x;
        r2x -= rep_all_w;
        replace_all_btn_->arrange(gfx::Rect{r2x, row2_y, rep_all_w, ctrl_h});
        r2x -= (gap + rep_w);
        replace_btn_->arrange(gfx::Rect{r2x, row2_y, rep_w, ctrl_h});

        int32_t rep_in_w = ui::max<int32_t>(100, r2x - gap - lx);
        replace_box_->arrange(gfx::Rect{lx, row2_y, rep_in_w, ctrl_h});
    }
}

void FindBar::paint(ui::PaintContext &ctx) {
    if (!open_ || !visible_ || bounds_.w <= 0 || bounds_.h <= 0) {
        return;
    }
    const ui::ThemeTokens &t = ui::active_theme();
    ctx.fill_rect(bounds_, t.card_bg);
    ctx.fill_rect(gfx::Rect{bounds_.x, bounds_.y + bounds_.h - 1, bounds_.w, 1}, t.divider);
    paint_children(ctx);
}

bool FindBar::on_key(const ui::KeyEvent &ev) {
    if (!open_ || ev.kind != ui::KeyEventKind::Down) {
        return false;
    }
    bool shift = (ev.modifiers & ui::MOD_SHIFT) != 0;
    if (ev.keycode == KEY_ESC) {
        close();
        return true;
    }
    if (ev.keycode == KEY_F3) {
        if (shift) {
            if (on_find_prev) on_find_prev();
        } else {
            if (on_find_next) on_find_next();
        }
        return true;
    }
    if ((ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER) && shift &&
        host_ && host_->focused() == find_box_) {
        if (on_find_prev) {
            on_find_prev();
        }
        return true;
    }
    return false;
}

} // namespace editor
