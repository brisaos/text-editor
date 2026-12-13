#include "config.hpp"
#include "i18n_local.hpp"

#include <stdio.h>
#include <string.h>

/* Minimal Stage 1 CLI entry point; full Wayland UI shell lands in Stage 3. */
int main(int argc, char **argv) {
    editor::EditorConfig cfg;
    const char *lang = nullptr;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--lang") == 0 && i + 1 < argc) {
            lang = argv[++i];
        } else if (strcmp(argv[i], "--sandbox") == 0 && i + 1 < argc) {
            cfg.set_sandbox_dir(argv[++i]);
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: editor [options] [file[:line[:col]] ...]\n");
            return 0;
        }
    }
    if (lang) {
        editor::set_locale(lang);
    }
    cfg.load();
    printf("%s (Stage 1 core build)\n", editor::tr("editor.app.name"));
    return 0;
}
