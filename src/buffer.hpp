#ifndef BRISA_EDITOR_BUFFER_HPP
#define BRISA_EDITOR_BUFFER_HPP

#include "base.hpp"

#include <stddef.h>
#include <stdint.h>

namespace editor {

enum class EolStyle : uint8_t {
    LF = 0,
    CRLF = 1,
};

enum class Encoding : uint8_t {
    Utf8 = 0,
    Utf8Bom = 1,
    Latin1Lossy = 2,
    BinaryReadOnly = 3,
};

struct LineCol {
    size_t line = 0;      /* 0-based line index */
    size_t col_bytes = 0; /* Byte offset from start of line */
    size_t col_chars = 0; /* UTF-8 codepoint column from start of line */
};

/* Contiguous byte buffer with a movable gap for O(1) local edits around the caret. */
class GapBuffer {
  public:
    static constexpr size_t MIN_GAP = 1024;

    struct Spans {
        const char *first = nullptr;
        size_t first_len = 0;
        const char *second = nullptr;
        size_t second_len = 0;
    };

    GapBuffer();
    ~GapBuffer();

    GapBuffer(const GapBuffer &) = delete;
    GapBuffer &operator=(const GapBuffer &) = delete;
    GapBuffer(GapBuffer &&other) noexcept;
    GapBuffer &operator=(GapBuffer &&other) noexcept;

    size_t size() const { return cap_ - (gap_end_ - gap_start_); }
    bool empty() const { return size() == 0; }
    size_t capacity() const { return cap_; }
    size_t gap_size() const { return gap_end_ - gap_start_; }

    char byte_at(size_t pos) const;
    Spans spans() const;

    void clear();
    bool reserve(size_t min_capacity);
    bool assign(const char *data, size_t len);
    bool insert(size_t pos, const char *data, size_t len);
    void erase(size_t pos, size_t len);

    void copy_range(size_t pos, size_t len, char *out) const;
    ui::String slice(size_t pos, size_t len) const;
    ui::String to_string() const { return slice(0, size()); }

  private:
    void move_gap(size_t pos);
    bool ensure_gap(size_t needed);

    char *buf_;
    size_t cap_;
    size_t gap_start_;
    size_t gap_end_;
};

/* Incremental O(log N) line-start index with deferred O(1) same-line edit delta. */
class LineIndex {
  public:
    LineIndex();

    void clear();
    void rebuild(const GapBuffer &buf);

    size_t line_count() const { return raw_starts_.size(); }
    size_t line_start(size_t line) const;
    size_t line_end(size_t line, size_t total_size) const;
    size_t line_from_offset(size_t offset) const;

    void on_insert(size_t pos, const char *data, size_t len);
    void on_erase(size_t pos, size_t len, size_t old_total_size);

  private:
    void flush_delta();

    ui::Vec<size_t> raw_starts_;
    size_t delta_from_;
    int64_t delta_bytes_;
};

/* Editable UTF-8 document over GapBuffer + LineIndex + coalesced/grouped Undo/Redo. */
class TextBuffer {
  public:
    static constexpr size_t MAX_UNDO_BYTES = 4u * 1024u * 1024u;
    static constexpr size_t MAX_UNDO_OPS = 4096u;
    static constexpr uint64_t COALESCE_WINDOW_MS = 600u;

    TextBuffer();

    /* Bulk content loading and access. */
    bool set_text(const char *utf8, size_t len, bool reset_history = true);
    bool set_text(const char *utf8, bool reset_history = true);
    size_t size() const { return gap_.size(); }
    bool empty() const { return gap_.empty(); }
    char byte_at(size_t pos) const { return gap_.byte_at(pos); }
    GapBuffer::Spans spans() const { return gap_.spans(); }
    ui::String slice(size_t pos, size_t len) const { return gap_.slice(pos, len); }
    ui::String to_string() const { return gap_.to_string(); }

    /* Document metadata & dirty state. */
    EolStyle eol_style() const { return eol_style_; }
    void set_eol_style(EolStyle style) { eol_style_ = style; }
    Encoding encoding() const { return encoding_; }
    void set_encoding(Encoding enc) { encoding_ = enc; }
    bool read_only() const { return read_only_; }
    void set_read_only(bool ro) { read_only_ = ro; }

    uint64_t revision() const { return current_rev_; }
    bool is_dirty() const { return current_rev_ != saved_rev_ || eol_style_ != saved_eol_; }
    void mark_saved();

    /* Line queries (O(1) by line index, O(log N) by byte offset). */
    size_t line_count() const { return lines_.line_count(); }
    size_t line_start(size_t line) const { return lines_.line_start(line); }
    size_t line_end(size_t line) const { return lines_.line_end(line, gap_.size()); }
    size_t line_length(size_t line) const { return line_end(line) - line_start(line); }
    ui::String line_text(size_t line) const;
    size_t line_from_offset(size_t pos) const;
    LineCol line_col_from_offset(size_t pos) const;
    size_t offset_from_line_col(size_t line, size_t col_chars) const;

