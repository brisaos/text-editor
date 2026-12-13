#ifndef BRISA_EDITOR_TAB_STRIP_HPP
#define BRISA_EDITOR_TAB_STRIP_HPP

#include "base.hpp"
#include "widget.hpp"

#include <stddef.h>
#include <stdint.h>

namespace editor {

struct TabStripItem {
    ui::String title;
    ui::String tooltip;
    bool dirty = false;
    bool read_only = false;
};

/* Windows 11 Notepad-inspired multi-tab strip with dirty dot (•), +, ×, middle-click & overflow. */
class TabStrip : public ui::Widget {
  public:
    static constexpr int32_t STRIP_HEIGHT = 36;
    static constexpr int32_t MIN_TAB_WIDTH = 108;
    static constexpr int32_t MAX_TAB_WIDTH = 216;
    static constexpr int32_t NEW_BTN_SIZE = 28;
    static constexpr int32_t SCROLL_BTN_W = 24;

    TabStrip();

    void set_tabs(const ui::Vec<TabStripItem> &tabs, int32_t active_index);
    size_t tab_count() const { return tabs_.size(); }
    int32_t active_index() const { return active_index_; }
    void set_active_index(int32_t index);
    void ensure_tab_visible(int32_t index);

    /* Geometry helpers (useful for layout inspection & unit tests). */
    gfx::Rect tab_rect(size_t index) const;
    gfx::Rect tab_close_rect(size_t index) const;
    gfx::Rect new_button_rect() const;

    ui::Callback<void(int32_t index)> on_select;
    ui::Callback<void(int32_t index)> on_close;
    ui::Callback<void()> on_new_tab;

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    bool on_wheel(const ui::WheelEvent &ev) override;
    void on_hover_changed(bool hovered) override;

  private:
    struct Layout {
        int32_t tab_w = MAX_TAB_WIDTH;
        int32_t strip_left = 0;
        int32_t strip_right = 0;
        bool overflow = false;
        gfx::Rect left_btn{0, 0, 0, 0};
        gfx::Rect right_btn{0, 0, 0, 0};
        gfx::Rect new_btn{0, 0, 0, 0};
    };

    Layout compute_layout() const;
    int32_t max_scroll_x(const Layout &l) const;
    void clamp_scroll();
    int32_t hit_tab(int32_t x, int32_t y, bool *out_on_close) const;

    ui::Vec<TabStripItem> tabs_;
    int32_t active_index_;
    int32_t scroll_x_;
    int32_t hovered_tab_;
    bool hovered_close_;
    bool hovered_new_;
    bool hovered_left_;
    bool hovered_right_;
};

} // namespace editor

#endif
