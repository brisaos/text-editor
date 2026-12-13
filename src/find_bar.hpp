#ifndef BRISA_EDITOR_FIND_BAR_HPP
#define BRISA_EDITOR_FIND_BAR_HPP

#include "base.hpp"
#include "search.hpp"
#include "widget.hpp"
#include "widgets.hpp"

#include <stdint.h>

namespace editor {

/* Docked non-modal Find & Replace bar (Ctrl+F / Ctrl+H) built on libui controls. */
class FindBar : public ui::Widget {
  public:
    static constexpr int32_t FIND_ROW_HEIGHT = 44;
    static constexpr int32_t REPLACE_TOTAL_HEIGHT = 82;

    FindBar();

    /* Opens the bar in Find or Find+Replace mode, optionally prefilling the query box. */
    void open(bool with_replace, const char *prefill = nullptr);
    void close();
    bool is_open() const { return open_; }
    bool is_replace_mode() const { return replace_mode_; }
    void set_replace_mode(bool enabled);

    void set_read_only(bool ro);
    void set_match_summary(const MatchSummary &summary);
    void refresh_locale();

    /* Current query, replacement text, and search flags. */
    const ui::String &query() const { return find_box_->text(); }
    const ui::String &replacement() const { return replace_box_->text(); }
    SearchOptions options() const { return opts_; }
    void set_options(const SearchOptions &opts);
    void set_query(const char *q);
    void set_replacement(const char *r);

    ui::TextBox *find_input() const { return find_box_; }
    ui::TextBox *replace_input() const { return replace_box_; }

    /* Callbacks wired by EditorApp. */
    ui::Callback<void()> on_query_changed;
    ui::Callback<void()> on_find_next;
    ui::Callback<void()> on_find_prev;
    ui::Callback<void()> on_replace;
    ui::Callback<void()> on_replace_all;
    ui::Callback<void()> on_close;

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_key(const ui::KeyEvent &ev) override;

  private:
    void sync_toggle_styles();
    void update_count_label();

    bool open_;
    bool replace_mode_;
    bool read_only_;
    SearchOptions opts_;
    MatchSummary last_summary_;

    ui::Button *expand_btn_;
    ui::TextBox *find_box_;
    ui::Label *count_label_;
    ui::Button *case_btn_;
    ui::Button *word_btn_;
    ui::Button *prev_btn_;
    ui::Button *next_btn_;
    ui::Button *close_btn_;

    ui::TextBox *replace_box_;
    ui::Button *replace_btn_;
    ui::Button *replace_all_btn_;
};

} // namespace editor

#endif
