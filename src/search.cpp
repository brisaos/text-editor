#include "search.hpp"

#include <string.h>

namespace editor {

namespace {

inline bool is_utf8_cont(unsigned char c) {
    return (c & 0xC0u) == 0x80u;
}

inline bool is_word_byte(unsigned char b) {
    return (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') ||
           b == '_' || b >= 0x80u;
}

inline unsigned char fold_ascii(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c - 'A' + 'a') : c;
}

/* Folds 2-byte UTF-8 Latin-1 Supplement uppercase (U+00C0..U+00DE except U+00D7 '×') to lower. */
inline unsigned char fold_latin1_c3_second(unsigned char b1) {
    if (b1 >= 0x80u && b1 <= 0x9Eu && b1 != 0x97u) {
        return static_cast<unsigned char>(b1 + 0x20u);
    }
    return b1;
}

bool bytes_match_at(const TextBuffer &buf, size_t pos, const unsigned char *q, size_t qlen,
                    bool match_case) {
    if (pos + qlen > buf.size()) {
        return false;
    }
    if (match_case) {
        for (size_t i = 0; i < qlen; i++) {
            if (static_cast<unsigned char>(buf.byte_at(pos + i)) != q[i]) {
                return false;
            }
        }
        return true;
    }

    for (size_t i = 0; i < qlen;) {
        unsigned char hb = static_cast<unsigned char>(buf.byte_at(pos + i));
        unsigned char qb = q[i];
        if (hb == 0xC3u && qb == 0xC3u && i + 1 < qlen) {
            unsigned char hb1 = static_cast<unsigned char>(buf.byte_at(pos + i + 1));
            unsigned char qb1 = q[i + 1];
            if (fold_latin1_c3_second(hb1) != fold_latin1_c3_second(qb1)) {
                return false;
            }
            i += 2;
            continue;
        }
        if (fold_ascii(hb) != fold_ascii(qb)) {
            return false;
        }
        i++;
    }
    return true;
}

bool check_whole_word(const TextBuffer &buf, size_t start, size_t end) {
    if (start > 0 && is_word_byte(static_cast<unsigned char>(buf.byte_at(start - 1)))) {
        return false;
    }
    if (end < buf.size() && is_word_byte(static_cast<unsigned char>(buf.byte_at(end)))) {
        return false;
    }
    return true;
}

bool match_here(const TextBuffer &buf, size_t pos, const unsigned char *q, size_t qlen,
                const SearchOptions &opts) {
    if (pos + qlen > buf.size()) {
        return false;
    }
    if (is_utf8_cont(static_cast<unsigned char>(buf.byte_at(pos)))) {
        return false;
    }
    if (!bytes_match_at(buf, pos, q, qlen, opts.match_case)) {
        return false;
    }
    if (opts.whole_word && !check_whole_word(buf, pos, pos + qlen)) {
        return false;
    }
    return true;
}

} // namespace

bool SearchEngine::matches_at(const TextBuffer &buf, size_t start, size_t end, const char *query,
                              const SearchOptions &opts) {
    if (!query || !query[0] || end <= start || end > buf.size()) {
        return false;
    }
    size_t qlen = strlen(query);
    if (end - start != qlen) {
        return false;
    }
    return match_here(buf, start, reinterpret_cast<const unsigned char *>(query), qlen, opts);
}

bool SearchEngine::find_next(const TextBuffer &buf, const char *query, size_t from_pos,
                             const SearchOptions &opts, SearchMatch *out) {
    if (out) {
        *out = SearchMatch{};
    }
    if (!query || !query[0]) {
        return false;
    }
    size_t qlen = strlen(query);
    size_t total = buf.size();
    if (qlen == 0 || qlen > total) {
        return false;
    }
    if (from_pos > total) {
        from_pos = total;
    }
    from_pos = buf.utf8_clamp_boundary(from_pos);

    const unsigned char *q = reinterpret_cast<const unsigned char *>(query);
    size_t max_start = total - qlen;

    for (size_t pos = from_pos; pos <= max_start; pos++) {
        if (match_here(buf, pos, q, qlen, opts)) {
            if (out) {
                out->start = pos;
                out->end = pos + qlen;
                out->wrapped = false;
            }
            return true;
        }
    }

    if (opts.wrap_around && from_pos > 0) {
        size_t wrap_limit = ui::min(from_pos - 1, max_start);
        for (size_t pos = 0; pos <= wrap_limit; pos++) {
            if (match_here(buf, pos, q, qlen, opts)) {
                if (out) {
                    out->start = pos;
                    out->end = pos + qlen;
                    out->wrapped = true;
                }
                return true;
            }
        }
    }
    return false;
}

bool SearchEngine::find_prev(const TextBuffer &buf, const char *query, size_t before_pos,
                             const SearchOptions &opts, SearchMatch *out) {
    if (out) {
        *out = SearchMatch{};
    }
    if (!query || !query[0]) {
        return false;
    }
    size_t qlen = strlen(query);
    size_t total = buf.size();
    if (qlen == 0 || qlen > total) {
        return false;
    }
    if (before_pos > total) {
        before_pos = total;
    }
    before_pos = buf.utf8_clamp_boundary(before_pos);

    const unsigned char *q = reinterpret_cast<const unsigned char *>(query);
    size_t max_start = total - qlen;

    if (before_pos >= qlen) {
        size_t pos = ui::min(before_pos - qlen, max_start);
        for (;;) {
            if (match_here(buf, pos, q, qlen, opts)) {
                if (out) {
                    out->start = pos;
                    out->end = pos + qlen;
                    out->wrapped = false;
                }
                return true;
            }
            if (pos == 0) {
                break;
            }
            pos--;
        }
    }

    if (opts.wrap_around) {
        size_t pos = max_start;
        for (;;) {
            if (match_here(buf, pos, q, qlen, opts)) {
                if (out) {
                    out->start = pos;
                    out->end = pos + qlen;
                    out->wrapped = true;
                }
                return true;
            }
            if (pos == 0) {
                break;
            }
            pos--;
        }
    }
    return false;
}

void SearchEngine::find_in_range(const TextBuffer &buf, const char *query, size_t range_start,
                                 size_t range_end, const SearchOptions &opts,
                                 ui::Vec<SearchMatch> *out, size_t max_results) {
    if (!out) {
        return;
    }
    out->clear();
    if (!query || !query[0] || max_results == 0) {
        return;
    }
    size_t qlen = strlen(query);
    size_t total = buf.size();
    if (qlen == 0 || qlen > total) {
        return;
    }
    if (range_start > total) {
        range_start = total;
    }
    if (range_end > total) {
        range_end = total;
    }
    if (range_end <= range_start) {
        return;
    }

    /* Align single-line queries to line start for exact non-overlapping parity with full scans;
     * for multi-line queries, back up by qlen - 1 so matches crossing range_start are caught. */
    size_t scan_start = range_start;
    if (memchr(query, '\n', qlen) != nullptr) {
        scan_start = (range_start >= qlen) ? (range_start - (qlen - 1)) : 0;
        scan_start = buf.utf8_clamp_boundary(scan_start);
    } else {
        scan_start = buf.line_start(buf.line_from_offset(range_start));
    }
    size_t max_start = ui::min(range_end - 1, total - qlen);

    const unsigned char *q = reinterpret_cast<const unsigned char *>(query);
    for (size_t pos = scan_start; pos <= max_start && out->size() < max_results;) {
        if (match_here(buf, pos, q, qlen, opts)) {
            if (pos + qlen > range_start) {
                SearchMatch m;
                m.start = pos;
                m.end = pos + qlen;
                m.wrapped = false;
                out->push_back(m);
            }
            pos += qlen;
        } else {
            pos++;
        }
    }
}

MatchSummary SearchEngine::summarize_matches(const TextBuffer &buf, const char *query,
                                             size_t sel_start, size_t sel_end,
                                             const SearchOptions &opts, size_t max_matches) {
    MatchSummary summary;
    if (!query || !query[0] || max_matches == 0) {
        return summary;
    }
    size_t qlen = strlen(query);
    size_t total = buf.size();
    if (qlen == 0 || qlen > total) {
        return summary;
    }

    const unsigned char *q = reinterpret_cast<const unsigned char *>(query);
    size_t max_start = total - qlen;
    for (size_t pos = 0; pos <= max_start;) {
        if (match_here(buf, pos, q, qlen, opts)) {
            if (summary.total >= max_matches) {
                summary.capped = true;
                break;
            }
            summary.total++;
            if (pos == sel_start && pos + qlen == sel_end) {
                summary.active_index = summary.total;
            }
            pos += qlen;
        } else {
            pos++;
        }
    }
    return summary;
}

bool SearchEngine::replace_current(TextBuffer *buf, const char *query, const char *replacement,
                                   const SearchOptions &opts, SearchMatch *next_match) {
    if (next_match) {
        *next_match = SearchMatch{};
    }
    if (!buf || buf->read_only() || !query || !query[0] || !buf->has_selection()) {
        return false;
    }
    size_t s = buf->sel_start();
    size_t e = buf->sel_end();
    if (!matches_at(*buf, s, e, query, opts)) {
        return false;
    }
    const char *rep = replacement ? replacement : "";
    size_t rep_len = strlen(rep);
    if (!buf->replace_range(s, e, rep, rep_len, false)) {
        return false;
    }

    SearchMatch next;
    if (find_next(*buf, query, s + rep_len, opts, &next)) {
        buf->set_selection(next.start, next.end);
        if (next_match) {
            *next_match = next;
        }
    }
    return true;
}

size_t SearchEngine::replace_all(TextBuffer *buf, const char *query, const char *replacement,
                                 const SearchOptions &opts) {
    if (!buf || buf->read_only() || !query || !query[0]) {
        return 0;
    }
    size_t qlen = strlen(query);
    size_t total = buf->size();
    if (qlen == 0 || qlen > total) {
        return 0;
    }

    const unsigned char *q = reinterpret_cast<const unsigned char *>(query);
    size_t max_start = total - qlen;
    ui::Vec<SearchMatch> matches;
    for (size_t pos = 0; pos <= max_start;) {
        if (match_here(*buf, pos, q, qlen, opts)) {
            SearchMatch m;
            m.start = pos;
            m.end = pos + qlen;
            matches.push_back(m);
            pos += qlen;
        } else {
            pos++;
        }
    }
    if (matches.empty()) {
        return 0;
    }

    const char *rep = replacement ? replacement : "";
    size_t rep_len = strlen(rep);

    buf->begin_undo_group();
    for (size_t i = matches.size(); i > 0; i--) {
        const SearchMatch &m = matches[i - 1];
        buf->replace_range(m.start, m.end, rep, rep_len, false);
    }
    buf->end_undo_group();
    return matches.size();
}

} // namespace editor
