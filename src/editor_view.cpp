#include "editor_view.hpp"

#include "i18n_local.hpp"
#include "theme.hpp"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

namespace editor {

namespace {

inline bool is_utf8_cont(unsigned char c) {
    return (c & 0xC0u) == 0x80u;
}

size_t utf8_step_next(const char *s, size_t len, size_t pos) {
    if (pos >= len) {
        return len;
    }
    pos++;
    while (pos < len && is_utf8_cont(static_cast<unsigned char>(s[pos]))) {
        pos++;
    }
    return pos;
}

int32_t count_digits(size_t n) {
    int32_t d = 1;
    while (n >= 10) {
        n /= 10;
        d++;
    }
    return d;
}

bool is_printable_ascii_no_tab(const char *s, size_t len) {
    for (size_t i = 0; i < len; i++) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x20u || c >= 0x7Fu) {
            return false;
        }
    }
    return true;
}

bool rect_contains(gfx::Rect r, int32_t x, int32_t y) {
    return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

} // namespace

EditorView::EditorView()
    : doc_(nullptr), loop_(nullptr), word_wrap_(false), show_line_numbers_(true),
      use_monospace_(true), insert_spaces_(true), syntax_enabled_(true),
      syntax_mode_(SyntaxMode::Plain), tab_width_(4), zoom_percent_(100), scroll_x_(0),
      scroll_y_(0), drag_mode_(DragMode::None), drag_origin_px_(0), drag_origin_scroll_(0),
      gutter_anchor_line_(0), last_drag_x_(0), last_drag_y_(0), autoscroll_timer_id_(0),
      wrap_cache_valid_(false), cached_rev_(0), cached_line_count_(0), cached_wrap_width_(0),
      cached_font_px_(0), cached_mono_(true), cached_tab_width_(4), cached_text_scale_(1.0f),
      cached_max_line_px_(0), cached_syntax_rev_(0), cached_syntax_mode_(SyntaxMode::Plain) {
    set_focusable(true);
    set_accessible_name("Text Editor");
}

EditorView::~EditorView() {
    stop_autoscroll_timer();
    context_menu_.close();
}

void EditorView::set_event_loop(ui::EventLoop *loop) {
    if (loop_ == loop) {
        return;
    }
    stop_autoscroll_timer();
    loop_ = loop;
}

void EditorView::set_document(TextBuffer *doc) {
    stop_autoscroll_timer();
    drag_mode_ = DragMode::None;
    ime_.clear();
    context_menu_.close();
    doc_ = doc;
    scroll_x_ = 0;
    scroll_y_ = 0;
    syntax_states_.clear();
    invalidate_wrap_cache();
    clamp_scroll();
    invalidate();
}

void EditorView::set_word_wrap(bool wrap) {
    if (word_wrap_ == wrap) {
        return;
    }
    word_wrap_ = wrap;
    if (word_wrap_) {
        scroll_x_ = 0;
    }
    invalidate_wrap_cache();
    clamp_scroll();
    ensure_caret_visible();
    invalidate();
    if (on_word_wrap_changed) {
        on_word_wrap_changed(word_wrap_);
    }
}

void EditorView::set_show_line_numbers(bool show) {
    if (show_line_numbers_ == show) {
        return;
    }
    show_line_numbers_ = show;
    invalidate_wrap_cache();
    clamp_scroll();
    invalidate();
    if (on_line_numbers_changed) {
        on_line_numbers_changed(show_line_numbers_);
    }
}

void EditorView::set_use_monospace(bool mono) {
    if (use_monospace_ == mono) {
        return;
    }
    use_monospace_ = mono;
    invalidate_wrap_cache();
    clamp_scroll();
    invalidate();
}

void EditorView::set_syntax_mode(SyntaxMode mode) {
    if (syntax_mode_ == mode) {
        return;
    }
    syntax_mode_ = mode;
    syntax_states_.clear();
    invalidate();
}

void EditorView::set_syntax_highlighting(bool enabled) {
    if (syntax_enabled_ == enabled) {
        return;
    }
    syntax_enabled_ = enabled;
    syntax_states_.clear();
    invalidate();
}

void EditorView::set_tab_width(int32_t width) {
    int32_t clamped = ui::clamp(width, 1, 16);
    if (tab_width_ == clamped) {
        return;
    }
    tab_width_ = clamped;
    invalidate_wrap_cache();
    clamp_scroll();
    invalidate();
}

void EditorView::set_zoom_percent(int32_t percent) {
    int32_t clamped = ui::clamp(percent, MIN_ZOOM, MAX_ZOOM);
    if (zoom_percent_ == clamped) {
        return;
    }
    zoom_percent_ = clamped;
    invalidate_wrap_cache();
    clamp_scroll();
    ensure_caret_visible();
    invalidate();
    if (on_zoom_changed) {
        on_zoom_changed(zoom_percent_);
    }
}

void EditorView::set_search_highlight(const char *query, const SearchOptions &opts) {
    search_query_ = query ? query : "";
    search_opts_ = opts;
    invalidate();
}

void EditorView::clear_search_highlight() {
    if (!search_query_.empty()) {
        search_query_.clear();
        invalidate();
    }
}

ui::String EditorView::normalize_pasted_newlines(const char *utf8, size_t len) {
    ui::String out;
    if (!utf8 || len == 0) {
        return out;
    }
    out.reserve(len + 1);
    for (size_t i = 0; i < len; i++) {
        if (utf8[i] == '\r') {
            if (i + 1 < len && utf8[i + 1] == '\n') {
                i++;
            }
            out.push_back('\n');
        } else {
            out.push_back(utf8[i]);
        }
    }
    return out;
}

bool EditorView::guard_writable() {
    if (!doc_) {
        return false;
    }
    if (doc_->read_only()) {
        if (on_readonly_blocked) {
            on_readonly_blocked();
        }
        return false;
    }
    return true;
}

bool EditorView::copy() const {
    if (!doc_ || !doc_->has_selection()) {
        return false;
    }
    ui::String sel = doc_->selected_text();
    ui::clipboard().set_text(sel);
    return true;
}

bool EditorView::cut() {
    if (!guard_writable() || !doc_->has_selection()) {
        return false;
    }
    ui::clipboard().set_text(doc_->selected_text());
    if (doc_->delete_selection()) {
        notify_document_changed();
        return true;
    }
    return false;
}

bool EditorView::paste() {
    if (!guard_writable()) {
        return false;
    }
    ui::String clip = ui::clipboard().text();
    if (clip.empty()) {
        return false;
    }
    ui::String norm = normalize_pasted_newlines(clip.c_str(), clip.size());
    if (norm.empty()) {
        return false;
    }
    if (doc_->insert(norm.c_str(), norm.size(), false)) {
        notify_document_changed();
        return true;
    }
    return false;
}

bool EditorView::delete_selection() {
    if (!guard_writable() || !doc_->has_selection()) {
        return false;
    }
    if (doc_->delete_selection()) {
        notify_document_changed();
        return true;
    }
    return false;
}

void EditorView::select_all() {
    if (!doc_) {
        return;
    }
    doc_->select_all();
    invalidate();
    notify_caret_changed();
}

bool EditorView::undo() {
    if (!guard_writable()) {
        return false;
    }
    if (doc_->undo()) {
        notify_document_changed();
        return true;
    }
    return false;
}

bool EditorView::redo() {
    if (!guard_writable()) {
        return false;
    }
    if (doc_->redo()) {
        notify_document_changed();
        return true;
    }
    return false;
}

bool EditorView::insert_auto_indented_newline() {
    if (!guard_writable()) {
        return false;
    }
    size_t pos = doc_->sel_start();
    size_t line = doc_->line_from_offset(pos);
    size_t ls = doc_->line_start(line);
    size_t indent_end = ls;
    while (indent_end < pos) {
        char c = doc_->byte_at(indent_end);
        if (c != ' ' && c != '\t') {
            break;
        }
        indent_end++;
    }
    ui::String nl("\n");
    if (indent_end > ls) {
        nl.append(doc_->slice(ls, indent_end - ls));
    }
    if (doc_->insert(nl.c_str(), nl.size(), false)) {
        notify_document_changed();
        return true;
    }
    return false;
}

bool EditorView::insert_timestamp() {
    if (!guard_writable()) {
        return false;
    }
    time_t now = time(nullptr);
    struct tm tm_buf {};
    if (localtime_r(&now, &tm_buf) == nullptr) {
        return false;
    }
    char ts[32];
    int n = snprintf(ts, sizeof(ts), "%02d:%02d %04d-%02d-%02d", tm_buf.tm_hour, tm_buf.tm_min,
                     tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday);
    if (n <= 0) {
        return false;
    }
    if (doc_->insert(ts, static_cast<size_t>(n), false)) {
        notify_document_changed();
        return true;
    }
    return false;
}

