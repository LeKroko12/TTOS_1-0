/*
 * TT-UI built-in syntax highlighter (spec rev 10 §7.26 no. 8).
 * Rules taken verbatim from the former kernel/apps/code/code_app.cpp
 * (highlight_line_impl), producing TTUI_HL_* token classes per byte.
 */
#include "tt_ui.h"
#include <string.h>

static bool hl_is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool hl_is_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool hl_is_alnum(char c) {
    return hl_is_alpha(c) || hl_is_digit(c);
}

static bool hl_word_in_list(const char* word, size_t wlen,
                            const char* const* list, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        size_t kwlen = strlen(list[i]);
        if (kwlen != wlen) {
            continue;
        }
        if (memcmp(word, list[i], wlen) == 0) {
            return true;
        }
    }
    return false;
}

static const char* const PY_KEYWORDS[] = {
    "False", "None", "True", "and", "as", "async", "await", "break",
    "class", "continue", "def", "elif", "else", "except", "finally",
    "for", "from", "if", "import", "in", "is", "lambda", "not", "or",
    "pass", "print", "raise", "return", "try", "while", "with", "yield",
};

static const char* const JS_KEYWORDS[] = {
    "abstract", "as", "async", "await", "break", "case", "catch", "class",
    "const", "continue", "declare", "default", "else", "enum", "export",
    "extends", "false", "finally", "for", "from", "function", "if",
    "implements", "import", "interface", "keyof", "let", "namespace",
    "new", "null", "private", "protected", "public", "readonly", "return",
    "satisfies", "switch", "this", "throw", "true", "try", "type",
    "typeof", "undefined", "var", "while",
};

static const char* const C_KEYWORDS[] = {
    "auto", "bool", "break", "case", "char", "class", "const",
    "continue", "default", "do", "double", "else", "enum", "extern",
    "false", "float", "for", "if", "inline", "int", "int32_t",
    "int64_t", "long", "namespace", "nullptr", "NULL", "override",
    "private", "protected", "public", "return", "short", "signed",
    "size_t", "sizeof", "static", "struct", "switch", "true",
    "typedef", "uint16_t", "uint32_t", "uint64_t", "uint8_t", "union",
    "unsigned", "using", "virtual", "void", "volatile", "while",
};

static const char* const RS_KEYWORDS[] = {
    "Err", "None", "Ok", "Self", "Some", "as", "bool", "break",
    "const", "continue", "crate", "else", "enum", "extern", "false",
    "fn", "for", "i32", "i64", "if", "impl", "in", "let", "loop",
    "match", "mod", "mut", "pub", "return", "self", "static",
    "struct", "trait", "true", "type", "u16", "u32", "u64", "u8",
    "unsafe", "use", "usize", "where", "while",
};

static const char* const TTSH_KEYWORDS[] = {
    "caps", "cat", "cd", "clear", "cp", "date", "echo", "exit",
    "help", "history", "kill", "lock", "ls", "mkdir", "mv", "open",
    "ps", "pwd", "rm", "run", "sha256", "stat", "sysinfo", "theme",
    "touch",
};

