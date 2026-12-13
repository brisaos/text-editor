#ifndef BRISA_EDITOR_SYNTAX_HPP
#define BRISA_EDITOR_SYNTAX_HPP

#include "canvas.hpp"
#include "theme.hpp"

#include <stddef.h>
#include <stdint.h>

namespace editor {

enum class SyntaxMode : uint8_t {
    Plain = 0,
    Cpp = 1,
    Shell = 2,
    Ini = 3,
    Markdown = 4,
    Json = 5,
};

enum class TokenKind : uint8_t {
    Normal = 0,
    Comment = 1,
    String = 2,
    Number = 3,
    Keyword = 4,
    Type = 5,
    Preprocessor = 6,
    Heading = 7,
    Operator = 8,
};

enum class LexerState : uint8_t {
    Normal = 0,
    BlockComment = 1, /* C/C++ multi-line block comment */
    CodeFence = 2,    /* Markdown fenced ``` code block */
};

struct TokenSpan {
    uint32_t start = 0;
    uint32_t end = 0;
    TokenKind kind = TokenKind::Normal;
};

/* Detects syntax mode from file path/extension and optional first line (shebang). */
SyntaxMode detect_syntax_mode(const char *path, const char *first_line = nullptr);

/* Returns the i18n key for the status bar label (e.g. "editor.status.mode_cpp"). */
const char *syntax_mode_i18n_key(SyntaxMode mode);

/* Cycles to the next syntax mode (for interactive status-bar switching). */
SyntaxMode next_syntax_mode(SyntaxMode mode);

/* Returns a WCAG-tuned token color for Light, Dark, and High Contrast themes. */
gfx::Color syntax_token_color(TokenKind kind, const ui::ThemeTokens &theme);

/* Computes the carry-over LexerState after scanning one logical line (zero allocation). */
LexerState scan_line_end_state(SyntaxMode mode, const char *line, size_t len,
                               LexerState start_state);

/* Zero-allocation single-line tokenizer writing spans covering [0, len) into out_spans.
 * Adjacent spans of identical TokenKind are coalesced. Updates *io_state for the next line.
 */
size_t tokenize_line(SyntaxMode mode, const char *line, size_t len, LexerState *io_state,
                     TokenSpan *out_spans, size_t max_spans);

} // namespace editor

#endif
