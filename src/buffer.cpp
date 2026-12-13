#include "buffer.hpp"

#include <stdlib.h>
#include <string.h>

namespace editor {

namespace {

inline bool is_utf8_cont(unsigned char c) {
    return (c & 0xC0u) == 0x80u;
}

inline bool is_ascii_space_inline(char c) {
    return c == ' ' || c == '\t';
}

} // namespace

/* ---------------- GapBuffer ---------------- */

GapBuffer::GapBuffer() : buf_(nullptr), cap_(0), gap_start_(0), gap_end_(0) {}

GapBuffer::~GapBuffer() {
    free(buf_);
}

GapBuffer::GapBuffer(GapBuffer &&other) noexcept
    : buf_(other.buf_), cap_(other.cap_), gap_start_(other.gap_start_), gap_end_(other.gap_end_) {
    other.buf_ = nullptr;
    other.cap_ = 0;
    other.gap_start_ = 0;
    other.gap_end_ = 0;
}

GapBuffer &GapBuffer::operator=(GapBuffer &&other) noexcept {
    if (this == &other) {
        return *this;
    }
    free(buf_);
    buf_ = other.buf_;
    cap_ = other.cap_;
    gap_start_ = other.gap_start_;
    gap_end_ = other.gap_end_;
    other.buf_ = nullptr;
    other.cap_ = 0;
    other.gap_start_ = 0;
    other.gap_end_ = 0;
    return *this;
}

char GapBuffer::byte_at(size_t pos) const {
    size_t len = size();
    if (pos >= len || !buf_) {
        return '\0';
    }
    if (pos < gap_start_) {
        return buf_[pos];
    }
    return buf_[pos + (gap_end_ - gap_start_)];
}

GapBuffer::Spans GapBuffer::spans() const {
    Spans s;
    if (!buf_) {
        return s;
    }
    s.first = buf_;
    s.first_len = gap_start_;
    s.second = buf_ + gap_end_;
    s.second_len = cap_ - gap_end_;
    return s;
}

void GapBuffer::clear() {
    gap_start_ = 0;
    gap_end_ = cap_;
}

void GapBuffer::move_gap(size_t pos) {
    size_t len = size();
    if (pos > len) {
        pos = len;
    }
    if (!buf_ || pos == gap_start_) {
        return;
    }
    if (pos < gap_start_) {
        size_t delta = gap_start_ - pos;
        memmove(buf_ + gap_end_ - delta, buf_ + pos, delta);
        gap_start_ -= delta;
        gap_end_ -= delta;
    } else {
        size_t delta = pos - gap_start_;
        memmove(buf_ + gap_start_, buf_ + gap_end_, delta);
        gap_start_ += delta;
        gap_end_ += delta;
    }
}

bool GapBuffer::reserve(size_t min_capacity) {
    if (min_capacity <= cap_) {
        return true;
    }
    size_t new_cap = cap_ > 0 ? cap_ : MIN_GAP;
    while (new_cap < min_capacity) {
        if (new_cap > (static_cast<size_t>(-1) / 2)) {
            new_cap = min_capacity;
            break;
        }
        new_cap *= 2;
    }
    char *next = static_cast<char *>(malloc(new_cap));
    if (!next) {
        return false;
    }
    size_t suffix_len = cap_ - gap_end_;
    if (buf_ && gap_start_ > 0) {
        memcpy(next, buf_, gap_start_);
    }
    if (buf_ && suffix_len > 0) {
        memcpy(next + (new_cap - suffix_len), buf_ + gap_end_, suffix_len);
    }
    free(buf_);
    buf_ = next;
    cap_ = new_cap;
    gap_end_ = new_cap - suffix_len;
    return true;
}

bool GapBuffer::ensure_gap(size_t needed) {
    if (gap_end_ - gap_start_ >= needed) {
        return true;
    }
    size_t cur_size = size();
    if (needed > static_cast<size_t>(-1) - cur_size - MIN_GAP) {
        return false;
    }
    return reserve(cur_size + needed + MIN_GAP);
}

bool GapBuffer::assign(const char *data, size_t len) {
    clear();
    if (len == 0) {
        return true;
    }
    if (!data) {
        return false;
    }
    return insert(0, data, len);
}

bool GapBuffer::insert(size_t pos, const char *data, size_t len) {
    if (len == 0) {
        return true;
    }
    if (!data) {
        return false;
    }
    size_t cur_size = size();
    if (pos > cur_size) {
        pos = cur_size;
    }
    move_gap(pos);
    if (!ensure_gap(len)) {
        return false;
    }
    memcpy(buf_ + gap_start_, data, len);
    gap_start_ += len;
    return true;
}

void GapBuffer::erase(size_t pos, size_t len) {
    size_t cur_size = size();
    if (pos >= cur_size || len == 0) {
        return;
    }
    if (len > cur_size - pos) {
        len = cur_size - pos;
    }
    move_gap(pos);
    gap_end_ += len;
}

void GapBuffer::copy_range(size_t pos, size_t len, char *out) const {
    if (!out || len == 0 || !buf_) {
        return;
    }
    size_t cur_size = size();
    if (pos >= cur_size) {
        return;
    }
    if (len > cur_size - pos) {
        len = cur_size - pos;
    }
    if (pos + len <= gap_start_) {
        memcpy(out, buf_ + pos, len);
    } else if (pos >= gap_start_) {
        memcpy(out, buf_ + pos + (gap_end_ - gap_start_), len);
    } else {
        size_t first = gap_start_ - pos;
        memcpy(out, buf_ + pos, first);
        memcpy(out + first, buf_ + gap_end_, len - first);
    }
}

ui::String GapBuffer::slice(size_t pos, size_t len) const {
    ui::String out;
    size_t cur_size = size();
    if (pos >= cur_size || len == 0 || !buf_) {
        return out;
    }
    if (len > cur_size - pos) {
        len = cur_size - pos;
    }
    if (pos + len <= gap_start_) {
        out.assign(buf_ + pos, len);
    } else if (pos >= gap_start_) {
        out.assign(buf_ + pos + (gap_end_ - gap_start_), len);
    } else {
        size_t first = gap_start_ - pos;
        out.reserve(len + 1);
        out.append(buf_ + pos, first);
        out.append(buf_ + gap_end_, len - first);
    }
    return out;
}

/* ---------------- LineIndex ---------------- */

LineIndex::LineIndex() : delta_from_(1), delta_bytes_(0) {
    raw_starts_.push_back(0);
}

void LineIndex::clear() {
    raw_starts_.clear();
    raw_starts_.push_back(0);
    delta_from_ = 1;
    delta_bytes_ = 0;
}

void LineIndex::flush_delta() {
    if (delta_bytes_ == 0) {
        delta_from_ = raw_starts_.size();
        return;
    }
    for (size_t i = delta_from_; i < raw_starts_.size(); i++) {
        raw_starts_[i] = static_cast<size_t>(static_cast<int64_t>(raw_starts_[i]) + delta_bytes_);
    }
    delta_bytes_ = 0;
    delta_from_ = raw_starts_.size();
}

void LineIndex::rebuild(const GapBuffer &buf) {
    raw_starts_.clear();
    raw_starts_.push_back(0);
    delta_bytes_ = 0;
    GapBuffer::Spans sp = buf.spans();
    size_t base = 0;
    if (sp.first && sp.first_len > 0) {
        for (size_t i = 0; i < sp.first_len; i++) {
            if (sp.first[i] == '\n') {
                raw_starts_.push_back(base + i + 1);
            }
        }
        base += sp.first_len;
    }
    if (sp.second && sp.second_len > 0) {
        for (size_t i = 0; i < sp.second_len; i++) {
            if (sp.second[i] == '\n') {
                raw_starts_.push_back(base + i + 1);
            }
        }
    }
    delta_from_ = raw_starts_.size();
}

size_t LineIndex::line_start(size_t line) const {
    if (raw_starts_.empty()) {
        return 0;
    }
    if (line >= raw_starts_.size()) {
        line = raw_starts_.size() - 1;
    }
    size_t v = raw_starts_[line];
    if (delta_bytes_ != 0 && line >= delta_from_) {
        v = static_cast<size_t>(static_cast<int64_t>(v) + delta_bytes_);
    }
    return v;
}

size_t LineIndex::line_end(size_t line, size_t total_size) const {
    if (line + 1 < raw_starts_.size()) {
        size_t next_start = line_start(line + 1);
        return next_start > 0 ? (next_start - 1) : 0;
    }
    return total_size;
}

size_t LineIndex::line_from_offset(size_t offset) const {
    if (raw_starts_.size() <= 1) {
        return 0;
    }
    size_t lo = 0;
    size_t hi = raw_starts_.size();
    while (lo + 1 < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (line_start(mid) <= offset) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return lo;
}

void LineIndex::on_insert(size_t pos, const char *data, size_t len) {
    if (len == 0 || !data) {
        return;
    }
    size_t nl_count = 0;
    for (size_t i = 0; i < len; i++) {
        if (data[i] == '\n') {
            nl_count++;
        }
    }

    size_t line = line_from_offset(pos);
    size_t next_line = line + 1;

    /* Fast path: O(1) deferred delta for same-line typing without newlines. */
    if (nl_count == 0) {
        if (next_line >= raw_starts_.size()) {
            return;
        }
        if (delta_bytes_ == 0) {
            delta_from_ = next_line;
            delta_bytes_ = static_cast<int64_t>(len);
        } else if (delta_from_ == next_line) {
            delta_bytes_ += static_cast<int64_t>(len);
        } else {
            flush_delta();
            delta_from_ = next_line;
            delta_bytes_ = static_cast<int64_t>(len);
        }
        return;
    }

    flush_delta();
    size_t old_count = raw_starts_.size();
    size_t new_count = old_count + nl_count;
    raw_starts_.reserve(new_count);
    for (size_t k = 0; k < nl_count; k++) {
        raw_starts_.push_back(0);
    }

    /* Shift existing lines after `line` right by nl_count and advance by len. */
    size_t tail = old_count - next_line;
    for (size_t t = tail; t > 0; t--) {
        size_t src = next_line + t - 1;
        raw_starts_[src + nl_count] = raw_starts_[src] + len;
    }

    /* Populate newly created line starts right after each inserted '\n'. */
    size_t dst = next_line;
    for (size_t i = 0; i < len; i++) {
        if (data[i] == '\n') {
            raw_starts_[dst++] = pos + i + 1;
        }
    }
    delta_from_ = raw_starts_.size();
}

void LineIndex::on_erase(size_t pos, size_t len, size_t old_total_size) {
    if (len == 0) {
        return;
    }
    size_t first_line = line_from_offset(pos);
    size_t first_end = line_end(first_line, old_total_size);

    /* Fast path: erased range stays strictly within a single line (no '\n' removed). */
    if (pos + len <= first_end) {
        size_t next_line = first_line + 1;
        if (next_line >= raw_starts_.size()) {
            return;
        }
        if (delta_bytes_ == 0) {
            delta_from_ = next_line;
            delta_bytes_ = -static_cast<int64_t>(len);
        } else if (delta_from_ == next_line) {
            delta_bytes_ -= static_cast<int64_t>(len);
        } else {
            flush_delta();
            delta_from_ = next_line;
            delta_bytes_ = -static_cast<int64_t>(len);
        }
        return;
    }

    flush_delta();
    size_t last_line = line_from_offset(pos + len);
    size_t removed = last_line - first_line;
    size_t old_count = raw_starts_.size();
    for (size_t src = last_line + 1; src < old_count; src++) {
        raw_starts_[src - removed] = raw_starts_[src] - len;
    }
    for (size_t k = 0; k < removed; k++) {
        raw_starts_.pop_back();
    }
    delta_from_ = raw_starts_.size();
}

/* ---------------- TextBuffer ---------------- */

TextBuffer::TextBuffer()
    : caret_(0), anchor_(0), preferred_col_(0), has_preferred_col_(false), eol_style_(EolStyle::LF),
      saved_eol_(EolStyle::LF), encoding_(Encoding::Utf8), read_only_(false), current_rev_(0),
      saved_rev_(0), next_rev_(1), group_depth_(0), active_group_id_(0), next_group_id_(1),
      undo_bytes_(0), use_clock_override_(false), clock_override_ms_(0) {}

uint64_t TextBuffer::now_ms() const {
    return use_clock_override_ ? clock_override_ms_ : ui::monotonic_ms();
}

size_t TextBuffer::op_byte_cost(const EditOp &op) {
    return sizeof(EditOp) + op.removed.size() + op.inserted.size();
}

bool TextBuffer::is_word_byte(unsigned char b) {
    return (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') ||
           b == '_' || b >= 0x80u;
}

bool TextBuffer::set_text(const char *utf8, size_t len, bool reset_history) {
    if (len > 0 && !utf8) {
        return false;
    }
    if (!gap_.assign(utf8, len)) {
        return false;
    }
    lines_.rebuild(gap_);
    caret_ = 0;
    anchor_ = 0;
    has_preferred_col_ = false;
    if (reset_history) {
        clear_history();
        current_rev_ = 0;
        saved_rev_ = 0;
        next_rev_ = 1;
        saved_eol_ = eol_style_;
    } else {
        current_rev_ = next_rev_++;
    }
    return true;
}

bool TextBuffer::set_text(const char *utf8, bool reset_history) {
    return set_text(utf8 ? utf8 : "", utf8 ? strlen(utf8) : 0, reset_history);
}

void TextBuffer::mark_saved() {
    saved_rev_ = current_rev_;
    saved_eol_ = eol_style_;
}

ui::String TextBuffer::line_text(size_t line) const {
    if (line >= line_count()) {
        return ui::String();
    }
    size_t s = line_start(line);
    size_t e = line_end(line);
    return gap_.slice(s, e - s);
}

size_t TextBuffer::line_from_offset(size_t pos) const {
    if (pos > gap_.size()) {
        pos = gap_.size();
    }
    return lines_.line_from_offset(pos);
}

LineCol TextBuffer::line_col_from_offset(size_t pos) const {
    pos = utf8_clamp_boundary(pos);
    LineCol lc;
    lc.line = lines_.line_from_offset(pos);
    size_t ls = lines_.line_start(lc.line);
    lc.col_bytes = pos - ls;
    lc.col_chars = utf8_codepoint_count(ls, lc.col_bytes);
    return lc;
}

size_t TextBuffer::offset_from_line_col(size_t line, size_t col_chars) const {
    if (line >= line_count()) {
        line = line_count() - 1;
    }
    size_t pos = line_start(line);
    size_t end = line_end(line);
    size_t count = 0;
    while (pos < end && count < col_chars) {
        pos = utf8_next(pos);
        count++;
    }
    return pos;
}

size_t TextBuffer::utf8_clamp_boundary(size_t pos) const {
    size_t len = gap_.size();
    if (pos >= len) {
        return len;
    }
    while (pos > 0 && is_utf8_cont(static_cast<unsigned char>(gap_.byte_at(pos)))) {
        pos--;
    }
    return pos;
}

size_t TextBuffer::utf8_prev(size_t pos) const {
    size_t len = gap_.size();
    if (pos > len) {
        pos = len;
    }
    if (pos == 0) {
        return 0;
    }
    pos--;
    while (pos > 0 && is_utf8_cont(static_cast<unsigned char>(gap_.byte_at(pos)))) {
        pos--;
    }
    return pos;
}

size_t TextBuffer::utf8_next(size_t pos) const {
    size_t len = gap_.size();
    if (pos >= len) {
        return len;
    }
    pos++;
    while (pos < len && is_utf8_cont(static_cast<unsigned char>(gap_.byte_at(pos)))) {
        pos++;
    }
    return pos;
}

size_t TextBuffer::utf8_word_left(size_t pos) const {
    pos = utf8_clamp_boundary(pos);
    while (pos > 0) {
        size_t p = utf8_prev(pos);
        if (is_word_byte(static_cast<unsigned char>(gap_.byte_at(p)))) {
            break;
        }
        pos = p;
    }
    while (pos > 0) {
        size_t p = utf8_prev(pos);
        if (!is_word_byte(static_cast<unsigned char>(gap_.byte_at(p)))) {
            break;
        }
        pos = p;
    }
    return pos;
}

size_t TextBuffer::utf8_word_right(size_t pos) const {
    size_t len = gap_.size();
    pos = utf8_clamp_boundary(pos);
    while (pos < len && is_word_byte(static_cast<unsigned char>(gap_.byte_at(pos)))) {
        pos = utf8_next(pos);
    }
    while (pos < len && !is_word_byte(static_cast<unsigned char>(gap_.byte_at(pos)))) {
        pos = utf8_next(pos);
    }
    return pos;
}

size_t TextBuffer::utf8_codepoint_count(size_t pos, size_t len) const {
    size_t total = gap_.size();
    if (pos >= total || len == 0) {
        return 0;
    }
    if (len > total - pos) {
        len = total - pos;
    }
    size_t count = 0;
    size_t end = pos + len;
    for (size_t i = pos; i < end; i++) {
        if (!is_utf8_cont(static_cast<unsigned char>(gap_.byte_at(i)))) {
            count++;
        }
    }
    return count;
}

ui::String TextBuffer::selected_text() const {
    if (!has_selection()) {
        return ui::String();
    }
    return gap_.slice(sel_start(), sel_end() - sel_start());
}

void TextBuffer::set_caret(size_t pos, bool extend_selection) {
    pos = utf8_clamp_boundary(pos);
    caret_ = pos;
    if (!extend_selection) {
        anchor_ = pos;
    }
    has_preferred_col_ = false;
}

void TextBuffer::set_selection(size_t anchor, size_t caret) {
    anchor_ = utf8_clamp_boundary(anchor);
    caret_ = utf8_clamp_boundary(caret);
    has_preferred_col_ = false;
}

void TextBuffer::clear_selection() {
    anchor_ = caret_;
    has_preferred_col_ = false;
}

void TextBuffer::select_all() {
    anchor_ = 0;
    caret_ = gap_.size();
    has_preferred_col_ = false;
}

void TextBuffer::select_word_at(size_t pos) {
    size_t len = gap_.size();
    pos = utf8_clamp_boundary(pos);
    if (pos == len && pos > 0) {
        pos = utf8_prev(pos);
    }
    if (pos >= len) {
        set_caret(len, false);
        return;
    }
    unsigned char b = static_cast<unsigned char>(gap_.byte_at(pos));
    bool want_word = is_word_byte(b);
    size_t start = pos;
    while (start > 0) {
        size_t p = utf8_prev(start);
        unsigned char pb = static_cast<unsigned char>(gap_.byte_at(p));
        if (pb == '\n' || is_word_byte(pb) != want_word) {
            break;
        }
        start = p;
    }
    size_t end = utf8_next(pos);
    while (end < len) {
        unsigned char eb = static_cast<unsigned char>(gap_.byte_at(end));
        if (eb == '\n' || is_word_byte(eb) != want_word) {
            break;
        }
        end = utf8_next(end);
    }
    set_selection(start, end);
}

void TextBuffer::select_line_at(size_t pos) {
    size_t line = line_from_offset(pos);
    size_t ls = line_start(line);
    size_t le = line_end(line);
    if (le < gap_.size() && gap_.byte_at(le) == '\n') {
        le++;
    }
    set_selection(ls, le);
}

void TextBuffer::move_left(bool extend, bool word) {
    if (!extend && has_selection() && !word) {
        set_caret(sel_start(), false);
        return;
    }
    size_t next = word ? utf8_word_left(caret_) : utf8_prev(caret_);
    set_caret(next, extend);
}

void TextBuffer::move_right(bool extend, bool word) {
    if (!extend && has_selection() && !word) {
        set_caret(sel_end(), false);
        return;
    }
    size_t next = word ? utf8_word_right(caret_) : utf8_next(caret_);
    set_caret(next, extend);
}

void TextBuffer::move_home(bool extend, bool doc_start, bool smart_indent) {
    if (doc_start) {
        set_caret(0, extend);
        return;
    }
    size_t line = line_from_offset(caret_);
    size_t ls = line_start(line);
    if (!smart_indent) {
        set_caret(ls, extend);
        return;
    }
    size_t le = line_end(line);
    size_t first_non_ws = ls;
    while (first_non_ws < le && is_ascii_space_inline(gap_.byte_at(first_non_ws))) {
        first_non_ws++;
    }
    if (caret_ == first_non_ws || first_non_ws == le) {
        set_caret(ls, extend);
    } else {
        set_caret(first_non_ws, extend);
    }
}

void TextBuffer::move_end(bool extend, bool doc_end) {
    if (doc_end) {
        set_caret(gap_.size(), extend);
        return;
    }
    size_t line = line_from_offset(caret_);
    set_caret(line_end(line), extend);
}

void TextBuffer::move_vertical(int32_t delta, bool extend) {
    LineCol lc = line_col_from_offset(caret_);
    if (!has_preferred_col_) {
        preferred_col_ = lc.col_chars;
        has_preferred_col_ = true;
    }
    size_t target_line = lc.line;
    if (delta < 0) {
        size_t steps = static_cast<size_t>(-delta);
        if (lc.line == 0) {
            caret_ = 0;
            if (!extend) {
                anchor_ = caret_;
            }
            return;
        }
        target_line = (lc.line > steps) ? (lc.line - steps) : 0;
    } else if (delta > 0) {
        size_t steps = static_cast<size_t>(delta);
        size_t last = line_count() - 1;
        if (lc.line >= last) {
            caret_ = gap_.size();
            if (!extend) {
                anchor_ = caret_;
            }
            return;
        }
        target_line = (lc.line + steps < last) ? (lc.line + steps) : last;
    }
    size_t next = offset_from_line_col(target_line, preferred_col_);
    caret_ = next;
    if (!extend) {
        anchor_ = next;
    }
}

void TextBuffer::move_up(bool extend) {
    move_vertical(-1, extend);
}

void TextBuffer::move_down(bool extend) {
    move_vertical(1, extend);
}

void TextBuffer::trim_undo_budget() {
    size_t budget_iters = undo_stack_.size();
    for (size_t iter = 0; iter < budget_iters && undo_stack_.size() > 1 &&
                          (undo_bytes_ > MAX_UNDO_BYTES || undo_stack_.size() > MAX_UNDO_OPS);
         iter++) {
        uint64_t gid = undo_stack_[0].group_id;
        size_t drop = 1;
        if (gid != 0) {
            while (drop < undo_stack_.size() && undo_stack_[drop].group_id == gid) {
                drop++;
            }
            /* Never drop the entire stack if one large transaction exceeds budget. */
            if (drop >= undo_stack_.size()) {
                break;
            }
        }
        for (size_t i = 0; i < drop; i++) {
            size_t cost = op_byte_cost(undo_stack_[0]);
            undo_bytes_ = (undo_bytes_ >= cost) ? (undo_bytes_ - cost) : 0;
            undo_stack_.erase(0);
        }
    }
}

bool TextBuffer::apply_raw(size_t start, size_t end, const char *utf8, size_t len) {
    size_t cur_size = gap_.size();
    if (start > cur_size) {
        start = cur_size;
    }
    if (end > cur_size) {
        end = cur_size;
    }
    if (end < start) {
        end = start;
    }
    size_t del_len = end - start;
    if (del_len > 0) {
        lines_.on_erase(start, del_len, cur_size);
        gap_.erase(start, del_len);
    }
    if (len > 0) {
        if (!gap_.insert(start, utf8, len)) {
            /* Keep LineIndex consistent if OOM occurred mid-edit. */
            lines_.rebuild(gap_);
            return false;
        }
        lines_.on_insert(start, utf8, len);
    }
    return true;
}

bool TextBuffer::apply_edit(size_t start, size_t end, const char *utf8, size_t len, OpKind kind,
                            size_t next_caret, size_t next_anchor) {
    if (read_only_) {
        return false;
    }
    start = utf8_clamp_boundary(start);
    end = utf8_clamp_boundary(end);
    if (end < start) {
        end = start;
    }
    if (start == end && len == 0) {
        return false;
    }

    size_t prev_caret = caret_;
    size_t prev_anchor = anchor_;
    ui::String removed = (end > start) ? gap_.slice(start, end - start) : ui::String();
    ui::String inserted = (len > 0 && utf8) ? ui::String(utf8, len) : ui::String();

    if (!apply_raw(start, end, utf8, len)) {
        return false;
    }

    caret_ = utf8_clamp_boundary(next_caret);
    anchor_ = utf8_clamp_boundary(next_anchor);
    has_preferred_col_ = false;

    uint64_t ts = now_ms();
    redo_stack_.clear();

    /* Try coalescing consecutive typing or backspace runs when not crossing saved_rev_. */
    bool coalesced = false;
    if (active_group_id_ == 0 && !undo_stack_.empty() &&
        (kind == OpKind::Typing || kind == OpKind::Backspace)) {
        EditOp &top = undo_stack_.back();
        if (top.group_id == 0 && top.kind == kind && top.after_rev != saved_rev_ &&
            ts >= top.time_ms && (ts - top.time_ms) <= COALESCE_WINDOW_MS) {
            if (kind == OpKind::Typing && removed.empty() && top.removed.empty() &&
                start == top.pos + top.inserted.size()) {
                bool break_run = (inserted.size() == 1 &&
                                  (inserted[0] == '\n' || inserted[0] == ' ' || inserted[0] == '\t'));
                if (!break_run) {
                    size_t old_cost = op_byte_cost(top);
                    top.inserted.append(inserted);
                    top.next_caret = caret_;
                    top.next_anchor = anchor_;
                    top.time_ms = ts;
                    top.after_rev = next_rev_++;
                    current_rev_ = top.after_rev;
                    undo_bytes_ = undo_bytes_ - old_cost + op_byte_cost(top);
                    coalesced = true;
                }
            } else if (kind == OpKind::Backspace && inserted.empty() && top.inserted.empty() &&
                       start + removed.size() == top.pos) {
                bool break_run = (removed.size() == 1 && removed[0] == '\n');
                if (!break_run) {
                    size_t old_cost = op_byte_cost(top);
                    ui::String merged;
                    merged.reserve(removed.size() + top.removed.size() + 1);
                    merged.append(removed);
                    merged.append(top.removed);
                    top.pos = start;
                    top.removed = ui::move(merged);
                    top.next_caret = caret_;
                    top.next_anchor = anchor_;
                    top.time_ms = ts;
                    top.after_rev = next_rev_++;
                    current_rev_ = top.after_rev;
                    undo_bytes_ = undo_bytes_ - old_cost + op_byte_cost(top);
                    coalesced = true;
                }
            }
        }
    }

    if (!coalesced) {
        EditOp op;
        op.pos = start;
        op.removed = ui::move(removed);
        op.inserted = ui::move(inserted);
        op.prev_caret = prev_caret;
        op.prev_anchor = prev_anchor;
        op.next_caret = caret_;
        op.next_anchor = anchor_;
        op.before_rev = current_rev_;
        op.after_rev = next_rev_++;
        op.group_id = active_group_id_;
        op.time_ms = ts;
        op.kind = kind;

        current_rev_ = op.after_rev;
        undo_bytes_ += op_byte_cost(op);
        undo_stack_.push_back(ui::move(op));
    }

    trim_undo_budget();
    return true;
}

bool TextBuffer::replace_range(size_t start, size_t end, const char *utf8, size_t len,
                               bool coalescable) {
    if (len > 0 && !utf8) {
        return false;
    }
    start = utf8_clamp_boundary(start);
    end = utf8_clamp_boundary(end);
    if (end < start) {
        end = start;
    }
    size_t next_pos = start + len;
    OpKind kind = (coalescable && start == end && len > 0) ? OpKind::Typing : OpKind::Other;
    return apply_edit(start, end, utf8, len, kind, next_pos, next_pos);
}

bool TextBuffer::insert(const char *utf8, size_t len, bool coalescable) {
    if (len == 0) {
        return false;
    }
    if (!utf8) {
        return false;
    }
    size_t s = sel_start();
    size_t e = sel_end();
    size_t next_pos = s + len;
    OpKind kind = (coalescable && s == e) ? OpKind::Typing : OpKind::Other;
    return apply_edit(s, e, utf8, len, kind, next_pos, next_pos);
}

bool TextBuffer::insert(const char *utf8, bool coalescable) {
    if (!utf8 || !utf8[0]) {
        return false;
    }
    return insert(utf8, strlen(utf8), coalescable);
}

bool TextBuffer::delete_selection() {
    if (!has_selection()) {
        return false;
    }
    size_t s = sel_start();
    size_t e = sel_end();
    return apply_edit(s, e, "", 0, OpKind::Other, s, s);
}

bool TextBuffer::delete_backward(bool word) {
    if (has_selection()) {
        return delete_selection();
    }
    if (caret_ == 0) {
        return false;
    }
    size_t s = word ? utf8_word_left(caret_) : utf8_prev(caret_);
    OpKind kind = word ? OpKind::Other : OpKind::Backspace;
    return apply_edit(s, caret_, "", 0, kind, s, s);
}

bool TextBuffer::delete_forward(bool word) {
    if (has_selection()) {
        return delete_selection();
    }
    if (caret_ >= gap_.size()) {
        return false;
    }
    size_t e = word ? utf8_word_right(caret_) : utf8_next(caret_);
    return apply_edit(caret_, e, "", 0, OpKind::Other, caret_, caret_);
}

bool TextBuffer::duplicate_line_or_selection() {
    if (read_only_) {
        return false;
    }
    if (has_selection()) {
        size_t e = sel_end();
        ui::String sel = selected_text();
        return apply_edit(e, e, sel.c_str(), sel.size(), OpKind::Other, e + sel.size(), e);
    }
    size_t line = line_from_offset(caret_);
    size_t ls = line_start(line);
    size_t le = line_end(line);
    size_t col = caret_ - ls;
    ui::String dup("\n");
    dup.append(gap_.slice(ls, le - ls));
    size_t new_caret = le + 1 + col;
    return apply_edit(le, le, dup.c_str(), dup.size(), OpKind::Other, new_caret, new_caret);
}

bool TextBuffer::delete_current_lines() {
    if (read_only_ || gap_.empty()) {
        return false;
    }
    size_t s_line = line_from_offset(sel_start());
    size_t e_pos = sel_end();
    size_t e_line = line_from_offset(e_pos);
    if (has_selection() && e_line > s_line && e_pos == line_start(e_line)) {
        e_line--;
    }
    size_t del_start = line_start(s_line);
    size_t del_end = line_end(e_line);
    if (del_end < gap_.size() && gap_.byte_at(del_end) == '\n') {
        del_end++;
    } else if (del_start > 0) {
        /* Last line without trailing newline: also remove preceding '\n'. */
        del_start--;
    }
    if (del_start == del_end) {
        return false;
    }
    return apply_edit(del_start, del_end, "", 0, OpKind::Other, del_start, del_start);
}

bool TextBuffer::move_lines(int32_t delta) {
    if (read_only_ || delta == 0 || line_count() <= 1) {
        return false;
    }
    size_t s_line = line_from_offset(sel_start());
    size_t e_pos = sel_end();
    size_t e_line = line_from_offset(e_pos);
    if (has_selection() && e_line > s_line && e_pos == line_start(e_line)) {
        e_line--;
    }

    if (delta < 0) {
        if (s_line == 0) {
            return false;
        }
        size_t prev_line = s_line - 1;
        size_t region_start = line_start(prev_line);
        size_t prev_end = line_end(prev_line);
        size_t block_start = line_start(s_line);
        size_t block_end = line_end(e_line);

        ui::String prev_text = gap_.slice(region_start, prev_end - region_start);
        ui::String block_text = gap_.slice(block_start, block_end - block_start);
        ui::String swapped;
        swapped.reserve(block_text.size() + 1 + prev_text.size() + 1);
        swapped.append(block_text);
        swapped.push_back('\n');
        swapped.append(prev_text);

        size_t shift = prev_text.size() + 1;
        size_t new_caret = caret_ >= shift ? (caret_ - shift) : region_start;
        size_t new_anchor = anchor_ >= shift ? (anchor_ - shift) : region_start;
        return apply_edit(region_start, block_end, swapped.c_str(), swapped.size(), OpKind::Other,
                          new_caret, new_anchor);
    }

    if (e_line + 1 >= line_count()) {
        return false;
    }
    size_t next_line = e_line + 1;
    size_t block_start = line_start(s_line);
    size_t block_end = line_end(e_line);
    size_t next_start = line_start(next_line);
    size_t region_end = line_end(next_line);

    ui::String block_text = gap_.slice(block_start, block_end - block_start);
    ui::String next_text = gap_.slice(next_start, region_end - next_start);
    ui::String swapped;
    swapped.reserve(next_text.size() + 1 + block_text.size() + 1);
    swapped.append(next_text);
    swapped.push_back('\n');
    swapped.append(block_text);

    size_t shift = next_text.size() + 1;
    size_t new_caret = caret_ + shift;
    size_t new_anchor = anchor_ + shift;
    return apply_edit(block_start, region_end, swapped.c_str(), swapped.size(), OpKind::Other,
                      new_caret, new_anchor);
}

bool TextBuffer::indent_selection(bool unindent, bool use_spaces, int32_t tab_width) {
    if (read_only_) {
        return false;
    }
    int32_t tw = ui::clamp(tab_width, 1, 16);
    ui::String unit;
    if (use_spaces) {
        for (int32_t i = 0; i < tw; i++) {
            unit.push_back(' ');
        }
    } else {
        unit.push_back('\t');
    }

    size_t orig_s = sel_start();
    size_t orig_e = sel_end();
    size_t s_line = line_from_offset(orig_s);
    size_t e_line = line_from_offset(orig_e);

    /* Single-line Tab without selection inserts indentation at caret. */
    if (!unindent && !has_selection()) {
        return insert(unit.c_str(), unit.size(), false);
    }

    if (has_selection() && e_line > s_line && orig_e == line_start(e_line)) {
        e_line--;
    }

    bool caret_at_end = (caret_ >= anchor_);
    size_t new_s = orig_s;
    size_t new_e = orig_e;
    bool changed = false;

    begin_undo_group();
    for (size_t line = s_line; line <= e_line; line++) {
        size_t ls = line_start(line);
        size_t le = line_end(line);
        if (!unindent) {
            if (apply_edit(ls, ls, unit.c_str(), unit.size(), OpKind::Other, ls + unit.size(),
                           ls + unit.size())) {
                changed = true;
                if (line == s_line) {
                    new_s += unit.size();
                }
                new_e += unit.size();
            }
        } else {
            size_t remove_n = 0;
            if (ls < le && gap_.byte_at(ls) == '\t') {
                remove_n = 1;
            } else {
                while (remove_n < static_cast<size_t>(tw) && ls + remove_n < le &&
                       gap_.byte_at(ls + remove_n) == ' ') {
                    remove_n++;
                }
            }
            if (remove_n > 0) {
                if (apply_edit(ls, ls + remove_n, "", 0, OpKind::Other, ls, ls)) {
                    changed = true;
                    if (line == s_line) {
                        size_t delta_s = (new_s > ls) ? ui::min(remove_n, new_s - ls) : 0;
                        new_s -= delta_s;
                    }
                    size_t delta_e = (new_e > ls) ? ui::min(remove_n, new_e - ls) : 0;
                    new_e -= delta_e;
                }
            }
        }
    }
    end_undo_group();

    if (changed) {
        if (orig_s == orig_e) {
            set_caret(new_s, false);
        } else if (caret_at_end) {
            set_selection(new_s, new_e);
        } else {
            set_selection(new_e, new_s);
        }
        if (!undo_stack_.empty()) {
            undo_stack_.back().next_caret = caret_;
            undo_stack_.back().next_anchor = anchor_;
        }
    }
    return changed;
}

void TextBuffer::begin_undo_group() {
    if (group_depth_ == 0) {
        active_group_id_ = next_group_id_++;
    }
    group_depth_++;
}

void TextBuffer::end_undo_group() {
    if (group_depth_ == 0) {
        return;
    }
    group_depth_--;
    if (group_depth_ == 0) {
        active_group_id_ = 0;
    }
}

bool TextBuffer::undo() {
    if (read_only_ || undo_stack_.empty()) {
        return false;
    }
    uint64_t gid = undo_stack_.back().group_id;
    size_t steps = 1;
    if (gid != 0) {
        while (steps < undo_stack_.size() &&
               undo_stack_[undo_stack_.size() - 1 - steps].group_id == gid) {
            steps++;
        }
    }
    for (size_t i = 0; i < steps; i++) {
        EditOp op = ui::move(undo_stack_.back());
        undo_stack_.pop_back();
        size_t cost = op_byte_cost(op);
        undo_bytes_ = (undo_bytes_ >= cost) ? (undo_bytes_ - cost) : 0;

        apply_raw(op.pos, op.pos + op.inserted.size(), op.removed.c_str(), op.removed.size());
        caret_ = utf8_clamp_boundary(op.prev_caret);
        anchor_ = utf8_clamp_boundary(op.prev_anchor);
        current_rev_ = op.before_rev;
        redo_stack_.push_back(ui::move(op));
    }
    has_preferred_col_ = false;
    return true;
}

bool TextBuffer::redo() {
    if (read_only_ || redo_stack_.empty()) {
        return false;
    }
    uint64_t gid = redo_stack_.back().group_id;
    size_t steps = 1;
    if (gid != 0) {
        while (steps < redo_stack_.size() &&
               redo_stack_[redo_stack_.size() - 1 - steps].group_id == gid) {
            steps++;
        }
    }
    for (size_t i = 0; i < steps; i++) {
        EditOp op = ui::move(redo_stack_.back());
        redo_stack_.pop_back();

        apply_raw(op.pos, op.pos + op.removed.size(), op.inserted.c_str(), op.inserted.size());
        caret_ = utf8_clamp_boundary(op.next_caret);
        anchor_ = utf8_clamp_boundary(op.next_anchor);
        current_rev_ = op.after_rev;
        undo_bytes_ += op_byte_cost(op);
        undo_stack_.push_back(ui::move(op));
    }
    has_preferred_col_ = false;
    trim_undo_budget();
    return true;
}

void TextBuffer::clear_history() {
    undo_stack_.clear();
    redo_stack_.clear();
    undo_bytes_ = 0;
    group_depth_ = 0;
    active_group_id_ = 0;
}

} // namespace editor
