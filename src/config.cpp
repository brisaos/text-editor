#include "config.hpp"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace editor {

namespace {

bool is_dir(const char *path) {
    if (!path || !path[0]) {
        return false;
    }
    struct stat st {};
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

bool mkdir_recursive(const char *dir) {
    if (!dir || !dir[0]) {
        return false;
    }
    size_t len = strlen(dir);
    ui::String buf(dir, len);
    char *data = buf.mutable_data();
    if (!data) {
        return false;
    }
    while (len > 1 && data[len - 1] == '/') {
        data[--len] = '\0';
    }
    for (char *p = data + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(data, 0755) < 0 && errno != EEXIST) {
                return false;
            }
            *p = '/';
        }
    }
    if (mkdir(data, 0755) < 0 && errno != EEXIST) {
        return false;
    }
    return true;
}

uint64_t next_temp_nonce() {
    uint64_t r = 0;
    if (getrandom(&r, sizeof(r), 0) == static_cast<ssize_t>(sizeof(r)) && r != 0) {
        return r;
    }
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (static_cast<uint64_t>(ts.tv_nsec) << 16) ^
           static_cast<uint64_t>(ts.tv_sec) ^
           static_cast<uint64_t>(getpid());
}

int acquire_lock(const char *config_path, bool exclusive) {
    if (!config_path || !config_path[0]) {
        return -1;
    }
    ui::String lock_path = ui::String::format("%s.lock", config_path);
    int fd = open(lock_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) {
        return -1;
    }
    while (flock(fd, exclusive ? LOCK_EX : LOCK_SH) != 0) {
        if (errno == EINTR) {
            continue;
        }
        close(fd);
        return -1;
    }
    return fd;
}

void release_lock(int fd) {
    if (fd >= 0) {
        flock(fd, LOCK_UN);
        close(fd);
    }
}

char *trim_ascii_inplace(char *s) {
    if (!s) {
        return s;
    }
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' ||
                       s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
    return s;
}

bool read_line_dynamic(FILE *f, ui::String *out) {
    if (!f || !out) {
        return false;
    }
    out->clear();
    char buf[512];
    bool got_any = false;
    while (fgets(buf, sizeof(buf), f) != nullptr) {
        got_any = true;
        size_t len = strlen(buf);
        out->append(buf, len);
        if (len > 0 && buf[len - 1] == '\n') {
            break;
        }
    }
    return got_any;
}

ui::String escape_value(const char *v) {
    ui::String out;
    if (!v) {
        return out;
    }
    out.reserve(strlen(v) + 8);
    for (const char *p = v; *p; p++) {
        if (*p == '\\') {
            out.append("\\\\");
        } else if (*p == '\n') {
            out.append("\\n");
        } else if (*p == '\t') {
            out.append("\\t");
        } else if (*p == '\r') {
            continue;
        } else {
            out.push_back(*p);
        }
    }
    return out;
}

ui::String unescape_value(const char *v) {
    ui::String out;
    if (!v) {
        return out;
    }
    out.reserve(strlen(v) + 1);
    for (const char *p = v; *p; p++) {
        if (*p == '\\' && p[1] != '\0') {
            p++;
            if (*p == 'n') {
                out.push_back('\n');
            } else if (*p == 't') {
                out.push_back('\t');
            } else {
                out.push_back(*p);
            }
        } else {
            out.push_back(*p);
        }
    }
    return out;
}

bool parse_bool_str(const char *v, bool fallback) {
    if (!v || !v[0]) {
        return fallback;
    }
    if (strcmp(v, "1") == 0 || strcmp(v, "true") == 0 || strcmp(v, "yes") == 0 ||
        strcmp(v, "on") == 0) {
        return true;
    }
    if (strcmp(v, "0") == 0 || strcmp(v, "false") == 0 || strcmp(v, "no") == 0 ||
        strcmp(v, "off") == 0) {
        return false;
    }
    return fallback;
}

bool parse_int_str(const char *v, int32_t *out) {
    if (!v || !v[0] || !out) {
        return false;
    }
    char *end = nullptr;
    errno = 0;
    long parsed = strtol(v, &end, 10);
    if (errno != 0 || end == v || *end != '\0') {
        return false;
    }
    *out = static_cast<int32_t>(parsed);
    return true;
}

} // namespace

EditorConfig::EditorConfig() {
    reset_defaults();
    init_default_paths();
}

void EditorConfig::reset_defaults() {
    word_wrap_ = false;
    line_numbers_ = true;
    syntax_highlighting_ = true;
    status_bar_ = true;
    use_monospace_ = true;
    insert_spaces_ = true;
    tab_width_ = 4;
    zoom_percent_ = 100;
    window_width_ = 920;
    window_height_ = 640;
    recent_files_.clear();
}

void EditorConfig::init_default_paths() {
    const char *home = getenv("HOME");
    if (home && home[0] == '/') {
        config_path_ = ui::String::format("%s/.config/brisa/editor.conf", home);
    } else {
        config_path_ = ui::String::format("/tmp/brisa-editor-%u.conf",
                                          static_cast<unsigned>(getuid()));
    }
}

