#include "file_io.hpp"

#include "config.hpp"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace editor {

namespace {

constexpr size_t BINARY_SNIFF_BYTES = 8192u;
constexpr char UTF8_REPLACEMENT[3] = {
    static_cast<char>(0xEFu),
    static_cast<char>(0xBFu),
    static_cast<char>(0xBDu),
};

void fill_stamp(const struct stat &st, FileStamp *out) {
    if (!out) {
        return;
    }
    out->valid = true;
    out->dev = static_cast<uint64_t>(st.st_dev);
    out->ino = static_cast<uint64_t>(st.st_ino);
    out->size = static_cast<uint64_t>(st.st_size);
    out->mtime_sec = static_cast<int64_t>(st.st_mtim.tv_sec);
    out->mtime_nsec = static_cast<int64_t>(st.st_mtim.tv_nsec);
}

/* Validates a UTF-8 sequence starting at data[pos] per RFC 3629; returns byte length (1..4) or 0. */
size_t valid_utf8_seq_len(const unsigned char *data, size_t len, size_t pos) {
    unsigned char b0 = data[pos];
    if (b0 < 0x80u) {
        return 1;
    }
    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        if (pos + 1 < len && (data[pos + 1] & 0xC0u) == 0x80u) {
            return 2;
        }
        return 0;
    }
    if (b0 >= 0xE0u && b0 <= 0xEFu) {
        if (pos + 2 >= len) {
            return 0;
        }
        unsigned char b1 = data[pos + 1];
        unsigned char b2 = data[pos + 2];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) {
            return 0;
        }
        /* Reject overlong 3-byte sequences and UTF-16 surrogate halves (U+D800..U+DFFF). */
        if (b0 == 0xE0u && b1 < 0xA0u) {
            return 0;
        }
        if (b0 == 0xEDu && b1 >= 0xA0u) {
            return 0;
        }
        return 3;
    }
    if (b0 >= 0xF0u && b0 <= 0xF4u) {
        if (pos + 3 >= len) {
            return 0;
        }
        unsigned char b1 = data[pos + 1];
        unsigned char b2 = data[pos + 2];
        unsigned char b3 = data[pos + 3];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) {
            return 0;
        }
        /* Reject overlong 4-byte sequences and codepoints above U+10FFFF. */
        if (b0 == 0xF0u && b1 < 0x90u) {
            return 0;
        }
        if (b0 == 0xF4u && b1 > 0x8Fu) {
            return 0;
        }
        return 4;
    }
    return 0;
}

bool contains_nul_byte(const char *data, size_t len) {
    size_t n = ui::min(len, BINARY_SNIFF_BYTES);
    return n > 0 && memchr(data, '\0', n) != nullptr;
}

bool write_direct_file(const char *path, const char *data, size_t len, unsigned int mode,
                       int *out_errno) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, static_cast<mode_t>(mode));
    if (fd < 0) {
        if (out_errno) {
            *out_errno = errno;
        }
        return false;
    }
    size_t written = 0;
    while (written < len) {
        ssize_t n = write(fd, data + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            int e = errno;
            close(fd);
            if (out_errno) {
                *out_errno = e;
            }
            return false;
        }
        if (n == 0) {
            close(fd);
            if (out_errno) {
                *out_errno = EIO;
            }
            return false;
        }
        written += static_cast<size_t>(n);
    }
    if (fsync(fd) != 0 && errno != EINVAL && errno != EROFS) {
        int e = errno;
        close(fd);
        if (out_errno) {
            *out_errno = e;
        }
        return false;
    }
    if (close(fd) != 0) {
        if (out_errno) {
            *out_errno = errno;
        }
        return false;
    }
    if (out_errno) {
        *out_errno = 0;
    }
    return true;
}

bool parse_positive_size(const char *s, size_t len, size_t *out) {
    if (!s || len == 0 || !out) {
        return false;
    }
    size_t v = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return false;
        }
        size_t d = static_cast<size_t>(s[i] - '0');
        if (v > (static_cast<size_t>(-1) - d) / 10u) {
            return false;
        }
        v = v * 10u + d;
    }
    if (v == 0) {
        return false;
    }
    *out = v;
    return true;
}

} // namespace

bool capture_file_stamp(const char *path, FileStamp *out) {
    if (!out) {
        return false;
    }
    *out = FileStamp{};
    if (!path || !path[0]) {
        return false;
    }
    struct stat st {};
    if (stat(path, &st) != 0) {
        return false;
    }
    fill_stamp(st, out);
    return true;
}

