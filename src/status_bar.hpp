#ifndef BRISA_EDITOR_STATUS_BAR_HPP
#define BRISA_EDITOR_STATUS_BAR_HPP

#include "base.hpp"
#include "buffer.hpp"
#include "syntax.hpp"
#include "widget.hpp"

#include <stddef.h>
#include <stdint.h>

namespace editor {

struct StatusInfo {
    size_t line = 1;            /* 1-based line */
    size_t column = 1;          /* 1-based UTF-8 codepoint column */
    size_t selection_chars = 0; /* Selected codepoints (0 = none) */
    size_t total_lines = 1;
    size_t total_bytes = 0;
    int32_t zoom_percent = 100;
    EolStyle eol_style = EolStyle::LF;
    Encoding encoding = Encoding::Utf8;
    SyntaxMode syntax_mode = SyntaxMode::Plain;
    bool read_only = false;
};

/* Fluent bottom status bar with Ln/Col, selection, Zoom %, clickable LF/CRLF, Encoding & Syntax. */
class StatusBar : public ui::Widget {
  public:
    static constexpr int32_t BAR_HEIGHT = 26;

    enum class PillId : int8_t {
        None = -1,
        Cursor = 0,
        Zoom = 1,
        Eol = 2,
        Encoding = 3,
        Syntax = 4,
    };

    StatusBar();

    void set_info(const StatusInfo &info);
    const StatusInfo &info() const { return info_; }

    /* Transient status message displayed on the left side (overrides line/size summary). */
    void set_notice(const char *message, bool is_error = false);
    void clear_notice();
    const ui::String &notice() const { return notice_; }

    /* Geometry helper for hit-testing & tests. */
    gfx::Rect pill_rect(PillId id) const;

    ui::Callback<void()> on_cursor_click; /* Opens Go to Line (Ctrl+G) */
    ui::Callback<void()> on_zoom_click;   /* Resets Zoom to 100% */
    ui::Callback<void()> on_eol_click;    /* Toggles LF <-> CRLF */
    ui::Callback<void()> on_syntax_click; /* Cycles SyntaxMode */

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    void on_hover_changed(bool hovered) override;

  private:
    struct PillLayout {
        PillId id = PillId::None;
        ui::String text;
        gfx::Rect rect{0, 0, 0, 0};
        bool clickable = false;
    };

    void rebuild_pills(uint32_t scale_120) const;
    ui::String format_summary() const;
    static ui::String format_bytes(size_t bytes);

    StatusInfo info_;
    ui::String notice_;
    bool notice_is_error_;
    PillId hovered_pill_;
    mutable ui::Vec<PillLayout> pills_;
};

} // namespace editor

#endif
