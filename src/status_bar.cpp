#include "status_bar.hpp"

#include "font_manager.hpp"
#include "i18n_local.hpp"
#include "theme.hpp"

#include <stdio.h>
#include <string.h>

namespace editor {

namespace {

bool pt_in_rect(gfx::Rect r, int32_t x, int32_t y) {
    return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

const char *encoding_label_key(Encoding enc) {
    switch (enc) {
    case Encoding::Utf8Bom:
        return "editor.status.enc_utf8_bom";
    case Encoding::Latin1Lossy:
        return "editor.status.enc_latin1";
    case Encoding::BinaryReadOnly:
        return "editor.status.enc_binary";
    case Encoding::Utf8:
    default:
        return "editor.status.enc_utf8";
    }
}

} // namespace

StatusBar::StatusBar() : notice_is_error_(false), hovered_pill_(PillId::None) {
    set_fixed_height(BAR_HEIGHT);
    set_accessible_name("Status Bar");
}

void StatusBar::set_info(const StatusInfo &info) {
    info_ = info;
    invalidate();
}

void StatusBar::set_notice(const char *message, bool is_error) {
    notice_ = message ? message : "";
    notice_is_error_ = is_error;
    invalidate();
}

void StatusBar::clear_notice() {
    if (!notice_.empty()) {
        notice_.clear();
        notice_is_error_ = false;
        invalidate();
    }
}

ui::String StatusBar::format_bytes(size_t bytes) {
    if (bytes < 1024u) {
        return ui::String::format("%zu B", bytes);
    }
    if (bytes < 1024u * 1024u) {
        return ui::String::format("%.1f KiB", static_cast<double>(bytes) / 1024.0);
    }
    return ui::String::format("%.1f MiB", static_cast<double>(bytes) / (1024.0 * 1024.0));
}

ui::String StatusBar::format_summary() const {
    char num[32];
    snprintf(num, sizeof(num), "%zu", info_.total_lines);
    ui::String lines_str = (info_.total_lines == 1u)
                               ? ui::String(tr("editor.status.lines_one"))
                               : tr_fmt("editor.status.lines_many", num);
    ui::String sz_str = format_bytes(info_.total_bytes);
    return ui::String::format("%s  \xC2\xB7  %s", lines_str.c_str(), sz_str.c_str());
}

void StatusBar::rebuild_pills(uint32_t scale_120) const {
    pills_.clear();
    const gfx::Font *f = ui::fonts().get_style(ui::TextStyle::Caption, scale_120);

    auto measure_w = [&](const ui::String &s) -> int32_t {
        if (f) {
            return ui::phys_to_logical(f->measure_text(s.c_str(), s.size()).width, scale_120);
        }
        return static_cast<int32_t>(s.size()) * 7;
    };

    /* Build pills from right to left so the most compact global metadata stays right-aligned. */
    char ln_buf[32], col_buf[32];
    snprintf(ln_buf, sizeof(ln_buf), "%zu", info_.line);
    snprintf(col_buf, sizeof(col_buf), "%zu", info_.column);
    ui::String cursor_txt = tr_fmt("editor.status.ln_col", ln_buf, col_buf);
    if (info_.selection_chars > 0) {
        char sel_buf[32];
        snprintf(sel_buf, sizeof(sel_buf), "%zu", info_.selection_chars);
        cursor_txt.append(" ");
        cursor_txt.append(tr_fmt("editor.status.sel", sel_buf));
    }

    PillLayout items[5];
    items[0] = PillLayout{PillId::Syntax, ui::String(tr(syntax_mode_i18n_key(info_.syntax_mode))),
                          gfx::Rect{0, 0, 0, 0}, true};
    items[1] = PillLayout{PillId::Encoding, ui::String(tr(encoding_label_key(info_.encoding))),
                          gfx::Rect{0, 0, 0, 0}, false};
    items[2] = PillLayout{
        PillId::Eol,
        ui::String(tr(info_.eol_style == EolStyle::CRLF ? "editor.status.eol_crlf"
                                                        : "editor.status.eol_lf")),
        gfx::Rect{0, 0, 0, 0}, !info_.read_only};
    items[3] = PillLayout{PillId::Zoom, ui::String::format("%d%%", info_.zoom_percent),
                          gfx::Rect{0, 0, 0, 0}, true};
    items[4] = PillLayout{PillId::Cursor, ui::move(cursor_txt), gfx::Rect{0, 0, 0, 0}, true};

    int32_t right_x = bounds_.x + bounds_.w - 6;
    int32_t min_x = bounds_.x + 120;
    for (int i = 0; i < 5; i++) {
        int32_t pw = measure_w(items[i].text) + 16;
        int32_t px = right_x - pw;
        if (px < min_x && i > 0) {
            break;
        }
        items[i].rect = gfx::Rect{px, bounds_.y + 3, pw, ui::max<int32_t>(16, bounds_.h - 6)};
        pills_.push_back(ui::move(items[i]));
        right_x = px - 2;
    }
}

gfx::Rect StatusBar::pill_rect(PillId id) const {
    rebuild_pills(120u);
    for (size_t i = 0; i < pills_.size(); i++) {
        if (pills_[i].id == id) {
            return pills_[i].rect;
        }
    }
    return gfx::Rect{0, 0, 0, 0};
}

ui::Size StatusBar::measure(ui::Size available) {
    int32_t w = (available.w > 0 && available.w < 100000) ? available.w : 640;
    measured_size_ = apply_constraints(ui::Size{w, BAR_HEIGHT});
    return measured_size_;
}

void StatusBar::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);
    rebuild_pills(120u);
}