DiskChangeState check_external_change(const char *path, const FileStamp &known) {
    if (!known.valid || !path || !path[0]) {
        return DiskChangeState::Unchanged;
    }
    struct stat st {};
    if (stat(path, &st) != 0) {
        if (errno == ENOENT || errno == ENOTDIR) {
            return DiskChangeState::Deleted;
        }
        return DiskChangeState::Unreadable;
    }
    if (static_cast<uint64_t>(st.st_dev) != known.dev ||
        static_cast<uint64_t>(st.st_ino) != known.ino ||
        static_cast<uint64_t>(st.st_size) != known.size ||
        static_cast<int64_t>(st.st_mtim.tv_sec) != known.mtime_sec ||
        static_cast<int64_t>(st.st_mtim.tv_nsec) != known.mtime_nsec) {
        return DiskChangeState::Modified;
    }
    return DiskChangeState::Unchanged;
}

FileLoadResult load_file_into_buffer(const char *path, TextBuffer *buf, size_t max_bytes) {
    FileLoadResult res;
    if (!path || !path[0] || !buf) {
        res.err_no = EINVAL;
        res.error_message = "Invalid file path";
        return res;
    }

    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        res.err_no = errno;
        res.not_found = (errno == ENOENT);
        res.error_message = strerror(errno);
        return res;
    }

    struct stat st {};
    if (fstat(fd, &st) != 0) {
        res.err_no = errno;
        res.error_message = strerror(errno);
        close(fd);
        return res;
    }
    if (S_ISDIR(st.st_mode)) {
        res.is_directory = true;
        res.err_no = EISDIR;
        res.error_message = strerror(EISDIR);
        close(fd);
        return res;
    }
    fill_stamp(st, &res.stamp);

    /* Read in chunks so virtual /proc and /sys files with st_size == 0 load properly. */
    size_t raw_cap = (st.st_size > 0) ? ui::min(static_cast<size_t>(st.st_size), max_bytes) : 4096u;
    if (raw_cap < 4096u) {
        raw_cap = 4096u;
    }
    char *raw = static_cast<char *>(malloc(raw_cap));
    if (!raw) {
        res.err_no = ENOMEM;
        res.error_message = strerror(ENOMEM);
        close(fd);
        return res;
    }

    size_t raw_len = 0;
    char chunk[16384];
    for (;;) {
        size_t want = sizeof(chunk);
        if (raw_len >= max_bytes) {
            /* Probe one extra byte to detect truncation cleanly. */
            ssize_t probe = read(fd, chunk, 1);
            if (probe > 0) {
                res.truncated = true;
            }
            break;
        }
        if (want > max_bytes - raw_len) {
            want = max_bytes - raw_len;
        }
        ssize_t n = read(fd, chunk, want);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            res.err_no = errno;
            res.error_message = strerror(errno);
            free(raw);
            close(fd);
            return res;
        }
        if (n == 0) {
            break;
        }
        size_t got = static_cast<size_t>(n);
        if (raw_len + got > raw_cap) {
            size_t next_cap = raw_cap;
            while (next_cap < raw_len + got) {
                next_cap = (next_cap <= max_bytes / 2u) ? (next_cap * 2u) : max_bytes;
                if (next_cap < raw_len + got) {
                    next_cap = raw_len + got;
                }
            }
            char *grown = static_cast<char *>(realloc(raw, next_cap));
            if (!grown) {
                res.err_no = ENOMEM;
                res.error_message = strerror(ENOMEM);
                free(raw);
                close(fd);
                return res;
            }
            raw = grown;
            raw_cap = next_cap;
        }
        memcpy(raw + raw_len, chunk, got);
        raw_len += got;
    }
    close(fd);

    /* Guard binary files: open safely in Read-Only mode with printable placeholders. */
    if (contains_nul_byte(raw, raw_len)) {
        res.is_binary = true;
        res.encoding = Encoding::BinaryReadOnly;
        res.eol_style = EolStyle::LF;

        ui::String safe;
        safe.reserve(raw_len + 1);
        for (size_t i = 0; i < raw_len; i++) {
            unsigned char c = static_cast<unsigned char>(raw[i]);
            if (c == '\r') {
                if (i + 1 < raw_len && raw[i + 1] == '\n') {
                    i++;
                }
                safe.push_back('\n');
            } else if (c == '\n' || c == '\t' || (c >= 0x20u && c <= 0x7Eu)) {
                safe.push_back(static_cast<char>(c));
            } else {
                safe.push_back('.');
            }
        }
        free(raw);

        buf->set_eol_style(EolStyle::LF);
        buf->set_encoding(Encoding::BinaryReadOnly);
        buf->set_read_only(false);
        if (!buf->set_text(safe.c_str(), safe.size(), true)) {
            res.err_no = ENOMEM;
            res.error_message = strerror(ENOMEM);
            return res;
        }
        buf->set_read_only(true);
        buf->mark_saved();
        res.ok = true;
        return res;
    }

    /* Detect UTF-8 BOM (EF BB BF). */
    size_t start = 0;
    bool has_bom = false;
    if (raw_len >= 3 && static_cast<unsigned char>(raw[0]) == 0xEFu &&
        static_cast<unsigned char>(raw[1]) == 0xBBu &&
        static_cast<unsigned char>(raw[2]) == 0xBFu) {
        has_bom = true;
        start = 3;
    }

    /* Single-pass UTF-8 validation and CRLF/CR -> LF normalization. */
    ui::String norm;
    norm.reserve((raw_len - start) + 1);
    const unsigned char *u = reinterpret_cast<const unsigned char *>(raw);
    size_t crlf_count = 0;
    size_t lf_count = 0;

    for (size_t i = start; i < raw_len;) {
        unsigned char c = u[i];
        if (c == '\r') {
            if (i + 1 < raw_len && u[i + 1] == '\n') {
                crlf_count++;
                i += 2;
            } else {
                i++;
            }
            norm.push_back('\n');
            continue;
        }
        if (c == '\n') {
            lf_count++;
            norm.push_back('\n');
            i++;
            continue;
        }
        if (c < 0x80u) {
            norm.push_back(static_cast<char>(c));
            i++;
            continue;
        }
        size_t seq = valid_utf8_seq_len(u, raw_len, i);
        if (seq > 0) {
            norm.append(raw + i, seq);
            i += seq;
        } else {
            res.had_invalid_utf8 = true;
            norm.append(UTF8_REPLACEMENT, sizeof(UTF8_REPLACEMENT));
            i++;
        }
    }
    free(raw);

    res.eol_style = (crlf_count > 0 && crlf_count >= lf_count) ? EolStyle::CRLF : EolStyle::LF;
    if (res.had_invalid_utf8) {
        res.encoding = Encoding::Latin1Lossy;
    } else if (has_bom) {
        res.encoding = Encoding::Utf8Bom;
    } else {
        res.encoding = Encoding::Utf8;
    }

    buf->set_eol_style(res.eol_style);
    buf->set_encoding(res.encoding);
    buf->set_read_only(false);
    if (!buf->set_text(norm.c_str(), norm.size(), true)) {
        res.err_no = ENOMEM;
        res.error_message = strerror(ENOMEM);
        return res;
    }
    buf->mark_saved();
    res.ok = true;
    return res;
}

