#include "syntax.hpp"

#include <string.h>

namespace editor {

namespace {

inline char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool ascii_ieq(const char *a, const char *b) {
    if (!a || !b) {
        return false;
    }
    while (*a && *b) {
        if (ascii_lower(*a) != ascii_lower(*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

bool slice_eq(const char *s, size_t len, const char *lit) {
    size_t l = strlen(lit);
    return len == l && memcmp(s, lit, len) == 0;
}

inline bool is_ident_start(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

inline bool is_ident_char(unsigned char c) {
    return is_ident_start(c) || (c >= '0' && c <= '9');
}

inline bool is_digit(unsigned char c) {
    return c >= '0' && c <= '9';
}

inline bool is_hex_digit(unsigned char c) {
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

inline bool is_space(char c) {
    return c == ' ' || c == '\t';
}

struct SpanEmitter {
    TokenSpan *out;
    size_t max_spans;
    size_t count;

    void emit(size_t start, size_t end, TokenKind kind) {
        if (!out || max_spans == 0 || end <= start) {
            return;
        }
        uint32_t s = static_cast<uint32_t>(start);
        uint32_t e = static_cast<uint32_t>(end);
        if (count > 0 && out[count - 1].kind == kind && out[count - 1].end == s) {
            out[count - 1].end = e;
            return;
        }
        if (count < max_spans) {
            out[count++] = TokenSpan{s, e, kind};
        } else {
            /* Overflow safety: extend the last span so no trailing bytes are ever dropped. */
            out[max_spans - 1].end = e;
        }
    }
};

bool is_cpp_keyword(const char *s, size_t len) {
    static const char *const kWords[] = {
        "alignas",   "alignof",  "auto",     "break",     "case",       "catch",
        "class",     "const",    "constexpr","const_cast","continue",   "default",
        "delete",    "do",       "else",     "enum",      "explicit",   "extern",
        "false",     "final",    "for",      "friend",    "goto",       "if",
        "inline",    "mutable",  "namespace","new",       "noexcept",   "nullptr",
        "operator",  "override", "private",  "protected", "public",     "reinterpret_cast",
        "return",    "sizeof",   "static",   "static_assert","static_cast","struct",
        "switch",    "template", "this",     "throw",     "true",       "try",
        "typedef",   "typename", "union",    "using",     "virtual",    "void",
        "volatile",  "while",
    };
    for (size_t i = 0; i < sizeof(kWords) / sizeof(kWords[0]); i++) {
        if (slice_eq(s, len, kWords[i])) {
            return true;
        }
    }
    return false;
}

bool is_cpp_type(const char *s, size_t len) {
    static const char *const kTypes[] = {
        "bool",     "char",     "double",    "float",     "int",      "long",
        "short",    "signed",   "unsigned",  "size_t",    "ssize_t",  "ptrdiff_t",
        "int8_t",   "uint8_t",  "int16_t",   "uint16_t",  "int32_t",  "uint32_t",
        "int64_t",  "uint64_t", "intptr_t",  "uintptr_t", "mode_t",   "off_t",
        "pid_t",    "uid_t",    "gid_t",     "time_t",    "FILE",
    };
    for (size_t i = 0; i < sizeof(kTypes) / sizeof(kTypes[0]); i++) {
        if (slice_eq(s, len, kTypes[i])) {
            return true;
        }
    }
    return false;
}

bool is_shell_keyword(const char *s, size_t len) {
    static const char *const kWords[] = {
        "break",  "case",  "cd",      "continue", "do",       "done",   "echo",
        "elif",   "else",  "esac",    "eval",     "exec",     "exit",   "export",
        "false",  "fi",    "for",     "function", "if",       "in",     "local",
        "printf", "read",  "readonly","return",   "set",      "shift",  "source",
        "then",   "true",  "unset",   "until",    "while",
    };
    for (size_t i = 0; i < sizeof(kWords) / sizeof(kWords[0]); i++) {
        if (slice_eq(s, len, kWords[i])) {
            return true;
        }
    }
    return false;
}

size_t scan_number_cpp(const char *line, size_t len, size_t i) {
    size_t p = i;
    if (p + 1 < len && line[p] == '0' && (line[p + 1] == 'x' || line[p + 1] == 'X')) {
        p += 2;
        while (p < len && (is_hex_digit(static_cast<unsigned char>(line[p])) || line[p] == '\'')) {
            p++;
        }
    } else if (p + 1 < len && line[p] == '0' && (line[p + 1] == 'b' || line[p + 1] == 'B')) {
        p += 2;
        while (p < len && (line[p] == '0' || line[p] == '1' || line[p] == '\'')) {
            p++;
        }
    } else {
        while (p < len && (is_digit(static_cast<unsigned char>(line[p])) || line[p] == '.')) {
            p++;
        }
        if (p < len && (line[p] == 'e' || line[p] == 'E')) {
            p++;
            if (p < len && (line[p] == '+' || line[p] == '-')) {
                p++;
            }
            while (p < len && is_digit(static_cast<unsigned char>(line[p]))) {
                p++;
            }
        }
    }
    while (p < len &&
           (line[p] == 'u' || line[p] == 'U' || line[p] == 'l' || line[p] == 'L' ||
            line[p] == 'f' || line[p] == 'F')) {
        p++;
    }
    return p;
}

size_t scan_quoted(const char *line, size_t len, size_t i, char quote, bool allow_escape) {
    size_t p = i + 1;
    while (p < len) {
        if (allow_escape && line[p] == '\\' && p + 1 < len) {
            p += 2;
            continue;
        }
        if (line[p] == quote) {
            return p + 1;
        }
        p++;
    }
    return len;
}

void lex_cpp(const char *line, size_t len, LexerState *io_state, SpanEmitter &em) {
    size_t i = 0;
    LexerState st = io_state ? *io_state : LexerState::Normal;

    if (st == LexerState::BlockComment) {
        size_t close_pos = len;
        for (size_t p = 0; p + 1 < len; p++) {
            if (line[p] == '*' && line[p + 1] == '/') {
                close_pos = p + 2;
                st = LexerState::Normal;
                break;
            }
        }
        em.emit(0, close_pos, TokenKind::Comment);
        i = close_pos;
    }

    /* Check for preprocessor directive at start of normal line. */
    if (st == LexerState::Normal && i == 0) {
        size_t ws = 0;
        while (ws < len && is_space(line[ws])) {
            ws++;
        }
        if (ws < len && line[ws] == '#') {
            if (ws > 0) {
                em.emit(0, ws, TokenKind::Normal);
            }
            size_t d_end = ws + 1;
            while (d_end < len && is_space(line[d_end])) {
                d_end++;
            }
            while (d_end < len && is_ident_char(static_cast<unsigned char>(line[d_end]))) {
                d_end++;
            }
            em.emit(ws, d_end, TokenKind::Preprocessor);
            i = d_end;
            /* Handle <header.h> right after #include. */
            size_t k = i;
            while (k < len && is_space(line[k])) {
                k++;
            }
            if (k < len && line[k] == '<') {
                size_t gt = k + 1;
                while (gt < len && line[gt] != '>') {
                    gt++;
                }
                if (gt < len && line[gt] == '>') {
                    if (k > i) {
                        em.emit(i, k, TokenKind::Normal);
                    }
                    em.emit(k, gt + 1, TokenKind::String);
                    i = gt + 1;
                }
            }
        }
    }

    while (i < len) {
        char c = line[i];
        if (c == '/' && i + 1 < len && line[i + 1] == '/') {
            em.emit(i, len, TokenKind::Comment);
            break;
        }
        if (c == '/' && i + 1 < len && line[i + 1] == '*') {
            size_t close_pos = len;
            st = LexerState::BlockComment;
            for (size_t p = i + 2; p + 1 < len; p++) {
                if (line[p] == '*' && line[p + 1] == '/') {
                    close_pos = p + 2;
                    st = LexerState::Normal;
                    break;
                }
            }
            em.emit(i, close_pos, TokenKind::Comment);
            i = close_pos;
            continue;
        }
        if (c == '"' || c == '\'') {
            size_t end = scan_quoted(line, len, i, c, true);
            em.emit(i, end, TokenKind::String);
            i = end;
            continue;
        }
        if (is_digit(static_cast<unsigned char>(c)) &&
            (i == 0 || !is_ident_char(static_cast<unsigned char>(line[i - 1])))) {
            size_t end = scan_number_cpp(line, len, i);
            em.emit(i, end, TokenKind::Number);
            i = end;
            continue;
        }
        if (is_ident_start(static_cast<unsigned char>(c))) {
            size_t end = i + 1;
            while (end < len && is_ident_char(static_cast<unsigned char>(line[end]))) {
                end++;
            }
            TokenKind tk = TokenKind::Normal;
            if (is_cpp_keyword(line + i, end - i)) {
                tk = TokenKind::Keyword;
            } else if (is_cpp_type(line + i, end - i)) {
                tk = TokenKind::Type;
            }
            em.emit(i, end, tk);
            i = end;
            continue;
        }
        em.emit(i, i + 1, TokenKind::Normal);
        i++;
    }

    if (io_state) {
        *io_state = st;
    }
}

void lex_shell(const char *line, size_t len, SpanEmitter &em) {
    if (len >= 2 && line[0] == '#' && line[1] == '!') {
        em.emit(0, len, TokenKind::Preprocessor);
        return;
    }
    size_t i = 0;
    while (i < len) {
        char c = line[i];
        if (c == '#' && (i == 0 || is_space(line[i - 1]) || line[i - 1] == ';')) {
            em.emit(i, len, TokenKind::Comment);
            return;
        }
        if (c == '\'' || c == '"') {
            size_t end = scan_quoted(line, len, i, c, c == '"');
            em.emit(i, end, TokenKind::String);
            i = end;
            continue;
        }
        if (c == '$' && i + 1 < len) {
            size_t end = i + 1;
            if (line[end] == '{') {
                end++;
                while (end < len && line[end] != '}') {
                    end++;
                }
                if (end < len && line[end] == '}') {
                    end++;
                }
            } else if (is_ident_start(static_cast<unsigned char>(line[end]))) {
                while (end < len && is_ident_char(static_cast<unsigned char>(line[end]))) {
                    end++;
                }
            } else {
                end++;
            }
            em.emit(i, end, TokenKind::Heading);
            i = end;
            continue;
        }
        if (is_digit(static_cast<unsigned char>(c)) &&
            (i == 0 || !is_ident_char(static_cast<unsigned char>(line[i - 1])))) {
            size_t end = i + 1;
            while (end < len && is_digit(static_cast<unsigned char>(line[end]))) {
                end++;
            }
            em.emit(i, end, TokenKind::Number);
            i = end;
            continue;
        }
        if (is_ident_start(static_cast<unsigned char>(c))) {
            size_t end = i + 1;
            while (end < len && is_ident_char(static_cast<unsigned char>(line[end]))) {
                end++;
            }
            TokenKind tk = is_shell_keyword(line + i, end - i) ? TokenKind::Keyword
                                                               : TokenKind::Normal;
            em.emit(i, end, tk);
            i = end;
            continue;
        }
        em.emit(i, i + 1, TokenKind::Normal);
        i++;
    }
}

void lex_ini(const char *line, size_t len, SpanEmitter &em) {
    size_t ws = 0;
    while (ws < len && is_space(line[ws])) {
        ws++;
    }
    if (ws >= len) {
        em.emit(0, len, TokenKind::Normal);
        return;
    }
    if (line[ws] == '#' || line[ws] == ';') {
        em.emit(0, len, TokenKind::Comment);
        return;
    }
    if (line[ws] == '[') {
        em.emit(0, ws, TokenKind::Normal);
        em.emit(ws, len, TokenKind::Heading);
        return;
    }

    const char *eq = static_cast<const char *>(memchr(line + ws, '=', len - ws));
    if (!eq) {
        em.emit(0, len, TokenKind::Normal);
        return;
    }
    size_t eq_pos = static_cast<size_t>(eq - line);
    size_t key_end = eq_pos;
    while (key_end > ws && is_space(line[key_end - 1])) {
        key_end--;
    }
    em.emit(0, ws, TokenKind::Normal);
    em.emit(ws, key_end, TokenKind::Keyword);
    em.emit(key_end, eq_pos, TokenKind::Normal);
    em.emit(eq_pos, eq_pos + 1, TokenKind::Operator);

    size_t val_s = eq_pos + 1;
    while (val_s < len && is_space(line[val_s])) {
        val_s++;
    }
    em.emit(eq_pos + 1, val_s, TokenKind::Normal);
    if (val_s >= len) {
        return;
    }
    size_t val_e = len;
    while (val_e > val_s && is_space(line[val_e - 1])) {
        val_e--;
    }

    const char *vp = line + val_s;
    size_t vlen = val_e - val_s;
    if (slice_eq(vp, vlen, "true") || slice_eq(vp, vlen, "false") || slice_eq(vp, vlen, "yes") ||
        slice_eq(vp, vlen, "no")) {
        em.emit(val_s, val_e, TokenKind::Type);
        em.emit(val_e, len, TokenKind::Normal);
        return;
    }
    bool all_num = (vlen > 0);
    for (size_t k = 0; k < vlen; k++) {
        char ch = vp[k];
        if (!is_digit(static_cast<unsigned char>(ch)) && !(k == 0 && ch == '-') && ch != '.') {
            all_num = false;
            break;
        }
    }
    if (all_num) {
        em.emit(val_s, val_e, TokenKind::Number);
        em.emit(val_e, len, TokenKind::Normal);
        return;
    }

    /* Highlight quoted strings or {0} placeholders inside values. */
    size_t i = val_s;
    while (i < len) {
        if (line[i] == '"' || line[i] == '\'') {
            size_t end = scan_quoted(line, len, i, line[i], true);
            em.emit(i, end, TokenKind::String);
            i = end;
        } else if (line[i] == '{' && i + 2 < len && is_digit(static_cast<unsigned char>(line[i + 1])) &&
                   line[i + 2] == '}') {
            em.emit(i, i + 3, TokenKind::Type);
            i += 3;
        } else {
            em.emit(i, i + 1, TokenKind::Normal);
            i++;
        }
    }
}

void lex_markdown(const char *line, size_t len, LexerState *io_state, SpanEmitter &em) {
    LexerState st = io_state ? *io_state : LexerState::Normal;
    size_t ws = 0;
    while (ws < len && is_space(line[ws])) {
        ws++;
    }
    if (ws + 3 <= len && line[ws] == '`' && line[ws + 1] == '`' && line[ws + 2] == '`') {
        st = (st == LexerState::CodeFence) ? LexerState::Normal : LexerState::CodeFence;
        em.emit(0, len, TokenKind::Preprocessor);
        if (io_state) {
            *io_state = st;
        }
        return;
    }
    if (st == LexerState::CodeFence) {
        em.emit(0, len, TokenKind::String);
        if (io_state) {
            *io_state = st;
        }
        return;
    }
    if (ws < len && line[ws] == '#') {
        em.emit(0, len, TokenKind::Heading);
        return;
    }
    if (ws < len && line[ws] == '>') {
        em.emit(0, len, TokenKind::Comment);
        return;
    }

    size_t i = 0;
    if (ws + 1 < len && (line[ws] == '-' || line[ws] == '*' || line[ws] == '+') &&
        line[ws + 1] == ' ') {
        em.emit(0, ws, TokenKind::Normal);
        em.emit(ws, ws + 1, TokenKind::Operator);
        i = ws + 1;
    }

    while (i < len) {
        if (line[i] == '`') {
            size_t end = scan_quoted(line, len, i, '`', false);
            em.emit(i, end, TokenKind::String);
            i = end;
            continue;
        }
        if (line[i] == '*' && i + 1 < len && line[i + 1] == '*') {
            size_t p = i + 2;
            while (p + 1 < len && !(line[p] == '*' && line[p + 1] == '*')) {
                p++;
            }
            if (p + 1 < len) {
                em.emit(i, p + 2, TokenKind::Keyword);
                i = p + 2;
                continue;
            }
        }
        if (line[i] == '[') {
            size_t close_b = i + 1;
            while (close_b < len && line[close_b] != ']') {
                close_b++;
            }
            if (close_b + 1 < len && line[close_b] == ']' && line[close_b + 1] == '(') {
                size_t close_p = close_b + 2;
                while (close_p < len && line[close_p] != ')') {
                    close_p++;
                }
                if (close_p < len && line[close_p] == ')') {
                    em.emit(i, close_b + 1, TokenKind::Heading);
                    em.emit(close_b + 1, close_p + 1, TokenKind::Type);
                    i = close_p + 1;
                    continue;
                }
            }
        }
        em.emit(i, i + 1, TokenKind::Normal);
        i++;
    }
}

void lex_json(const char *line, size_t len, SpanEmitter &em) {
    size_t i = 0;
    while (i < len) {
        char c = line[i];
        if (c == '/' && i + 1 < len && line[i + 1] == '/') {
            em.emit(i, len, TokenKind::Comment);
            return;
        }
        if (c == '"') {
            size_t end = scan_quoted(line, len, i, '"', true);
            size_t k = end;
            while (k < len && is_space(line[k])) {
                k++;
            }
            TokenKind tk = (k < len && line[k] == ':') ? TokenKind::Heading : TokenKind::String;
            em.emit(i, end, tk);
            i = end;
            continue;
        }
        if (is_digit(static_cast<unsigned char>(c)) ||
            (c == '-' && i + 1 < len && is_digit(static_cast<unsigned char>(line[i + 1])))) {
            size_t end = i + 1;
            while (end < len && (is_digit(static_cast<unsigned char>(line[end])) ||
                                 line[end] == '.' || line[end] == 'e' || line[end] == 'E' ||
                                 line[end] == '+' || line[end] == '-')) {
                end++;
            }
            em.emit(i, end, TokenKind::Number);
            i = end;
            continue;
        }
        if (is_ident_start(static_cast<unsigned char>(c))) {
            size_t end = i + 1;
            while (end < len && is_ident_char(static_cast<unsigned char>(line[end]))) {
                end++;
            }
            bool kw = slice_eq(line + i, end - i, "true") || slice_eq(line + i, end - i, "false") ||
                      slice_eq(line + i, end - i, "null");
            em.emit(i, end, kw ? TokenKind::Keyword : TokenKind::Normal);
            i = end;
            continue;
        }
        em.emit(i, i + 1, TokenKind::Normal);
        i++;
    }
}

} // namespace

SyntaxMode detect_syntax_mode(const char *path, const char *first_line) {
    if (path && path[0]) {
        const char *slash = strrchr(path, '/');
        const char *base = slash ? (slash + 1) : path;

        if (ascii_ieq(base, "Makefile") || ascii_ieq(base, "GNUmakefile") ||
            ascii_ieq(base, ".bashrc") || ascii_ieq(base, ".profile") ||
            ascii_ieq(base, "profile")) {
            return SyntaxMode::Shell;
        }
        if (ascii_ieq(base, "fstab") || ascii_ieq(base, "hosts") ||
            ascii_ieq(base, "hostname")) {
            return SyntaxMode::Ini;
        }

        const char *dot = strrchr(base, '.');
        if (dot && dot[1] != '\0') {
            const char *ext = dot + 1;
            if (ascii_ieq(ext, "c") || ascii_ieq(ext, "h") || ascii_ieq(ext, "cc") ||
                ascii_ieq(ext, "cpp") || ascii_ieq(ext, "cxx") || ascii_ieq(ext, "hh") ||
                ascii_ieq(ext, "hpp") || ascii_ieq(ext, "hxx")) {
                return SyntaxMode::Cpp;
            }
            if (ascii_ieq(ext, "sh") || ascii_ieq(ext, "bash") || ascii_ieq(ext, "zsh") ||
                ascii_ieq(ext, "mk")) {
                return SyntaxMode::Shell;
            }
            if (ascii_ieq(ext, "ini") || ascii_ieq(ext, "conf") || ascii_ieq(ext, "cfg") ||
                ascii_ieq(ext, "app") || ascii_ieq(ext, "lang") || ascii_ieq(ext, "toml") ||
                ascii_ieq(ext, "rules") || ascii_ieq(ext, "service")) {
                return SyntaxMode::Ini;
            }
            if (ascii_ieq(ext, "md") || ascii_ieq(ext, "markdown")) {
                return SyntaxMode::Markdown;
            }
            if (ascii_ieq(ext, "json") || ascii_ieq(ext, "jsonc")) {
                return SyntaxMode::Json;
            }
        }
    }

    if (first_line && first_line[0] == '#' && first_line[1] == '!') {
        if (strstr(first_line, "sh") != nullptr) {
            return SyntaxMode::Shell;
        }
    }
    return SyntaxMode::Plain;
}

const char *syntax_mode_i18n_key(SyntaxMode mode) {
    switch (mode) {
    case SyntaxMode::Cpp:
        return "editor.status.mode_cpp";
    case SyntaxMode::Shell:
        return "editor.status.mode_shell";
    case SyntaxMode::Ini:
        return "editor.status.mode_ini";
    case SyntaxMode::Markdown:
        return "editor.status.mode_markdown";
    case SyntaxMode::Json:
        return "editor.status.mode_json";
    case SyntaxMode::Plain:
    default:
        return "editor.status.mode_plain";
    }
}

SyntaxMode next_syntax_mode(SyntaxMode mode) {
    uint8_t next = (static_cast<uint8_t>(mode) + 1u) % 6u;
    return static_cast<SyntaxMode>(next);
}

gfx::Color syntax_token_color(TokenKind kind, const ui::ThemeTokens &theme) {
    if (kind == TokenKind::Normal) {
        return theme.text_primary;
    }

    if (theme.mode == ui::ThemeMode::HighContrast) {
        switch (kind) {
        case TokenKind::Comment:
            return gfx::Color::rgb(63, 242, 63);
        case TokenKind::String:
            return gfx::Color::rgb(255, 216, 102);
        case TokenKind::Number:
            return gfx::Color::rgb(124, 232, 255);
        case TokenKind::Keyword:
            return gfx::Color::rgb(86, 212, 255);
        case TokenKind::Type:
            return gfx::Color::rgb(114, 245, 200);
        case TokenKind::Preprocessor:
            return gfx::Color::rgb(255, 150, 245);
        case TokenKind::Heading:
            return gfx::Color::rgb(255, 232, 77);
        case TokenKind::Operator:
        case TokenKind::Normal:
        default:
            return theme.text_primary;
        }
    }

    if (theme.mode == ui::ThemeMode::Dark) {
        switch (kind) {
        case TokenKind::Comment:
            return gfx::Color::rgb(106, 153, 85);
        case TokenKind::String:
            return gfx::Color::rgb(206, 145, 120);
        case TokenKind::Number:
            return gfx::Color::rgb(181, 206, 168);
        case TokenKind::Keyword:
            return gfx::Color::rgb(86, 156, 214);
        case TokenKind::Type:
            return gfx::Color::rgb(78, 201, 176);
        case TokenKind::Preprocessor:
            return gfx::Color::rgb(197, 134, 192);
        case TokenKind::Heading:
            return gfx::Color::rgb(156, 220, 254);
        case TokenKind::Operator:
            return gfx::Color::rgb(212, 212, 212);
        case TokenKind::Normal:
        default:
            return theme.text_primary;
        }
    }

    /* Light theme palette (>= 4.5:1 WCAG AA contrast on #FFFFFF). */
    switch (kind) {
    case TokenKind::Comment:
        return gfx::Color::rgb(0, 112, 32);
    case TokenKind::String:
        return gfx::Color::rgb(163, 21, 21);
    case TokenKind::Number:
        return gfx::Color::rgb(9, 105, 88);
    case TokenKind::Keyword:
        return gfx::Color::rgb(0, 56, 168);
    case TokenKind::Type:
        return gfx::Color::rgb(30, 107, 123);
    case TokenKind::Preprocessor:
        return gfx::Color::rgb(122, 40, 138);
    case TokenKind::Heading:
        return gfx::Color::rgb(0, 80, 160);
    case TokenKind::Operator:
        return gfx::Color::rgb(82, 82, 82);
    case TokenKind::Normal:
    default:
        return theme.text_primary;
    }
}

LexerState scan_line_end_state(SyntaxMode mode, const char *line, size_t len,
                               LexerState start_state) {
    if (!line || len == 0) {
        return start_state;
    }
    if (mode == SyntaxMode::Markdown) {
        size_t ws = 0;
        while (ws < len && is_space(line[ws])) {
            ws++;
        }
        if (ws + 3 <= len && line[ws] == '`' && line[ws + 1] == '`' && line[ws + 2] == '`') {
            return (start_state == LexerState::CodeFence) ? LexerState::Normal
                                                          : LexerState::CodeFence;
        }
        return start_state;
    }
    if (mode != SyntaxMode::Cpp) {
        return LexerState::Normal;
    }

    LexerState st = start_state;
    size_t i = 0;
    while (i < len) {
        if (st == LexerState::BlockComment) {
            if (line[i] == '*' && i + 1 < len && line[i + 1] == '/') {
                st = LexerState::Normal;
                i += 2;
            } else {
                i++;
            }
            continue;
        }
        if (line[i] == '/' && i + 1 < len && line[i + 1] == '/') {
            break;
        }
        if (line[i] == '/' && i + 1 < len && line[i + 1] == '*') {
            st = LexerState::BlockComment;
            i += 2;
            continue;
        }
        if (line[i] == '"' || line[i] == '\'') {
            i = scan_quoted(line, len, i, line[i], true);
            continue;
        }
        i++;
    }
    return st;
}

size_t tokenize_line(SyntaxMode mode, const char *line, size_t len, LexerState *io_state,
                     TokenSpan *out_spans, size_t max_spans) {
    SpanEmitter em{out_spans, max_spans, 0};
    if (!line || len == 0) {
        return 0;
    }
    switch (mode) {
    case SyntaxMode::Cpp:
        lex_cpp(line, len, io_state, em);
        break;
    case SyntaxMode::Shell:
        if (io_state) *io_state = LexerState::Normal;
        lex_shell(line, len, em);
        break;
    case SyntaxMode::Ini:
        if (io_state) *io_state = LexerState::Normal;
        lex_ini(line, len, em);
        break;
    case SyntaxMode::Markdown:
        lex_markdown(line, len, io_state, em);
        break;
    case SyntaxMode::Json:
        if (io_state) *io_state = LexerState::Normal;
        lex_json(line, len, em);
        break;
    case SyntaxMode::Plain:
    default:
        if (io_state) *io_state = LexerState::Normal;
        em.emit(0, len, TokenKind::Normal);
        break;
    }
    return em.count;
}

} // namespace editor
