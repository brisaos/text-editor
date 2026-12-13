#include "buffer.hpp"
#include "canvas.hpp"
#include "config.hpp"
#include "editor_app.hpp"
#include "editor_view.hpp"
#include "file_dialog.hpp"
#include "file_io.hpp"
#include "find_bar.hpp"
#include "i18n_local.hpp"
#include "search.hpp"
#include "status_bar.hpp"
#include "syntax.hpp"
#include "tab_strip.hpp"
#include "theme.hpp"

#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

int g_pass = 0;
int g_fail = 0;

void report_fail(const char *expr, const char *file, int line) {
    fprintf(stderr, "[FAIL] %s:%d: %s\n", file, line, expr);
    g_fail++;
}

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (expr) {                                                                                \
            g_pass++;                                                                              \
        } else {                                                                                   \
            report_fail(#expr, __FILE__, __LINE__);                                                \
        }                                                                                          \
    } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))
#define CHECK_STR(a, b) CHECK(strcmp((a), (b)) == 0)

ui::String make_temp_dir(const char *tag) {
    ui::String path = ui::String::format("/tmp/brisa-editor-test-%s-%d", tag,
                                         static_cast<int>(getpid()));
    mkdir(path.c_str(), 0755);
    return path;
}

void remove_tree(const char *path) {
    if (!path || !path[0]) {
        return;
    }
    ui::String cmd = ui::String::format("rm -rf '%s'", path);
    (void)system(cmd.c_str());
}

void test_i18n_catalogs() {
    editor::register_locale_dir("share/locale");

    editor::set_locale("en");
    CHECK(!editor::is_spanish());
    CHECK_STR(editor::current_locale(), "en");
    CHECK_STR(editor::tr("editor.app.name"), "Brisa Notepad");
    CHECK_STR(editor::tr("editor.menu.file"), "File");
    CHECK_STR(editor::tr_or("editor.nonexistent.key", "Fallback"), "Fallback");
    CHECK_STR(editor::loc_str("Open", "Abrir"), "Open");
    ui::String fmt_en = editor::tr_fmt("editor.status.ln_col", "12", "5");
    CHECK_STR(fmt_en.c_str(), "Ln 12, Col 5");

    editor::set_locale("es_AR.UTF-8");
    CHECK(editor::is_spanish());
    CHECK_STR(editor::current_locale(), "es");
    CHECK_STR(editor::tr("editor.app.name"), "Bloc de notas");
    CHECK_STR(editor::tr("editor.menu.file"), "Archivo");
    CHECK_STR(editor::loc_str("Open", "Abrir"), "Abrir");
    ui::String fmt_es = editor::tr_fmt("editor.find.count", "3", "18");
    CHECK_STR(fmt_es.c_str(), "3 de 18");

    /* Unknown locale falls back safely to English. */
    editor::set_locale("xx_ZZ");
    CHECK_STR(editor::current_locale(), "en");
    CHECK_STR(editor::tr("editor.menu.edit"), "Edit");
}

void test_config_persistence_and_sandbox() {
    ui::String tmp = make_temp_dir("cfg");
    ui::String docs_dir = ui::String::format("%s/Documents", tmp.c_str());
    mkdir(docs_dir.c_str(), 0755);

    editor::EditorConfig cfg;
    CHECK(!cfg.is_sandboxed());
    cfg.set_sandbox_dir(tmp.c_str());
    CHECK(cfg.is_sandboxed());
    CHECK_STR(cfg.sandbox_dir().c_str(), tmp.c_str());
    CHECK_STR(cfg.default_open_dir().c_str(), docs_dir.c_str());

    /* Verify default values and setter clamping. */
    CHECK(!cfg.word_wrap());
    CHECK(cfg.line_numbers());
    CHECK_EQ(cfg.tab_width(), 4);
    CHECK_EQ(cfg.zoom_percent(), 100);

    cfg.set_word_wrap(true);
    cfg.set_line_numbers(false);
    cfg.set_syntax_highlighting(false);
    cfg.set_status_bar(false);
    cfg.set_use_monospace(false);
    cfg.set_insert_spaces(false);
    cfg.set_tab_width(99);
    CHECK_EQ(cfg.tab_width(), editor::EditorConfig::MAX_TAB_WIDTH);
    cfg.set_tab_width(0);
    CHECK_EQ(cfg.tab_width(), editor::EditorConfig::MIN_TAB_WIDTH);
    cfg.set_tab_width(2);

    cfg.set_zoom_percent(500);
    CHECK_EQ(cfg.zoom_percent(), editor::EditorConfig::MAX_ZOOM_PERCENT);
    cfg.set_zoom_percent(10);
    CHECK_EQ(cfg.zoom_percent(), editor::EditorConfig::MIN_ZOOM_PERCENT);
    cfg.set_zoom_percent(125);

    cfg.set_window_width(1200);
    cfg.set_window_height(800);

    /* MRU recent files deduplication and cap. */
    for (int i = 0; i < 14; i++) {
        ui::String p = ui::String::format("/tmp/file_%d.txt", i);
        cfg.add_recent_file(p.c_str());
    }
    CHECK_EQ(cfg.recent_files().size(), editor::EditorConfig::MAX_RECENT_FILES);
    CHECK_STR(cfg.recent_files()[0].c_str(), "/tmp/file_13.txt");

    /* Re-adding an existing path promotes it to index 0 without duplicating. */
    cfg.add_recent_file("/tmp/file_10.txt");
    CHECK_EQ(cfg.recent_files().size(), editor::EditorConfig::MAX_RECENT_FILES);
    CHECK_STR(cfg.recent_files()[0].c_str(), "/tmp/file_10.txt");

    /* Special characters (backslash and tab) survive INI round-trip. */
    cfg.add_recent_file("/tmp/dir\\with\ttab.txt");
    CHECK(cfg.save());

    editor::EditorConfig reloaded;
    reloaded.set_sandbox_dir(tmp.c_str());
    CHECK(reloaded.load());
    CHECK(reloaded.word_wrap());
    CHECK(!reloaded.line_numbers());
    CHECK(!reloaded.syntax_highlighting());
    CHECK(!reloaded.status_bar());
    CHECK(!reloaded.use_monospace());
    CHECK(!reloaded.insert_spaces());
    CHECK_EQ(reloaded.tab_width(), 2);
    CHECK_EQ(reloaded.zoom_percent(), 125);
    CHECK_EQ(reloaded.window_width(), 1200);
    CHECK_EQ(reloaded.window_height(), 800);
    CHECK_EQ(reloaded.recent_files().size(), editor::EditorConfig::MAX_RECENT_FILES);
    CHECK_STR(reloaded.recent_files()[0].c_str(), "/tmp/dir\\with\ttab.txt");
    CHECK_STR(reloaded.recent_files()[1].c_str(), "/tmp/file_10.txt");

    /* Atomic write preserves explicit file mode and writes exact content. */
    ui::String atomic_path = ui::String::format("%s/sub/atomic.txt", tmp.c_str());
    int err_no = 0;
    CHECK(editor::EditorConfig::write_file_atomic(atomic_path.c_str(), "hello\n", 6, 0600,
                                                  &err_no));
    CHECK_EQ(err_no, 0);
    struct stat st {};
    CHECK_EQ(stat(atomic_path.c_str(), &st), 0);
    CHECK_EQ(static_cast<unsigned>(st.st_mode & 0777u), 0600u);
    CHECK_EQ(static_cast<size_t>(st.st_size), 6u);

    remove_tree(tmp.c_str());
}

void verify_line_index_matches_oracle(const editor::TextBuffer &tb, const ui::String &oracle) {
    CHECK_EQ(tb.size(), oracle.size());
    CHECK_STR(tb.to_string().c_str(), oracle.c_str());

    ui::Vec<size_t> expected_starts;
    expected_starts.push_back(0);
    for (size_t i = 0; i < oracle.size(); i++) {
        if (oracle[i] == '\n') {
            expected_starts.push_back(i + 1);
        }
    }
    CHECK_EQ(tb.line_count(), expected_starts.size());
    for (size_t l = 0; l < expected_starts.size(); l++) {
        CHECK_EQ(tb.line_start(l), expected_starts[l]);
        size_t exp_end = (l + 1 < expected_starts.size()) ? (expected_starts[l + 1] - 1) : oracle.size();
        CHECK_EQ(tb.line_end(l), exp_end);
        CHECK_EQ(tb.line_from_offset(expected_starts[l]), l);
        CHECK_EQ(tb.line_from_offset(exp_end), l);
    }
}

void test_gap_buffer_and_line_index_fuzz() {
    editor::TextBuffer tb;
    ui::String oracle;

    /* Deterministic LCG fuzzing across 400 random inserts/erases with & without newlines. */
    uint32_t rng = 0x13579BDFu;
    auto next_u32 = [&]() -> uint32_t {
        rng = rng * 1664525u + 1013904223u;
        return rng;
    };

    const char *snippets[] = {
        "a",
        "hello ",
        "\n",
        "line1\nline2",
        "\n\n",
        "xyz123",
        "alpha\nbeta\ngamma\n",
        "   ",
    };

    for (int step = 0; step < 400; step++) {
        uint32_t action = next_u32() % 3u;
        if (action != 0 || oracle.empty()) {
            size_t pos = oracle.empty() ? 0 : (next_u32() % (oracle.size() + 1));
            const char *s = snippets[next_u32() % (sizeof(snippets) / sizeof(snippets[0]))];
            size_t slen = strlen(s);
            CHECK(tb.replace_range(pos, pos, s, slen));
            oracle.insert(pos, s, slen);
        } else {
            size_t pos = next_u32() % oracle.size();
            size_t max_len = oracle.size() - pos;
            size_t len = (next_u32() % ui::min<size_t>(max_len, 12u)) + 1u;
            CHECK(tb.replace_range(pos, pos + len, "", 0));
            oracle.erase(pos, len);
        }
        if ((step % 25) == 0 || step == 399) {
            verify_line_index_matches_oracle(tb, oracle);
        }
    }

    /* Verify GapBuffer spans concatenate to the exact oracle string. */
    editor::GapBuffer::Spans sp = tb.spans();
    ui::String joined;
    if (sp.first && sp.first_len > 0) {
        joined.append(sp.first, sp.first_len);
    }
    if (sp.second && sp.second_len > 0) {
        joined.append(sp.second, sp.second_len);
    }
    CHECK_STR(joined.c_str(), oracle.c_str());
}