void EditorConfig::set_sandbox_dir(const char *dir) {
    if (!dir || !dir[0]) {
        sandbox_dir_.clear();
        init_default_paths();
        return;
    }
    sandbox_dir_ = dir;
    while (sandbox_dir_.size() > 1 && sandbox_dir_[sandbox_dir_.size() - 1] == '/') {
        sandbox_dir_.erase(sandbox_dir_.size() - 1, 1);
    }
    config_path_ = ui::String::format("%s/config/editor.conf", sandbox_dir_.c_str());
}

ui::String EditorConfig::default_open_dir() const {
    if (!sandbox_dir_.empty()) {
        ui::String docs = ui::String::format("%s/Documents", sandbox_dir_.c_str());
        if (is_dir(docs.c_str())) {
            return docs;
        }
        if (is_dir(sandbox_dir_.c_str())) {
            return sandbox_dir_;
        }
    }
    const char *home = getenv("HOME");
    if (home && home[0] == '/' && is_dir(home)) {
        return ui::String(home);
    }
    return ui::String("/");
}

bool EditorConfig::is_brisa_os_runtime() {
    return access("/etc/services.d/desktop.conf", F_OK) == 0 ||
           access("/etc/services.d/compositor.conf", F_OK) == 0 ||
           access("/run/net/ctl", F_OK) == 0;
}

bool EditorConfig::ensure_parent_dirs(const char *file_path) {
    if (!file_path || !file_path[0]) {
        return false;
    }
    const char *slash = strrchr(file_path, '/');
    if (!slash || slash == file_path) {
        return true;
    }
    ui::String dir(file_path, static_cast<size_t>(slash - file_path));
    return mkdir_recursive(dir.c_str());
}

bool EditorConfig::write_file_atomic(const char *path, const char *content, size_t len,
                                     unsigned int mode, int *out_errno) {
    if (out_errno) {
        *out_errno = 0;
    }
    if (!path || !path[0] || (!content && len > 0)) {
        if (out_errno) {
            *out_errno = EINVAL;
        }
        return false;
    }
    if (!ensure_parent_dirs(path)) {
        if (out_errno) {
            *out_errno = errno ? errno : EIO;
        }
        return false;
    }

    const char *slash = strrchr(path, '/');
    ui::String dir_prefix;
    const char *base_name = path;
    if (slash) {
        dir_prefix.assign(path, static_cast<size_t>(slash - path + 1));
        base_name = slash + 1;
    }

    ui::String tmp;
    int fd = -1;
    int saved_err = EIO;
    for (int attempt = 0; attempt < 16; attempt++) {
        tmp = ui::String::format("%s.%s.brisa-tmp.%d.%08llx", dir_prefix.c_str(), base_name,
                                 static_cast<int>(getpid()),
                                 static_cast<unsigned long long>(next_temp_nonce()));
        fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                  static_cast<mode_t>(mode));
        if (fd >= 0) {
            break;
        }
        saved_err = errno;
        if (errno != EEXIST) {
            if (out_errno) {
                *out_errno = saved_err;
            }
            return false;
        }
    }
    if (fd < 0) {
        if (out_errno) {
            *out_errno = saved_err;
        }
        return false;
    }

    size_t written = 0;
    while (written < len) {
        ssize_t n = write(fd, content + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            saved_err = errno;
            close(fd);
            unlink(tmp.c_str());
            if (out_errno) {
                *out_errno = saved_err;
            }
            return false;
        }
        if (n == 0) {
            saved_err = EIO;
            close(fd);
            unlink(tmp.c_str());
            if (out_errno) {
                *out_errno = saved_err;
            }
            return false;
        }
        written += static_cast<size_t>(n);
    }

    /* Preserve requested permissions even when process umask is restrictive. */
    (void)fchmod(fd, static_cast<mode_t>(mode & 07777u));

    if (fsync(fd) != 0 && errno != EINVAL && errno != EROFS) {
        saved_err = errno;
        close(fd);
        unlink(tmp.c_str());
        if (out_errno) {
            *out_errno = saved_err;
        }
        return false;
    }
    if (close(fd) != 0) {
        saved_err = errno;
        unlink(tmp.c_str());
        if (out_errno) {
            *out_errno = saved_err;
        }
        return false;
    }
    if (rename(tmp.c_str(), path) != 0) {
        saved_err = errno;
        unlink(tmp.c_str());
        if (out_errno) {
            *out_errno = saved_err;
        }
        return false;
    }
    return true;
}

void EditorConfig::add_recent_file(const char *path) {
    if (!path || !path[0]) {
        return;
    }
    remove_recent_file(path);
    recent_files_.insert(0, ui::String(path));
    if (recent_files_.size() > MAX_RECENT_FILES) {
        size_t excess = recent_files_.size() - MAX_RECENT_FILES;
        for (size_t i = 0; i < excess; i++) {
            recent_files_.pop_back();
        }
    }
}

