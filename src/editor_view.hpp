#ifndef BRISA_EDITOR_VIEW_HPP
#define BRISA_EDITOR_VIEW_HPP

#include "base.hpp"
#include "buffer.hpp"
#include "font_manager.hpp"
#include "search.hpp"
#include "text_edit.hpp"
#include "widget.hpp"

#include <stddef.h>
#include <stdint.h>

namespace editor {

/* Visual sub-line slice inside a logical line (used for both unwrapped and Word Wrap modes). */
struct WrapSegment {
    size_t byte_start = 0; /* Offset relative to line_start(logical_line) */
    size_t byte_end = 0;
};

/* Virtualized multi-line UTF-8 text editor canvas widget with gutter, scrollbars, and Word Wrap. */
class EditorView : public ui::Widget {
  public:
    static constexpr int32_t BASE_FONT_PX = 14;
    static constexpr int32_t MIN_ZOOM = 50;
    static constexpr int32_t MAX_ZOOM = 300;
    static constexpr int32_t SCROLLBAR_THICKNESS = 10;
    static constexpr int32_t TEXT_PAD_X = 10;
    static constexpr int32_t TEXT_PAD_Y = 8;

    EditorView();
    ~EditorView() override = default;

    /* Attaches a non-owned TextBuffer (nullptr clears the view). */
    void set_document(TextBuffer *doc);
    TextBuffer *document() const { return doc_; }

    /* View configuration. */
    void set_word_wrap(bool wrap);
    bool word_wrap() const { return word_wrap_; }

    void set_show_line_numbers(bool show);
    bool show_line_numbers() const { return show_line_numbers_; }

    void set_use_monospace(bool mono);
    bool use_monospace() const { return use_monospace_; }

    void set_tab_width(int32_t width);
    int32_t tab_width() const { return tab_width_; }

    void set_zoom_percent(int32_t percent);
    int32_t zoom_percent() const { return zoom_percent_; }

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

    /* ui::Widget overrides. */
    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_wheel(const ui::WheelEvent &ev) override;
    void on_focus_changed(bool focused) override;

  protected:
    /* Measures logical pixel width of s[0..len) starting at visual column offset start_x. */
    int32_t measure_run_logical(const gfx::Font *f, const char *s, size_t len,
                                int32_t start_x, uint32_t scale_120) const;
    /* Draws s[0..len) expanding '\t' to tab stops; returns ending logical x. */
    int32_t draw_run_with_tabs(ui::PaintContext &ctx, const gfx::Font *f, int32_t base_x,
                               int32_t cur_x, int32_t y, const char *s, size_t len,
                               gfx::Color color) const;
    /* Paints one visual line segment's text (overridden/hooked by syntax highlighter in 2.3). */
    void paint_segment_text(ui::PaintContext &ctx, const gfx::Font *f, size_t logical_line,
                            const ui::String &line_str, size_t seg_start, size_t seg_end,
                            int32_t base_x, int32_t y, gfx::Color default_color) const;

    void invalidate_wrap_cache() const;
    void ensure_wrap_cache() const;
    void clamp_scroll();
    void paint_scrollbars(ui::PaintContext &ctx) const;
    void compute_vscroll_thumb(gfx::Rect *out_track, gfx::Rect *out_thumb) const;
    void compute_hscroll_thumb(gfx::Rect *out_track, gfx::Rect *out_thumb) const;
    void notify_caret_changed();
    void notify_document_changed();

    TextBuffer *doc_;
    bool word_wrap_;
    bool show_line_numbers_;
    bool use_monospace_;
    int32_t tab_width_;
    int32_t zoom_percent_;

    int32_t scroll_x_;
    int32_t scroll_y_;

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
};

} // namespace editor

#endif