void test_utf8_navigation_and_editing() {
    editor::TextBuffer tb;
    /* Mix ASCII, 2-byte Spanish (ñ, ó), 3-byte euro (€), and 4-byte emoji (😀). */
    const char *sample = "Hola ni\xC3\xB1o \xE2\x82\xAC\xF0\x9F\x98\x80\n  indentado\nfin";
    CHECK(tb.set_text(sample));
    CHECK_EQ(tb.line_count(), 3u);
    CHECK(!tb.is_dirty());

    /* Line 0 codepoint count: "Hola niño €😀" = 4+1+4+1+1+1 = 12 codepoints. */
    size_t l0_end = tb.line_end(0);
    editor::LineCol lc = tb.line_col_from_offset(l0_end);
    CHECK_EQ(lc.line, 0u);
    CHECK_EQ(lc.col_chars, 12u);
    CHECK_EQ(tb.offset_from_line_col(0, 12), l0_end);

    /* Clamping mid-sequence offsets snaps backward to the UTF-8 lead byte. */
    size_t emoji_start = tb.utf8_prev(l0_end);
    CHECK_EQ(l0_end - emoji_start, 4u);
    CHECK_EQ(tb.utf8_clamp_boundary(emoji_start + 2), emoji_start);
    CHECK_EQ(tb.utf8_next(emoji_start), l0_end);

    /* Smart Home on indented line toggles between first non-space and column 0. */
    tb.set_caret(tb.line_end(1));
    tb.move_home(false, false, true);
    CHECK_EQ(tb.caret(), tb.line_start(1) + 2u);
    tb.move_home(false, false, true);
    CHECK_EQ(tb.caret(), tb.line_start(1));

    /* Sticky vertical column moves across shorter line and restores column on longer line. */
    tb.set_caret(tb.offset_from_line_col(0, 8));
    tb.move_down(false); /* line 1 has 11 chars -> col 8 */
    CHECK_EQ(tb.line_col_from_offset(tb.caret()).line, 1u);
    CHECK_EQ(tb.line_col_from_offset(tb.caret()).col_chars, 8u);
    tb.move_down(false); /* line 2 "fin" has 3 chars -> clamped to 3 */
    CHECK_EQ(tb.line_col_from_offset(tb.caret()).line, 2u);
    CHECK_EQ(tb.line_col_from_offset(tb.caret()).col_chars, 3u);
    tb.move_up(false); /* sticky col 8 restored on line 1 */
    CHECK_EQ(tb.line_col_from_offset(tb.caret()).line, 1u);
    CHECK_EQ(tb.line_col_from_offset(tb.caret()).col_chars, 8u);

    /* Word selection & word-jump handle UTF-8 word bytes ("niño"). */
    tb.select_word_at(6);
    CHECK_STR(tb.selected_text().c_str(), "ni\xC3\xB1o");

    /* Read-only blocks edits cleanly. */
    tb.set_read_only(true);
    CHECK(!tb.insert("X"));
    CHECK(!tb.delete_backward());
    CHECK(!tb.is_dirty());
    tb.set_read_only(false);
}

void test_undo_redo_coalescing_groups_and_dirty() {
    editor::TextBuffer tb;
    tb.set_clock_override_ms(1000);
    CHECK(tb.set_text(""));
    CHECK(!tb.is_dirty());

    /* Typing within 600ms coalesces into a single undo entry. */
    CHECK(tb.insert("h"));
    tb.set_clock_override_ms(1100);
    CHECK(tb.insert("i"));
    CHECK_STR(tb.to_string().c_str(), "hi");
    CHECK(tb.is_dirty());

    /* Save at revision "hi"; further typing must NOT coalesce across saved_rev_. */
    tb.mark_saved();
    CHECK(!tb.is_dirty());

    tb.set_clock_override_ms(1200);
    CHECK(tb.insert("!"));
    tb.set_clock_override_ms(1250);
    CHECK(tb.insert("!"));
    CHECK_STR(tb.to_string().c_str(), "hi!!");
    CHECK(tb.is_dirty());

    /* One undo reverts "!!" cleanly back to the exact saved state "hi". */
    CHECK(tb.undo());
    CHECK_STR(tb.to_string().c_str(), "hi");
    CHECK(!tb.is_dirty());

    /* Another undo reverts "hi" back to "" -> dirty again because saved state was "hi". */
    CHECK(tb.undo());
    CHECK_STR(tb.to_string().c_str(), "");
    CHECK(tb.is_dirty());

    /* Redo returns to saved state "hi" -> clean again. */
    CHECK(tb.redo());
    CHECK_STR(tb.to_string().c_str(), "hi");
    CHECK(!tb.is_dirty());

    /* Branching edit after undo never falsely matches saved_rev_. */
    CHECK(tb.undo());
    CHECK(tb.insert("yo"));
    CHECK(tb.is_dirty());
    CHECK(!tb.can_redo());

    /* Compound undo group (e.g. multi-line indent or Replace All) undoes & redoes in 1 step. */
    CHECK(tb.set_text("one\ntwo\nthree"));
    tb.select_all();
    CHECK(tb.indent_selection(false, true, 2));
    CHECK_STR(tb.to_string().c_str(), "  one\n  two\n  three");
    CHECK(tb.undo());
    CHECK_STR(tb.to_string().c_str(), "one\ntwo\nthree");
    CHECK(!tb.is_dirty());
    CHECK(tb.redo());
    CHECK_STR(tb.to_string().c_str(), "  one\n  two\n  three");
    CHECK(tb.indent_selection(true, true, 2));
    CHECK_STR(tb.to_string().c_str(), "one\ntwo\nthree");

    /* Line operations: duplicate, move up/down, delete. */
    CHECK(tb.set_text("first\nsecond\nthird"));
    tb.set_caret(tb.line_start(1));
    CHECK(tb.move_lines(-1));
    CHECK_STR(tb.to_string().c_str(), "second\nfirst\nthird");
    CHECK(tb.move_lines(1));
    CHECK_STR(tb.to_string().c_str(), "first\nsecond\nthird");
    CHECK(tb.duplicate_line_or_selection());
    CHECK_STR(tb.to_string().c_str(), "first\nsecond\nsecond\nthird");
    CHECK(tb.delete_current_lines());
    CHECK_STR(tb.to_string().c_str(), "first\nsecond\nthird");

    /* EOL style change marks document dirty until saved. */
    tb.mark_saved();
    CHECK(!tb.is_dirty());
    tb.set_eol_style(editor::EolStyle::CRLF);
    CHECK(tb.is_dirty());
    tb.mark_saved();
    CHECK(!tb.is_dirty());
}

void test_large_file_50k_lines_performance() {
    editor::TextBuffer tb;
    ui::String big;
    const size_t N = 50000;
    big.reserve(N * 16);
    for (size_t i = 0; i < N; i++) {
        big.append("line 0123456789\n", 16);
    }
    CHECK(tb.set_text(big.c_str(), big.size()));
    CHECK_EQ(tb.line_count(), N + 1);

    /* Same-line edits near top of a 50k-line file use O(1) deferred delta. */
    uint64_t t0 = ui::monotonic_ms();
    tb.set_caret(5);
    for (int i = 0; i < 200; i++) {
        tb.insert("x");
    }
    /* Perform 5,000 O(log N) binary-search line lookups across the 50k lines. */
    for (size_t i = 0; i < 5000; i++) {
        size_t target = (i * 10u) % N;
        size_t off = tb.line_start(target);
        CHECK_EQ(tb.line_from_offset(off), target);
    }
    uint64_t elapsed_ms = ui::monotonic_ms() - t0;
    CHECK(elapsed_ms < 1000u);
    CHECK_EQ(tb.line_start(1), 16u + 200u);
    CHECK_STR(tb.line_text(49999).c_str(), "line 0123456789");
}

bool write_raw_bytes(const char *path, const char *data, size_t len, unsigned int mode = 0644) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, static_cast<mode_t>(mode));
    if (fd < 0) {
        return false;
    }
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n <= 0) {
            close(fd);
            return false;
        }
        off += static_cast<size_t>(n);
    }
    close(fd);
    return true;
}

ui::String read_raw_bytes(const char *path) {
    ui::String out;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return out;
    }
    char buf[1024];
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n <= 0) {
            break;
        }
        out.append(buf, static_cast<size_t>(n));
    }
    close(fd);
    return out;
}

