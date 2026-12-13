#include "i18n_local.hpp"

#include "i18n.hpp"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace editor {

namespace {

bool g_catalogs_registered = false;
bool g_init_done = false;

bool is_existing_dir(const char *path) {
    if (!path || !path[0]) {
        return false;
    }
    struct stat st {};
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

ui::String executable_dir() {
    char exe[1024];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) {
        return ui::String();
    }
    exe[n] = '\0';
    char *slash = strrchr(exe, '/');
    if (!slash) {
        return ui::String();
    }
    if (slash == exe) {
        return ui::String("/");
    }
    *slash = '\0';
    return ui::String(exe);
}

void ensure_catalogs() {
    if (g_catalogs_registered) {
        return;
    }
    g_catalogs_registered = true;
    ui::String dir = resolve_app_share_dir("locale");
    if (!dir.empty()) {
        ui::i18n().add_catalog_dir(dir.c_str());
    }
}

} // namespace

ui::String resolve_app_share_dir(const char *subdir) {
    if (!subdir || !subdir[0]) {
        return ui::String();
    }
    ui::String sys_p = ui::String::format("/usr/share/editor/%s", subdir);
    if (is_existing_dir(sys_p.c_str())) {
        return sys_p;
    }
    const char *env_dir = getenv("BRISA_EDITOR_DIR");
    if (env_dir && env_dir[0]) {
        ui::String p = ui::String::format("%s/share/%s", env_dir, subdir);
        if (is_existing_dir(p.c_str())) {
            return p;
        }
    }
    ui::String exe = executable_dir();
    if (!exe.empty()) {
        const char *rels[] = {
            "../share",
            "../../share",
            "../../../brisa-apps/text-editor/share",
            "../../../../brisa-apps/text-editor/share",
        };
        for (size_t i = 0; i < sizeof(rels) / sizeof(rels[0]); i++) {
            ui::String p = ui::String::format("%s/%s/%s", exe.c_str(), rels[i], subdir);
            if (is_existing_dir(p.c_str())) {
                return p;
            }
        }
    }
    ui::String local_p = ui::String::format("share/%s", subdir);
    if (is_existing_dir(local_p.c_str())) {
        return local_p;
    }
    return ui::String();
}

void register_locale_dir(const char *dir) {
    if (dir && dir[0]) {
        ensure_catalogs();
        ui::i18n().add_catalog_dir(dir);
    }
}

void set_locale(const char *lang) {
    ensure_catalogs();
    g_init_done = true;
    ui::String norm = ui::I18nManager::normalize_locale(lang);
    if (!ui::i18n().set_locale(norm.c_str())) {
        ui::i18n().set_locale("en");
    }
}

const char *current_locale() {
    ensure_catalogs();
    if (!g_init_done) {
        g_init_done = true;
        ui::i18n().tr("editor.app.name");
    }
    return ui::i18n().current_locale();
}

bool is_spanish() {
    return strcmp(current_locale(), "es") == 0;
}

const char *tr(const char *key) {
    if (!key) {
        return "";
    }
    ensure_catalogs();
    g_init_done = true;
    return ui::i18n().tr(key);
}

const char *tr_or(const char *key, const char *fallback) {
    if (!key || !key[0]) {
        return fallback ? fallback : "";
    }
    const char *v = tr(key);
    if (v && strcmp(v, key) != 0) {
        return v;
    }
    return fallback ? fallback : key;
}

ui::String tr_fmt(const char *key, const char *arg0, const char *arg1, const char *arg2) {
    if (!key || !key[0]) {
        return ui::String();
    }
    ensure_catalogs();
    g_init_done = true;
    return ui::i18n().tr_fmt(key, arg0, arg1, arg2);
}

const char *loc_str(const char *en, const char *es) {
    if (is_spanish()) {
        return (es && es[0]) ? es : (en ? en : "");
    }
    return en ? en : "";
}

} // namespace editor
