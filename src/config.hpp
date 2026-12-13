#ifndef BRISA_EDITOR_CONFIG_HPP
#define BRISA_EDITOR_CONFIG_HPP

#include "base.hpp"

#include <stddef.h>
#include <stdint.h>

namespace editor {

/* Persistent atomic INI configuration (~/.config/brisa/editor.conf) with recent files & sandbox. */
class EditorConfig {
  public:
    static constexpr size_t MAX_RECENT_FILES = 10;
    static constexpr int32_t MIN_TAB_WIDTH = 1;
    static constexpr int32_t MAX_TAB_WIDTH = 16;
    static constexpr int32_t MIN_ZOOM_PERCENT = 50;
    static constexpr int32_t MAX_ZOOM_PERCENT = 300;
    static constexpr int32_t MIN_WINDOW_WIDTH = 520;
    static constexpr int32_t MAX_WINDOW_WIDTH = 4096;
    static constexpr int32_t MIN_WINDOW_HEIGHT = 360;
    static constexpr int32_t MAX_WINDOW_HEIGHT = 4096;

    EditorConfig();

    /* Resets all preferences and recent files to clean defaults (preserves configured paths). */
    void reset_defaults();

    /* Routes config persistence and default open directory under dir when sandboxed. */
    void set_sandbox_dir(const char *dir);
    bool is_sandboxed() const { return !sandbox_dir_.empty(); }
    const ui::String &sandbox_dir() const { return sandbox_dir_; }

    /* Overrides the config file path directly (useful for CLI or unit tests). */
    void set_config_path(const char *path) { config_path_ = path ? path : ""; }
    const ui::String &config_path() const { return config_path_; }

    /* Returns the initial directory used by the File Open / Save As dialog. */
    ui::String default_open_dir() const;

    /* Returns true when running inside a real BrisaOS runtime rather than host Wayland. */
    static bool is_brisa_os_runtime();

    /* Creates parent directories for a file path (recursive mkdir -p). */
    static bool ensure_parent_dirs(const char *file_path);

    /* Atomically writes bytes to path via O_EXCL|O_NOFOLLOW temp file + fsync + rename. */
    static bool write_file_atomic(const char *path, const char *content, size_t len,
                                  unsigned int mode = 0644, int *out_errno = nullptr);

    /* Loads preferences from config_path_. Returns false if missing or unreadable. */
    bool load();

    /* Atomically writes preferences to config_path_ under an advisory file lock. */
    bool save() const;

    /* Preferences (clamped on load and setter calls). */
    bool word_wrap() const { return word_wrap_; }
    void set_word_wrap(bool v) { word_wrap_ = v; }

    bool line_numbers() const { return line_numbers_; }
    void set_line_numbers(bool v) { line_numbers_ = v; }

    bool syntax_highlighting() const { return syntax_highlighting_; }
    void set_syntax_highlighting(bool v) { syntax_highlighting_ = v; }

    bool status_bar() const { return status_bar_; }
    void set_status_bar(bool v) { status_bar_ = v; }

    bool use_monospace() const { return use_monospace_; }
    void set_use_monospace(bool v) { use_monospace_ = v; }

    bool insert_spaces() const { return insert_spaces_; }
    void set_insert_spaces(bool v) { insert_spaces_ = v; }

    int32_t tab_width() const { return tab_width_; }
    void set_tab_width(int32_t w) { tab_width_ = ui::clamp(w, MIN_TAB_WIDTH, MAX_TAB_WIDTH); }

    int32_t zoom_percent() const { return zoom_percent_; }
    void set_zoom_percent(int32_t z) {
        zoom_percent_ = ui::clamp(z, MIN_ZOOM_PERCENT, MAX_ZOOM_PERCENT);
    }

    int32_t window_width() const { return window_width_; }
    void set_window_width(int32_t w) {
        window_width_ = ui::clamp(w, MIN_WINDOW_WIDTH, MAX_WINDOW_WIDTH);
    }

    int32_t window_height() const { return window_height_; }
    void set_window_height(int32_t h) {
        window_height_ = ui::clamp(h, MIN_WINDOW_HEIGHT, MAX_WINDOW_HEIGHT);
    }

    /* Recent file MRU list (most recent first, deduplicated, capped at MAX_RECENT_FILES). */
    const ui::Vec<ui::String> &recent_files() const { return recent_files_; }
    void add_recent_file(const char *path);
    void remove_recent_file(const char *path);
    void clear_recent_files() { recent_files_.clear(); }

  private:
    void init_default_paths();
    ui::String serialize_ini() const;
    void apply_kv(const char *key, const char *value);

    ui::String sandbox_dir_;
    ui::String config_path_;

    bool word_wrap_;
    bool line_numbers_;
    bool syntax_highlighting_;
    bool status_bar_;
    bool use_monospace_;
    bool insert_spaces_;
    int32_t tab_width_;
    int32_t zoom_percent_;
    int32_t window_width_;
    int32_t window_height_;
    ui::Vec<ui::String> recent_files_;
};

} // namespace editor

#endif