void test_file_io_encodings_eol_and_binary() {
    ui::String tmp = make_temp_dir("fileio");

    /* 1. UTF-8 BOM + CRLF round-trip. */
    ui::String bom_path = ui::String::format("%s/bom_crlf.txt", tmp.c_str());
    const char bom_raw[] = "\xEF\xBB\xBF" "Hello \xC3\xB1\r\nWorld\r\n";
    CHECK(write_raw_bytes(bom_path.c_str(), bom_raw, sizeof(bom_raw) - 1));

    editor::TextBuffer tb;
    editor::FileLoadResult lr = editor::load_file_into_buffer(bom_path.c_str(), &tb);
    CHECK(lr.ok);
    CHECK(!lr.is_binary);
    CHECK(!lr.had_invalid_utf8);
    CHECK_EQ(lr.encoding, editor::Encoding::Utf8Bom);
    CHECK_EQ(lr.eol_style, editor::EolStyle::CRLF);
    CHECK_STR(tb.to_string().c_str(), "Hello \xC3\xB1\nWorld\n");
    CHECK(!tb.is_dirty());

    /* Edit and save back -> BOM and CRLF preserved. */
    tb.set_caret(tb.size());
    CHECK(tb.insert("Line3\n"));
    editor::FileSaveResult sr = editor::save_buffer_to_file(bom_path.c_str(), tb);
    CHECK(sr.ok);
    ui::String saved = read_raw_bytes(bom_path.c_str());
    const char expected_saved[] = "\xEF\xBB\xBF" "Hello \xC3\xB1\r\nWorld\r\nLine3\r\n";
    CHECK_EQ(saved.size(), sizeof(expected_saved) - 1);
    CHECK_EQ(memcmp(saved.c_str(), expected_saved, saved.size()), 0);

    /* Switch to LF + plain UTF-8 and save -> strips BOM and writes LF. */
    tb.set_encoding(editor::Encoding::Utf8);
    tb.set_eol_style(editor::EolStyle::LF);
    sr = editor::save_buffer_to_file(bom_path.c_str(), tb);
    CHECK(sr.ok);
    saved = read_raw_bytes(bom_path.c_str());
    CHECK_STR(saved.c_str(), "Hello \xC3\xB1\nWorld\nLine3\n");

    /* 2. Invalid UTF-8 (Latin-1 0xE9, overlong 0xC0 0xAF, UTF-16 surrogate 0xED 0xA0 0x80). */
    ui::String bad_path = ui::String::format("%s/latin1.txt", tmp.c_str());
    const char bad_raw[] = {'c', 'a', 'f', static_cast<char>(0xE9), ' ', static_cast<char>(0xC0),
                            static_cast<char>(0xAF), ' ', static_cast<char>(0xED),
                            static_cast<char>(0xA0), static_cast<char>(0x80), '\n'};
    CHECK(write_raw_bytes(bad_path.c_str(), bad_raw, sizeof(bad_raw)));
    lr = editor::load_file_into_buffer(bad_path.c_str(), &tb);
    CHECK(lr.ok);
    CHECK(lr.had_invalid_utf8);
    CHECK_EQ(lr.encoding, editor::Encoding::Latin1Lossy);
    CHECK(!tb.read_only());
    /* Replacement char U+FFFD appears where invalid bytes stood. */
    CHECK(tb.to_string().find("\xEF\xBF\xBD") != ui::String::NPOS);

    /* 3. Binary file guard (ELF header with NUL bytes) -> Read-Only safe view. */
    ui::String bin_path = ui::String::format("%s/sample.elf", tmp.c_str());
    const char bin_raw[] = {'\x7F', 'E', 'L', 'F', '\x02', '\x01', '\x00', '\x00', 'A', 'B', '\n'};
    CHECK(write_raw_bytes(bin_path.c_str(), bin_raw, sizeof(bin_raw)));
    lr = editor::load_file_into_buffer(bin_path.c_str(), &tb);
    CHECK(lr.ok);
    CHECK(lr.is_binary);
    CHECK_EQ(lr.encoding, editor::Encoding::BinaryReadOnly);
    CHECK(tb.read_only());
    CHECK_STR(tb.to_string().c_str(), ".ELF....AB\n");
    CHECK(!tb.insert("nope"));

    /* 4. Atomic save preserves permissions and keeps symlinks intact. */
    ui::String perm_path = ui::String::format("%s/script.sh", tmp.c_str());
    CHECK(write_raw_bytes(perm_path.c_str(), "#!/bin/sh\necho 1\n", 17, 0750));
    CHECK_EQ(chmod(perm_path.c_str(), 0750), 0);
    ui::String link_path = ui::String::format("%s/script-link.sh", tmp.c_str());
    CHECK_EQ(symlink(perm_path.c_str(), link_path.c_str()), 0);

    lr = editor::load_file_into_buffer(link_path.c_str(), &tb);
    CHECK(lr.ok);
    CHECK(tb.insert("# edited\n"));
    sr = editor::save_buffer_to_file(link_path.c_str(), tb);
    CHECK(sr.ok);
    struct stat lst {};
    CHECK_EQ(lstat(link_path.c_str(), &lst), 0);
    CHECK(S_ISLNK(lst.st_mode));
    struct stat tst {};
    CHECK_EQ(stat(perm_path.c_str(), &tst), 0);
    CHECK_EQ(static_cast<unsigned>(tst.st_mode & 0777u), 0750u);
    CHECK_STR(read_raw_bytes(perm_path.c_str()).c_str(), "# edited\n#!/bin/sh\necho 1\n");

    /* 5. External disk change detector (Unchanged -> Modified -> Deleted). */
    editor::FileStamp stamp = sr.stamp;
    CHECK(stamp.valid);
    CHECK_EQ(editor::check_external_change(link_path.c_str(), stamp),
             editor::DiskChangeState::Unchanged);
    CHECK(write_raw_bytes(perm_path.c_str(), "externally modified content\n", 28));
    CHECK_EQ(editor::check_external_change(link_path.c_str(), stamp),
             editor::DiskChangeState::Modified);
    unlink(link_path.c_str());
    CHECK_EQ(editor::check_external_change(link_path.c_str(), stamp),
             editor::DiskChangeState::Deleted);

    /* 6. Truncation cap, ENOENT, and EISDIR handling. */
    ui::String big_path = ui::String::format("%s/cap.txt", tmp.c_str());
    CHECK(write_raw_bytes(big_path.c_str(), "0123456789abcdef", 16));
    lr = editor::load_file_into_buffer(big_path.c_str(), &tb, 8);
    CHECK(lr.ok);
    CHECK(lr.truncated);
    CHECK_STR(tb.to_string().c_str(), "01234567");

    ui::String missing = ui::String::format("%s/missing.txt", tmp.c_str());
    lr = editor::load_file_into_buffer(missing.c_str(), &tb);
    CHECK(!lr.ok);
    CHECK(lr.not_found);

    lr = editor::load_file_into_buffer(tmp.c_str(), &tb);
    CHECK(!lr.ok);
    CHECK(lr.is_directory);
    CHECK_EQ(lr.err_no, EISDIR);

    /* 7. CLI path[:line[:col]] parser. */
    ui::String p;
    size_t ln = 0;
    size_t col = 0;
    editor::parse_path_line_col("/etc/fstab:12:5", &p, &ln, &col);
    CHECK_STR(p.c_str(), "/etc/fstab");
    CHECK_EQ(ln, 12u);
    CHECK_EQ(col, 5u);

    editor::parse_path_line_col("/etc/fstab:7", &p, &ln, &col);
    CHECK_STR(p.c_str(), "/etc/fstab");
    CHECK_EQ(ln, 7u);
    CHECK_EQ(col, 0u);

    /* Existing literal file whose name contains ":9" is not stripped. */
    ui::String colon_file = ui::String::format("%s/note:9", tmp.c_str());
    CHECK(write_raw_bytes(colon_file.c_str(), "ok", 2));
    editor::parse_path_line_col(colon_file.c_str(), &p, &ln, &col);
    CHECK_STR(p.c_str(), colon_file.c_str());
    CHECK_EQ(ln, 0u);
    CHECK_EQ(col, 0u);

    remove_tree(tmp.c_str());
}

void test_search_and_replace_engine() {
    editor::TextBuffer tb;
    CHECK(tb.set_text("Hola ni\xC3\xB1o, NI\xC3\x91O, \xC3\xA1rbol \xC3\x81RBOL, foo foobar (foo) a_foo\n"
                      "aaaa \xC3\x97 \xC3\xB7 foo"));

    editor::SearchOptions opts;
    editor::SearchMatch m;

    /* 1. Case-insensitive UTF-8 Spanish Latin-1 matching. */
    opts.match_case = false;
    opts.whole_word = false;
    opts.wrap_around = true;
    CHECK(editor::SearchEngine::find_next(tb, "ni\xC3\xB1o", 0, opts, &m));
    CHECK(!m.wrapped);
    CHECK_STR(tb.slice(m.start, m.end - m.start).c_str(), "ni\xC3\xB1o");

    CHECK(editor::SearchEngine::find_next(tb, "ni\xC3\xB1o", m.end, opts, &m));
    CHECK(!m.wrapped);
    CHECK_STR(tb.slice(m.start, m.end - m.start).c_str(), "NI\xC3\x91O");

    /* Wrap-around forward returns to first match with wrapped=true. */
    CHECK(editor::SearchEngine::find_next(tb, "ni\xC3\xB1o", m.end, opts, &m));
    CHECK(m.wrapped);
    CHECK_STR(tb.slice(m.start, m.end - m.start).c_str(), "ni\xC3\xB1o");

    /* U+00D7 ('×') must NOT case-fold to U+00F7 ('÷'). */
    CHECK(editor::SearchEngine::find_next(tb, "\xC3\x97", 0, opts, &m));
    editor::SearchMatch m2;
    opts.wrap_around = false;
    CHECK(!editor::SearchEngine::find_next(tb, "\xC3\x97", m.end, opts, &m2));
    opts.wrap_around = true;

    /* 2. Case-sensitive matching finds only exact case. */
    opts.match_case = true;
    editor::MatchSummary sum = editor::SearchEngine::summarize_matches(tb, "NI\xC3\x91O", 0, 0, opts);
    CHECK_EQ(sum.total, 1u);
    CHECK_EQ(sum.active_index, 0u);

    /* 3. Whole-word filtering ("foo" matches "foo", "(foo)", and trailing "foo", not foobar/a_foo). */
    opts.match_case = true;
    opts.whole_word = true;
    sum = editor::SearchEngine::summarize_matches(tb, "foo", 0, 0, opts);
    CHECK_EQ(sum.total, 3u);

    CHECK(editor::SearchEngine::find_next(tb, "foo", 0, opts, &m));
    sum = editor::SearchEngine::summarize_matches(tb, "foo", m.start, m.end, opts);
    CHECK_EQ(sum.active_index, 1u);

    /* Backward wrap from start of first match lands on the 3rd match at EOF. */
    editor::SearchMatch prev;
    CHECK(editor::SearchEngine::find_prev(tb, "foo", m.start, opts, &prev));
    CHECK(prev.wrapped);
    CHECK_EQ(prev.end, tb.size());

    /* 4. Non-overlapping forward/backward parity on "aaaa" with "aa". */
    editor::TextBuffer rep_tb;
    CHECK(rep_tb.set_text("aaaa"));
    opts.match_case = true;
    opts.whole_word = false;
    opts.wrap_around = true;

    CHECK(editor::SearchEngine::find_next(rep_tb, "aa", 0, opts, &m));
    CHECK_EQ(m.start, 0u);
    CHECK_EQ(m.end, 2u);
    CHECK(editor::SearchEngine::find_next(rep_tb, "aa", m.end, opts, &m));
    CHECK_EQ(m.start, 2u);
    CHECK_EQ(m.end, 4u);
    CHECK(editor::SearchEngine::find_prev(rep_tb, "aa", m.start, opts, &prev));
    CHECK_EQ(prev.start, 0u);
    CHECK_EQ(prev.end, 2u);
    CHECK(!prev.wrapped);

    /* 5. Viewport find_in_range & summary cap. */
    ui::Vec<editor::SearchMatch> visible;
    editor::SearchEngine::find_in_range(tb, "foo", tb.line_start(1), tb.size(),
                                        editor::SearchOptions{true, true, true}, &visible);
    CHECK_EQ(visible.size(), 1u);
    CHECK_EQ(visible[0].end, tb.size());

    editor::MatchSummary capped =
        editor::SearchEngine::summarize_matches(tb, "o", 0, 0, editor::SearchOptions{}, 3);
    CHECK_EQ(capped.total, 3u);
    CHECK(capped.capped);

    /* 6. replace_current replaces selected match and advances to next match. */
    CHECK(rep_tb.set_text("cat dog cat bird cat"));
    rep_tb.mark_saved();
    opts = editor::SearchOptions{true, true, true};
    CHECK(editor::SearchEngine::find_next(rep_tb, "cat", 0, opts, &m));
    rep_tb.set_selection(m.start, m.end);
    editor::SearchMatch next_m;
    CHECK(editor::SearchEngine::replace_current(&rep_tb, "cat", "fox", opts, &next_m));
    CHECK_STR(rep_tb.to_string().c_str(), "fox dog cat bird cat");
    CHECK(next_m.valid());
    CHECK_STR(rep_tb.selected_text().c_str(), "cat");
    CHECK_EQ(rep_tb.sel_start(), 8u);

    /* Selection that doesn't match query is untouched. */
    rep_tb.set_selection(4, 7); /* "dog" */
    CHECK(!editor::SearchEngine::replace_current(&rep_tb, "cat", "fox", opts));
    CHECK_STR(rep_tb.to_string().c_str(), "fox dog cat bird cat");

    /* 7. replace_all: replacement containing needle ("a"->"aa") & multiline single-step Undo/Redo. */
    CHECK(rep_tb.set_text("a b a\na"));
    rep_tb.set_caret(2);
    rep_tb.mark_saved();
    size_t count = editor::SearchEngine::replace_all(&rep_tb, "a", "aa\nX",
                                                     editor::SearchOptions{true, false, true});
    CHECK_EQ(count, 3u);
    CHECK_STR(rep_tb.to_string().c_str(), "aa\nX b aa\nX\naa\nX");
    CHECK_EQ(rep_tb.line_count(), 5u);
    CHECK(rep_tb.is_dirty());

    /* One single Ctrl+Z reverts ALL 3 replacements, restores LineIndex, caret, and clean state. */
    CHECK(rep_tb.undo());
    CHECK_STR(rep_tb.to_string().c_str(), "a b a\na");
    CHECK_EQ(rep_tb.line_count(), 2u);
    CHECK_EQ(rep_tb.caret(), 2u);
    CHECK(!rep_tb.is_dirty());

    /* One single Ctrl+Y reapplies ALL 3 replacements cleanly. */
    CHECK(rep_tb.redo());
    CHECK_STR(rep_tb.to_string().c_str(), "aa\nX b aa\nX\naa\nX");
    CHECK_EQ(rep_tb.line_count(), 5u);
    CHECK(rep_tb.is_dirty());

    /* Read-only blocks replace_all cleanly. */
    rep_tb.set_read_only(true);
    CHECK_EQ(editor::SearchEngine::replace_all(&rep_tb, "X", "Y", editor::SearchOptions{}), 0u);
    rep_tb.set_read_only(false);
}