void EditorView::page_up(bool extend) {
    if (!doc_) {
        return;
    }
    gfx::Rect vp = text_viewport_rect();
    int32_t lh = line_height();
    size_t rows = static_cast<size_t>(ui::max<int32_t>(1, (vp.h - TEXT_PAD_Y * 2) / lh));
    size_t cur_vrow = logical_offset_to_visual_row(doc_->caret());
    size_t dst_vrow = (cur_vrow > rows) ? (cur_vrow - rows) : 0u;
    ui::Point cur_pt = point_from_offset(doc_->caret());
    size_t dst_line = 0, dst_sub = 0;
    visual_row_to_logical(dst_vrow, &dst_line, &dst_sub);
    scroll_y_ = ui::max<int32_t>(0, scroll_y_ - static_cast<int32_t>(rows) * lh);
    clamp_scroll();
    int32_t target_y = vp.y + TEXT_PAD_Y + static_cast<int32_t>(dst_vrow) * lh - scroll_y_ + 2;
    size_t next_off = offset_from_point(cur_pt.x, target_y);
    doc_->set_caret(next_off, extend);
    ensure_caret_visible();
    invalidate();
    notify_caret_changed();
}

void EditorView::page_down(bool extend) {
    if (!doc_) {
        return;
    }
    gfx::Rect vp = text_viewport_rect();
    int32_t lh = line_height();
    size_t rows = static_cast<size_t>(ui::max<int32_t>(1, (vp.h - TEXT_PAD_Y * 2) / lh));
    size_t total = total_visual_rows();
    size_t cur_vrow = logical_offset_to_visual_row(doc_->caret());
    size_t last_vrow = (total > 0) ? (total - 1) : 0u;
    size_t dst_vrow = (cur_vrow + rows < last_vrow) ? (cur_vrow + rows) : last_vrow;
    ui::Point cur_pt = point_from_offset(doc_->caret());
    scroll_y_ += static_cast<int32_t>(rows) * lh;
    clamp_scroll();
    int32_t target_y = vp.y + TEXT_PAD_Y + static_cast<int32_t>(dst_vrow) * lh - scroll_y_ + 2;
    size_t next_off = offset_from_point(cur_pt.x, target_y);
    doc_->set_caret(next_off, extend);
    ensure_caret_visible();
    invalidate();
    notify_caret_changed();
}

/* ---------------- ui::ImeClient ---------------- */

void EditorView::ime_set_preedit(const char *utf8, int32_t cursor_begin, int32_t cursor_end) {
    if (!doc_ || doc_->read_only()) {
        return;
    }
    if (!utf8 || !utf8[0]) {
        ime_.clear();
    } else {
        ime_.preedit = utf8;
        ime_.cursor_begin = cursor_begin;
        ime_.cursor_end = cursor_end;
        ime_.active = true;
    }
    ensure_caret_visible();
    invalidate();
}

void EditorView::ime_commit_text(const char *utf8) {
    ime_.clear();
    if (!guard_writable()) {
        invalidate();
        return;
    }
    if (utf8 && utf8[0]) {
        ui::String norm = normalize_pasted_newlines(utf8, strlen(utf8));
        if (!norm.empty() && doc_->insert(norm.c_str(), norm.size(), true)) {
            notify_document_changed();
            return;
        }
    }
    invalidate();
}

void EditorView::ime_delete_surrounding(size_t before_bytes, size_t after_bytes) {
    if (!guard_writable()) {
        return;
    }
    size_t caret = doc_->caret();
    size_t s = (before_bytes >= caret) ? 0u : (caret - before_bytes);
    size_t e = (after_bytes > doc_->size() - caret) ? doc_->size() : (caret + after_bytes);
    s = doc_->utf8_clamp_boundary(s);
    e = doc_->utf8_clamp_boundary(e);
    if (e > s && doc_->replace_range(s, e, "", 0, false)) {
        notify_document_changed();
    }
}

void EditorView::ime_surrounding_text(ui::String *out_text, size_t *out_cursor,
                                      size_t *out_anchor) const {
    if (!doc_) {
        if (out_text) out_text->clear();
        if (out_cursor) *out_cursor = 0;
        if (out_anchor) *out_anchor = 0;
        return;
    }
    size_t total = doc_->size();
    size_t caret = doc_->caret();
    size_t anchor = doc_->anchor();
    size_t win_start = 0;
    size_t win_end = total;

    if (total > IME_SURROUNDING_MAX_BYTES) {
        size_t half = IME_SURROUNDING_MAX_BYTES / 2u;
        win_start = (caret > half) ? (caret - half) : 0u;
        win_start = doc_->utf8_clamp_boundary(win_start);
        win_end = ui::min(total, win_start + IME_SURROUNDING_MAX_BYTES);
        win_end = doc_->utf8_clamp_boundary(win_end);
    }

    if (out_text) {
        *out_text = doc_->slice(win_start, win_end - win_start);
    }
    if (out_cursor) {
        *out_cursor = ui::clamp(caret, win_start, win_end) - win_start;
    }
    if (out_anchor) {
        *out_anchor = ui::clamp(anchor, win_start, win_end) - win_start;
    }
}

gfx::Rect EditorView::ime_cursor_rect() const {
    ui::Point pt = doc_ ? point_from_offset(doc_->caret()) : ui::Point{bounds_.x, bounds_.y};
    return gfx::Rect{pt.x, pt.y, 2, line_height()};
}

/* ---------------- Edge Auto-Scroll & Context Menu ---------------- */

void EditorView::stop_autoscroll_timer() {
    if (autoscroll_timer_id_ != 0 && loop_) {
        loop_->cancel_timer(autoscroll_timer_id_);
    }
    autoscroll_timer_id_ = 0;
}

void EditorView::step_edge_autoscroll() {
    if (!doc_ || (drag_mode_ != DragMode::TextSelect && drag_mode_ != DragMode::GutterSelect)) {
        stop_autoscroll_timer();
        return;
    }
    gfx::Rect vp = text_viewport_rect();
    int32_t dy = 0;
    int32_t dx = 0;
    int32_t lh = line_height();
    int32_t cw = space_width();

    if (last_drag_y_ < vp.y) {
        dy = -ui::max(lh, (vp.y - last_drag_y_) / 2);
    } else if (last_drag_y_ > vp.y + vp.h) {
        dy = ui::max(lh, (last_drag_y_ - (vp.y + vp.h)) / 2);
    }
    if (!word_wrap_ && drag_mode_ == DragMode::TextSelect) {
        if (last_drag_x_ < vp.x) {
            dx = -ui::max(cw * 2, (vp.x - last_drag_x_) / 2);
        } else if (last_drag_x_ > vp.x + vp.w) {
            dx = ui::max(cw * 2, (last_drag_x_ - (vp.x + vp.w)) / 2);
        }
    }

    if (dx == 0 && dy == 0) {
        stop_autoscroll_timer();
        return;
    }
    set_scroll(scroll_x_ + dx, scroll_y_ + dy);
    if (drag_mode_ == DragMode::TextSelect) {
        size_t off = offset_from_point(last_drag_x_, last_drag_y_);
        doc_->set_caret(off, true);
    } else {
        size_t off = offset_from_point(vp.x + TEXT_PAD_X, last_drag_y_);
        size_t cur_line = doc_->line_from_offset(off);
        size_t a_line = ui::min(gutter_anchor_line_, cur_line);
        size_t b_line = ui::max(gutter_anchor_line_, cur_line);
        size_t sel_s = doc_->line_start(a_line);
        size_t sel_e = doc_->line_end(b_line);
        if (sel_e < doc_->size()) {
            sel_e++;
        }
        doc_->set_selection(sel_s, sel_e);
    }
    invalidate();
    notify_caret_changed();
}

void EditorView::update_autoscroll_timer() {
    if (drag_mode_ != DragMode::TextSelect && drag_mode_ != DragMode::GutterSelect) {
        stop_autoscroll_timer();
        return;
    }
    gfx::Rect vp = text_viewport_rect();
    bool outside_y = (last_drag_y_ < vp.y || last_drag_y_ > vp.y + vp.h);
    bool outside_x = (!word_wrap_ && drag_mode_ == DragMode::TextSelect &&
                      (last_drag_x_ < vp.x || last_drag_x_ > vp.x + vp.w));
    if (outside_y || outside_x) {
        step_edge_autoscroll();
        if (loop_ && autoscroll_timer_id_ == 0) {
            autoscroll_timer_id_ = loop_->add_timer(40, 40, [this]() { step_edge_autoscroll(); });
        }
    } else {
        stop_autoscroll_timer();
    }
}

