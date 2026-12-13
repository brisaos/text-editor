#ifndef BRISA_EDITOR_VIEW_HPP
#define BRISA_EDITOR_VIEW_HPP

#include "base.hpp"
#include "buffer.hpp"
#include "font_manager.hpp"
#include "loop.hpp"
#include "search.hpp"
#include "syntax.hpp"
#include "text_edit.hpp"
#include "widget.hpp"
#include "widgets.hpp"

#include <stddef.h>
#include <stdint.h>

namespace editor {

/* Visual sub-line slice inside a logical line (used for both unwrapped and Word Wrap modes). */
struct WrapSegment {
    size_t byte_start = 0; /* Offset relative to line_start(logical_line) */
    size_t byte_end = 0;
};

/* Virtualized multi-line UTF-8 text editor canvas widget with gutter, scrollbars, Word Wrap,
 * full mouse/keyboard interaction, ContextMenu, zoom, and zwp_text_input_v3-ready IME hooks.
 */
class EditorView : public ui::Widget, public ui::ImeClient {
  public:
    static constexpr int32_t BASE_FONT_PX = 14;
    static constexpr int32_t MIN_ZOOM = 50;
    static constexpr int32_t MAX_ZOOM = 300;
    static constexpr int32_t ZOOM_STEP = 10;
    static constexpr int32_t SCROLLBAR_THICKNESS = 10;
    static constexpr int32_t TEXT_PAD_X = 10;
    static constexpr int32_t TEXT_PAD_Y = 8;
    static constexpr size_t IME_SURROUNDING_MAX_BYTES = 4000u;

    EditorView();
    ~EditorView() override;

    /* Attaches a non-owned TextBuffer (nullptr clears the view). */
    void set_document(TextBuffer *doc);
    TextBuffer *document() const { return doc_; }

    /* Optional EventLoop for edge auto-scrolling during pointer drag-selection (~0% idle CPU). */
    void set_event_loop(ui::EventLoop *loop);

    /* View configuration. */
    void set_word_wrap(bool wrap);
    bool word_wrap() const { return word_wrap_; }

    void set_show_line_numbers(bool show);
    bool show_line_numbers() const { return show_line_numbers_; }

    void set_use_monospace(bool mono);
    bool use_monospace() const { return use_monospace_; }

    void set_syntax_mode(SyntaxMode mode);
    SyntaxMode syntax_mode() const { return syntax_mode_; }

    void set_syntax_highlighting(bool enabled);
    bool syntax_highlighting() const { return syntax_enabled_; }

    void set_insert_spaces(bool spaces) { insert_spaces_ = spaces; }
    bool insert_spaces() const { return insert_spaces_; }

    void set_tab_width(int32_t width);
    int32_t tab_width() const { return tab_width_; }

    void set_zoom_percent(int32_t percent);
    int32_t zoom_percent() const { return zoom_percent_; }
    void zoom_in() { set_zoom_percent(zoom_percent_ + ZOOM_STEP); }
    void zoom_out() { set_zoom_percent(zoom_percent_ - ZOOM_STEP); }
    void zoom_reset() { set_zoom_percent(100); }

    /* Search highlighting overlay (queries only visible lines during paint). */
    void set_search_highlight(const char *query, const SearchOptions &opts);
    void clear_search_highlight();
    const ui::String &search_query() const { return search_query_; }

    /* Scroll state (logical pixels). */
    int32_t scroll_x() const { return scroll_x_; }
    int32_t scroll_y() const { return scroll_y_; }
    void set_scroll(int32_t sx, int32_t sy);
    int32_t max_scroll_x() const;
    int32_t max_scroll_y() const;
    void ensure_caret_visible();
    void center_caret_in_view();

    /* Editing & clipboard commands (also usable directly from MenuBar / shortcuts). */
    bool cut();
    bool copy() const;
    bool paste();
    bool delete_selection();
    void select_all();
    bool undo();
    bool redo();
    bool insert_auto_indented_newline();
    bool insert_timestamp();
    void page_up(bool extend = false);
    void page_down(bool extend = false);

    /* Context menu inspection (for tests and shell integration). */
    bool is_context_menu_open() const { return context_menu_.is_open(); }
    void close_context_menu() { context_menu_.close(); }

    /* ui::ImeClient interface (zwp_text_input_v3 semantics). */
    void ime_set_preedit(const char *utf8, int32_t cursor_begin, int32_t cursor_end) override;
    void ime_commit_text(const char *utf8) override;
    void ime_delete_surrounding(size_t before_bytes, size_t after_bytes) override;
    void ime_surrounding_text(ui::String *out_text, size_t *out_cursor,
                              size_t *out_anchor) const override;
    gfx::Rect ime_cursor_rect() const override;
    const ui::ImeState &ime_state() const { return ime_; }