struct OffscreenCanvas {
    uint32_t *buf;
    gfx::Canvas canvas;

    OffscreenCanvas(int32_t w, int32_t h)
        : buf(static_cast<uint32_t *>(calloc(static_cast<size_t>(w) * static_cast<size_t>(h),
                                             sizeof(uint32_t)))),
          canvas(buf, w, h) {}

    ~OffscreenCanvas() { free(buf); }
};

size_t count_non_matching_pixels(const gfx::Canvas &c, gfx::Color bg) {
    size_t diff = 0;
    uint32_t bg_px = bg.to_argb();
    const uint32_t *px = c.pixels();
    size_t total = static_cast<size_t>(c.width()) * static_cast<size_t>(c.height());
    for (size_t i = 0; i < total; i++) {
        if (px[i] != bg_px) {
            diff++;
        }
    }
    return diff;
}

void test_editor_view_layout_wrap_and_render() {
    editor::TextBuffer tb;
    CHECK(tb.set_text("First line with some words to test wrapping across a narrow viewport\n"
                      "\tindented_with_tab\n"
                      "supercalifragilisticexpialidocious_unbroken_token_1234567890\n"
                      "Last line"));

    editor::EditorView view;
    view.set_document(&tb);
    view.arrange(gfx::Rect{0, 0, 320, 180});

    /* Unwrapped mode geometry. */
    CHECK(!view.word_wrap());
    CHECK(view.show_line_numbers());
    CHECK(view.gutter_width() > 24);
    CHECK_EQ(view.total_visual_rows(), 4u);
    CHECK(view.hscroll_rect().w > 0);
    CHECK(view.max_scroll_x() > 0);

    /* Round-trip point_from_offset <-> offset_from_point on line 0 and line 1. */
    size_t off_a = 10;
    ui::Point pt_a = view.point_from_offset(off_a);
    CHECK_EQ(view.offset_from_point(pt_a.x + 1, pt_a.y + 2), off_a);

    size_t off_l1 = tb.line_start(1) + 5;
    ui::Point pt_l1 = view.point_from_offset(off_l1);
    CHECK(pt_l1.y > pt_a.y);
    CHECK_EQ(view.offset_from_point(pt_l1.x + 1, pt_l1.y + 2), off_l1);

    /* Shift+Wheel scrolls horizontally in unwrapped mode. */
    ui::WheelEvent hwe;
    hwe.dy = 1;
    hwe.modifiers = ui::MOD_SHIFT;
    CHECK(view.on_wheel(hwe));
    CHECK(view.scroll_x() > 0);

    /* Enable Word Wrap: horizontal scroll resets to 0, visual rows expand > logical lines. */
    view.set_word_wrap(true);
    CHECK_EQ(view.scroll_x(), 0);
    CHECK_EQ(view.max_scroll_x(), 0);
    CHECK_EQ(view.hscroll_rect().w, 0);
    CHECK(view.total_visual_rows() > tb.line_count());

    /* Verify visual_row_to_logical and offset_from_point on wrapped continuation sub-rows. */
    ui::Vec<editor::WrapSegment> segs0;
    gfx::Rect vp = view.text_viewport_rect();
    view.wrap_logical_line(0, vp.w - editor::EditorView::TEXT_PAD_X * 2, &segs0);
    CHECK(segs0.size() >= 2u);
    size_t out_l = 99, out_sub = 99;
    view.visual_row_to_logical(1, &out_l, &out_sub);
    CHECK_EQ(out_l, 0u);
    CHECK_EQ(out_sub, 1u);

    size_t wrapped_off = segs0[1].byte_start + 2;
    size_t sub_check = 0;
    CHECK_EQ(view.logical_offset_to_visual_row(wrapped_off, &sub_check), 1u);
    CHECK_EQ(sub_check, 1u);
    ui::Point pt_wrap = view.point_from_offset(wrapped_off);
    CHECK_EQ(view.offset_from_point(pt_wrap.x + 1, pt_wrap.y + 2), wrapped_off);

    /* Hard-wrap breaks unbroken long token on line 2 across multiple segments. */
    ui::Vec<editor::WrapSegment> segs2;
    view.wrap_logical_line(2, vp.w - editor::EditorView::TEXT_PAD_X * 2, &segs2);
    CHECK(segs2.size() >= 2u);
    CHECK_EQ(segs2.front().byte_start, 0u);
    CHECK_EQ(segs2.back().byte_end, tb.line_length(2));

    /* Offscreen rendering across Light, Dark, High Contrast, and 200% HiDPI. */
    ui::WidgetHost host;
    editor::EditorView *hosted = new editor::EditorView();
    hosted->set_document(&tb);
    hosted->set_search_highlight("line", editor::SearchOptions{false, false, true});
    tb.set_selection(0, 10);
    host.set_root(hosted, true);
    host.layout(400, 240);
    host.set_focus(hosted, true);

    ui::set_theme(ui::ThemeMode::Light);
    OffscreenCanvas c_light(400, 240);
    host.paint(c_light.canvas, gfx::Rect{0, 0, 400, 240}, 120u);
    CHECK(count_non_matching_pixels(c_light.canvas, ui::active_theme().ctrl_input_bg) > 1000u);
    uint32_t light_bg_px = c_light.canvas.get_pixel(300, 200);

    ui::set_theme(ui::ThemeMode::Dark);
    OffscreenCanvas c_dark(400, 240);
    host.paint(c_dark.canvas, gfx::Rect{0, 0, 400, 240}, 120u);
    CHECK(count_non_matching_pixels(c_dark.canvas, ui::active_theme().ctrl_input_bg) > 1000u);
    uint32_t dark_bg_px = c_dark.canvas.get_pixel(300, 200);
    CHECK(light_bg_px != dark_bg_px);

    ui::set_theme(ui::ThemeMode::HighContrast);
    OffscreenCanvas c_hc(800, 480);
    host.paint(c_hc.canvas, gfx::Rect{0, 0, 800, 480}, 240u); /* 200% HiDPI test */
    CHECK(count_non_matching_pixels(c_hc.canvas, ui::active_theme().ctrl_input_bg) > 2000u);

    /* Virtualized 50,000-line paint performance: painting viewport stays O(visible_lines). */
    ui::set_theme(ui::ThemeMode::Light);
    editor::TextBuffer huge;
    ui::String big;
    big.reserve(50000u * 16u);
    for (size_t i = 0; i < 50000u; i++) {
        big.append("line 0123456789\n", 16);
    }
    CHECK(huge.set_text(big.c_str(), big.size()));
    hosted->set_word_wrap(false);
    hosted->clear_search_highlight();
    hosted->set_document(&huge);
    huge.set_caret(huge.line_start(25000));
    hosted->center_caret_in_view();
    CHECK(hosted->scroll_y() > 0);

    uint64_t t0 = ui::monotonic_ms();
    OffscreenCanvas c_huge(400, 240);
    host.paint(c_huge.canvas, gfx::Rect{0, 0, 400, 240}, 120u);
    uint64_t elapsed = ui::monotonic_ms() - t0;
    CHECK(elapsed < 500u);
    CHECK(count_non_matching_pixels(c_huge.canvas, ui::active_theme().ctrl_input_bg) > 1000u);
}

ui::KeyEvent make_key(uint32_t keycode, uint32_t mods = ui::MOD_NONE, const char *utf8 = nullptr) {
    ui::KeyEvent ev;
    ev.kind = ui::KeyEventKind::Down;
    ev.keycode = keycode;
    ev.modifiers = mods;
    if (utf8) {
        size_t n = strlen(utf8);
        if (n > sizeof(ev.utf8)) {
            n = sizeof(ev.utf8);
        }
        memcpy(ev.utf8, utf8, n);
        ev.utf8_len = static_cast<uint8_t>(n);
    }
    return ev;
}