int64_t ttui_highlight_line(uint32_t lang, const char* line, size_t len, uint8_t* classes) {
    if (!classes || len == 0) {
        return 0;
    }

    for (size_t i = 0; i < len; ++i) {
        classes[i] = TTUI_HL_TEXT;
    }

    if (!line || lang < TTUI_LANG_PY || lang > TTUI_LANG_TTSH) {
        return 0;
    }

    bool hash_comment  = (lang == TTUI_LANG_PY || lang == TTUI_LANG_TTSH);
    bool slash_comment = (lang == TTUI_LANG_JS || lang == TTUI_LANG_C || lang == TTUI_LANG_RS);

    size_t i = 0;
    while (i < len) {
        char c = line[i];

        if (hash_comment && c == '#') {
            for (size_t j = i; j < len; ++j) classes[j] = TTUI_HL_COMMENT;
            break;
        }
        if (slash_comment && c == '/' && i + 1 < len && line[i + 1] == '/') {
            for (size_t j = i; j < len; ++j) classes[j] = TTUI_HL_COMMENT;
            break;
        }
        if (lang == TTUI_LANG_C && c == '#') {
            size_t j = i + 1;
            while (j < len && hl_is_alpha(line[j])) ++j;
            for (size_t k = i; k < j; ++k) classes[k] = TTUI_HL_PREPROC;
            i = j;
            continue;
        }
        if (c == '"' || c == '\'') {
            /* In Rust, only treat '\'' as a char literal if a closing quote follows soon */
            if (lang == TTUI_LANG_RS && c == '\'') {
                size_t close = 0;
                for (size_t j = i + 1; j < len && j <= i + 4; ++j) {
                    if (line[j] == '\\') {
                        ++j;
                        continue;
                    }
                    if (line[j] == '\'') {
                        close = j;
                        break;
                    }
                }
                if (close == 0) {
                    ++i;
                    continue;
                }
            }
            char q = c;
            classes[i++] = TTUI_HL_STRING;
            while (i < len) {
                classes[i] = TTUI_HL_STRING;
                if (line[i] == '\\' && i + 1 < len) {
                    ++i;
                    classes[i++] = TTUI_HL_STRING;
                    continue;
                }
                if (line[i] == q) {
                    ++i;
                    break;
                }
                ++i;
            }
            continue;
        }
        if (hl_is_digit(c)) {
            size_t j = i;
            if (c == '0' && j + 1 < len && (line[j + 1] == 'x' || line[j + 1] == 'X')) {
                j += 2;
                while (j < len && (hl_is_digit(line[j]) ||
                       (line[j] >= 'a' && line[j] <= 'f') ||
                       (line[j] >= 'A' && line[j] <= 'F') || line[j] == '_')) {
                    ++j;
                }
            } else {
                while (j < len && (hl_is_digit(line[j]) || line[j] == '_')) {
                    ++j;
                }
            }
            for (size_t k = i; k < j; ++k) classes[k] = TTUI_HL_NUMBER;
            i = j;
            continue;
        }
        if (hl_is_alpha(c)) {
            size_t j = i + 1;
            while (j < len && hl_is_alnum(line[j])) {
                ++j;
            }
            size_t wlen = j - i;
            bool is_kw = false;
            switch (lang) {
                case TTUI_LANG_PY:
                    is_kw = hl_word_in_list(line + i, wlen, PY_KEYWORDS,
                                            sizeof(PY_KEYWORDS) / sizeof(PY_KEYWORDS[0]));
                    break;
                case TTUI_LANG_JS:
                    is_kw = hl_word_in_list(line + i, wlen, JS_KEYWORDS,
                                            sizeof(JS_KEYWORDS) / sizeof(JS_KEYWORDS[0]));
                    break;
                case TTUI_LANG_C:
                    is_kw = hl_word_in_list(line + i, wlen, C_KEYWORDS,
                                            sizeof(C_KEYWORDS) / sizeof(C_KEYWORDS[0]));
                    break;
                case TTUI_LANG_RS:
                    is_kw = hl_word_in_list(line + i, wlen, RS_KEYWORDS,
                                            sizeof(RS_KEYWORDS) / sizeof(RS_KEYWORDS[0]));
                    break;
                case TTUI_LANG_TTSH:
                    is_kw = hl_word_in_list(line + i, wlen, TTSH_KEYWORDS,
                                            sizeof(TTSH_KEYWORDS) / sizeof(TTSH_KEYWORDS[0]));
                    break;
                default:
                    break;
            }
            if (is_kw) {
                for (size_t k = i; k < j; ++k) classes[k] = TTUI_HL_KEYWORD;
            }
            i = j;
            continue;
        }
        ++i;
    }

    return 0;
}
