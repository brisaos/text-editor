#ifndef BRISA_EDITOR_SEARCH_HPP
#define BRISA_EDITOR_SEARCH_HPP

#include "base.hpp"
#include "buffer.hpp"

#include <stddef.h>

namespace editor {

struct SearchOptions {
    bool match_case = false;
    bool whole_word = false;
    bool wrap_around = true;
};

struct SearchMatch {
    size_t start = 0;
    size_t end = 0;
    bool wrapped = false;

    bool valid() const { return end > start; }
};

struct MatchSummary {
    size_t total = 0;        /* Non-overlapping matches found (up to max_matches) */
    size_t active_index = 0; /* 1-based index of match equal to [sel_start, sel_end), or 0 */
    bool capped = false;     /* True when match count exceeded max_matches */
};

/* UTF-8 aware search & replace engine operating directly over TextBuffer. */
class SearchEngine {
  public:
    static constexpr size_t DEFAULT_MAX_MATCHES = 10000u;

    /* Returns true if [start, end) in buf matches query under opts. */
    static bool matches_at(const TextBuffer &buf, size_t start, size_t end, const char *query,
                           const SearchOptions &opts);

    /* Finds the next occurrence starting at or after from_pos (wrapping if enabled). */
    static bool find_next(const TextBuffer &buf, const char *query, size_t from_pos,
                          const SearchOptions &opts, SearchMatch *out);

    /* Finds the rightmost occurrence ending at or before before_pos (wrapping if enabled). */
    static bool find_prev(const TextBuffer &buf, const char *query, size_t before_pos,
                          const SearchOptions &opts, SearchMatch *out);

    /* Collects non-overlapping matches intersecting [range_start, range_end) for viewport paint. */
    static void find_in_range(const TextBuffer &buf, const char *query, size_t range_start,
                              size_t range_end, const SearchOptions &opts,
                              ui::Vec<SearchMatch> *out, size_t max_results = 4096u);

    /* Counts total matches in buf and identifies the 1-based active match for [sel_start, sel_end). */
    static MatchSummary summarize_matches(const TextBuffer &buf, const char *query,
                                          size_t sel_start, size_t sel_end,
                                          const SearchOptions &opts,
                                          size_t max_matches = DEFAULT_MAX_MATCHES);

    /* Replaces the active selection if it matches query, then optionally locates the next match. */
    static bool replace_current(TextBuffer *buf, const char *query, const char *replacement,
                                const SearchOptions &opts, SearchMatch *next_match = nullptr);

    /* Replaces every non-overlapping match in a single compound Undo group. Returns replace count. */
    static size_t replace_all(TextBuffer *buf, const char *query, const char *replacement,
                              const SearchOptions &opts);
};

} // namespace editor

#endif
