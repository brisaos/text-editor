#include "tab_strip.hpp"

#include "font_manager.hpp"
#include "theme.hpp"

#include <string.h>

namespace editor {

namespace {

bool pt_in_rect(gfx::Rect r, int32_t x, int32_t y) {
    return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

ui::String ellipsize_utf8(const gfx::Font *f, const ui::String &text, int32_t max_w,
                          uint32_t scale_120) {
    if (text.empty() || max_w <= 8) {
        return ui::String();
    }
    if (!f) {
        size_t max_chars = static_cast<size_t>(ui::max<int32_t>(1, max_w / 7));
        if (text.size() <= max_chars) {
            return text;
        }
        if (max_chars <= 3) {
            return text.substr(0, max_chars);
        }
        ui::String out = text.substr(0, max_chars - 3);
        out.append("...");
        return out;
    }
    int32_t full_w = ui::phys_to_logical(f->measure_text(text.c_str(), text.size()).width, scale_120);
    if (full_w <= max_w) {
        return text;
    }
    const char *dots = "...";
    int32_t dots_w = ui::phys_to_logical(f->measure_text(dots, 3).width, scale_120);
    int32_t budget = ui::max<int32_t>(0, max_w - dots_w);

    size_t best = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t next = i + 1;
        while (next < text.size() && (static_cast<unsigned char>(text[next]) & 0xC0u) == 0x80u) {
            next++;
        }
        int32_t w = ui::phys_to_logical(f->measure_text(text.c_str(), next).width, scale_120);
        if (w > budget) {
            break;
        }
        best = next;
        i = next;
    }
    ui::String out = text.substr(0, best);
    out.append(dots);
    return out;
}

} // namespace

TabStrip::TabStrip()
    : active_index_(0), scroll_x_(0), hovered_tab_(-1), hovered_close_(false), hovered_new_(false),
      hovered_left_(false), hovered_right_(false) {
    set_fixed_height(STRIP_HEIGHT);
    set_accessible_name("Document Tabs");
}

void TabStrip::set_tabs(const ui::Vec<TabStripItem> &tabs, int32_t active_index) {
    tabs_ = tabs;
    if (tabs_.empty()) {
        active_index_ = -1;
    } else {
        active_index_ = ui::clamp<int32_t>(active_index, 0, static_cast<int32_t>(tabs_.size()) - 1);
    }
    clamp_scroll();
    if (active_index_ >= 0) {
        ensure_tab_visible(active_index_);
    }
    invalidate();
}

void TabStrip::set_active_index(int32_t index) {
    if (tabs_.empty()) {
        active_index_ = -1;
        return;
    }
    int32_t clamped = ui::clamp<int32_t>(index, 0, static_cast<int32_t>(tabs_.size()) - 1);
    if (clamped == active_index_) {
        return;
    }
    active_index_ = clamped;
    ensure_tab_visible(active_index_);
    invalidate();
}

TabStrip::Layout TabStrip::compute_layout() const {
    Layout l;
    int32_t pad_l = 8;
    int32_t pad_r = 8;
    int32_t avail_w = ui::max<int32_t>(0, bounds_.w - pad_l - pad_r - NEW_BTN_SIZE - 8);
    size_t n = tabs_.size();

    if (n == 0) {
        l.strip_left = bounds_.x + pad_l;
        l.strip_right = l.strip_left;
        l.new_btn = gfx::Rect{bounds_.x + pad_l, bounds_.y + (bounds_.h - NEW_BTN_SIZE) / 2,
                              NEW_BTN_SIZE, NEW_BTN_SIZE};
        return l;
    }

    int32_t per_tab = avail_w / static_cast<int32_t>(n);
    if (per_tab >= MIN_TAB_WIDTH) {
        l.tab_w = ui::min<int32_t>(MAX_TAB_WIDTH, per_tab);
        l.overflow = false;
        l.strip_left = bounds_.x + pad_l;
        l.strip_right = l.strip_left + static_cast<int32_t>(n) * l.tab_w;
        l.new_btn = gfx::Rect{l.strip_right + 6, bounds_.y + (bounds_.h - NEW_BTN_SIZE) / 2,
                              NEW_BTN_SIZE, NEW_BTN_SIZE};
    } else {
        l.tab_w = MIN_TAB_WIDTH;
        l.overflow = true;
        int32_t btn_y = bounds_.y + (bounds_.h - NEW_BTN_SIZE) / 2;
        l.left_btn = gfx::Rect{bounds_.x + 4, btn_y, SCROLL_BTN_W, NEW_BTN_SIZE};
        l.new_btn = gfx::Rect{bounds_.x + bounds_.w - pad_r - NEW_BTN_SIZE, btn_y, NEW_BTN_SIZE,
                              NEW_BTN_SIZE};
        l.right_btn = gfx::Rect{l.new_btn.x - 4 - SCROLL_BTN_W, btn_y, SCROLL_BTN_W, NEW_BTN_SIZE};
        l.strip_left = l.left_btn.x + l.left_btn.w + 4;
        l.strip_right = ui::max(l.strip_left, l.right_btn.x - 4);
    }
    return l;
}

int32_t TabStrip::max_scroll_x(const Layout &l) const {
    if (!l.overflow || tabs_.empty()) {
        return 0;
    }
    int32_t content_w = static_cast<int32_t>(tabs_.size()) * l.tab_w;
    int32_t view_w = ui::max<int32_t>(0, l.strip_right - l.strip_left);
    return ui::max<int32_t>(0, content_w - view_w);
}

void TabStrip::clamp_scroll() {
    Layout l = compute_layout();
    scroll_x_ = ui::clamp<int32_t>(scroll_x_, 0, max_scroll_x(l));
}

void TabStrip::ensure_tab_visible(int32_t index) {
    if (index < 0 || static_cast<size_t>(index) >= tabs_.size()) {
        return;
    }
    Layout l = compute_layout();
    if (!l.overflow) {
        scroll_x_ = 0;
        return;
    }
    int32_t view_w = ui::max<int32_t>(1, l.strip_right - l.strip_left);
    int32_t tab_left = index * l.tab_w;
    int32_t tab_right = tab_left + l.tab_w;
    if (tab_left < scroll_x_) {
        scroll_x_ = tab_left;
    } else if (tab_right > scroll_x_ + view_w) {
        scroll_x_ = tab_right - view_w;
    }
    clamp_scroll();
}

gfx::Rect TabStrip::tab_rect(size_t index) const {
    if (index >= tabs_.size()) {
        return gfx::Rect{0, 0, 0, 0};
    }
    Layout l = compute_layout();
    int32_t x = l.strip_left + static_cast<int32_t>(index) * l.tab_w - (l.overflow ? scroll_x_ : 0);
    return gfx::Rect{x, bounds_.y + 4, l.tab_w - 2, ui::max<int32_t>(0, bounds_.h - 4)};
}

gfx::Rect TabStrip::tab_close_rect(size_t index) const {
    gfx::Rect tr = tab_rect(index);
    if (tr.w < 36 || tr.h < 20) {
        return gfx::Rect{0, 0, 0, 0};
    }
    int32_t sz = 18;
    return gfx::Rect{tr.x + tr.w - sz - 6, tr.y + (tr.h - sz) / 2, sz, sz};
}

gfx::Rect TabStrip::new_button_rect() const {
    return compute_layout().new_btn;
}

int32_t TabStrip::hit_tab(int32_t x, int32_t y, bool *out_on_close) const {
    if (out_on_close) {
        *out_on_close = false;
    }
    Layout l = compute_layout();
    if (x < l.strip_left || x >= l.strip_right || y < bounds_.y || y >= bounds_.y + bounds_.h) {
        return -1;
    }
    for (size_t i = 0; i < tabs_.size(); i++) {
        gfx::Rect r = tab_rect(i);
        if (pt_in_rect(r, x, y)) {
            if (out_on_close && pt_in_rect(tab_close_rect(i), x, y)) {
                *out_on_close = true;
            }
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

ui::Size TabStrip::measure(ui::Size available) {
    int32_t w = (available.w > 0 && available.w < 100000) ? available.w : 640;
    measured_size_ = apply_constraints(ui::Size{w, STRIP_HEIGHT});
    return measured_size_;
}

void TabStrip::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);
    clamp_scroll();
}

void TabStrip::paint(ui::PaintContext &ctx) {
    if (!visible_ || bounds_.w <= 0 || bounds_.h <= 0) {
        return;
    }
    const ui::ThemeTokens &t = ui::active_theme();
    const gfx::Font *f = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());
    int32_t fh = f ? ui::phys_to_logical(f->line_height(), ctx.scale_120()) : 14;

    /* Bottom hairline separating tab strip from MenuBar/content; active tab paints over it. */
    ctx.fill_rect(gfx::Rect{bounds_.x, bounds_.y + bounds_.h - 1, bounds_.w, 1}, t.divider);

    Layout l = compute_layout();

    auto draw_icon_btn = [&](gfx::Rect r, const char *glyph, bool hovered, bool enabled_btn) {
        if (r.w <= 0 || r.h <= 0) {
            return;
        }
        if (hovered && enabled_btn) {
            ctx.fill_rounded_rect(r, 4, t.ctrl_hover);
        }
        gfx::Color c = enabled_btn ? t.text_primary : t.text_disabled;
        if (f) {
            int32_t gw = ui::phys_to_logical(f->measure_text(glyph, strlen(glyph)).width,
                                             ctx.scale_120());
            ctx.draw_text(*f, r.x + (r.w - gw) / 2, r.y + (r.h - fh) / 2, glyph, c);
        }
    };

    if (l.overflow) {
        draw_icon_btn(l.left_btn, "<", hovered_left_, scroll_x_ > 0);
        draw_icon_btn(l.right_btn, ">", hovered_right_, scroll_x_ < max_scroll_x(l));
    }

    gfx::Rect clip_strip{l.strip_left, bounds_.y, ui::max<int32_t>(0, l.strip_right - l.strip_left),
                         bounds_.h};
    if (clip_strip.w > 0 && ctx.push_clip(clip_strip)) {
        for (size_t i = 0; i < tabs_.size(); i++) {
            gfx::Rect tr = tab_rect(i);
            if (tr.x + tr.w < clip_strip.x || tr.x >= clip_strip.x + clip_strip.w) {
                continue;
            }
            bool active = (static_cast<int32_t>(i) == active_index_);
            bool hov = (static_cast<int32_t>(i) == hovered_tab_);

            if (active) {
                /* Active tab rises cleanly from the content surface below. */
                ctx.fill_rounded_rect(gfx::Rect{tr.x, tr.y, tr.w, tr.h + 4}, 6, t.layer_bg);
                ctx.stroke_rounded_rect(gfx::Rect{tr.x, tr.y, tr.w, tr.h + 4}, 6, 1, t.divider);
                ctx.fill_rect(gfx::Rect{tr.x + 1, bounds_.y + bounds_.h - 1, tr.w - 2, 1},
                              t.layer_bg);
            } else if (hov) {
                ctx.fill_rounded_rect(gfx::Rect{tr.x, tr.y + 1, tr.w, tr.h - 4}, 6, t.ctrl_hover);
            } else if (i + 1 < tabs_.size() && static_cast<int32_t>(i + 1) != active_index_) {
                ctx.fill_rect(gfx::Rect{tr.x + tr.w, tr.y + 8, 1, ui::max(4, tr.h - 16)}, t.divider);
            }

            int32_t text_x = tr.x + 10;
            if (tabs_[i].dirty) {
                /* Accent dot indicating unsaved changes. */
                int32_t dot_sz = 6;
                int32_t dot_y = tr.y + (tr.h - dot_sz) / 2;
                ctx.fill_rounded_rect(gfx::Rect{text_x, dot_y, dot_sz, dot_sz}, 3, t.accent);
                text_x += dot_sz + 6;
            }

            gfx::Rect cr = tab_close_rect(i);
            int32_t text_max_w = ui::max<int32_t>(8, (cr.w > 0 ? cr.x : (tr.x + tr.w)) - text_x - 4);
            ui::String label = ellipsize_utf8(f, tabs_[i].title, text_max_w, ctx.scale_120());
            if (f && !label.empty()) {
                gfx::Color tc = active ? t.text_primary : t.text_secondary;
                ctx.draw_text_len(*f, text_x, tr.y + (tr.h - fh) / 2, label.c_str(), label.size(),
                                  tc);
            }

            if (cr.w > 0 && (active || hov)) {
                if (hov && hovered_close_) {
                    ctx.fill_rounded_rect(cr, 4, t.ctrl_pressed);
                }
                int32_t cx = cr.x + cr.w / 2;
                int32_t cy = cr.y + cr.h / 2;
                gfx::Color xc = (hov && hovered_close_) ? t.text_primary : t.text_secondary;
                ctx.draw_line_aa(cx - 3, cy - 3, cx + 3, cy + 3, xc);
                ctx.draw_line_aa(cx + 3, cy - 3, cx - 3, cy + 3, xc);
            }
        }
        ctx.pop_clip();
    }

    draw_icon_btn(l.new_btn, "+", hovered_new_, true);
}

bool TabStrip::on_pointer(const ui::PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    Layout l = compute_layout();
    bool hit_close = false;
    int32_t hit = hit_tab(ev.x, ev.y, &hit_close);
    bool on_new = pt_in_rect(l.new_btn, ev.x, ev.y);
    bool on_left = l.overflow && pt_in_rect(l.left_btn, ev.x, ev.y);
    bool on_right = l.overflow && pt_in_rect(l.right_btn, ev.x, ev.y);

    if (ev.kind == ui::PointerEventKind::Motion || ev.kind == ui::PointerEventKind::Enter) {
        if (hit != hovered_tab_ || hit_close != hovered_close_ || on_new != hovered_new_ ||
            on_left != hovered_left_ || on_right != hovered_right_) {
            hovered_tab_ = hit;
            hovered_close_ = hit_close;
            hovered_new_ = on_new;
            hovered_left_ = on_left;
            hovered_right_ = on_right;
            if (hit >= 0 && static_cast<size_t>(hit) < tabs_.size()) {
                set_tooltip(tabs_[static_cast<size_t>(hit)].tooltip.c_str());
            } else {
                set_tooltip("");
            }
            invalidate();
        }
        return false;
    }

    if (ev.kind == ui::PointerEventKind::Down) {
        if (ev.button == ui::MouseButton::Middle && hit >= 0) {
            if (on_close) {
                on_close(hit);
            }
            return true;
        }
        if (ev.button == ui::MouseButton::Left) {
            if (on_new) {
                if (on_new_tab) {
                    on_new_tab();
                }
                return true;
            }
            if (on_left) {
                scroll_x_ = ui::max<int32_t>(0, scroll_x_ - l.tab_w);
                invalidate();
                return true;
            }
            if (on_right) {
                scroll_x_ = ui::min<int32_t>(max_scroll_x(l), scroll_x_ + l.tab_w);
                invalidate();
                return true;
            }
            if (hit >= 0) {
                if (hit_close) {
                    if (on_close) {
                        on_close(hit);
                    }
                } else {
                    set_active_index(hit);
                    if (on_select) {
                        on_select(hit);
                    }
                }
                return true;
            }
        }
    }

    return false;
}

bool TabStrip::on_wheel(const ui::WheelEvent &ev) {
    Layout l = compute_layout();
    if (!l.overflow || tabs_.empty()) {
        return false;
    }
    int32_t delta = (ev.dx != 0) ? ev.dx : ev.dy;
    if (delta == 0) {
        return false;
    }
    int32_t next = ui::clamp<int32_t>(scroll_x_ + (delta > 0 ? 64 : -64), 0, max_scroll_x(l));
    if (next != scroll_x_) {
        scroll_x_ = next;
        invalidate();
        return true;
    }
    return false;
}

void TabStrip::on_hover_changed(bool hovered) {
    if (!hovered) {
        hovered_tab_ = -1;
        hovered_close_ = false;
        hovered_new_ = false;
        hovered_left_ = false;
        hovered_right_ = false;
        invalidate();
    }
}

} // namespace editor