bool serialize_buffer_bytes(const TextBuffer &buf, ui::String *out) {
    if (!out) {
        return false;
    }
    out->clear();
    bool write_bom = (buf.encoding() == Encoding::Utf8Bom);
    bool crlf = (buf.eol_style() == EolStyle::CRLF);

    size_t extra = (write_bom ? 3u : 0u) + (crlf ? buf.line_count() : 0u);
    if (!out->reserve(buf.size() + extra + 1)) {
        return false;
    }
    if (write_bom) {
        const char bom[3] = {
            static_cast<char>(0xEFu),
            static_cast<char>(0xBBu),
            static_cast<char>(0xBFu),
        };
        if (!out->append(bom, 3)) {
            return false;
        }
    }

    GapBuffer::Spans sp = buf.spans();
    const char *parts[2] = {sp.first, sp.second};
    size_t lens[2] = {sp.first_len, sp.second_len};
    for (int p = 0; p < 2; p++) {
        if (!parts[p] || lens[p] == 0) {
            continue;
        }
        if (!crlf) {
            if (!out->append(parts[p], lens[p])) {
                return false;
            }
        } else {
            size_t run_start = 0;
            for (size_t i = 0; i < lens[p]; i++) {
                if (parts[p][i] == '\n') {
                    if (i > run_start && !out->append(parts[p] + run_start, i - run_start)) {
                        return false;
                    }
                    if (!out->append("\r\n", 2)) {
                        return false;
                    }
                    run_start = i + 1;
                }
            }
            if (lens[p] > run_start &&
                !out->append(parts[p] + run_start, lens[p] - run_start)) {
                return false;
            }
        }
    }
    return true;
}