void EditorView::show_context_menu_at(int32_t x, int32_t y) {
    if (!host_ || !doc_) {
        return;
    }
    bool ro = doc_->read_only();
    bool has_sel = doc_->has_selection();

    context_menu_.clear_items();
    context_menu_.add_item(
        ui::MenuItem::action(tr("editor.edit.undo"), [this]() { undo(); }, "Ctrl+Z",
                             !ro && doc_->can_undo()));
    context_menu_.add_item(
        ui::MenuItem::action(tr("editor.edit.redo"), [this]() { redo(); }, "Ctrl+Y",
                             !ro && doc_->can_redo()));
    context_menu_.add_item(ui::MenuItem::sep());
    context_menu_.add_item(
        ui::MenuItem::action(tr("editor.edit.cut"), [this]() { cut(); }, "Ctrl+X",
                             !ro && has_sel));
    context_menu_.add_item(
        ui::MenuItem::action(tr("editor.edit.copy"), [this]() { copy(); }, "Ctrl+C", has_sel));
    context_menu_.add_item(
        ui::MenuItem::action(tr("editor.edit.paste"), [this]() { paste(); }, "Ctrl+V",
                             !ro && ui::clipboard().has_text()));
    context_menu_.add_item(
        ui::MenuItem::action(tr("editor.edit.delete"), [this]() { delete_selection(); }, "Del",
                             !ro && has_sel));
    context_menu_.add_item(ui::MenuItem::sep());
    context_menu_.add_item(
        ui::MenuItem::action(tr("editor.edit.select_all"), [this]() { select_all(); }, "Ctrl+A",
                             !doc_->empty()));
    context_menu_.show_at(host_, x, y);
}

/* ---------------- Metrics & Layout ---------------- */

uint32_t EditorView::logical_font_px() const {
    int32_t px = (BASE_FONT_PX * zoom_percent_ + 50) / 100;
    return static_cast<uint32_t>(ui::clamp(px, 7, 48));
}

ui::FontRole EditorView::font_role() const {
    return use_monospace_ ? ui::FontRole::Mono : ui::FontRole::Regular;
}

int32_t EditorView::line_height() const {
    const gfx::Font *f = ui::fonts().get(font_role(), logical_font_px(), 120u);
    if (f && f->line_height() > 0) {
        return ui::max<int32_t>(14, f->line_height() + 4);
    }
    int32_t scaled = static_cast<int32_t>(static_cast<float>(logical_font_px()) *
                                          ui::fonts().text_scale() * 1.45f +
                                          0.5f);
    return ui::max<int32_t>(14, scaled);
}

int32_t EditorView::space_width() const {
    const gfx::Font *f = ui::fonts().get(font_role(), logical_font_px(), 120u);
    if (f) {
        int32_t w = f->measure_text("M", 1).width;
        if (w > 0) {
            return w;
        }
    }
    int32_t scaled = static_cast<int32_t>(static_cast<float>(logical_font_px()) *
                                          ui::fonts().text_scale() * 0.60f +
                                          0.5f);
    return ui::max<int32_t>(6, scaled);
}

int32_t EditorView::gutter_width() const {
    if (!show_line_numbers_) {
        return 0;
    }
    size_t lines = doc_ ? doc_->line_count() : 1u;
    int32_t digits = ui::max<int32_t>(3, count_digits(lines));
    return digits * space_width() + 24;
}

gfx::Rect EditorView::gutter_rect() const {
    int32_t gw = gutter_width();
    if (gw <= 0 || bounds_.w <= 0 || bounds_.h <= 0) {
        return gfx::Rect{bounds_.x, bounds_.y, 0, bounds_.h};
    }
    return gfx::Rect{bounds_.x, bounds_.y, ui::min(gw, bounds_.w), bounds_.h};
}