    /* Font and layout metrics (logical pixels). */
    uint32_t logical_font_px() const;
    ui::FontRole font_role() const;
    int32_t line_height() const;
    int32_t space_width() const;
    int32_t gutter_width() const;
    gfx::Rect gutter_rect() const;
    gfx::Rect text_viewport_rect() const;
    gfx::Rect vscroll_rect() const;
    gfx::Rect hscroll_rect() const;

    /* Visual row & coordinate mapping (works in both unwrapped and Word Wrap modes). */
    size_t total_visual_rows() const;
    void visual_row_to_logical(size_t visual_row, size_t *out_line, size_t *out_sub_row) const;
    size_t logical_offset_to_visual_row(size_t offset, size_t *out_sub_row = nullptr) const;
    void wrap_logical_line(size_t line, int32_t max_width, ui::Vec<WrapSegment> *out) const;

    size_t offset_from_point(int32_t x, int32_t y) const;
    ui::Point point_from_offset(size_t offset) const;

    /* Callbacks for status bar, tab dirty dot, and chrome synchronization. */
    ui::Callback<void()> on_document_changed;
    ui::Callback<void()> on_caret_changed;
    ui::Callback<void(int32_t zoom_percent)> on_zoom_changed;
    ui::Callback<void(bool word_wrap)> on_word_wrap_changed;
    ui::Callback<void(bool line_numbers)> on_line_numbers_changed;
    ui::Callback<void()> on_readonly_blocked;

    /* ui::Widget overrides. */
    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    bool on_wheel(const ui::WheelEvent &ev) override;
    bool on_key(const ui::KeyEvent &ev) override;
    void on_focus_changed(bool focused) override;

  protected:
    enum class DragMode : uint8_t {
        None = 0,
        TextSelect = 1,
        GutterSelect = 2,
        VScroll = 3,
        HScroll = 4,
    };

    /* Measures logical pixel width of s[0..len) starting at visual column offset start_x. */
    int32_t measure_run_logical(const gfx::Font *f, const char *s, size_t len,
                                int32_t start_x, uint32_t scale_120) const;
    /* Draws s[0..len) expanding '\t' to tab stops; returns ending logical x. */
    int32_t draw_run_with_tabs(ui::PaintContext &ctx, const gfx::Font *f, int32_t base_x,
                               int32_t cur_x, int32_t y, const char *s, size_t len,
                               gfx::Color color) const;
    /* Paints one visual line segment's text (hooked by syntax highlighter in 2.3). */
    void paint_segment_text(ui::PaintContext &ctx, const gfx::Font *f, size_t logical_line,
                            const ui::String &line_str, size_t seg_start, size_t seg_end,
                            int32_t base_x, int32_t y, gfx::Color default_color) const;

    static ui::String normalize_pasted_newlines(const char *utf8, size_t len);
    bool guard_writable();
    void update_autoscroll_timer();
    void stop_autoscroll_timer();
    void step_edge_autoscroll();
    void show_context_menu_at(int32_t x, int32_t y);

    void invalidate_wrap_cache() const;
    void ensure_wrap_cache() const;
    LexerState entry_state_for_line(size_t line) const;
    void clamp_scroll();
    void paint_scrollbars(ui::PaintContext &ctx) const;
    void compute_vscroll_thumb(gfx::Rect *out_track, gfx::Rect *out_thumb) const;
    void compute_hscroll_thumb(gfx::Rect *out_track, gfx::Rect *out_thumb) const;
    void notify_caret_changed();
    void notify_document_changed();

    TextBuffer *doc_;
    ui::EventLoop *loop_;
    bool word_wrap_;
    bool show_line_numbers_;
    bool use_monospace_;
    bool insert_spaces_;
    bool syntax_enabled_;
    SyntaxMode syntax_mode_;
    int32_t tab_width_;
    int32_t zoom_percent_;

    int32_t scroll_x_;
    int32_t scroll_y_;

    DragMode drag_mode_;
    int32_t drag_origin_px_;
    int32_t drag_origin_scroll_;
    size_t gutter_anchor_line_;
    int32_t last_drag_x_;
    int32_t last_drag_y_;
    uint64_t autoscroll_timer_id_;

    ui::ImeState ime_;
    ui::ContextMenu context_menu_;

    ui::String search_query_;
    SearchOptions search_opts_;

    /* Lazily computed visual row prefix sums for Word Wrap mode + unwrapped max line width. */
    mutable bool wrap_cache_valid_;
    mutable uint64_t cached_rev_;
    mutable size_t cached_line_count_;
    mutable int32_t cached_wrap_width_;
    mutable uint32_t cached_font_px_;
    mutable bool cached_mono_;
    mutable int32_t cached_tab_width_;
    mutable float cached_text_scale_;
    mutable int32_t cached_max_line_px_;
    mutable ui::Vec<size_t> wrap_prefix_;

    /* Lazily extended multi-line lexer entry states (1 byte per line, C++/Markdown only). */
    mutable uint64_t cached_syntax_rev_;
    mutable SyntaxMode cached_syntax_mode_;
    mutable ui::Vec<uint8_t> syntax_states_;
};

} // namespace editor

#endif