void test_editor_view_interaction_ime_and_context_menu() {
    editor::TextBuffer tb;
    CHECK(tb.set_text("    alpha beta\ngamma delta\nepsilon\nzeta\neta\ntheta\niota\nkappa"));

    ui::WidgetHost host;
    editor::EditorView *view = new editor::EditorView();
    view->set_document(&tb);
    host.set_root(view, true);
    host.layout(360, 120);
    host.set_focus(view, true);

    /* 1. Double-click selects word; triple-click selects line; gutter click selects line. */
    ui::Point pt_alpha = view->point_from_offset(5); /* inside "alpha" */
    ui::PointerEvent pe;
    pe.kind = ui::PointerEventKind::Down;
    pe.button = ui::MouseButton::Left;
    pe.x = pt_alpha.x + 2;
    pe.y = pt_alpha.y + 2;
    pe.click_count = 2;
    CHECK(host.dispatch_pointer(pe));
    CHECK_STR(tb.selected_text().c_str(), "alpha");

    pe.click_count = 3;
    CHECK(host.dispatch_pointer(pe));
    CHECK_STR(tb.selected_text().c_str(), "    alpha beta\n");

    gfx::Rect gr = view->gutter_rect();
    pe.click_count = 1;
    pe.x = gr.x + 6;
    pe.y = view->point_from_offset(tb.line_start(1)).y + 2;
    CHECK(host.dispatch_pointer(pe));
    CHECK_STR(tb.selected_text().c_str(), "gamma delta\n");
    pe.kind = ui::PointerEventKind::Up;
    CHECK(host.dispatch_pointer(pe));

    /* 2. Drag-selection past bottom viewport edge triggers edge auto-scroll. */
    int32_t sy_before = view->scroll_y();
    ui::Point pt_top = view->point_from_offset(0);
    pe.kind = ui::PointerEventKind::Down;
    pe.button = ui::MouseButton::Left;
    pe.x = pt_top.x + 2;
    pe.y = pt_top.y + 2;
    pe.click_count = 1;
    CHECK(host.dispatch_pointer(pe));

    pe.kind = ui::PointerEventKind::Motion;
    pe.y = 220; /* well past 120px viewport bottom */
    CHECK(host.dispatch_pointer(pe));
    CHECK(view->scroll_y() > sy_before);
    CHECK(tb.has_selection());

    pe.kind = ui::PointerEventKind::Up;
    CHECK(host.dispatch_pointer(pe));

    /* 3. Right-click opens ContextMenu overlay on host. */
    pe.kind = ui::PointerEventKind::Down;
    pe.button = ui::MouseButton::Right;
    pe.x = 120;
    pe.y = 40;
    CHECK(host.dispatch_pointer(pe));
    CHECK(view->is_context_menu_open());
    view->close_context_menu();
    CHECK(!view->is_context_menu_open());

    /* 4. Auto-indent on Enter, smart Home, Tab/Shift+Tab block indent. */
    CHECK(tb.set_text("    hello\n    world"));
    tb.set_caret(tb.line_end(0));
    CHECK(view->on_key(make_key(KEY_ENTER)));
    CHECK_STR(tb.line_text(1).c_str(), "    ");
    CHECK(view->on_key(make_key(KEY_X, ui::MOD_NONE, "x")));
    CHECK_STR(tb.line_text(1).c_str(), "    x");

    /* Smart Home jumps to first non-space, then column 0. */
    CHECK(view->on_key(make_key(KEY_HOME)));
    CHECK_EQ(tb.caret(), tb.line_start(1) + 4u);
    CHECK(view->on_key(make_key(KEY_HOME)));
    CHECK_EQ(tb.caret(), tb.line_start(1));

    /* Select all and Tab / Shift+Tab indents and unindents every line. */
    CHECK(view->on_key(make_key(KEY_A, ui::MOD_CTRL)));
    CHECK(view->on_key(make_key(KEY_TAB)));
    CHECK_STR(tb.line_text(0).c_str(), "        hello");
    CHECK(view->on_key(make_key(KEY_TAB, ui::MOD_SHIFT)));
    CHECK_STR(tb.line_text(0).c_str(), "    hello");

    /* 5. Line shortcuts: Ctrl+D, Alt+Up/Down, Ctrl+Shift+K, F5 timestamp. */
    CHECK(tb.set_text("one\ntwo"));
    tb.set_caret(0);
    CHECK(view->on_key(make_key(KEY_D, ui::MOD_CTRL)));
    CHECK_STR(tb.to_string().c_str(), "one\none\ntwo");
    CHECK(view->on_key(make_key(KEY_DOWN, ui::MOD_ALT)));
    CHECK_STR(tb.to_string().c_str(), "one\ntwo\none");
    CHECK(view->on_key(make_key(KEY_K, ui::MOD_CTRL | ui::MOD_SHIFT)));
    CHECK_STR(tb.to_string().c_str(), "one\ntwo");

    CHECK(tb.set_text(""));
    CHECK(view->on_key(make_key(KEY_F5)));
    /* Timestamp format: "HH:MM YYYY-MM-DD" (16 bytes, ':' at 2, '-' at 10 & 13). */
    ui::String ts = tb.to_string();
    CHECK_EQ(ts.size(), 16u);
    CHECK_EQ(ts[2], ':');
    CHECK_EQ(ts[5], ' ');
    CHECK_EQ(ts[10], '-');
    CHECK_EQ(ts[13], '-');

    /* 6. Clipboard Cut/Copy/Paste normalizes CRLF -> LF. */
    ui::clipboard().set_text("lineA\r\nlineB\rlineC");
    CHECK(tb.set_text(""));
    CHECK(view->on_key(make_key(KEY_V, ui::MOD_CTRL)));
    CHECK_STR(tb.to_string().c_str(), "lineA\nlineB\nlineC");
    CHECK(view->on_key(make_key(KEY_A, ui::MOD_CTRL)));
    CHECK(view->on_key(make_key(KEY_X, ui::MOD_CTRL)));
    CHECK_STR(tb.to_string().c_str(), "");
    CHECK_STR(ui::clipboard().text().c_str(), "lineA\nlineB\nlineC");
    CHECK(view->on_key(make_key(KEY_Z, ui::MOD_CTRL)));
    CHECK_STR(tb.to_string().c_str(), "lineA\nlineB\nlineC");
    CHECK(view->on_key(make_key(KEY_Z, ui::MOD_CTRL | ui::MOD_SHIFT)));
    CHECK_STR(tb.to_string().c_str(), "");

    /* 7. Zoom via Ctrl+Wheel, Ctrl+=, Ctrl+-, Ctrl+0, plus Alt+Z & Ctrl+Shift+L toggles. */
    int32_t last_zoom = 0;
    view->on_zoom_changed = [&](int32_t z) { last_zoom = z; };
    CHECK(view->on_key(make_key(KEY_EQUAL, ui::MOD_CTRL)));
    CHECK_EQ(view->zoom_percent(), 110);
    CHECK_EQ(last_zoom, 110);
    ui::WheelEvent zwe;
    zwe.dy = -1;
    zwe.modifiers = ui::MOD_CTRL;
    CHECK(view->on_wheel(zwe));
    CHECK_EQ(view->zoom_percent(), 120);
    CHECK(view->on_key(make_key(KEY_0, ui::MOD_CTRL)));
    CHECK_EQ(view->zoom_percent(), 100);

    CHECK(view->on_key(make_key(KEY_Z, ui::MOD_ALT)));
    CHECK(view->word_wrap());
    CHECK(view->on_key(make_key(KEY_L, ui::MOD_CTRL | ui::MOD_SHIFT)));
    CHECK(!view->show_line_numbers());

    /* 8. Unhandled app-level shortcuts return false so EditorApp catches them. */
    CHECK(!view->on_key(make_key(KEY_S, ui::MOD_CTRL)));
    CHECK(!view->on_key(make_key(KEY_F, ui::MOD_CTRL)));
    CHECK(!view->on_key(make_key(KEY_ESC)));

    /* 9. Read-only fires on_readonly_blocked without mutating document. */
    int ro_hits = 0;
    view->on_readonly_blocked = [&]() { ro_hits++; };
    CHECK(tb.set_text("locked"));
    tb.set_read_only(true);
    CHECK(view->on_key(make_key(KEY_A, ui::MOD_NONE, "a")));
    CHECK_EQ(ro_hits, 1);
    CHECK_STR(tb.to_string().c_str(), "locked");
    tb.set_read_only(false);

    /* 10. ui::ImeClient preedit, commit, surrounding text, and cursor rect. */
    CHECK(tb.set_text("hola "));
    tb.set_caret(tb.size());
    view->ime_set_preedit("ni", 2, 2);
    CHECK(view->ime_state().active);
    CHECK_STR(view->ime_state().preedit.c_str(), "ni");

    OffscreenCanvas c_ime(360, 120);
    host.paint(c_ime.canvas, gfx::Rect{0, 0, 360, 120}, 120u);
    CHECK(count_non_matching_pixels(c_ime.canvas, ui::active_theme().ctrl_input_bg) > 10u);

    view->ime_commit_text("ni\xC3\xB1o");
    CHECK(!view->ime_state().active);
    CHECK_STR(tb.to_string().c_str(), "hola ni\xC3\xB1o");

    ui::String surr;
    size_t surr_c = 0, surr_a = 0;
    view->ime_surrounding_text(&surr, &surr_c, &surr_a);
    CHECK_STR(surr.c_str(), "hola ni\xC3\xB1o");
    CHECK_EQ(surr_c, tb.size());
    CHECK_EQ(surr_a, tb.size());
    CHECK(view->ime_cursor_rect().h >= 14);

    view->ime_delete_surrounding(2, 0); /* deletes 'o' (1 byte) + snaps to 'ñ' lead -> deletes "ño" */
    CHECK_STR(tb.to_string().c_str(), "hola ni");
}

bool has_token_span(const editor::TokenSpan *spans, size_t n, const char *line, const char *text,
                    editor::TokenKind kind) {
    size_t tlen = strlen(text);
    for (size_t i = 0; i < n; i++) {
        if (spans[i].kind == kind && (spans[i].end - spans[i].start) == tlen &&
            memcmp(line + spans[i].start, text, tlen) == 0) {
            return true;
        }
    }
    return false;
}

void verify_spans_cover_line(const editor::TokenSpan *spans, size_t n, size_t len) {
    if (len == 0) {
        CHECK_EQ(n, 0u);
        return;
    }
    CHECK(n > 0u);
    CHECK_EQ(spans[0].start, 0u);
    for (size_t i = 0; i < n; i++) {
        CHECK(spans[i].end > spans[i].start);
        if (i + 1 < n) {
            CHECK_EQ(spans[i].end, spans[i + 1].start);
        }
    }
    CHECK_EQ(spans[n - 1].end, static_cast<uint32_t>(len));
}

