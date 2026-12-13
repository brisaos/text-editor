#ifndef BRISA_EDITOR_FILE_DIALOG_HPP
#define BRISA_EDITOR_FILE_DIALOG_HPP

#include "base.hpp"
#include "widget.hpp"
#include "widgets.hpp"

#include <stddef.h>
#include <stdint.h>

namespace editor {

/* ---------------- InfoBanner (Reload / Read-Only / Encoding Warning) ---------------- */

enum class InfoBannerKind : uint8_t {
    Info = 0,
    Warning = 1,
    Error = 2,
};

/* Slim non-modal top banner for external disk changes, binary read-only, or encoding warnings. */
class InfoBanner : public ui::Widget {
  public:
    static constexpr int32_t BANNER_HEIGHT = 36;

    InfoBanner();

    void show(InfoBannerKind kind, const char *message, const char *action_label = nullptr,
              ui::Callback<void()> on_action = nullptr);
    void hide();
    bool is_shown() const { return shown_; }
    InfoBannerKind kind() const { return kind_; }
    const ui::String &message() const { return message_; }

    ui::Callback<void()> on_dismiss;

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;

  private:
    bool shown_;
    InfoBannerKind kind_;
    ui::String message_;
    ui::Button *action_btn_;
    ui::Button *dismiss_btn_;
    ui::Callback<void()> action_cb_;
};

/* ---------------- UnsavedDialog (Save / Don't Save / Cancel) ---------------- */

enum class UnsavedChoice : uint8_t {
    Cancel = 0,
    Save = 1,
    DontSave = 2,
};

/* 3-action Fluent modal dialog shown when closing a modified tab or exiting with unsaved files. */
class UnsavedDialog : public ui::Widget {
  public:
    UnsavedDialog();
    ~UnsavedDialog() override;

    void show(ui::WidgetHost *host, const char *document_name,
              ui::Callback<void(UnsavedChoice)> on_choice);
    void close(UnsavedChoice choice = UnsavedChoice::Cancel);
    bool is_open() const { return open_; }

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    ui::Widget *hit_test(int32_t x, int32_t y) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    bool on_key(const ui::KeyEvent &ev) override;

  private:
    ui::WidgetHost *open_host_;
    gfx::Rect card_rect_;
    bool open_;
    ui::String title_;
    ui::String message_;
    ui::Button *save_btn_;
    ui::Button *dont_save_btn_;
    ui::Button *cancel_btn_;
    ui::Callback<void(UnsavedChoice)> choice_cb_;
};

/* ---------------- GoToLineDialog (Ctrl+G) ---------------- */

/* Compact Fluent modal dialog accepting "line" or "line:col" (1-based). */
class GoToLineDialog : public ui::Widget {
  public:
    GoToLineDialog();
    ~GoToLineDialog() override;

    /* Parses "42" or "42:10" (1-based). Returns false if invalid. */
    static bool parse_line_col_spec(const char *s, size_t *out_line, size_t *out_col);

    void show(ui::WidgetHost *host, size_t current_line, size_t total_lines,
              ui::Callback<void(size_t line, size_t col)> on_goto);
    void close();
    bool is_open() const { return open_; }
    ui::TextBox *input() const { return input_; }

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    ui::Widget *hit_test(int32_t x, int32_t y) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    bool on_key(const ui::KeyEvent &ev) override;

  private:
    void submit();

    ui::WidgetHost *open_host_;
    gfx::Rect card_rect_;
    bool open_;
    size_t total_lines_;
    ui::String title_;
    ui::String prompt_;
    ui::TextBox *input_;
    ui::Button *go_btn_;
    ui::Button *cancel_btn_;
    ui::Callback<void(size_t line, size_t col)> goto_cb_;
};

/* ---------------- FilePickerDialog (Open & Save As) ---------------- */

enum class FilePickerMode : uint8_t {
    Open = 0,
    SaveAs = 1,
};

/* Native Fluent Open / Save As modal with Quick Access, directory listing, filter & overwrite prompt. */
class FilePickerDialog : public ui::Widget {
  public:
    struct Entry {
        ui::String name;
        bool is_dir = false;
        bool is_parent = false;
    };

    FilePickerDialog();
    ~FilePickerDialog() override;

    void set_sandbox_dir(const char *dir) { sandbox_dir_ = dir ? dir : ""; }

    void show(ui::WidgetHost *host, FilePickerMode mode, const char *initial_dir,
              const char *initial_filename, ui::Callback<void(const ui::String &path)> on_confirm);
    void close();
    bool is_open() const { return open_; }
    FilePickerMode mode() const { return mode_; }
    const ui::String &current_dir() const { return current_dir_; }
    bool is_confirming_overwrite() const { return confirming_overwrite_; }
    bool filter_text_only() const { return filter_text_only_; }
    void set_filter_text_only(bool text_only);

    /* Navigation & action helpers (also used directly by unit tests). */
    bool navigate_to(const char *dir);
    bool navigate_up();
    bool create_folder(const char *name);
    void set_filename(const char *name);
    void trigger_confirm();
    void confirm_overwrite_yes();
    void cancel_overwrite();
    const ui::Vec<Entry> &entries() const { return entries_; }

    /* Returns true if filename matches common plain-text/source extensions. */
    static bool is_text_filename(const char *name);

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    ui::Widget *hit_test(int32_t x, int32_t y) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    bool on_key(const ui::KeyEvent &ev) override;

  private:
    void populate_entries();
    void rebuild_quick_access();
    ui::String resolved_target_path() const;
    void finish_confirm(const ui::String &full_path);

    ui::WidgetHost *open_host_;
    gfx::Rect card_rect_;
    bool open_;
    FilePickerMode mode_;
    bool filter_text_only_;
    bool confirming_overwrite_;
    ui::String pending_overwrite_path_;
    ui::String sandbox_dir_;
    ui::String current_dir_;
    ui::String error_msg_;
    ui::Vec<Entry> entries_;
    ui::Vec<ui::String> place_paths_;

    ui::TextBox *path_box_;
    ui::Button *up_btn_;
    ui::ListView *places_list_;
    ui::ListView *file_list_;
    ui::TextBox *filename_box_;
    ui::Button *filter_btn_;
    ui::Button *primary_btn_;
    ui::Button *cancel_btn_;

    ui::Callback<void(const ui::String &path)> confirm_cb_;
};

} // namespace editor

#endif
