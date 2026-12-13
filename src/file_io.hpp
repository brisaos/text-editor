#ifndef BRISA_EDITOR_FILE_IO_HPP
#define BRISA_EDITOR_FILE_IO_HPP

#include "base.hpp"
#include "buffer.hpp"

#include <stddef.h>
#include <stdint.h>

namespace editor {

/* Snapshot of stat metadata used to detect external modifications on disk without polling. */
struct FileStamp {
    bool valid = false;
    uint64_t dev = 0;
    uint64_t ino = 0;
    uint64_t size = 0;
    int64_t mtime_sec = 0;
    int64_t mtime_nsec = 0;
};

enum class DiskChangeState : uint8_t {
    Unchanged = 0,
    Modified = 1,
    Deleted = 2,
    Unreadable = 3,
};

struct FileLoadResult {
    bool ok = false;
    bool not_found = false;
    bool is_directory = false;
    bool is_binary = false;
    bool had_invalid_utf8 = false;
    bool truncated = false;
    Encoding encoding = Encoding::Utf8;
    EolStyle eol_style = EolStyle::LF;
    int err_no = 0;
    ui::String error_message;
    FileStamp stamp;
};

struct FileSaveResult {
    bool ok = false;
    size_t bytes_written = 0;
    int err_no = 0;
    ui::String error_message;
    FileStamp stamp;
};

/* Safety upper bound for loading files into memory (32 MiB). */
constexpr size_t MAX_EDITOR_FILE_BYTES = 32u * 1024u * 1024u;

/* Captures stat metadata for path into out. Returns false if stat fails. */
bool capture_file_stamp(const char *path, FileStamp *out);

/* Compares current on-disk stat metadata against a previously captured FileStamp. */
DiskChangeState check_external_change(const char *path, const FileStamp &known);

/* Loads path into buf with UTF-8/BOM/Latin-1/binary detection and LF/CRLF normalization. */
FileLoadResult load_file_into_buffer(const char *path, TextBuffer *buf,
                                     size_t max_bytes = MAX_EDITOR_FILE_BYTES);

/* Serializes buf according to its Encoding (UTF-8 / UTF-8 BOM) and EolStyle (LF / CRLF). */
bool serialize_buffer_bytes(const TextBuffer &buf, ui::String *out);

/* Atomically saves buf to path preserving permissions (and following existing symlinks). */
FileSaveResult save_buffer_to_file(const char *path, const TextBuffer &buf);

/* Parses "path[:line[:col]]" (1-based) when the literal path with colons does not exist. */
void parse_path_line_col(const char *arg, ui::String *out_path, size_t *out_line,
                         size_t *out_col);

} // namespace editor

#endif