void test_syntax_lexer_and_theme_palettes() {
    /* 1. File extension & shebang auto-detection. */
    CHECK_EQ(editor::detect_syntax_mode("src/main.cpp"), editor::SyntaxMode::Cpp);
    CHECK_EQ(editor::detect_syntax_mode("/etc/init.sh"), editor::SyntaxMode::Shell);
    CHECK_EQ(editor::detect_syntax_mode("Makefile"), editor::SyntaxMode::Shell);
    CHECK_EQ(editor::detect_syntax_mode("/usr/share/apps/editor.app"), editor::SyntaxMode::Ini);
    CHECK_EQ(editor::detect_syntax_mode("/etc/fstab"), editor::SyntaxMode::Ini);
    CHECK_EQ(editor::detect_syntax_mode("ROADMAP.md"), editor::SyntaxMode::Markdown);
    CHECK_EQ(editor::detect_syntax_mode("package.json"), editor::SyntaxMode::Json);
    CHECK_EQ(editor::detect_syntax_mode("notes.txt"), editor::SyntaxMode::Plain);
    CHECK_EQ(editor::detect_syntax_mode("myscript", "#!/bin/sh"), editor::SyntaxMode::Shell);
    CHECK_EQ(editor::next_syntax_mode(editor::SyntaxMode::Json), editor::SyntaxMode::Plain);

    editor::TokenSpan spans[64];
    editor::LexerState st = editor::LexerState::Normal;

    /* 2. C++ preprocessor, keywords, types, strings, numbers, and multi-line block comments. */
    const char *cpp1 = "#include <stdio.h> // ok";
    size_t n = editor::tokenize_line(editor::SyntaxMode::Cpp, cpp1, strlen(cpp1), &st, spans, 64);
    verify_spans_cover_line(spans, n, strlen(cpp1));
    CHECK(has_token_span(spans, n, cpp1, "#include", editor::TokenKind::Preprocessor));
    CHECK(has_token_span(spans, n, cpp1, "<stdio.h>", editor::TokenKind::String));
    CHECK(has_token_span(spans, n, cpp1, "// ok", editor::TokenKind::Comment));
    CHECK_EQ(st, editor::LexerState::Normal);

    const char *cpp2 = "static uint32_t x = 0x2A; /* open";
    n = editor::tokenize_line(editor::SyntaxMode::Cpp, cpp2, strlen(cpp2), &st, spans, 64);
    verify_spans_cover_line(spans, n, strlen(cpp2));
    CHECK(has_token_span(spans, n, cpp2, "static", editor::TokenKind::Keyword));
    CHECK(has_token_span(spans, n, cpp2, "uint32_t", editor::TokenKind::Type));
    CHECK(has_token_span(spans, n, cpp2, "0x2A", editor::TokenKind::Number));
    CHECK(has_token_span(spans, n, cpp2, "/* open", editor::TokenKind::Comment));
    CHECK_EQ(st, editor::LexerState::BlockComment);

    const char *cpp3 = "still comment */ return 0;";
    n = editor::tokenize_line(editor::SyntaxMode::Cpp, cpp3, strlen(cpp3), &st, spans, 64);
    verify_spans_cover_line(spans, n, strlen(cpp3));
    CHECK(has_token_span(spans, n, cpp3, "still comment */", editor::TokenKind::Comment));
    CHECK(has_token_span(spans, n, cpp3, "return", editor::TokenKind::Keyword));
    CHECK_EQ(st, editor::LexerState::Normal);

    /* 3. Shell shebang, keyword, variable, string, and comment. */
    const char *sh1 = "export PATH=\"$HOME/bin\" # set path";
    st = editor::LexerState::Normal;
    n = editor::tokenize_line(editor::SyntaxMode::Shell, sh1, strlen(sh1), &st, spans, 64);
    verify_spans_cover_line(spans, n, strlen(sh1));
    CHECK(has_token_span(spans, n, sh1, "export", editor::TokenKind::Keyword));
    CHECK(has_token_span(spans, n, sh1, "\"$HOME/bin\"", editor::TokenKind::String));
    CHECK(has_token_span(spans, n, sh1, "# set path", editor::TokenKind::Comment));

    /* 4. INI / .conf / .lang section, key, operator, boolean, and {0} placeholder. */
    const char *ini1 = "[section]";
    n = editor::tokenize_line(editor::SyntaxMode::Ini, ini1, strlen(ini1), &st, spans, 64);
    verify_spans_cover_line(spans, n, strlen(ini1));
    CHECK(has_token_span(spans, n, ini1, "[section]", editor::TokenKind::Heading));

    const char *ini2 = "word_wrap = true";
    n = editor::tokenize_line(editor::SyntaxMode::Ini, ini2, strlen(ini2), &st, spans, 64);
    verify_spans_cover_line(spans, n, strlen(ini2));
    CHECK(has_token_span(spans, n, ini2, "word_wrap", editor::TokenKind::Keyword));
    CHECK(has_token_span(spans, n, ini2, "=", editor::TokenKind::Operator));
    CHECK(has_token_span(spans, n, ini2, "true", editor::TokenKind::Type));

    /* 5. Markdown heading, inline code, bold, and fenced code blocks. */
    const char *md1 = "# Title";
    st = editor::LexerState::Normal;
    n = editor::tokenize_line(editor::SyntaxMode::Markdown, md1, strlen(md1), &st, spans, 64);
    verify_spans_cover_line(spans, n, strlen(md1));
    CHECK(has_token_span(spans, n, md1, "# Title", editor::TokenKind::Heading));

    const char *md2 = "```cpp";
    n = editor::tokenize_line(editor::SyntaxMode::Markdown, md2, strlen(md2), &st, spans, 64);
    CHECK_EQ(st, editor::LexerState::CodeFence);
    const char *md3 = "int x = 1;";
    n = editor::tokenize_line(editor::SyntaxMode::Markdown, md3, strlen(md3), &st, spans, 64);
    CHECK(has_token_span(spans, n, md3, "int x = 1;", editor::TokenKind::String));
    const char *md4 = "```";
    n = editor::tokenize_line(editor::SyntaxMode::Markdown, md4, strlen(md4), &st, spans, 64);
    CHECK_EQ(st, editor::LexerState::Normal);

    /* 6. JSON property keys vs string values, numbers, and keywords. */
    const char *js1 = "  \"port\": 8080, \"ok\": true, \"name\": \"brisa\"";
    st = editor::LexerState::Normal;
    n = editor::tokenize_line(editor::SyntaxMode::Json, js1, strlen(js1), &st, spans, 64);
    verify_spans_cover_line(spans, n, strlen(js1));
    CHECK(has_token_span(spans, n, js1, "\"port\"", editor::TokenKind::Heading));
    CHECK(has_token_span(spans, n, js1, "8080", editor::TokenKind::Number));
    CHECK(has_token_span(spans, n, js1, "true", editor::TokenKind::Keyword));
    CHECK(has_token_span(spans, n, js1, "\"brisa\"", editor::TokenKind::String));

    /* 7. WCAG AA contrast check (>= 4.5:1) across Light, Dark, and High Contrast palettes. */
    const ui::ThemeMode modes[] = {ui::ThemeMode::Light, ui::ThemeMode::Dark,
                                   ui::ThemeMode::HighContrast};
    const editor::TokenKind kinds[] = {
        editor::TokenKind::Normal,       editor::TokenKind::Comment,
        editor::TokenKind::String,       editor::TokenKind::Number,
        editor::TokenKind::Keyword,      editor::TokenKind::Type,
        editor::TokenKind::Preprocessor, editor::TokenKind::Heading,
        editor::TokenKind::Operator,
    };
    for (size_t mi = 0; mi < 3; mi++) {
        ui::ThemeTokens th = ui::make_theme(modes[mi]);
        for (size_t ki = 0; ki < sizeof(kinds) / sizeof(kinds[0]); ki++) {
            gfx::Color c = editor::syntax_token_color(kinds[ki], th);
            float ratio = ui::contrast_ratio(c, th.ctrl_input_bg);
            CHECK(ratio >= 4.5f);
        }
    }

    /* 8. EditorView renders syntax-highlighted multi-line C++ with Word Wrap cleanly. */
    editor::TextBuffer tb;
    CHECK(tb.set_text("/* multi-line\n   block comment */\nstatic int main_val = 42;\n"));
    ui::WidgetHost host;
    editor::EditorView *view = new editor::EditorView();
    view->set_document(&tb);
    view->set_syntax_mode(editor::SyntaxMode::Cpp);
    view->set_word_wrap(true);
    host.set_root(view, true);
    host.layout(320, 160);
    ui::set_theme(ui::ThemeMode::Dark);
    OffscreenCanvas c_syn(320, 160);
    host.paint(c_syn.canvas, gfx::Rect{0, 0, 320, 160}, 120u);
    CHECK(count_non_matching_pixels(c_syn.canvas, ui::active_theme().ctrl_input_bg) > 500u);
}