gfx::Rect EditorView::vscroll_rect() const {
    if (bounds_.w <= SCROLLBAR_THICKNESS || bounds_.h <= 0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    int32_t h_reserve = word_wrap_ ? 0 : SCROLLBAR_THICKNESS;
    return gfx::Rect{bounds_.x + bounds_.w - SCROLLBAR_THICKNESS, bounds_.y, SCROLLBAR_THICKNESS,
                     ui::max(0, bounds_.h - h_reserve)};
}

gfx::Rect EditorView::hscroll_rect() const {
    if (word_wrap_ || bounds_.w <= SCROLLBAR_THICKNESS || bounds_.h <= SCROLLBAR_THICKNESS) {
        return gfx::Rect{0, 0, 0, 0};
    }
    int32_t gw = gutter_width();
    int32_t x = bounds_.x + gw;
    int32_t w = ui::max(0, bounds_.w - gw - SCROLLBAR_THICKNESS);
    return gfx::Rect{x, bounds_.y + bounds_.h - SCROLLBAR_THICKNESS, w, SCROLLBAR_THICKNESS};
}

gfx::Rect EditorView::text_viewport_rect() const {
    int32_t gw = gutter_width();
    int32_t right_pad = SCROLLBAR_THICKNESS;
    int32_t bottom_pad = word_wrap_ ? 0 : SCROLLBAR_THICKNESS;
    int32_t x = bounds_.x + gw;
    int32_t y = bounds_.y;
    int32_t w = ui::max(0, bounds_.w - gw - right_pad);
    int32_t h = ui::max(0, bounds_.h - bottom_pad);
    return gfx::Rect{x, y, w, h};
}

int32_t EditorView::measure_run_logical(const gfx::Font *f, const char *s, size_t len,
                                        int32_t start_x, uint32_t scale_120) const {
    if (!s || len == 0) {
        return 0;
    }
    int32_t tab_px = ui::max<int32_t>(1, tab_width_ * space_width());
    int32_t x = start_x;
    size_t seg_start = 0;

    auto measure_plain = [&](const char *p, size_t n) -> int32_t {
        if (n == 0) {
            return 0;
        }
        if (f) {
            gfx::TextMetrics m = f->measure_text(p, n);
            return ui::phys_to_logical(m.width, scale_120);
        }
        size_t cps = 0;
        for (size_t i = 0; i < n; i++) {
            if (!is_utf8_cont(static_cast<unsigned char>(p[i]))) {
                cps++;
            }
        }
        return static_cast<int32_t>(cps) * space_width();
    };

    for (size_t i = 0; i < len; i++) {
        if (s[i] == '\t') {
            if (i > seg_start) {
                x += measure_plain(s + seg_start, i - seg_start);
            }
            int32_t next_stop = ((x / tab_px) + 1) * tab_px;
            x = next_stop;
            seg_start = i + 1;
        }
    }
    if (len > seg_start) {
        x += measure_plain(s + seg_start, len - seg_start);
    }
    return x - start_x;
}

int32_t EditorView::draw_run_with_tabs(ui::PaintContext &ctx, const gfx::Font *f, int32_t base_x,
                                       int32_t cur_x, int32_t y, const char *s, size_t len,
                                       gfx::Color color) const {
    if (!s || len == 0) {
        return cur_x;
    }
    int32_t tab_px = ui::max<int32_t>(1, tab_width_ * space_width());
    int32_t rel_x = cur_x - base_x;
    size_t seg_start = 0;

    auto draw_plain = [&](const char *p, size_t n) {
        if (n == 0) {
            return;
        }
        if (f) {
            ctx.draw_text_len(*f, base_x + rel_x, y, p, n, color);
        }
        rel_x += measure_run_logical(f, p, n, rel_x, ctx.scale_120());
    };

    for (size_t i = 0; i < len; i++) {
        if (s[i] == '\t') {
            if (i > seg_start) {
                draw_plain(s + seg_start, i - seg_start);
            }
            rel_x = ((rel_x / tab_px) + 1) * tab_px;
            seg_start = i + 1;
        }
    }
    if (len > seg_start) {
        draw_plain(s + seg_start, len - seg_start);
    }
    return base_x + rel_x;
}

LexerState EditorView::entry_state_for_line(size_t line) const {
    if (!syntax_enabled_ || !doc_ ||
        (syntax_mode_ != SyntaxMode::Cpp && syntax_mode_ != SyntaxMode::Markdown)) {
        return LexerState::Normal;
    }
    uint64_t rev = doc_->revision();
    if (syntax_states_.empty() || cached_syntax_rev_ != rev ||
        cached_syntax_mode_ != syntax_mode_) {
        syntax_states_.clear();
        syntax_states_.push_back(static_cast<uint8_t>(LexerState::Normal));
        cached_syntax_rev_ = rev;
        cached_syntax_mode_ = syntax_mode_;
    }
    size_t max_line = doc_->line_count();
    if (line >= max_line) {
        line = max_line > 0 ? (max_line - 1) : 0;
    }
    while (syntax_states_.size() <= line) {
        size_t prev = syntax_states_.size() - 1;
        ui::String prev_text = doc_->line_text(prev);
        LexerState st = static_cast<LexerState>(syntax_states_[prev]);
        LexerState next_st = scan_line_end_state(syntax_mode_, prev_text.c_str(), prev_text.size(),
                                                 st);
        if (!syntax_states_.push_back(static_cast<uint8_t>(next_st))) {
            return LexerState::Normal;
        }
    }
    return static_cast<LexerState>(syntax_states_[line]);
}

void EditorView::paint_segment_text(ui::PaintContext &ctx, const gfx::Font *f, size_t logical_line,
                                    const ui::String &line_str, size_t seg_start, size_t seg_end,
                                    int32_t base_x, int32_t y, gfx::Color default_color) const {
    if (seg_end <= seg_start || seg_end > line_str.size()) {
        return;
    }
    if (!syntax_enabled_ || syntax_mode_ == SyntaxMode::Plain) {
        draw_run_with_tabs(ctx, f, base_x, base_x, y, line_str.c_str() + seg_start,
                           seg_end - seg_start, default_color);
        return;
    }

    const ui::ThemeTokens &t = ui::active_theme();
    LexerState st = entry_state_for_line(logical_line);
    TokenSpan spans[128];
    size_t n = tokenize_line(syntax_mode_, line_str.c_str(), line_str.size(), &st, spans, 128);

    int32_t cur_x = base_x;
    for (size_t i = 0; i < n; i++) {
        size_t s = spans[i].start;
        size_t e = spans[i].end;
        if (e <= seg_start) {
            continue;
        }
        if (s >= seg_end) {
            break;
        }
        size_t cs = ui::max(s, seg_start);
        size_t ce = ui::min(e, seg_end);
        gfx::Color c = syntax_token_color(spans[i].kind, t);
        cur_x = draw_run_with_tabs(ctx, f, base_x, cur_x, y, line_str.c_str() + cs, ce - cs, c);
    }
}

void EditorView::wrap_logical_line(size_t line, int32_t max_width,
                                   ui::Vec<WrapSegment> *out) const {
    if (!out) {
        return;
    }
    out->clear();
    if (!doc_ || line >= doc_->line_count()) {
        out->push_back(WrapSegment{0, 0});
        return;
    }
    size_t len = doc_->line_length(line);
    if (!word_wrap_ || len == 0 || max_width <= 16) {
        out->push_back(WrapSegment{0, len});
        return;
    }

    ui::String text = doc_->line_text(line);
    const char *s = text.c_str();
    const gfx::Font *f = ui::fonts().get(font_role(), logical_font_px(), 120u);
    int32_t cw = space_width();

    if (use_monospace_ && is_printable_ascii_no_tab(s, len)) {
        int32_t single_w = static_cast<int32_t>(len) * cw;
        if (single_w <= max_width) {
            out->push_back(WrapSegment{0, len});
            return;
        }
    } else if (measure_run_logical(f, s, len, 0, 120u) <= max_width) {
        out->push_back(WrapSegment{0, len});
        return;
    }

    size_t seg_start = 0;
    while (seg_start < len) {
        size_t pos = seg_start;
        size_t last_break = seg_start;
        int32_t cur_w = 0;

        while (pos < len) {
            size_t next = utf8_step_next(s, len, pos);
            int32_t next_w =
                (use_monospace_ && next - pos == 1 && static_cast<unsigned char>(s[pos]) >= 0x20u &&
                 static_cast<unsigned char>(s[pos]) < 0x7Fu)
                    ? (cur_w + cw)
                    : measure_run_logical(f, s + seg_start, next - seg_start, 0, 120u);

            if (next_w > max_width && pos > seg_start) {
                break;
            }
            cur_w = next_w;
            if (s[pos] == ' ' || s[pos] == '\t') {
                last_break = next;
            }
            pos = next;
        }

        size_t seg_end = pos;
        if (pos < len && last_break > seg_start) {
            seg_end = last_break;
        }
        if (seg_end <= seg_start) {
            seg_end = utf8_step_next(s, len, seg_start);
        }
        out->push_back(WrapSegment{seg_start, seg_end});
        seg_start = seg_end;
    }
}

void EditorView::invalidate_wrap_cache() const {
    wrap_cache_valid_ = false;
}

void EditorView::ensure_wrap_cache() const {
    gfx::Rect vp = text_viewport_rect();
    int32_t wrap_w = ui::max(0, vp.w - TEXT_PAD_X * 2);
    uint64_t rev = doc_ ? doc_->revision() : 0u;
    size_t lcount = doc_ ? doc_->line_count() : 1u;
    uint32_t fpx = logical_font_px();
    float tscale = ui::fonts().text_scale();

    if (wrap_cache_valid_ && cached_rev_ == rev && cached_line_count_ == lcount &&
        cached_wrap_width_ == wrap_w && cached_font_px_ == fpx && cached_mono_ == use_monospace_ &&
        cached_tab_width_ == tab_width_ && cached_text_scale_ == tscale) {
        return;
    }

    cached_rev_ = rev;
    cached_line_count_ = lcount;
    cached_wrap_width_ = wrap_w;
    cached_font_px_ = fpx;
    cached_mono_ = use_monospace_;
    cached_tab_width_ = tab_width_;
    cached_text_scale_ = tscale;
    wrap_cache_valid_ = true;

    wrap_prefix_.clear();
    cached_max_line_px_ = 0;

    if (!doc_) {
        wrap_prefix_.push_back(0);
        wrap_prefix_.push_back(1);
        return;
    }

    if (!word_wrap_) {
        int32_t cw = space_width();
        size_t max_chars = 0;
        size_t sample_cap = ui::min<size_t>(lcount, 4096u);
        for (size_t i = 0; i < sample_cap; i++) {
            size_t ll = doc_->line_length(i);
            if (ll > max_chars) {
                max_chars = ll;
            }
        }
        if (lcount > sample_cap) {
            size_t cl = doc_->line_from_offset(doc_->caret());
            size_t lo = (cl > 256u) ? (cl - 256u) : 0u;
            size_t hi = ui::min(lcount, cl + 256u);
            for (size_t i = lo; i < hi; i++) {
                size_t ll = doc_->line_length(i);
                if (ll > max_chars) {
                    max_chars = ll;
                }
            }
        }
        cached_max_line_px_ = static_cast<int32_t>(max_chars) * cw + TEXT_PAD_X * 2 + 24;
        return;
    }

    wrap_prefix_.reserve(lcount + 1);
    wrap_prefix_.push_back(0);
    ui::Vec<WrapSegment> segs;
    size_t acc = 0;
    for (size_t i = 0; i < lcount; i++) {
        wrap_logical_line(i, wrap_w, &segs);
        acc += segs.empty() ? 1u : segs.size();
        wrap_prefix_.push_back(acc);
    }
}

size_t EditorView::total_visual_rows() const {
    if (!doc_) {
        return 1u;
    }
    if (!word_wrap_) {
        return doc_->line_count();
    }
    ensure_wrap_cache();
    return wrap_prefix_.empty() ? 1u : wrap_prefix_.back();
}

void EditorView::visual_row_to_logical(size_t visual_row, size_t *out_line,
                                       size_t *out_sub_row) const {
    if (!doc_) {
        if (out_line) *out_line = 0;
        if (out_sub_row) *out_sub_row = 0;
        return;
    }
    if (!word_wrap_) {
        size_t clamped = ui::min(visual_row, doc_->line_count() - 1);
        if (out_line) *out_line = clamped;
        if (out_sub_row) *out_sub_row = 0;
        return;
    }
    ensure_wrap_cache();
    size_t lcount = doc_->line_count();
    size_t total = total_visual_rows();
    if (visual_row >= total) {
        visual_row = total > 0 ? (total - 1) : 0;
    }
    size_t lo = 0;
    size_t hi = lcount;
    while (lo + 1 < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (wrap_prefix_[mid] <= visual_row) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    if (out_line) *out_line = lo;
    if (out_sub_row) *out_sub_row = visual_row - wrap_prefix_[lo];
}

size_t EditorView::logical_offset_to_visual_row(size_t offset, size_t *out_sub_row) const {
    if (!doc_) {
        if (out_sub_row) *out_sub_row = 0;
        return 0;
    }
    size_t line = doc_->line_from_offset(offset);
    if (!word_wrap_) {
        if (out_sub_row) *out_sub_row = 0;
        return line;
    }
    ensure_wrap_cache();
    size_t col_bytes = offset - doc_->line_start(line);
    ui::Vec<WrapSegment> segs;
    wrap_logical_line(line, cached_wrap_width_, &segs);
    size_t sub = 0;
    for (size_t i = 0; i < segs.size(); i++) {
        bool is_last = (i + 1 == segs.size());
        if (col_bytes < segs[i].byte_end || (is_last && col_bytes <= segs[i].byte_end)) {
            sub = i;
            break;
        }
        sub = i;
    }
    if (out_sub_row) *out_sub_row = sub;
    return wrap_prefix_[line] + sub;
}

int32_t EditorView::max_scroll_x() const {
    if (word_wrap_ || !doc_) {
        return 0;
    }
    ensure_wrap_cache();
    gfx::Rect vp = text_viewport_rect();
    return ui::max<int32_t>(0, cached_max_line_px_ - vp.w);
}

int32_t EditorView::max_scroll_y() const {
    gfx::Rect vp = text_viewport_rect();
    int32_t lh = line_height();
    size_t rows = total_visual_rows();
    int64_t content_h = static_cast<int64_t>(rows) * lh + TEXT_PAD_Y * 2;
    int64_t max_sy = content_h - vp.h;
    if (max_sy <= 0) {
        return 0;
    }
    if (max_sy > INT32_MAX / 2) {
        return INT32_MAX / 2;
    }
    return static_cast<int32_t>(max_sy);
}

void EditorView::clamp_scroll() {
    scroll_x_ = ui::clamp<int32_t>(scroll_x_, 0, max_scroll_x());
    scroll_y_ = ui::clamp<int32_t>(scroll_y_, 0, max_scroll_y());
}

void EditorView::set_scroll(int32_t sx, int32_t sy) {
    int32_t old_x = scroll_x_;
    int32_t old_y = scroll_y_;
    scroll_x_ = sx;
    scroll_y_ = sy;
    clamp_scroll();
    if (scroll_x_ != old_x || scroll_y_ != old_y) {
        invalidate();
    }
}

ui::Point EditorView::point_from_offset(size_t offset) const {
    gfx::Rect vp = text_viewport_rect();
    int32_t lh = line_height();
    if (!doc_) {
        return ui::Point{vp.x + TEXT_PAD_X, vp.y + TEXT_PAD_Y};
    }
    offset = doc_->utf8_clamp_boundary(offset);
    size_t line = doc_->line_from_offset(offset);
    size_t sub_row = 0;
    size_t vrow = logical_offset_to_visual_row(offset, &sub_row);
    size_t col_bytes = offset - doc_->line_start(line);

    ui::String ltext = doc_->line_text(line);
    size_t seg_start = 0;
    if (word_wrap_) {
        ensure_wrap_cache();
        ui::Vec<WrapSegment> segs;
        wrap_logical_line(line, cached_wrap_width_, &segs);
        if (sub_row < segs.size()) {
            seg_start = segs[sub_row].byte_start;
        }
    }

    const gfx::Font *f = ui::fonts().get(font_role(), logical_font_px(), 120u);
    int32_t rel_x = 0;
    if (col_bytes > seg_start && col_bytes <= ltext.size()) {
        rel_x = measure_run_logical(f, ltext.c_str() + seg_start, col_bytes - seg_start, 0, 120u);
    }

    int32_t px = vp.x + TEXT_PAD_X + rel_x - (word_wrap_ ? 0 : scroll_x_);
    int32_t py = vp.y + TEXT_PAD_Y + static_cast<int32_t>(vrow) * lh - scroll_y_;
    return ui::Point{px, py};
}

size_t EditorView::offset_from_point(int32_t x, int32_t y) const {
    if (!doc_ || doc_->empty()) {
        return 0;
    }
    gfx::Rect vp = text_viewport_rect();
    int32_t lh = line_height();
    int32_t doc_y = (y - vp.y - TEXT_PAD_Y) + scroll_y_;
    size_t vrow = (doc_y <= 0) ? 0u : static_cast<size_t>(doc_y / lh);
    size_t total_rows = total_visual_rows();
    if (vrow >= total_rows) {
        vrow = total_rows - 1;
    }

    size_t line = 0;
    size_t sub_row = 0;
    visual_row_to_logical(vrow, &line, &sub_row);

    ui::String ltext = doc_->line_text(line);
    size_t seg_start = 0;
    size_t seg_end = ltext.size();
    if (word_wrap_) {
        ensure_wrap_cache();
        ui::Vec<WrapSegment> segs;
        wrap_logical_line(line, cached_wrap_width_, &segs);
        if (sub_row < segs.size()) {
            seg_start = segs[sub_row].byte_start;
            seg_end = segs[sub_row].byte_end;
        }
    }

    int32_t rel_x = x - (vp.x + TEXT_PAD_X) + (word_wrap_ ? 0 : scroll_x_);
    size_t ls = doc_->line_start(line);
    if (rel_x <= 0 || seg_end <= seg_start) {
        return ls + seg_start;
    }

    const gfx::Font *f = ui::fonts().get(font_role(), logical_font_px(), 120u);
    const char *seg_ptr = ltext.c_str() + seg_start;
    size_t seg_len = seg_end - seg_start;

    int32_t prev_w = 0;
    size_t pos = 0;
    while (pos < seg_len) {
        size_t next = utf8_step_next(seg_ptr, seg_len, pos);
        int32_t w = measure_run_logical(f, seg_ptr, next, 0, 120u);
        if (rel_x < (prev_w + w) / 2) {
            return ls + seg_start + pos;
        }
        prev_w = w;
        pos = next;
    }
    if (word_wrap_ && seg_end < ltext.size() && seg_len > 0 && seg_ptr[seg_len - 1] == ' ') {
        return ls + seg_end - 1;
    }
    return ls + seg_end;
}

void EditorView::ensure_caret_visible() {
    if (!doc_) {
        return;
    }
    gfx::Rect vp = text_viewport_rect();
    if (vp.w <= 16 || vp.h <= 16) {
        return;
    }
    int32_t lh = line_height();
    ui::Point pt = point_from_offset(doc_->caret());

    if (pt.y < vp.y + TEXT_PAD_Y) {
        scroll_y_ -= (vp.y + TEXT_PAD_Y - pt.y);
    } else if (pt.y + lh > vp.y + vp.h - TEXT_PAD_Y) {
        scroll_y_ += (pt.y + lh) - (vp.y + vp.h - TEXT_PAD_Y);
    }

    if (!word_wrap_) {
        int32_t doc_x = pt.x - (vp.x + TEXT_PAD_X) + scroll_x_;
        ensure_wrap_cache();
        if (doc_x + TEXT_PAD_X * 2 + 24 > cached_max_line_px_) {
            cached_max_line_px_ = doc_x + TEXT_PAD_X * 2 + 24;
        }
        int32_t visible_w = ui::max(1, vp.w - TEXT_PAD_X * 2);
        if (doc_x < scroll_x_) {
            scroll_x_ = ui::max(0, doc_x - 24);
        } else if (doc_x > scroll_x_ + visible_w - 8) {
            scroll_x_ = doc_x - visible_w + 32;
        }
    }
    clamp_scroll();
}

void EditorView::center_caret_in_view() {
    if (!doc_) {
        return;
    }
    gfx::Rect vp = text_viewport_rect();
    if (vp.h <= 16) {
        return;
    }
    int32_t lh = line_height();
    size_t vrow = logical_offset_to_visual_row(doc_->caret());
    int32_t target_y = TEXT_PAD_Y + static_cast<int32_t>(vrow) * lh - (vp.h - lh) / 2;
    scroll_y_ = target_y;
    clamp_scroll();
    ensure_caret_visible();
    invalidate();
}

void EditorView::compute_vscroll_thumb(gfx::Rect *out_track, gfx::Rect *out_thumb) const {
    gfx::Rect track = vscroll_rect();
    if (out_track) *out_track = track;
    if (!out_thumb) return;
    *out_thumb = gfx::Rect{0, 0, 0, 0};

    int32_t max_sy = max_scroll_y();
    if (max_sy <= 0 || track.w <= 0 || track.h <= 8) {
        return;
    }
    gfx::Rect vp = text_viewport_rect();
    int64_t total_h = static_cast<int64_t>(vp.h) + max_sy;
    int32_t thumb_h = static_cast<int32_t>((static_cast<int64_t>(track.h) * vp.h) / total_h);
    thumb_h = ui::clamp(thumb_h, 24, track.h);
    int32_t travel = track.h - thumb_h;
    int32_t thumb_y =
        track.y + static_cast<int32_t>((static_cast<int64_t>(scroll_y_) * travel) / max_sy);
    *out_thumb = gfx::Rect{track.x + 2, thumb_y, ui::max(4, track.w - 4), thumb_h};
}

void EditorView::compute_hscroll_thumb(gfx::Rect *out_track, gfx::Rect *out_thumb) const {
    gfx::Rect track = hscroll_rect();
    if (out_track) *out_track = track;
    if (!out_thumb) return;
    *out_thumb = gfx::Rect{0, 0, 0, 0};

    int32_t max_sx = max_scroll_x();
    if (max_sx <= 0 || track.w <= 8 || track.h <= 0) {
        return;
    }
    gfx::Rect vp = text_viewport_rect();
    int64_t total_w = static_cast<int64_t>(vp.w) + max_sx;
    int32_t thumb_w = static_cast<int32_t>((static_cast<int64_t>(track.w) * vp.w) / total_w);
    thumb_w = ui::clamp(thumb_w, 24, track.w);
    int32_t travel = track.w - thumb_w;
    int32_t thumb_x =
        track.x + static_cast<int32_t>((static_cast<int64_t>(scroll_x_) * travel) / max_sx);
    *out_thumb = gfx::Rect{thumb_x, track.y + 2, thumb_w, ui::max(4, track.h - 4)};
}

void EditorView::paint_scrollbars(ui::PaintContext &ctx) const {
    const ui::ThemeTokens &t = ui::active_theme();
    gfx::Color thumb_color = (t.mode == ui::ThemeMode::HighContrast)
                                 ? t.text_primary
                                 : gfx::Color::rgba(t.text_secondary.r, t.text_secondary.g,
                                                    t.text_secondary.b, 140);
    gfx::Color active_thumb = (t.mode == ui::ThemeMode::HighContrast) ? t.accent : t.text_secondary;

    gfx::Rect vtrack, vthumb;
    compute_vscroll_thumb(&vtrack, &vthumb);
    if (vthumb.w > 0 && vthumb.h > 0) {
        ctx.fill_rect(vtrack, t.layer_bg);
        ctx.fill_rounded_rect(vthumb, 3,
                              drag_mode_ == DragMode::VScroll ? active_thumb : thumb_color);
    }

    gfx::Rect htrack, hthumb;
    compute_hscroll_thumb(&htrack, &hthumb);
    if (hthumb.w > 0 && hthumb.h > 0) {
        ctx.fill_rect(htrack, t.layer_bg);
        ctx.fill_rounded_rect(hthumb, 3,
                              drag_mode_ == DragMode::HScroll ? active_thumb : thumb_color);
    }
}

void EditorView::notify_caret_changed() {
    if (on_caret_changed) {
        on_caret_changed();
    }
}

void EditorView::notify_document_changed() {
    invalidate_wrap_cache();
    ensure_caret_visible();
    invalidate();
    if (on_document_changed) {
        on_document_changed();
    }
    notify_caret_changed();
}

/* ---------------- Widget Lifecycle & Paint ---------------- */

ui::Size EditorView::measure(ui::Size available) {
    int32_t w = (available.w > 0 && available.w < 100000) ? available.w : 640;
    int32_t h = (available.h > 0 && available.h < 100000) ? available.h : 400;
    measured_size_ = apply_constraints(ui::Size{w, h});
    return measured_size_;
}

void EditorView::arrange(gfx::Rect bounds) {
    bool width_changed = (bounds.w != bounds_.w);
    Widget::arrange(bounds);
    if (width_changed && word_wrap_) {
        invalidate_wrap_cache();
    }
    clamp_scroll();
}

void EditorView::paint(ui::PaintContext &ctx) {
    if (!visible_ || bounds_.w <= 0 || bounds_.h <= 0) {
        return;
    }
    const ui::ThemeTokens &t = ui::active_theme();
    gfx::Rect vp = text_viewport_rect();
    gfx::Rect gr = gutter_rect();

    ctx.fill_rect(bounds_, t.ctrl_input_bg);
    if (gr.w > 0) {
        ctx.fill_rect(gr, t.card_bg_secondary);
        ctx.fill_rect(gfx::Rect{gr.x + gr.w - 1, gr.y, 1, gr.h}, t.divider);
    }

    if (!doc_) {
        paint_scrollbars(ctx);
        return;
    }

    ensure_wrap_cache();
    clamp_scroll();

    const gfx::Font *f = ui::fonts().get(font_role(), logical_font_px(), ctx.scale_120());
    int32_t lh = line_height();
    int32_t text_y_offset = 2;
    if (f) {
        int32_t flh = ui::phys_to_logical(f->line_height(), ctx.scale_120());
        text_y_offset = ui::max<int32_t>(0, (lh - flh) / 2);
    }

    size_t total_rows = total_visual_rows();
    size_t first_row =
        (scroll_y_ > TEXT_PAD_Y) ? static_cast<size_t>((scroll_y_ - TEXT_PAD_Y) / lh) : 0u;
    int32_t visible_rows = (vp.h / lh) + 3;
    size_t last_row = ui::min(total_rows, first_row + static_cast<size_t>(visible_rows));

    size_t active_line = doc_->line_from_offset(doc_->caret());
    bool has_sel = doc_->has_selection();
    size_t sel_s = doc_->sel_start();
    size_t sel_e = doc_->sel_end();

    ui::Vec<SearchMatch> vis_matches;
    if (!search_query_.empty() && first_row < last_row) {
        size_t first_l = 0, first_sub = 0;
        size_t last_l = 0, last_sub = 0;
        visual_row_to_logical(first_row, &first_l, &first_sub);
        visual_row_to_logical(last_row - 1, &last_l, &last_sub);
        size_t range_s = doc_->line_start(first_l);
        size_t range_e = doc_->line_end(last_l);
        if (range_e < doc_->size()) {
            range_e++;
        }
        SearchEngine::find_in_range(*doc_, search_query_.c_str(), range_s, range_e, search_opts_,
                                    &vis_matches);
    }

    gfx::Color active_line_bg =
        (t.mode == ui::ThemeMode::HighContrast)
            ? gfx::Color::rgba(t.accent.r, t.accent.g, t.accent.b, 28)
            : (t.mode == ui::ThemeMode::Dark ? gfx::Color::rgba(255, 255, 255, 11)
                                             : gfx::Color::rgba(0, 0, 0, 9));
    gfx::Color match_bg =
        (t.mode == ui::ThemeMode::HighContrast)
            ? gfx::Color::rgba(t.warning.r, t.warning.g, t.warning.b, 80)
            : gfx::Color::rgba(t.warning.r, t.warning.g, t.warning.b, 64);

    size_t cur_line = 0;
    size_t cur_sub = 0;
    visual_row_to_logical(first_row, &cur_line, &cur_sub);

    ui::String cur_line_str;
    ui::Vec<WrapSegment> cur_segs;
    size_t loaded_line = static_cast<size_t>(-1);

    if (ctx.push_clip(gfx::Rect{bounds_.x, bounds_.y, ui::max(0, bounds_.w - SCROLLBAR_THICKNESS),
                                vp.h})) {
        for (size_t vrow = first_row; vrow < last_row; vrow++) {
            if (vrow > first_row) {
                if (!word_wrap_) {
                    cur_line = vrow;
                    cur_sub = 0;
                } else {
                    cur_sub++;
                    if (cur_sub >= cur_segs.size()) {
                        cur_line++;
                        cur_sub = 0;
                    }
                }
            }
            if (cur_line >= doc_->line_count()) {
                break;
            }
            if (cur_line != loaded_line) {
                cur_line_str = doc_->line_text(cur_line);
                if (word_wrap_) {
                    wrap_logical_line(cur_line, cached_wrap_width_, &cur_segs);
                } else {
                    cur_segs.clear();
                    cur_segs.push_back(WrapSegment{0, cur_line_str.size()});
                }
                loaded_line = cur_line;
            }

            size_t seg_s = (cur_sub < cur_segs.size()) ? cur_segs[cur_sub].byte_start : 0u;
            size_t seg_e = (cur_sub < cur_segs.size()) ? cur_segs[cur_sub].byte_end
                                                       : cur_line_str.size();
            int32_t row_y = vp.y + TEXT_PAD_Y + static_cast<int32_t>(vrow) * lh - scroll_y_;
            int32_t base_x = vp.x + TEXT_PAD_X - (word_wrap_ ? 0 : scroll_x_);
            size_t ls = doc_->line_start(cur_line);
            size_t doc_seg_s = ls + seg_s;
            size_t doc_seg_e = ls + seg_e;

            if (cur_line == active_line && !has_sel) {
                ctx.fill_rect(gfx::Rect{vp.x, row_y, vp.w, lh}, active_line_bg);
            }

            if (gr.w > 0 && cur_sub == 0) {
                char num_buf[24];
                int nlen = snprintf(num_buf, sizeof(num_buf), "%zu", cur_line + 1);
                if (nlen > 0) {
                    int32_t nw = measure_run_logical(f, num_buf, static_cast<size_t>(nlen), 0,
                                                     ctx.scale_120());
                    int32_t nx = gr.x + gr.w - 12 - nw;
                    gfx::Color nc = (cur_line == active_line) ? t.text_primary : t.text_secondary;
                    if (f) {
                        ctx.draw_text_len(*f, nx, row_y + text_y_offset, num_buf,
                                          static_cast<size_t>(nlen), nc);
                    }
                }
            }

            if (ctx.push_clip(vp)) {
                const char *seg_ptr = cur_line_str.c_str() + seg_s;

                for (size_t mi = 0; mi < vis_matches.size(); mi++) {
                    const SearchMatch &m = vis_matches[mi];
                    if (m.end <= doc_seg_s || m.start >= doc_seg_e) {
                        continue;
                    }
                    size_t hs = ui::max(m.start, doc_seg_s) - doc_seg_s;
                    size_t he = ui::min(m.end, doc_seg_e) - doc_seg_s;
                    int32_t x0 = base_x + measure_run_logical(f, seg_ptr, hs, 0, ctx.scale_120());
                    int32_t x1 = base_x + measure_run_logical(f, seg_ptr, he, 0, ctx.scale_120());
                    gfx::Rect mr{x0, row_y + 1, ui::max(2, x1 - x0), ui::max(2, lh - 2)};
                    ctx.fill_rounded_rect(mr, 2, match_bg);
                    if (has_sel && m.start == sel_s && m.end == sel_e) {
                        ctx.stroke_rounded_rect(mr, 2, 1, t.accent);
                    }
                }

                if (has_sel && sel_e > doc_seg_s && sel_s <= doc_seg_e) {
                    size_t ss = (sel_s > doc_seg_s) ? (sel_s - doc_seg_s) : 0u;
                    size_t se = (sel_e < doc_seg_e) ? (sel_e - doc_seg_s) : (doc_seg_e - doc_seg_s);
                    bool includes_nl = (cur_sub + 1 == cur_segs.size()) && (sel_e > doc_seg_e);
                    if (se > ss || includes_nl) {
                        int32_t x0 =
                            base_x + measure_run_logical(f, seg_ptr, ss, 0, ctx.scale_120());
                        int32_t x1 =
                            base_x + measure_run_logical(f, seg_ptr, se, 0, ctx.scale_120());
                        if (includes_nl) {
                            x1 += ui::max<int32_t>(6, space_width());
                        }
                        ctx.fill_rect(gfx::Rect{x0, row_y, ui::max(2, x1 - x0), lh},
                                      t.selection_bg);
                    }
                }

                paint_segment_text(ctx, f, cur_line, cur_line_str, seg_s, seg_e, base_x,
                                   row_y + text_y_offset, t.text_primary);

                if (focused_ && cur_line == active_line) {
                    size_t caret_off = doc_->caret();
                    bool on_this_seg =
                        (caret_off >= doc_seg_s && caret_off < doc_seg_e) ||
                        (cur_sub + 1 == cur_segs.size() && caret_off == doc_seg_e);
                    if (on_this_seg) {
                        size_t rel_b = caret_off - doc_seg_s;
                        int32_t cx =
                            base_x + measure_run_logical(f, seg_ptr, rel_b, 0, ctx.scale_120());
                        gfx::Color cc =
                            (t.mode == ui::ThemeMode::HighContrast) ? t.text_primary : t.accent;

                        if (ime_.active && !ime_.preedit.empty()) {
                            int32_t pw = measure_run_logical(f, ime_.preedit.c_str(),
                                                             ime_.preedit.size(), 0,
                                                             ctx.scale_120());
                            ctx.fill_rect(gfx::Rect{cx, row_y, ui::max(4, pw), lh}, t.flyout_bg);
                            if (f) {
                                ctx.draw_text_len(*f, cx, row_y + text_y_offset,
                                                  ime_.preedit.c_str(), ime_.preedit.size(),
                                                  t.text_primary);
                            }
                            ctx.fill_rect(gfx::Rect{cx, row_y + lh - 2, ui::max(4, pw), 2}, cc);
                            if (ime_.cursor_begin >= 0) {
                                size_t cb = ui::min<size_t>(static_cast<size_t>(ime_.cursor_begin),
                                                            ime_.preedit.size());
                                int32_t icx = cx + measure_run_logical(f, ime_.preedit.c_str(), cb,
                                                                       0, ctx.scale_120());
                                ctx.fill_rect(gfx::Rect{icx, row_y + 1, 2, ui::max(4, lh - 2)}, cc);
                            }
                        } else {
                            ctx.fill_rect(gfx::Rect{cx, row_y + 1, 2, ui::max(4, lh - 2)}, cc);
                        }
                    }
                }

                ctx.pop_clip();
            }
        }
        ctx.pop_clip();
    }

    paint_scrollbars(ctx);

    if (focus_visible_) {
        ui::draw_focus_indicator(ctx, bounds_, 0);
    }
}

/* ---------------- Pointer, Wheel & Keyboard Input ---------------- */

bool EditorView::on_pointer(const ui::PointerEvent &ev) {
    if (!effectively_enabled() || !doc_) {
        return false;
    }

    if (ev.kind == ui::PointerEventKind::Down && ev.button == ui::MouseButton::Right) {
        if (host_) {
            host_->set_focus(this, false);
        }
        if (!doc_->has_selection() && rect_contains(text_viewport_rect(), ev.x, ev.y)) {
            size_t off = offset_from_point(ev.x, ev.y);
            doc_->set_caret(off, false);
            notify_caret_changed();
        }
        show_context_menu_at(ev.x, ev.y);
        invalidate();
        return true;
    }

    if (ev.kind == ui::PointerEventKind::Down && ev.button == ui::MouseButton::Left) {
        context_menu_.close();
        if (host_) {
            host_->set_focus(this, false);
        }

        /* 1. Vertical scrollbar click / drag. */
        gfx::Rect vtrack, vthumb;
        compute_vscroll_thumb(&vtrack, &vthumb);
        if (vthumb.w > 0 && rect_contains(vtrack, ev.x, ev.y)) {
            if (!rect_contains(vthumb, ev.x, ev.y)) {
                int32_t travel = ui::max(1, vtrack.h - vthumb.h);
                int32_t rel = ui::clamp(ev.y - vtrack.y - vthumb.h / 2, 0, travel);
                int32_t target =
                    static_cast<int32_t>((static_cast<int64_t>(rel) * max_scroll_y()) / travel);
                set_scroll(scroll_x_, target);
                compute_vscroll_thumb(&vtrack, &vthumb);
            }
            drag_mode_ = DragMode::VScroll;
            drag_origin_px_ = ev.y;
            drag_origin_scroll_ = scroll_y_;
            invalidate();
            return true;
        }

        /* 2. Horizontal scrollbar click / drag. */
        gfx::Rect htrack, hthumb;
        compute_hscroll_thumb(&htrack, &hthumb);
        if (hthumb.w > 0 && rect_contains(htrack, ev.x, ev.y)) {
            if (!rect_contains(hthumb, ev.x, ev.y)) {
                int32_t travel = ui::max(1, htrack.w - hthumb.w);
                int32_t rel = ui::clamp(ev.x - htrack.x - hthumb.w / 2, 0, travel);
                int32_t target =
                    static_cast<int32_t>((static_cast<int64_t>(rel) * max_scroll_x()) / travel);
                set_scroll(target, scroll_y_);
                compute_hscroll_thumb(&htrack, &hthumb);
            }
            drag_mode_ = DragMode::HScroll;
            drag_origin_px_ = ev.x;
            drag_origin_scroll_ = scroll_x_;
            invalidate();
            return true;
        }

        /* 3. Gutter click selects the entire logical line. */
        if (rect_contains(gutter_rect(), ev.x, ev.y)) {
            gfx::Rect vp = text_viewport_rect();
            size_t off = offset_from_point(vp.x + TEXT_PAD_X, ev.y);
            gutter_anchor_line_ = doc_->line_from_offset(off);
            doc_->select_line_at(off);
            drag_mode_ = DragMode::GutterSelect;
            last_drag_x_ = ev.x;
            last_drag_y_ = ev.y;
            invalidate();
            notify_caret_changed();
            return true;
        }

        /* 4. Text viewport click / double-click / triple-click / drag-select. */
        size_t off = offset_from_point(ev.x, ev.y);
        if (ev.click_count == 2) {
            doc_->select_word_at(off);
            drag_mode_ = DragMode::None;
        } else if (ev.click_count >= 3) {
            doc_->select_line_at(off);
            drag_mode_ = DragMode::None;
        } else {
            bool extend = (ev.modifiers & ui::MOD_SHIFT) != 0;
            doc_->set_caret(off, extend);
            drag_mode_ = DragMode::TextSelect;
            last_drag_x_ = ev.x;
            last_drag_y_ = ev.y;
        }
        ensure_caret_visible();
        invalidate();
        notify_caret_changed();
        return true;
    }

    if (ev.kind == ui::PointerEventKind::Motion && drag_mode_ != DragMode::None) {
        if (drag_mode_ == DragMode::VScroll) {
            gfx::Rect vtrack, vthumb;
            compute_vscroll_thumb(&vtrack, &vthumb);
            int32_t travel = ui::max(1, vtrack.h - vthumb.h);
            int32_t dy = ev.y - drag_origin_px_;
            int32_t delta_scroll =
                static_cast<int32_t>((static_cast<int64_t>(dy) * max_scroll_y()) / travel);
            set_scroll(scroll_x_, drag_origin_scroll_ + delta_scroll);
            return true;
        }
        if (drag_mode_ == DragMode::HScroll) {
            gfx::Rect htrack, hthumb;
            compute_hscroll_thumb(&htrack, &hthumb);
            int32_t travel = ui::max(1, htrack.w - hthumb.w);
            int32_t dx = ev.x - drag_origin_px_;
            int32_t delta_scroll =
                static_cast<int32_t>((static_cast<int64_t>(dx) * max_scroll_x()) / travel);
            set_scroll(drag_origin_scroll_ + delta_scroll, scroll_y_);
            return true;
        }

        last_drag_x_ = ev.x;
        last_drag_y_ = ev.y;
        if (drag_mode_ == DragMode::TextSelect) {
            size_t off = offset_from_point(ev.x, ev.y);
            doc_->set_caret(off, true);
        } else if (drag_mode_ == DragMode::GutterSelect) {
            gfx::Rect vp = text_viewport_rect();
            size_t off = offset_from_point(vp.x + TEXT_PAD_X, ev.y);
            size_t cur_line = doc_->line_from_offset(off);
            size_t a_line = ui::min(gutter_anchor_line_, cur_line);
            size_t b_line = ui::max(gutter_anchor_line_, cur_line);
            size_t sel_s = doc_->line_start(a_line);
            size_t sel_e = doc_->line_end(b_line);
            if (sel_e < doc_->size()) {
                sel_e++;
            }
            doc_->set_selection(sel_s, sel_e);
        }
        update_autoscroll_timer();
        invalidate();
        notify_caret_changed();
        return true;
    }

    if (ev.kind == ui::PointerEventKind::Up && ev.button == ui::MouseButton::Left &&
        drag_mode_ != DragMode::None) {
        drag_mode_ = DragMode::None;
        stop_autoscroll_timer();
        invalidate();
        return true;
    }

    return false;
}

bool EditorView::on_wheel(const ui::WheelEvent &ev) {
    if (!effectively_enabled() || !doc_) {
        return false;
    }
    bool ctrl = (ev.modifiers & ui::MOD_CTRL) != 0;
    if (ctrl && ev.dy != 0) {
        if (ev.dy < 0) {
            zoom_in();
        } else {
            zoom_out();
        }
        return true;
    }

    int32_t step_y = line_height() * 3;
    int32_t step_x = space_width() * 6;
    bool shift = (ev.modifiers & ui::MOD_SHIFT) != 0;

    if (shift && !word_wrap_) {
        int32_t delta = (ev.dy != 0) ? ev.dy : ev.dx;
        if (delta != 0) {
            set_scroll(scroll_x_ + (delta > 0 ? step_x : -step_x), scroll_y_);
            return true;
        }
    }

    int32_t next_x = scroll_x_;
    int32_t next_y = scroll_y_;
    if (ev.dy != 0) {
        next_y += (ev.dy > 0 ? step_y : -step_y);
    }
    if (ev.dx != 0 && !word_wrap_) {
        next_x += (ev.dx > 0 ? step_x : -step_x);
    }
    set_scroll(next_x, next_y);
    return true;
}

bool EditorView::on_key(const ui::KeyEvent &ev) {
    if (!effectively_enabled() || !doc_ || ev.kind != ui::KeyEventKind::Down) {
        return false;
    }
    bool shift = (ev.modifiers & ui::MOD_SHIFT) != 0;
    bool ctrl = (ev.modifiers & ui::MOD_CTRL) != 0;
    bool alt = (ev.modifiers & ui::MOD_ALT) != 0;

    /* Alt shortcuts handled directly by the editor view. */
    if (alt && !ctrl) {
        if (ev.keycode == KEY_Z) {
            set_word_wrap(!word_wrap_);
            return true;
        }
        if (ev.keycode == KEY_UP) {
            if (guard_writable() && doc_->move_lines(-1)) {
                notify_document_changed();
            }
            return true;
        }
        if (ev.keycode == KEY_DOWN) {
            if (guard_writable() && doc_->move_lines(1)) {
                notify_document_changed();
            }
            return true;
        }
        return false;
    }

    /* Ctrl shortcuts handled directly by the editor view. */
    if (ctrl && !alt) {
        if (ev.keycode == KEY_A) {
            select_all();
            return true;
        }
        if (ev.keycode == KEY_C) {
            copy();
            return true;
        }
        if (ev.keycode == KEY_X) {
            cut();
            return true;
        }
        if (ev.keycode == KEY_V) {
            paste();
            return true;
        }
        if (ev.keycode == KEY_Z) {
            if (shift) {
                redo();
            } else {
                undo();
            }
            return true;
        }
        if (ev.keycode == KEY_Y) {
            redo();
            return true;
        }
        if (ev.keycode == KEY_D && !shift) {
            if (guard_writable() && doc_->duplicate_line_or_selection()) {
                notify_document_changed();
            }
            return true;
        }
        if (ev.keycode == KEY_K && shift) {
            if (guard_writable() && doc_->delete_current_lines()) {
                notify_document_changed();
            }
            return true;
        }
        if (ev.keycode == KEY_L && shift) {
            set_show_line_numbers(!show_line_numbers_);
            return true;
        }
        if (ev.keycode == KEY_EQUAL || ev.keycode == KEY_KPPLUS) {
            zoom_in();
            return true;
        }
        if (ev.keycode == KEY_MINUS || ev.keycode == KEY_KPMINUS) {
            zoom_out();
            return true;
        }
        if (ev.keycode == KEY_0 || ev.keycode == KEY_KP0) {
            zoom_reset();
            return true;
        }
        if (ev.keycode == KEY_UP && !shift) {
            set_scroll(scroll_x_, scroll_y_ - line_height());
            return true;
        }
        if (ev.keycode == KEY_DOWN && !shift) {
            set_scroll(scroll_x_, scroll_y_ + line_height());
            return true;
        }
    }

    /* Navigation keys. */
    if (ev.keycode == KEY_LEFT) {
        doc_->move_left(shift, ctrl);
        ensure_caret_visible();
        invalidate();
        notify_caret_changed();
        return true;
    }
    if (ev.keycode == KEY_RIGHT) {
        doc_->move_right(shift, ctrl);
        ensure_caret_visible();
        invalidate();
        notify_caret_changed();
        return true;
    }
    if (ev.keycode == KEY_UP && !ctrl && !alt) {
        doc_->move_up(shift);
        ensure_caret_visible();
        invalidate();
        notify_caret_changed();
        return true;
    }
    if (ev.keycode == KEY_DOWN && !ctrl && !alt) {
        doc_->move_down(shift);
        ensure_caret_visible();
        invalidate();
        notify_caret_changed();
        return true;
    }
    if (ev.keycode == KEY_HOME) {
        doc_->move_home(shift, ctrl, true);
        ensure_caret_visible();
        invalidate();
        notify_caret_changed();
        return true;
    }
    if (ev.keycode == KEY_END) {
        doc_->move_end(shift, ctrl);
        ensure_caret_visible();
        invalidate();
        notify_caret_changed();
        return true;
    }
    if (ev.keycode == KEY_PAGEUP && !ctrl && !alt) {
        page_up(shift);
        return true;
    }
    if (ev.keycode == KEY_PAGEDOWN && !ctrl && !alt) {
        page_down(shift);
        return true;
    }

    /* Editing keys. */
    if (ev.keycode == KEY_BACKSPACE && !alt) {
        if (guard_writable() && doc_->delete_backward(ctrl)) {
            notify_document_changed();
        }
        return true;
    }
    if (ev.keycode == KEY_DELETE && !alt) {
        if (guard_writable() && doc_->delete_forward(ctrl)) {
            notify_document_changed();
        }
        return true;
    }
    if ((ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER) && !ctrl && !alt) {
        insert_auto_indented_newline();
        return true;
    }
    if (ev.keycode == KEY_TAB && !ctrl && !alt) {
        if (guard_writable() && doc_->indent_selection(shift, insert_spaces_, tab_width_)) {
            notify_document_changed();
        }
        return true;
    }
    if (ev.keycode == KEY_F5 && !ctrl && !alt && !shift) {
        insert_timestamp();
        return true;
    }

    /* Printable UTF-8 character input. */
    if (!ctrl && !alt && ev.utf8_len > 0) {
        unsigned char first = static_cast<unsigned char>(ev.utf8[0]);
        if (first >= 0x20u && first != 0x7Fu) {
            if (guard_writable() && doc_->insert(ev.utf8, ev.utf8_len, true)) {
                notify_document_changed();
            }
            return true;
        }
    }

    return false;
}

void EditorView::on_focus_changed(bool focused) {
    if (!focused) {
        ime_.clear();
        stop_autoscroll_timer();
        drag_mode_ = DragMode::None;
    }
    invalidate();
}

} // namespace editor