FileSaveResult save_buffer_to_file(const char *path, const TextBuffer &buf) {
    FileSaveResult res;
    if (!path || !path[0]) {
        res.err_no = EINVAL;
        res.error_message = "Invalid file path";
        return res;
    }

    ui::String serialized;
    if (!serialize_buffer_bytes(buf, &serialized)) {
        res.err_no = ENOMEM;
        res.error_message = strerror(ENOMEM);
        return res;
    }

    ui::String target_path(path);
    unsigned int mode = 0644u;
    bool use_direct = false;

    struct stat lst {};
    if (lstat(path, &lst) == 0) {
        if (S_ISDIR(lst.st_mode)) {
            res.err_no = EISDIR;
            res.error_message = strerror(EISDIR);
            return res;
        }
        if (S_ISLNK(lst.st_mode)) {
            /* Preserve symlinks by atomically updating their resolved target when possible. */
            char resolved[PATH_MAX];
            if (realpath(path, resolved) != nullptr) {
                struct stat tst {};
                if (stat(resolved, &tst) == 0 && S_ISREG(tst.st_mode)) {
                    target_path = resolved;
                    mode = static_cast<unsigned int>(tst.st_mode & 07777u);
                } else {
                    use_direct = true;
                }
            } else {
                use_direct = true;
            }
        } else if (S_ISREG(lst.st_mode)) {
            mode = static_cast<unsigned int>(lst.st_mode & 07777u);
        } else {
            use_direct = true;
        }
    }

    int err_no = 0;
    bool ok = false;
    if (use_direct) {
        ok = write_direct_file(target_path.c_str(), serialized.c_str(), serialized.size(), mode,
                               &err_no);
    } else {
        ok = EditorConfig::write_file_atomic(target_path.c_str(), serialized.c_str(),
                                             serialized.size(), mode, &err_no);
        if (!ok && err_no == EXDEV) {
            ok = write_direct_file(target_path.c_str(), serialized.c_str(), serialized.size(), mode,
                                   &err_no);
        }
    }

    if (!ok) {
        res.err_no = err_no ? err_no : EIO;
        res.error_message = strerror(res.err_no);
        return res;
    }

    res.ok = true;
    res.bytes_written = serialized.size();
    capture_file_stamp(path, &res.stamp);
    return res;
}

void parse_path_line_col(const char *arg, ui::String *out_path, size_t *out_line,
                         size_t *out_col) {
    if (out_path) {
        out_path->clear();
    }
    if (out_line) {
        *out_line = 0;
    }
    if (out_col) {
        *out_col = 0;
    }
    if (!arg || !arg[0]) {
        return;
    }

    /* If the exact path with colons exists on disk, do not strip any suffix. */
    struct stat st {};
    if (stat(arg, &st) == 0) {
        if (out_path) {
            *out_path = arg;
        }
        return;
    }

    size_t len = strlen(arg);
    const char *last_colon = strrchr(arg, ':');
    if (!last_colon || last_colon == arg) {
        if (out_path) {
            *out_path = arg;
        }
        return;
    }

    size_t n1 = 0;
    size_t tail1_len = len - static_cast<size_t>((last_colon + 1) - arg);
    if (!parse_positive_size(last_colon + 1, tail1_len, &n1)) {
        if (out_path) {
            *out_path = arg;
        }
        return;
    }

    /* Check for a second ":line:col" suffix. */
    const char *prev_colon = nullptr;
    for (const char *p = last_colon; p > arg; p--) {
        if (p[-1] == ':') {
            prev_colon = p - 1;
            break;
        }
    }

    size_t n0 = 0;
    if (prev_colon && prev_colon > arg &&
        parse_positive_size(prev_colon + 1, static_cast<size_t>(last_colon - (prev_colon + 1)),
                            &n0)) {
        if (out_path) {
            out_path->assign(arg, static_cast<size_t>(prev_colon - arg));
        }
        if (out_line) {
            *out_line = n0;
        }
        if (out_col) {
            *out_col = n1;
        }
        return;
    }

    if (out_path) {
        out_path->assign(arg, static_cast<size_t>(last_colon - arg));
    }
    if (out_line) {
        *out_line = n1;
    }
}

} // namespace editor