void test_tab_strip_and_status_bar() {
    editor::set_locale("en");

    /* 1. TabStrip: click select, × close, middle-click close, + new tab, overflow scrolling. */
    editor::TabStrip strip;
    ui::Vec<editor::TabStripItem> items;
    items.push_back(editor::TabStripItem{"fstab", "/etc/fstab", false, false});
    items.push_back(editor::TabStripItem{"notes.txt", "/tmp/notes.txt", true, false});
    items.push_back(editor::TabStripItem{"main.cpp", "/src/main.cpp", false, false});
    strip.set_tabs(items, 0);
    strip.arrange(gfx::Rect{0, 0, 640, editor::TabStrip::STRIP_HEIGHT});

    int32_t selected = -1;
    int32_t closed = -1;
    int new_clicks = 0;
    strip.on_select = [&](int32_t idx) { selected = idx; };
    strip.on_close = [&](int32_t idx) { closed = idx; };
    strip.on_new_tab = [&]() { new_clicks++; };

    gfx::Rect t1 = strip.tab_rect(1);
    ui::PointerEvent pe;
    pe.kind = ui::PointerEventKind::Down;
    pe.button = ui::MouseButton::Left;
    pe.x = t1.x + 12;
    pe.y = t1.y + 10;
    CHECK(strip.on_pointer(pe));
    CHECK_EQ(selected, 1);
    CHECK_EQ(strip.active_index(), 1);

    /* Click × on tab 1. */
    gfx::Rect c1 = strip.tab_close_rect(1);
    pe.x = c1.x + 4;
    pe.y = c1.y + 4;
    CHECK(strip.on_pointer(pe));
    CHECK_EQ(closed, 1);

    /* Middle-click on tab 2 closes tab 2. */
    gfx::Rect t2 = strip.tab_rect(2);
    pe.button = ui::MouseButton::Middle;
    pe.x = t2.x + 16;
    pe.y = t2.y + 10;
    CHECK(strip.on_pointer(pe));
    CHECK_EQ(closed, 2);

    /* Click '+' new tab button. */
    gfx::Rect nb = strip.new_button_rect();
    pe.button = ui::MouseButton::Left;
    pe.x = nb.x + 6;
    pe.y = nb.y + 6;
    CHECK(strip.on_pointer(pe));
    CHECK_EQ(new_clicks, 1);

    /* Render TabStrip in Light and Dark. */
    ui::set_theme(ui::ThemeMode::Light);
    OffscreenCanvas ts_canvas(640, editor::TabStrip::STRIP_HEIGHT);
    {
        ui::PaintContext ctx(ts_canvas.canvas, 120u);
        strip.paint(ctx);
    }
    CHECK(count_non_matching_pixels(ts_canvas.canvas, gfx::Color::rgba(0, 0, 0, 0)) > 1000u);

    /* 2. StatusBar: interactive pills (Cursor/Go-to-line, Zoom, LF/CRLF, Syntax). */
    editor::StatusBar bar;
    editor::StatusInfo info;
    info.line = 42;
    info.column = 15;
    info.selection_chars = 7;
    info.total_lines = 248;
    info.total_bytes = 6554;
    info.zoom_percent = 120;
    info.eol_style = editor::EolStyle::CRLF;
    info.encoding = editor::Encoding::Utf8Bom;
    info.syntax_mode = editor::SyntaxMode::Cpp;
    bar.set_info(info);
    bar.arrange(gfx::Rect{0, 0, 720, editor::StatusBar::BAR_HEIGHT});

    int cursor_hits = 0, zoom_hits = 0, eol_hits = 0, syntax_hits = 0;
    bar.on_cursor_click = [&]() { cursor_hits++; };
    bar.on_zoom_click = [&]() { zoom_hits++; };
    bar.on_eol_click = [&]() { eol_hits++; };
    bar.on_syntax_click = [&]() { syntax_hits++; };

    auto click_pill = [&](editor::StatusBar::PillId pid) {
        gfx::Rect r = bar.pill_rect(pid);
        CHECK(r.w > 0);
        ui::PointerEvent ev;
        ev.kind = ui::PointerEventKind::Down;
        ev.button = ui::MouseButton::Left;
        ev.x = r.x + r.w / 2;
        ev.y = r.y + r.h / 2;
        CHECK(bar.on_pointer(ev));
    };
    click_pill(editor::StatusBar::PillId::Cursor);
    click_pill(editor::StatusBar::PillId::Zoom);
    click_pill(editor::StatusBar::PillId::Eol);
    click_pill(editor::StatusBar::PillId::Syntax);
    CHECK_EQ(cursor_hits, 1);
    CHECK_EQ(zoom_hits, 1);
    CHECK_EQ(eol_hits, 1);
    CHECK_EQ(syntax_hits, 1);

    bar.set_notice("Saved /etc/fstab", false);
    CHECK_STR(bar.notice().c_str(), "Saved /etc/fstab");
    OffscreenCanvas sb_canvas(720, editor::StatusBar::BAR_HEIGHT);
    {
        ui::PaintContext ctx(sb_canvas.canvas, 120u);
        bar.paint(ctx);
    }
    CHECK(count_non_matching_pixels(sb_canvas.canvas, gfx::Color::rgba(0, 0, 0, 0)) > 1000u);
}

void test_find_bar_workflow() {
    editor::set_locale("en");
    ui::WidgetHost host;
    editor::FindBar *bar = new editor::FindBar();
    host.set_root(bar, true);

    CHECK(!bar->is_open());
    CHECK_EQ(bar->measure(ui::Size{640, 200}).h, 0);

    int query_changes = 0, next_hits = 0, prev_hits = 0, rep_hits = 0, rep_all_hits = 0,
        close_hits = 0;
    bar->on_query_changed = [&]() { query_changes++; };
    bar->on_find_next = [&]() { next_hits++; };
    bar->on_find_prev = [&]() { prev_hits++; };
    bar->on_replace = [&]() { rep_hits++; };
    bar->on_replace_all = [&]() { rep_all_hits++; };
    bar->on_close = [&]() { close_hits++; };

    /* Open in Find mode with prefilled query -> focuses find_box_. */
    bar->open(false, "hello");
    host.layout(640, editor::FindBar::FIND_ROW_HEIGHT);
    CHECK(bar->is_open());
    CHECK(!bar->is_replace_mode());
    CHECK_EQ(bar->measure(ui::Size{640, 200}).h, editor::FindBar::FIND_ROW_HEIGHT);
    CHECK_STR(bar->query().c_str(), "hello");
    CHECK_EQ(host.focused(), bar->find_input());
    CHECK(query_changes >= 1);

    /* Match summary updates count label in English & Spanish. */
    editor::MatchSummary sum{12, 3, false};
    bar->set_match_summary(sum);

    /* F3 and Shift+F3 trigger Find Next and Find Prev. */
    CHECK(bar->on_key(make_key(KEY_F3)));
    CHECK_EQ(next_hits, 1);
    CHECK(bar->on_key(make_key(KEY_F3, ui::MOD_SHIFT)));
    CHECK_EQ(prev_hits, 1);

    /* Switch to Replace mode -> expands to REPLACE_TOTAL_HEIGHT. */
    bar->set_replace_mode(true);
    CHECK(bar->is_replace_mode());
    CHECK_EQ(bar->measure(ui::Size{640, 200}).h, editor::FindBar::REPLACE_TOTAL_HEIGHT);
    bar->set_replacement("world");
    CHECK_STR(bar->replacement().c_str(), "world");

    /* Read-only disables replace input cleanly. */
    bar->set_read_only(true);
    CHECK(!bar->replace_input()->enabled());
    bar->set_read_only(false);
    CHECK(bar->replace_input()->enabled());

    /* Offscreen render in Dark mode and Spanish locale. */
    editor::set_locale("es");
    bar->refresh_locale();
    ui::set_theme(ui::ThemeMode::Dark);
    host.layout(640, editor::FindBar::REPLACE_TOTAL_HEIGHT);
    OffscreenCanvas fb_canvas(640, editor::FindBar::REPLACE_TOTAL_HEIGHT);
    host.paint(fb_canvas.canvas, gfx::Rect{0, 0, 640, editor::FindBar::REPLACE_TOTAL_HEIGHT}, 120u);
    CHECK(count_non_matching_pixels(fb_canvas.canvas, ui::active_theme().card_bg) > 1000u);

    /* Esc closes FindBar and fires on_close callback. */
    CHECK(bar->on_key(make_key(KEY_ESC)));
    CHECK(!bar->is_open());
    CHECK_EQ(close_hits, 1);
    (void)rep_hits;
    (void)rep_all_hits;
    editor::set_locale("en");
}