void StatusBar::paint(ui::PaintContext &ctx) {
    if (!visible_ || bounds_.w <= 0 || bounds_.h <= 0) {
        return;
    }
    const ui::ThemeTokens &t = ui::active_theme();
    ctx.fill_rect(bounds_, t.layer_bg);
    ctx.fill_rect(gfx::Rect{bounds_.x, bounds_.y, bounds_.w, 1}, t.divider);

    rebuild_pills(ctx.scale_120());
    const gfx::Font *f = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());
    int32_t fh = f ? ui::phys_to_logical(f->line_height(), ctx.scale_120()) : 14;
    int32_t text_y = bounds_.y + (bounds_.h - fh) / 2;

    int32_t left_limit = bounds_.x + bounds_.w - 12;
    for (size_t i = 0; i < pills_.size(); i++) {
        const PillLayout &p = pills_[i];
        if (p.rect.x - 10 < left_limit) {
            left_limit = p.rect.x - 10;
        }
        if (p.clickable && hovered_pill_ == p.id) {
            ctx.fill_rounded_rect(p.rect, 4, t.ctrl_hover);
        }
        if (i + 1 < pills_.size()) {
            ctx.fill_rect(gfx::Rect{p.rect.x - 1, bounds_.y + 6, 1, bounds_.h - 12}, t.divider);
        }
        if (f) {
            gfx::Color c = (p.clickable && hovered_pill_ == p.id) ? t.text_primary
                                                                  : t.text_secondary;
            ctx.draw_text_len(*f, p.rect.x + 8, text_y, p.text.c_str(), p.text.size(), c);
        }
    }

    int32_t left_x = bounds_.x + 12;
    int32_t left_w = ui::max<int32_t>(0, left_limit - left_x);
    if (left_w > 16 && f && ctx.push_clip(gfx::Rect{left_x, bounds_.y, left_w, bounds_.h})) {
        ui::String left_text = !notice_.empty() ? notice_ : format_summary();
        gfx::Color lc = !notice_.empty() ? (notice_is_error_ ? t.danger : t.accent)
                                         : t.text_secondary;
        ctx.draw_text_len(*f, left_x, text_y, left_text.c_str(), left_text.size(), lc);
        ctx.pop_clip();
    }
}

bool StatusBar::on_pointer(const ui::PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    rebuild_pills(120u);
    PillId hit = PillId::None;
    for (size_t i = 0; i < pills_.size(); i++) {
        if (pills_[i].clickable && pt_in_rect(pills_[i].rect, ev.x, ev.y)) {
            hit = pills_[i].id;
            break;
        }
    }

    if (ev.kind == ui::PointerEventKind::Motion || ev.kind == ui::PointerEventKind::Enter) {
        if (hit != hovered_pill_) {
            hovered_pill_ = hit;
            invalidate();
        }
        return false;
    }

    if (ev.kind == ui::PointerEventKind::Down && ev.button == ui::MouseButton::Left &&
        hit != PillId::None) {
        switch (hit) {
        case PillId::Cursor:
            if (on_cursor_click) on_cursor_click();
            return true;
        case PillId::Zoom:
            if (on_zoom_click) on_zoom_click();
            return true;
        case PillId::Eol:
            if (on_eol_click) on_eol_click();
            return true;
        case PillId::Syntax:
            if (on_syntax_click) on_syntax_click();
            return true;
        case PillId::Encoding:
        case PillId::None:
        default:
            break;
        }
    }
    return false;
}

void StatusBar::on_hover_changed(bool hovered) {
    if (!hovered && hovered_pill_ != PillId::None) {
        hovered_pill_ = PillId::None;
        invalidate();
    }
}

} // namespace editor