void EditorConfig::remove_recent_file(const char *path) {
    if (!path || !path[0]) {
        return;
    }
    for (size_t i = 0; i < recent_files_.size(); i++) {
        if (recent_files_[i] == path) {
            recent_files_.erase(i);
            return;
        }
    }
}

void EditorConfig::apply_kv(const char *key, const char *value) {
    if (!key || !key[0] || !value) {
        return;
    }
    int32_t iv = 0;
    if (strcmp(key, "word_wrap") == 0) {
        word_wrap_ = parse_bool_str(value, word_wrap_);
    } else if (strcmp(key, "line_numbers") == 0) {
        line_numbers_ = parse_bool_str(value, line_numbers_);
    } else if (strcmp(key, "syntax_highlighting") == 0) {
        syntax_highlighting_ = parse_bool_str(value, syntax_highlighting_);
    } else if (strcmp(key, "status_bar") == 0) {
        status_bar_ = parse_bool_str(value, status_bar_);
    } else if (strcmp(key, "use_monospace") == 0) {
        use_monospace_ = parse_bool_str(value, use_monospace_);
    } else if (strcmp(key, "insert_spaces") == 0) {
        insert_spaces_ = parse_bool_str(value, insert_spaces_);
    } else if (strcmp(key, "tab_width") == 0) {
        if (parse_int_str(value, &iv)) {
            set_tab_width(iv);
        }
    } else if (strcmp(key, "zoom_percent") == 0) {
        if (parse_int_str(value, &iv)) {
            set_zoom_percent(iv);
        }
    } else if (strcmp(key, "window_width") == 0) {
        if (parse_int_str(value, &iv)) {
            set_window_width(iv);
        }
    } else if (strcmp(key, "window_height") == 0) {
        if (parse_int_str(value, &iv)) {
            set_window_height(iv);
        }
    } else if (strncmp(key, "recent.", 7) == 0) {
        ui::String unesc = unescape_value(value);
        if (!unesc.empty() && recent_files_.size() < MAX_RECENT_FILES) {
            bool dup = false;
            for (size_t i = 0; i < recent_files_.size(); i++) {
                if (recent_files_[i] == unesc) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                recent_files_.push_back(ui::move(unesc));
            }
        }
    }
}

bool EditorConfig::load() {
    if (config_path_.empty()) {
        return false;
    }
    int lock_fd = acquire_lock(config_path_.c_str(), false);
    FILE *f = fopen(config_path_.c_str(), "r");
    if (!f) {
        release_lock(lock_fd);
        return false;
    }
    reset_defaults();
    ui::String line;
    while (read_line_dynamic(f, &line)) {
        char *s = trim_ascii_inplace(line.mutable_data());
        if (!s || s[0] == '\0' || s[0] == '#' || s[0] == ';') {
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) {
            continue;
        }
        *eq = '\0';
        char *k = trim_ascii_inplace(s);
        char *v = trim_ascii_inplace(eq + 1);
        apply_kv(k, v);
    }
    fclose(f);
    release_lock(lock_fd);
    return true;
}

ui::String EditorConfig::serialize_ini() const {
    ui::String out("# Brisa Notepad configuration\n");
    out.append(ui::String::format("word_wrap = %s\n", word_wrap_ ? "true" : "false"));
    out.append(ui::String::format("line_numbers = %s\n", line_numbers_ ? "true" : "false"));
    out.append(ui::String::format("syntax_highlighting = %s\n",
                                  syntax_highlighting_ ? "true" : "false"));
    out.append(ui::String::format("status_bar = %s\n", status_bar_ ? "true" : "false"));
    out.append(ui::String::format("use_monospace = %s\n", use_monospace_ ? "true" : "false"));
    out.append(ui::String::format("insert_spaces = %s\n", insert_spaces_ ? "true" : "false"));
    out.append(ui::String::format("tab_width = %d\n", tab_width_));
    out.append(ui::String::format("zoom_percent = %d\n", zoom_percent_));
    out.append(ui::String::format("window_width = %d\n", window_width_));
    out.append(ui::String::format("window_height = %d\n", window_height_));
    for (size_t i = 0; i < recent_files_.size(); i++) {
        ui::String esc = escape_value(recent_files_[i].c_str());
        out.append(ui::String::format("recent.%zu = %s\n", i, esc.c_str()));
    }
    return out;
}

bool EditorConfig::save() const {
    if (config_path_.empty()) {
        return false;
    }
    if (!ensure_parent_dirs(config_path_.c_str())) {
        return false;
    }
    int lock_fd = acquire_lock(config_path_.c_str(), true);
    ui::String data = serialize_ini();
    bool ok = write_file_atomic(config_path_.c_str(), data.c_str(), data.size(), 0644);
    release_lock(lock_fd);
    return ok;
}

} // namespace editor