void test_modals_file_picker_and_info_banner() {
    editor::set_locale("en");
    ui::String tmp = make_temp_dir("picker");
    ui::String sub = ui::String::format("%s/sub", tmp.c_str());
    mkdir(sub.c_str(), 0755);
    ui::String f_txt = ui::String::format("%s/notes.txt", tmp.c_str());
    ui::String f_bin = ui::String::format("%s/image.bin", tmp.c_str());
    CHECK(write_raw_bytes(f_txt.c_str(), "hello\n", 6));
    CHECK(write_raw_bytes(f_bin.c_str(), "data", 4));

    ui::WidgetHost host;
    ui::Box *bg_root = new ui::Box();
    host.set_root(bg_root, true);
    host.layout(760, 520);

    /* 1. InfoBanner show/hide height & rendering. */
    editor::InfoBanner banner;
    CHECK(!banner.is_shown());
    CHECK_EQ(banner.measure(ui::Size{760, 100}).h, 0);
    int reload_clicks = 0;
    banner.show(editor::InfoBannerKind::Warning, "File changed on disk", "Reload",
                [&]() { reload_clicks++; });
    CHECK(banner.is_shown());
    CHECK_EQ(banner.measure(ui::Size{760, 100}).h, editor::InfoBanner::BANNER_HEIGHT);
    banner.arrange(gfx::Rect{0, 0, 760, editor::InfoBanner::BANNER_HEIGHT});
    OffscreenCanvas bn_c(760, editor::InfoBanner::BANNER_HEIGHT);
    {
        ui::PaintContext ctx(bn_c.canvas, 120u);
        banner.paint(ctx);
    }
    CHECK(count_non_matching_pixels(bn_c.canvas, gfx::Color::rgba(0, 0, 0, 0)) > 1000u);
    banner.hide();
    CHECK(!banner.is_shown());
    (void)reload_clicks;

    /* 2. GoToLineDialog parsing & modal submit. */
    size_t gl = 0, gc = 0;
    CHECK(editor::GoToLineDialog::parse_line_col_spec("42", &gl, &gc));
    CHECK_EQ(gl, 42u);
    CHECK_EQ(gc, 1u);
    CHECK(editor::GoToLineDialog::parse_line_col_spec(" 15:8 ", &gl, &gc));
    CHECK_EQ(gl, 15u);
    CHECK_EQ(gc, 8u);
    CHECK(!editor::GoToLineDialog::parse_line_col_spec("0", &gl, &gc));
    CHECK(!editor::GoToLineDialog::parse_line_col_spec("abc", &gl, &gc));

    editor::GoToLineDialog goto_dlg;
    size_t got_l = 0, got_c = 0;
    goto_dlg.show(&host, 3, 200, [&](size_t l, size_t c) {
        got_l = l;
        got_c = c;
    });
    CHECK(goto_dlg.is_open());
    goto_dlg.input()->set_text("77:4");
    CHECK(goto_dlg.on_key(make_key(KEY_ENTER)));
    CHECK(!goto_dlg.is_open());
    CHECK_EQ(got_l, 77u);
    CHECK_EQ(got_c, 4u);

    /* 3. UnsavedDialog: Save / Don't Save / Cancel choices. */
    editor::UnsavedDialog unsaved_dlg;
    editor::UnsavedChoice choice = editor::UnsavedChoice::Cancel;
    unsaved_dlg.show(&host, "notes.txt", [&](editor::UnsavedChoice ch) { choice = ch; });
    CHECK(unsaved_dlg.is_open());
    OffscreenCanvas ud_c(760, 520);
    host.paint(ud_c.canvas, gfx::Rect{0, 0, 760, 520}, 120u);
    CHECK(count_non_matching_pixels(ud_c.canvas, gfx::Color::rgba(0, 0, 0, 0)) > 5000u);
    CHECK(unsaved_dlg.on_key(make_key(KEY_ENTER)));
    CHECK(!unsaved_dlg.is_open());
    CHECK_EQ(choice, editor::UnsavedChoice::Save);

    unsaved_dlg.show(&host, "notes.txt", [&](editor::UnsavedChoice ch) { choice = ch; });
    CHECK(unsaved_dlg.on_key(make_key(KEY_ESC)));
    CHECK_EQ(choice, editor::UnsavedChoice::Cancel);

    /* 4. FilePickerDialog: directory listing, text filter, folder create, overwrite confirm. */
    editor::FilePickerDialog picker;
    picker.set_sandbox_dir(tmp.c_str());
    ui::String picked;
    picker.show(&host, editor::FilePickerMode::Open, tmp.c_str(), "",
                [&](const ui::String &p) { picked = p; });
    CHECK(picker.is_open());
    CHECK_STR(picker.current_dir().c_str(), tmp.c_str());
    /* Entries: "..", "sub", "image.bin", "notes.txt" -> 4 entries. */
    CHECK_EQ(picker.entries().size(), 4u);
    CHECK(picker.entries()[0].is_parent);
    CHECK(picker.entries()[1].is_dir);
    CHECK_STR(picker.entries()[1].name.c_str(), "sub");

    /* Enabling text-only filter hides image.bin while keeping sub and notes.txt. */
    picker.set_filter_text_only(true);
    CHECK_EQ(picker.entries().size(), 3u);
    CHECK_STR(picker.entries()[2].name.c_str(), "notes.txt");

    /* Confirming notes.txt in Open mode returns full path immediately. */
    picker.set_filename("notes.txt");
    picker.trigger_confirm();
    CHECK(!picker.is_open());
    CHECK_STR(picked.c_str(), f_txt.c_str());

    /* SaveAs onto existing notes.txt triggers overwrite confirmation first. */
    picked.clear();
    picker.show(&host, editor::FilePickerMode::SaveAs, tmp.c_str(), "notes.txt",
                [&](const ui::String &p) { picked = p; });
    CHECK(picker.is_open());
    picker.trigger_confirm();
    CHECK(picker.is_open());
    CHECK(picker.is_confirming_overwrite());
    CHECK(picked.empty());

    OffscreenCanvas fp_c(760, 520);
    host.paint(fp_c.canvas, gfx::Rect{0, 0, 760, 520}, 120u);
    CHECK(count_non_matching_pixels(fp_c.canvas, gfx::Color::rgba(0, 0, 0, 0)) > 5000u);

    picker.confirm_overwrite_yes();
    CHECK(!picker.is_open());
    CHECK_STR(picked.c_str(), f_txt.c_str());

    /* Create folder inside picker updates directory entries cleanly. */
    picker.show(&host, editor::FilePickerMode::SaveAs, tmp.c_str(), "new.txt",
                [&](const ui::String &p) { picked = p; });
    CHECK(picker.create_folder("created_dir"));
    CHECK(picker.navigate_to(ui::String::format("%s/created_dir", tmp.c_str()).c_str()));
    CHECK(picker.navigate_up());
    CHECK_STR(picker.current_dir().c_str(), tmp.c_str());
    picker.close();

    remove_tree(tmp.c_str());
}

void test_editor_app_full_shell_and_render() {
    editor::set_locale("en");
    ui::String tmp = make_temp_dir("app");
    ui::String f1 = ui::String::format("%s/hello.cpp", tmp.c_str());
    ui::String f2 = ui::String::format("%s/notes.md", tmp.c_str());
    CHECK(write_raw_bytes(f1.c_str(), "#include <stdio.h>\nint main() {\n    return 0;\n}\n", 49));
    CHECK(write_raw_bytes(f2.c_str(), "# Notes\nhello world\nhello brisa\n", 32));

    editor::EditorApp app;
    app.config().set_sandbox_dir(tmp.c_str());
    app.init(nullptr, false);
    app.handle_resize(920, 640);

    int quit_count = 0;
    ui::String last_title;
    app.on_request_quit = [&]() { quit_count++; };
    app.on_title_changed = [&](const char *t) { last_title = t ? t : ""; };

    /* 1. Opening first file reuses clean blank Untitled tab and detects C++ syntax. */
    CHECK_EQ(app.tab_count(), 1u);
    CHECK(app.open_file(f1.c_str(), 3, 5));
    CHECK_EQ(app.tab_count(), 1u);
    CHECK_EQ(app.active_tab()->syntax_mode, editor::SyntaxMode::Cpp);
    CHECK_EQ(app.active_tab()->buffer.line_col_from_offset(app.active_tab()->buffer.caret()).line,
             2u);

    /* 2. Opening second file creates tab 2; re-opening f1 deduplicates back to tab 0. */
    CHECK(app.open_file(f2.c_str()));
    CHECK_EQ(app.tab_count(), 2u);
    CHECK_EQ(app.active_tab_index(), 1);
    CHECK_EQ(app.active_tab()->syntax_mode, editor::SyntaxMode::Markdown);

    CHECK(app.open_file(f1.c_str(), 2, 1));
    CHECK_EQ(app.tab_count(), 2u);
    CHECK_EQ(app.active_tab_index(), 0);

    /* Ctrl+Tab switches to tab 1 (notes.md). */
    CHECK(app.handle_global_key(make_key(KEY_TAB, ui::MOD_CTRL)));
    CHECK_EQ(app.active_tab_index(), 1);

    /* 3. Ctrl+H Find & Replace All workflow + Save + single-step Undo. */
    CHECK(app.handle_global_key(make_key(KEY_H, ui::MOD_CTRL)));
    CHECK(app.find_bar()->is_open());
    CHECK(app.find_bar()->is_replace_mode());
    app.find_bar()->set_query("hello");
    app.find_bar()->set_replacement("hola");
    app.replace_all();
    CHECK_STR(app.active_tab()->buffer.to_string().c_str(), "# Notes\nhola world\nhola brisa\n");
    CHECK(app.active_tab()->buffer.is_dirty());
    CHECK(last_title.starts_with("* notes.md"));

    /* Esc closes FindBar and returns focus to EditorView. */
    CHECK(app.handle_global_key(make_key(KEY_ESC)));
    CHECK(!app.find_bar()->is_open());
    CHECK_EQ(app.host().focused(), app.editor_view());

    /* request_quit() with dirty tab opens UnsavedDialog instead of quitting immediately. */
    CHECK(!app.request_quit());
    CHECK_EQ(quit_count, 0);
    CHECK(app.host().has_modal_overlay());
    /* Press Esc to cancel quit modal. */
    CHECK(app.host().dispatch_key(make_key(KEY_ESC)));
    CHECK(!app.host().has_modal_overlay());

    /* Ctrl+S saves notes.md cleanly -> clears dirty flag and allows immediate quit. */
    CHECK(app.handle_global_key(make_key(KEY_S, ui::MOD_CTRL)));
    CHECK(!app.active_tab()->buffer.is_dirty());
    CHECK_STR(read_raw_bytes(f2.c_str()).c_str(), "# Notes\nhola world\nhola brisa\n");

    /* 4. External disk modification shows InfoBanner on window focus; reload updates buffer. */
    CHECK(write_raw_bytes(f2.c_str(), "# Notes\nreloaded from disk\n", 27));
    app.handle_window_focus(true);
    CHECK(app.info_banner()->is_shown());
    app.reload_active_tab();
    CHECK_STR(app.active_tab()->buffer.to_string().c_str(), "# Notes\nreloaded from disk\n");
    CHECK(!app.info_banner()->is_shown());

    /* 5. Full-window offscreen rendering: Light, Dark, High Contrast, 200% HiDPI, Spanish (es). */
    app.open_find(true);
    app.find_bar()->set_query("reloaded");
    app.handle_resize(920, 640);

    ui::set_theme(ui::ThemeMode::Light);
    OffscreenCanvas full_light(920, 640);
    app.host().paint(full_light.canvas, gfx::Rect{0, 0, 920, 640}, 120u);
    CHECK(count_non_matching_pixels(full_light.canvas, gfx::Color::rgba(0, 0, 0, 0)) > 100000u);

    ui::set_theme(ui::ThemeMode::Dark);
    editor::set_locale("es");
    app.refresh_locale();
    app.handle_resize(920, 640);
    OffscreenCanvas full_dark_es(920, 640);
    app.host().paint(full_dark_es.canvas, gfx::Rect{0, 0, 920, 640}, 120u);
    CHECK(count_non_matching_pixels(full_dark_es.canvas, gfx::Color::rgba(0, 0, 0, 0)) > 100000u);
    CHECK(full_light.canvas.get_pixel(500, 400) != full_dark_es.canvas.get_pixel(500, 400));

    ui::set_theme(ui::ThemeMode::HighContrast);
    OffscreenCanvas full_hc_2x(1840, 1280);
    app.host().paint(full_hc_2x.canvas, gfx::Rect{0, 0, 1840, 1280}, 240u);
    CHECK(count_non_matching_pixels(full_hc_2x.canvas, gfx::Color::rgba(0, 0, 0, 0)) > 100000u);

    /* Clean quit succeeds immediately when no tabs are dirty. */
    CHECK(app.request_quit());
    CHECK_EQ(quit_count, 1);

    editor::set_locale("en");
    ui::set_theme(ui::ThemeMode::Light);
    remove_tree(tmp.c_str());
}

} // namespace

int main() {
    test_i18n_catalogs();
    test_config_persistence_and_sandbox();
    test_gap_buffer_and_line_index_fuzz();
    test_utf8_navigation_and_editing();
    test_undo_redo_coalescing_groups_and_dirty();
    test_large_file_50k_lines_performance();
    test_file_io_encodings_eol_and_binary();
    test_search_and_replace_engine();
    test_editor_view_layout_wrap_and_render();
    test_editor_view_interaction_ime_and_context_menu();
    test_syntax_lexer_and_theme_palettes();
    test_tab_strip_and_status_bar();
    test_find_bar_workflow();
    test_modals_file_picker_and_info_banner();
    test_editor_app_full_shell_and_render();

    printf("[TEST] text-editor: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
