#include "config.hpp"
#include "i18n_local.hpp"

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

} // namespace

int main() {
    test_i18n_catalogs();
    test_config_persistence_and_sandbox();

    printf("[TEST] text-editor: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