    /* UTF-8 navigation utilities directly over the gap buffer. */
    size_t utf8_clamp_boundary(size_t pos) const;
    size_t utf8_prev(size_t pos) const;
    size_t utf8_next(size_t pos) const;
    size_t utf8_word_left(size_t pos) const;
    size_t utf8_word_right(size_t pos) const;
    size_t utf8_codepoint_count(size_t pos, size_t len) const;

    /* Caret and selection (byte offsets aligned to UTF-8 codepoint boundaries). */
    size_t caret() const { return caret_; }
    size_t anchor() const { return anchor_; }
    bool has_selection() const { return caret_ != anchor_; }
    size_t sel_start() const { return ui::min(caret_, anchor_); }
    size_t sel_end() const { return ui::max(caret_, anchor_); }
    size_t selection_length_bytes() const { return sel_end() - sel_start(); }
    size_t selection_length_chars() const {
        return utf8_codepoint_count(sel_start(), selection_length_bytes());
    }
    ui::String selected_text() const;

    void set_caret(size_t pos, bool extend_selection = false);
    void set_selection(size_t anchor, size_t caret);
    void clear_selection();
    void select_all();
    void select_word_at(size_t pos);
    void select_line_at(size_t pos);

    /* Caret movement. */
    void move_left(bool extend = false, bool word = false);
    void move_right(bool extend = false, bool word = false);
    void move_home(bool extend = false, bool doc_start = false, bool smart_indent = true);
    void move_end(bool extend = false, bool doc_end = false);
    void move_up(bool extend = false);
    void move_down(bool extend = false);

    /* Editing operations (return true if content changed). */
    bool replace_range(size_t start, size_t end, const char *utf8, size_t len,
                       bool coalescable = false);
    bool insert(const char *utf8, size_t len, bool coalescable = true);
    bool insert(const char *utf8, bool coalescable = true);
    bool delete_selection();
    bool delete_backward(bool word = false);
    bool delete_forward(bool word = false);

    /* Line-level ergonomic commands. */
    bool duplicate_line_or_selection();
    bool delete_current_lines();
    bool move_lines(int32_t delta);
    bool indent_selection(bool unindent, bool use_spaces, int32_t tab_width);

    /* Compound Undo/Redo transactions and history controls. */
    void begin_undo_group();
    void end_undo_group();
    bool can_undo() const { return !undo_stack_.empty(); }
    bool can_redo() const { return !redo_stack_.empty(); }
    bool undo();
    bool redo();
    void clear_history();

    /* Optional deterministic timestamp override for unit tests (0 = live monotonic_ms()). */
    void set_clock_override_ms(uint64_t ms) {
        use_clock_override_ = true;
        clock_override_ms_ = ms;
    }
    void clear_clock_override() { use_clock_override_ = false; }

  private:
    enum class OpKind : uint8_t {
        Other = 0,
        Typing = 1,
        Backspace = 2,
    };

    struct EditOp {
        size_t pos = 0;
        ui::String removed;
        ui::String inserted;
        size_t prev_caret = 0;
        size_t prev_anchor = 0;
        size_t next_caret = 0;
        size_t next_anchor = 0;
        uint64_t before_rev = 0;
        uint64_t after_rev = 0;
        uint64_t group_id = 0;
        uint64_t time_ms = 0;
        OpKind kind = OpKind::Other;
    };

    uint64_t now_ms() const;
    static size_t op_byte_cost(const EditOp &op);
    void trim_undo_budget();
    bool apply_raw(size_t start, size_t end, const char *utf8, size_t len);
    bool apply_edit(size_t start, size_t end, const char *utf8, size_t len, OpKind kind,
                    size_t next_caret, size_t next_anchor);
    void move_vertical(int32_t delta, bool extend);
    static bool is_word_byte(unsigned char b);

    GapBuffer gap_;
    LineIndex lines_;
    size_t caret_;
    size_t anchor_;
    size_t preferred_col_;
    bool has_preferred_col_;

    EolStyle eol_style_;
    EolStyle saved_eol_;
    Encoding encoding_;
    bool read_only_;

    uint64_t current_rev_;
    uint64_t saved_rev_;
    uint64_t next_rev_;

    uint32_t group_depth_;
    uint64_t active_group_id_;
    uint64_t next_group_id_;

    ui::Vec<EditOp> undo_stack_;
    ui::Vec<EditOp> redo_stack_;
    size_t undo_bytes_;

    bool use_clock_override_;
    uint64_t clock_override_ms_;
};

} // namespace editor

#endif
