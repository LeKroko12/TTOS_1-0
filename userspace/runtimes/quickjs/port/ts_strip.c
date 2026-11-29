/*
 * TTOS 1.0 - TypeScript type stripper (spec rev 5 section 7.10)
 *
 * Pure C11, depends only on <stddef.h>, <stdint.h>, <string.h> and "ts_strip.h".
 * O(n), zero heap allocation, stack <= 4 KiB, max nesting depth 64.
 * Replaces every TypeScript-only byte with ' ' while preserving CR/LF and exact length.
 */

#include "ts_strip.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define TS_MAX_DEPTH 64U

/* Static German ASCII error strings (spec section 7.10.5) */
static const char ERR_ENUM[]       = "enum wird nicht unterstuetzt";
static const char ERR_NAMESPACE[]  = "namespace wird nicht unterstuetzt";
static const char ERR_PARAM_PROP[] = "Parameter-Property wird nicht unterstuetzt";
static const char ERR_DECORATOR[]  = "Decorator wird nicht unterstuetzt";
static const char ERR_ANGLE_CAST[] = "Typ-Assertion <T>x wird nicht unterstuetzt, as verwenden";
static const char ERR_IMP_EXP_EQ[] = "import/export = wird nicht unterstuetzt";
static const char ERR_JSX[]        = "JSX wird nicht unterstuetzt";
static const char ERR_BAD_TYPE[]   = "unvollstaendiger Typ";
static const char ERR_TOO_DEEP[]   = "Verschachtelung zu tief";

/* Token kinds */
typedef enum {
    TOK_EOF = 0,
    TOK_IDENT,
    TOK_PRIV_IDENT,
    TOK_NUMBER,
    TOK_STRING,
    TOK_REGEX,
    TOK_TMPL_NO_SUB,
    TOK_TMPL_HEAD,
    TOK_TMPL_MID,
    TOK_TMPL_TAIL,
    TOK_LPAREN,      /* ( */
    TOK_RPAREN,      /* ) */
    TOK_LBRACKET,    /* [ */
    TOK_RBRACKET,    /* ] */
    TOK_LBRACE,      /* { */
    TOK_RBRACE,      /* } */
    TOK_DOT,         /* . */
    TOK_ELLIPSIS,    /* ... */
    TOK_QDOT,        /* ?. */
    TOK_SEMI,        /* ; */
    TOK_COMMA,       /* , */
    TOK_COLON,       /* : */
    TOK_QUESTION,    /* ? */
    TOK_QQ,          /* ?? */
    TOK_ARROW,       /* => */
    TOK_EQ,          /* = */
    TOK_LT,          /* < */
    TOK_GT,          /* > */
    TOK_BANG,        /* ! */
    TOK_PIPE,        /* | */
    TOK_AMP,         /* & */
    TOK_OR_OR,       /* || */
    TOK_AND_AND,     /* && */
    TOK_STAR,        /* * */
    TOK_SLASH,       /* / */
    TOK_PLUS,        /* + */
    TOK_MINUS,       /* - */
    TOK_INCDEC,      /* ++ -- */
    TOK_AT,          /* @ */
    TOK_OP           /* other operators: == != === !== <= >= << >> >>> += etc. */
} TokKind;

typedef struct {
    TokKind  kind;
    size_t   start;
    size_t   end;
    uint8_t  newline_before;
} Tok;

/* Brace / nesting context kinds */
typedef enum {
    CTX_TOP = 0,
    CTX_BLOCK,
    CTX_OBJ,
    CTX_CLASS,
    CTX_SWITCH,
    CTX_PAREN,
    CTX_PARAMS,
    CTX_BRACKET,
    CTX_TMPL_EXPR
} CtxKind;

/* Variable declaration tracking */
typedef enum {
    DECL_NONE = 0,
    DECL_BINDING,
    DECL_AFTER_BINDING,
    DECL_INIT
} DeclState;

/* Frame flags */
#define FL_IN_CASE          (1U << 0)
#define FL_OBJ_EXPECT_KEY   (1U << 1)
#define FL_CONTROL_PAREN    (1U << 2)
#define FL_IS_CTOR          (1U << 3)
#define FL_CAN_OVERLOAD     (1U << 4)
#define FL_DECLARE_ABSTRACT (1U << 5)
#define FL_IN_FIELD_INIT    (1U << 6)
#define FL_PARAM_START      (1U << 7)

/* Secondary frame flags */
#define FL2_FIRST_PARAM     (1U << 0)
#define FL2_AFTER_NEW       (1U << 1)
#define FL2_AFTER_EXTENDS   (1U << 2)
#define FL2_CLASS_HDR       (1U << 3)
#define FL2_CLASS_MEM_START (1U << 4)
#define FL2_OBJ_METHOD_KEY  (1U << 5)
#define FL2_EXPR_BLOCK      (1U << 6)
#define FL2_FOR_PAREN       (1U << 7)

/* Extra per-frame paren subtypes */
#define PTYPE_NORMAL        0U
#define PTYPE_SWITCH        1U
#define PTYPE_CATCH         2U

typedef struct {
    uint8_t  kind;
    uint8_t  decl_state;
    uint8_t  flags;
    uint8_t  flags2;
    uint8_t  ternary_depth;
    uint8_t  ptype;
    uint8_t  pad[2];
    uint32_t span_start;
} Frame;

typedef struct {
    const char*       src;
    size_t            len;
    char*             out;
    ts_strip_error_t* err;
    int               failed;
    size_t            pos;
    uint8_t           can_start_regex;
    uint8_t           prev_ended_expr;
    uint8_t           stmt_start;
    uint8_t           after_dot;
    uint8_t           expect_fn_body;
    uint8_t           expect_class_body;
    uint8_t           expect_switch_body;
    uint8_t           expect_control_paren;
    uint8_t           expect_for_paren;
    uint8_t           expect_paren_type;
    uint8_t           expect_fn_expr_block;
    uint8_t           prev_was_ident_or_rparen_rbrack;
    uint8_t           prev_was_ident;
    size_t            prev_end;
    uint32_t          frame_top; /* 0 = CTX_TOP, valid indices 0..TS_MAX_DEPTH */
    uint32_t          type_depth;
    Frame             frames[TS_MAX_DEPTH + 1U];
    uint8_t           bstack[TS_MAX_DEPTH + 2U];
} Parser;

/* ---- Character helpers -------------------------------------------------- */

static int is_space_no_nl(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\v' || c == '\f';
}

static int is_newline(unsigned char c) {
    return c == '\n' || c == '\r';
}

static int is_digit(unsigned char c) {
    return c >= '0' && c <= '9';
}

static int is_hex(unsigned char c) {
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int is_ident_start(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           c == '_' || c == '$' || c >= 0x80U;
}

static int is_ident_part(unsigned char c) {
    return is_ident_start(c) || is_digit(c);
}

/* ---- Error and blanking helpers ----------------------------------------- */

static void compute_line_col(const char* src, size_t len, size_t offset,
                             uint32_t* out_line, uint32_t* out_col) {
    uint32_t line = 1U;
    uint32_t col = 1U;
    size_t lim = (offset < len) ? offset : len;
    for (size_t i = 0; i < lim; ++i) {
        if (src[i] == '\n') {
            line++;
            col = 1U;
        } else {
            col++;
        }
    }
    *out_line = line;
    *out_col = col;
}

static int fail_at(Parser* p, size_t offset, const char* reason) {
    if (!p->failed) {
        p->failed = 1;
        if (p->err != NULL) {
            uint32_t line = 1U;
            uint32_t col = 1U;
            compute_line_col(p->src, p->len, offset, &line, &col);
            p->err->line = line;
            p->err->column = col;
            p->err->reason = reason;
        }
    }
    return -1;
}

/* Replace bytes [start, end) in out with ' ', preserving '\r' and '\n'. */
static void blank_range(Parser* p, size_t start, size_t end) {
    if (start >= end || start >= p->len) {
        return;
    }
    if (end > p->len) {
        end = p->len;
    }
    for (size_t i = start; i < end; ++i) {
        char c = p->src[i];
        if (c != '\n' && c != '\r') {
            p->out[i] = ' ';
        }
    }
}

/* ---- Keyword matching --------------------------------------------------- */

static int tok_is(const Parser* p, const Tok* t, const char* kw) {
    if (t->kind != TOK_IDENT) {
        return 0;
    }
    size_t klen = strlen(kw);
    if ((t->end - t->start) != klen) {
        return 0;
    }
    return memcmp(p->src + t->start, kw, klen) == 0;
}

static int is_regex_prev_kw(const Parser* p, const Tok* t) {
    return tok_is(p, t, "return") || tok_is(p, t, "typeof") ||
           tok_is(p, t, "instanceof") || tok_is(p, t, "in") ||
           tok_is(p, t, "of") || tok_is(p, t, "new") ||
           tok_is(p, t, "delete") || tok_is(p, t, "void") ||
           tok_is(p, t, "throw") || tok_is(p, t, "case") ||
           tok_is(p, t, "default") || tok_is(p, t, "do") ||
           tok_is(p, t, "else") || tok_is(p, t, "yield") ||
           tok_is(p, t, "await");
}

static int is_expr_non_ending_kw(const Parser* p, const Tok* t) {
    return is_regex_prev_kw(p, t) ||
           tok_is(p, t, "let") || tok_is(p, t, "const") ||
           tok_is(p, t, "var") || tok_is(p, t, "function") ||
           tok_is(p, t, "class") || tok_is(p, t, "export") ||
           tok_is(p, t, "import") || tok_is(p, t, "async") ||
           tok_is(p, t, "extends");
}

static int is_ts_class_mod(const Parser* p, const Tok* t) {
    return tok_is(p, t, "public") || tok_is(p, t, "private") ||
           tok_is(p, t, "protected") || tok_is(p, t, "readonly") ||
           tok_is(p, t, "override") || tok_is(p, t, "abstract") ||
           tok_is(p, t, "declare");
}

static int is_param_prop_mod(const Parser* p, const Tok* t) {
    return tok_is(p, t, "public") || tok_is(p, t, "private") ||
           tok_is(p, t, "protected") || tok_is(p, t, "readonly") ||
           tok_is(p, t, "override");
}

static int is_js_class_mod(const Parser* p, const Tok* t) {
    return tok_is(p, t, "static") || tok_is(p, t, "async") ||
           tok_is(p, t, "get") || tok_is(p, t, "set") ||
           tok_is(p, t, "accessor");
}

static int is_primitive_type_kw(const Parser* p, const Tok* t) {
    return tok_is(p, t, "number") || tok_is(p, t, "string") ||
           tok_is(p, t, "boolean") || tok_is(p, t, "void") ||
           tok_is(p, t, "never") || tok_is(p, t, "any") ||
           tok_is(p, t, "unknown") || tok_is(p, t, "null") ||
           tok_is(p, t, "undefined") || tok_is(p, t, "bigint") ||
           tok_is(p, t, "symbol") || tok_is(p, t, "object");
}

static int is_declare_kw(const Parser* p, const Tok* t) {
    return tok_is(p, t, "const") || tok_is(p, t, "let") ||
           tok_is(p, t, "var") || tok_is(p, t, "function") ||
           tok_is(p, t, "async") || tok_is(p, t, "class") ||
           tok_is(p, t, "abstract") || tok_is(p, t, "interface") ||
           tok_is(p, t, "type") || tok_is(p, t, "enum") ||
           tok_is(p, t, "namespace") || tok_is(p, t, "module") ||
           tok_is(p, t, "global");
}

/* ---- Lexer -------------------------------------------------------------- */

static void skip_trivia(const char* src, size_t len, size_t* ppos, uint8_t* seen_nl) {
    size_t i = *ppos;
    uint8_t nl = 0;
    while (i < len) {
        unsigned char c = (unsigned char)src[i];
        if (is_space_no_nl(c)) {
            i++;
        } else if (is_newline(c)) {
            nl = 1;
            i++;
        } else if (c == '/' && i + 1U < len && src[i + 1U] == '/') {
            i += 2U;
            while (i < len && !is_newline((unsigned char)src[i])) {
                i++;
            }
        } else if (c == '/' && i + 1U < len && src[i + 1U] == '*') {
            i += 2U;
            while (i < len) {
                if (is_newline((unsigned char)src[i])) {
                    nl = 1;
                }
                if (src[i] == '*' && i + 1U < len && src[i + 1U] == '/') {
                    i += 2U;
                    break;
                }
                i++;
            }
        } else {
            break;
        }
    }
    *ppos = i;
    if (seen_nl != NULL) {
        *seen_nl = nl;
    }
}

static Tok lex_template_body(const char* src, size_t len, size_t start,
                             int is_start, uint8_t nl_before) {
    Tok t;
    t.start = start;
    t.newline_before = nl_before;
    size_t i = start + 1U; /* skip opening ` or } */
    while (i < len) {
        char c = src[i];
        if (c == '\\') {
            i++;
            if (i < len) {
                i++;
            }
        } else if (c == '`') {
            t.kind = is_start ? TOK_TMPL_NO_SUB : TOK_TMPL_TAIL;
            t.end = i + 1U;
            return t;
        } else if (c == '$' && i + 1U < len && src[i + 1U] == '{') {
            t.kind = is_start ? TOK_TMPL_HEAD : TOK_TMPL_MID;
            t.end = i + 2U;
            return t;
        } else {
            i++;
        }
    }
    t.kind = is_start ? TOK_TMPL_NO_SUB : TOK_TMPL_TAIL;
    t.end = len;
    return t;
}

/* Lex one token starting at *ppos. If single_gt is non-zero, '>' is never
 * merged into >=, >>, >>>, >>=, >>>= (used inside type angle brackets). */
static Tok lex_raw(const char* src, size_t len, size_t pos,
                   uint8_t allow_regex, uint8_t single_gt) {
    Tok t;
    uint8_t nl = 0;
    skip_trivia(src, len, &pos, &nl);
    t.start = pos;
    t.newline_before = nl;
    if (pos >= len) {
        t.kind = TOK_EOF;
        t.end = len;
        return t;
    }

    unsigned char c = (unsigned char)src[pos];
    size_t i = pos;

    /* String literals */
    if (c == '\'' || c == '"') {
        char quote = (char)c;
        i++;
        while (i < len) {
            char ch = src[i];
            if (ch == '\\') {
                i++;
                if (i < len) {
                    i++;
                }
            } else if (ch == quote) {
                i++;
                break;
            } else if (ch == '\n' || ch == '\r') {
                break;
            } else {
                i++;
            }
        }
        t.kind = TOK_STRING;
        t.end = i;
        return t;
    }

    /* Template literal start */
    if (c == '`') {
        return lex_template_body(src, len, pos, 1, nl);
    }

    /* Regex literal */
    if (c == '/' && allow_regex) {
        size_t j = pos + 1U;
        int in_class = 0;
        int closed = 0;
        while (j < len) {
            char ch = src[j];
            if (ch == '\\') {
                j++;
                if (j < len && !is_newline((unsigned char)src[j])) {
                    j++;
                }
            } else if (ch == '[') {
                in_class = 1;
                j++;
            } else if (ch == ']') {
                in_class = 0;
                j++;
            } else if (ch == '/' && !in_class) {
                j++;
                closed = 1;
                break;
            } else if (is_newline((unsigned char)ch)) {
                break;
            } else {
                j++;
            }
        }
        if (closed) {
            while (j < len && is_ident_part((unsigned char)src[j])) {
                j++;
            }
            t.kind = TOK_REGEX;
            t.end = j;
            return t;
        }
    }

    /* Private identifier #name */
    if (c == '#' && i + 1U < len && is_ident_start((unsigned char)src[i + 1U])) {
        i += 2U;
        while (i < len && is_ident_part((unsigned char)src[i])) {
            i++;
        }
        t.kind = TOK_PRIV_IDENT;
        t.end = i;
        return t;
    }

    /* Identifier */
    if (is_ident_start(c)) {
        i++;
        while (i < len && is_ident_part((unsigned char)src[i])) {
            i++;
        }
        t.kind = TOK_IDENT;
        t.end = i;
        return t;
    }

    /* Numbers */
    if (is_digit(c) || (c == '.' && i + 1U < len && is_digit((unsigned char)src[i + 1U]))) {
        if (c == '0' && i + 1U < len &&
            (src[i + 1U] == 'x' || src[i + 1U] == 'X' ||
             src[i + 1U] == 'b' || src[i + 1U] == 'B' ||
             src[i + 1U] == 'o' || src[i + 1U] == 'O')) {
            i += 2U;
            while (i < len && (is_hex((unsigned char)src[i]) || src[i] == '_')) {
                i++;
            }
            if (i < len && src[i] == 'n') {
                i++;
            }
        } else {
            while (i < len && (is_digit((unsigned char)src[i]) || src[i] == '_')) {
                i++;
            }
            if (i < len && src[i] == '.') {
                i++;
                while (i < len && (is_digit((unsigned char)src[i]) || src[i] == '_')) {
                    i++;
                }
            }
            if (i < len && (src[i] == 'e' || src[i] == 'E')) {
                i++;
                if (i < len && (src[i] == '+' || src[i] == '-')) {
                    i++;
                }
                while (i < len && (is_digit((unsigned char)src[i]) || src[i] == '_')) {
                    i++;
                }
            }
            if (i < len && src[i] == 'n') {
                i++;
            }
        }
        t.kind = TOK_NUMBER;
        t.end = i;
        return t;
    }

    /* Punctuators and operators */
    char c1 = (i + 1U < len) ? src[i + 1U] : '\0';
    char c2 = (i + 2U < len) ? src[i + 2U] : '\0';
    char c3 = (i + 3U < len) ? src[i + 3U] : '\0';

    switch (c) {
    case '(': t.kind = TOK_LPAREN;   t.end = i + 1U; return t;
    case ')': t.kind = TOK_RPAREN;   t.end = i + 1U; return t;
    case '[': t.kind = TOK_LBRACKET; t.end = i + 1U; return t;
    case ']': t.kind = TOK_RBRACKET; t.end = i + 1U; return t;
    case '{': t.kind = TOK_LBRACE;   t.end = i + 1U; return t;
    case '}': t.kind = TOK_RBRACE;   t.end = i + 1U; return t;
    case ';': t.kind = TOK_SEMI;     t.end = i + 1U; return t;
    case ',': t.kind = TOK_COMMA;    t.end = i + 1U; return t;
    case ':': t.kind = TOK_COLON;    t.end = i + 1U; return t;
    case '@': t.kind = TOK_AT;       t.end = i + 1U; return t;
    case '~': t.kind = TOK_OP;       t.end = i + 1U; return t;

    case '.':
        if (c1 == '.' && c2 == '.') {
            t.kind = TOK_ELLIPSIS;
            t.end = i + 3U;
        } else {
            t.kind = TOK_DOT;
            t.end = i + 1U;
        }
        return t;

    case '?':
        if (c1 == '?') {
            if (c2 == '=') {
                t.kind = TOK_OP;
                t.end = i + 3U;
            } else {
                t.kind = TOK_QQ;
                t.end = i + 2U;
            }
        } else if (c1 == '.' && !is_digit((unsigned char)c2)) {
            t.kind = TOK_QDOT;
            t.end = i + 2U;
        } else {
            t.kind = TOK_QUESTION;
            t.end = i + 1U;
        }
        return t;

    case '=':
        if (c1 == '>') {
            t.kind = TOK_ARROW;
            t.end = i + 2U;
        } else if (c1 == '=' && c2 == '=') {
            t.kind = TOK_OP;
            t.end = i + 3U;
        } else if (c1 == '=') {
            t.kind = TOK_OP;
            t.end = i + 2U;
        } else {
            t.kind = TOK_EQ;
            t.end = i + 1U;
        }
        return t;

    case '!':
        if (c1 == '=' && c2 == '=') {
            t.kind = TOK_OP;
            t.end = i + 3U;
        } else if (c1 == '=') {
            t.kind = TOK_OP;
            t.end = i + 2U;
        } else {
            t.kind = TOK_BANG;
            t.end = i + 1U;
        }
        return t;

    case '<':
        if (!single_gt) {
            if (c1 == '<' && c2 == '=') {
                t.kind = TOK_OP;
                t.end = i + 3U;
                return t;
            }
            if (c1 == '<' || c1 == '=') {
                t.kind = TOK_OP;
                t.end = i + 2U;
                return t;
            }
        }
        t.kind = TOK_LT;
        t.end = i + 1U;
        return t;

    case '>':
        if (!single_gt) {
            if (c1 == '>' && c2 == '>' && c3 == '=') {
                t.kind = TOK_OP;
                t.end = i + 4U;
                return t;
            }
            if ((c1 == '>' && c2 == '>') || (c1 == '>' && c2 == '=')) {
                t.kind = TOK_OP;
                t.end = i + 3U;
                return t;
            }
            if (c1 == '>' || c1 == '=') {
                t.kind = TOK_OP;
                t.end = i + 2U;
                return t;
            }
        }
        t.kind = TOK_GT;
        t.end = i + 1U;
        return t;

    case '|':
        if (c1 == '|' && c2 == '=') {
            t.kind = TOK_OP;
            t.end = i + 3U;
        } else if (c1 == '|') {
            t.kind = TOK_OR_OR;
            t.end = i + 2U;
        } else if (c1 == '=') {
            t.kind = TOK_OP;
            t.end = i + 2U;
        } else {
            t.kind = TOK_PIPE;
            t.end = i + 1U;
        }
        return t;

    case '&':
        if (c1 == '&' && c2 == '=') {
            t.kind = TOK_OP;
            t.end = i + 3U;
        } else if (c1 == '&') {
            t.kind = TOK_AND_AND;
            t.end = i + 2U;
        } else if (c1 == '=') {
            t.kind = TOK_OP;
            t.end = i + 2U;
        } else {
            t.kind = TOK_AMP;
            t.end = i + 1U;
        }
        return t;

    case '+':
        if (c1 == '+') {
            t.kind = TOK_INCDEC;
            t.end = i + 2U;
        } else if (c1 == '=') {
            t.kind = TOK_OP;
            t.end = i + 2U;
        } else {
            t.kind = TOK_PLUS;
            t.end = i + 1U;
        }
        return t;

    case '-':
        if (c1 == '-') {
            t.kind = TOK_INCDEC;
            t.end = i + 2U;
        } else if (c1 == '=') {
            t.kind = TOK_OP;
            t.end = i + 2U;
        } else {
            t.kind = TOK_MINUS;
            t.end = i + 1U;
        }
        return t;

    case '*':
        if (c1 == '*' && c2 == '=') {
            t.kind = TOK_OP;
            t.end = i + 3U;
        } else if (c1 == '*' || c1 == '=') {
            t.kind = TOK_OP;
            t.end = i + 2U;
        } else {
            t.kind = TOK_STAR;
            t.end = i + 1U;
        }
        return t;

    case '/':
        if (c1 == '=') {
            t.kind = TOK_OP;
            t.end = i + 2U;
        } else {
            t.kind = TOK_SLASH;
            t.end = i + 1U;
        }
        return t;

    case '%':
    case '^':
        if (c1 == '=') {
            t.kind = TOK_OP;
            t.end = i + 2U;
        } else {
            t.kind = TOK_OP;
            t.end = i + 1U;
        }
        return t;

    default:
        t.kind = TOK_OP;
        t.end = i + 1U;
        return t;
    }
}

static Tok peek_at(const Parser* p, size_t pos, uint8_t allow_regex, uint8_t single_gt) {
    return lex_raw(p->src, p->len, pos, allow_regex, single_gt);
}

/* ---- Balanced delimiter scanner (iterative, uses p->bstack) ------------- */

/* Scans a balanced delimited sequence starting at open_tok ('(', '[', '{', '<').
 * Returns 0 on success with *out_end set right after the matching closer,
 * or -1 on error (sets fail_at unless silent != 0).
 * When in_type_angle != 0, '<' opens nested angle brackets and '>' splits '>>'. */
static int skip_balanced(Parser* p, const Tok* open_tok, size_t* out_end,
                         uint8_t in_type_angle, uint8_t silent) {
    uint32_t base_depth = p->frame_top + p->type_depth;
    uint32_t btop = 0;

    uint8_t open_ch = (uint8_t)p->src[open_tok->start];
    if (base_depth + 1U > TS_MAX_DEPTH) {
        return silent ? -1 : fail_at(p, open_tok->start, ERR_TOO_DEEP);
    }
    p->bstack[btop++] = open_ch;

    size_t pos = open_tok->end;
    uint8_t allow_re = 1;

    while (btop > 0) {
        uint8_t top = p->bstack[btop - 1U];
        uint8_t single_gt = (top == '<') ? 1U : 0U;
        Tok t = peek_at(p, pos, allow_re, single_gt);
        if (t.kind == TOK_EOF) {
            return silent ? -1 : fail_at(p, open_tok->start, ERR_BAD_TYPE);
        }

        if (t.kind == TOK_TMPL_HEAD) {
            if (base_depth + btop + 1U > TS_MAX_DEPTH) {
                return silent ? -1 : fail_at(p, t.start, ERR_TOO_DEEP);
            }
            p->bstack[btop++] = '$'; /* template ${...} */
            pos = t.end;
            allow_re = 1;
            continue;
        }

        if (t.kind == TOK_RBRACE && top == '$') {
            Tok cont = lex_template_body(p->src, p->len, t.start, 0, 0);
            pos = cont.end;
            if (cont.kind == TOK_TMPL_TAIL) {
                btop--;
                allow_re = 0;
            } else {
                allow_re = 1;
            }
            continue;
        }

        if (t.kind == TOK_LPAREN || t.kind == TOK_LBRACKET || t.kind == TOK_LBRACE ||
            (t.kind == TOK_LT && (in_type_angle || top == '<'))) {
            if (base_depth + btop + 1U > TS_MAX_DEPTH) {
                return silent ? -1 : fail_at(p, t.start, ERR_TOO_DEEP);
            }
            p->bstack[btop++] = (uint8_t)p->src[t.start];
            pos = t.end;
            allow_re = 1;
            continue;
        }

        if ((t.kind == TOK_RPAREN && top == '(') ||
            (t.kind == TOK_RBRACKET && top == '[') ||
            (t.kind == TOK_RBRACE && top == '{') ||
            (t.kind == TOK_GT && top == '<')) {
            btop--;
            pos = t.end;
            allow_re = (t.kind == TOK_RBRACE) ? 1U : 0U;
            continue;
        }

        /* Mismatched closer */
        if (t.kind == TOK_RPAREN || t.kind == TOK_RBRACKET || t.kind == TOK_RBRACE) {
            return silent ? -1 : fail_at(p, t.start, ERR_BAD_TYPE);
        }

        /* Update regex eligibility */
        if (t.kind == TOK_IDENT) {
            allow_re = is_regex_prev_kw(p, &t) ? 1U : 0U;
        } else if (t.kind == TOK_NUMBER || t.kind == TOK_STRING ||
                   t.kind == TOK_REGEX || t.kind == TOK_TMPL_NO_SUB ||
                   t.kind == TOK_PRIV_IDENT || t.kind == TOK_INCDEC) {
            allow_re = 0;
        } else {
            allow_re = 1;
        }
        pos = t.end;
    }

    *out_end = pos;
    return 0;
}

/* ---- Type Grammar Parser (spec section 7.10.4) -------------------------- */

#define TYPE_FL_SILENT       (1U << 0) /* do not set p->failed on error */
#define TYPE_FL_IN_ANGLE     (1U << 1) /* inside <...>, '>' splits '>>' */
#define TYPE_FL_TYPE_ALIAS   (1U << 2) /* allow newline before '[' etc. */
#define TYPE_FL_NO_COND      (1U << 3) /* inside Conditional LHS of '?' */

/* Parse a Type starting at *ppos; advances *ppos to end of Type.
 * Uses iterative loops for Union/Intersection/Operator/Postfix and tail-call
 * goto for '=> Type', 'is Type', and ': Type' to keep stack usage tiny. */
static int parse_type(Parser* p, size_t* ppos, uint8_t flags) {
    uint8_t silent = (flags & TYPE_FL_SILENT) ? 1U : 0U;
    uint8_t single_gt = (flags & TYPE_FL_IN_ANGLE) ? 1U : 0U;
    uint8_t allow_nl_bracket = (flags & TYPE_FL_TYPE_ALIAS) ? 1U : 0U;
    size_t pos = *ppos;

    if (p->frame_top + p->type_depth + 1U > TS_MAX_DEPTH) {
        return silent ? -1 : fail_at(p, pos, ERR_TOO_DEEP);
    }

restart_type:;
    /* Optional leading '|' or '&' (multi-line union/intersection) */
    {
        Tok lead = peek_at(p, pos, 0, single_gt);
        if (lead.kind == TOK_PIPE || lead.kind == TOK_AMP) {
            pos = lead.end;
        }
    }

    for (;;) {
        /* Operator prefixes: keyof | unique | readonly | infer */
        for (;;) {
            Tok op = peek_at(p, pos, 0, single_gt);
            if (tok_is(p, &op, "keyof") || tok_is(p, &op, "unique") ||
                tok_is(p, &op, "readonly") || tok_is(p, &op, "infer")) {
                /* Make sure it's not a standalone identifier type named e.g. readonly */
                Tok after = peek_at(p, op.end, 0, single_gt);
                if (after.kind != TOK_EOF && after.kind != TOK_SEMI &&
                    after.kind != TOK_COMMA && after.kind != TOK_RPAREN &&
                    after.kind != TOK_RBRACKET && after.kind != TOK_RBRACE &&
                    after.kind != TOK_GT && after.kind != TOK_EQ &&
                    after.kind != TOK_PIPE && after.kind != TOK_AMP &&
                    after.kind != TOK_ARROW) {
                    pos = op.end;
                    continue;
                }
            }
            break;
        }

        /* Primary */
        Tok t = peek_at(p, pos, 0, single_gt);
        if (t.kind == TOK_EOF) {
            return silent ? -1 : fail_at(p, pos, ERR_BAD_TYPE);
        }

        /* Ctor: [ "abstract" ] "new" [ TypeArgs ] "(" Balanced ")" "=>" Type */
        if (tok_is(p, &t, "abstract") || tok_is(p, &t, "new")) {
            size_t cpos = t.start;
            Tok ct = t;
            int is_ctor = 0;
            if (tok_is(p, &ct, "abstract")) {
                Tok nt = peek_at(p, ct.end, 0, single_gt);
                if (tok_is(p, &nt, "new")) {
                    ct = nt;
                }
            }
            if (tok_is(p, &ct, "new")) {
                size_t scan = ct.end;
                Tok nxt = peek_at(p, scan, 0, single_gt);
                if (nxt.kind == TOK_LT) {
                    size_t gend = 0;
                    if (skip_balanced(p, &nxt, &gend, 1, 1) == 0) {
                        scan = gend;
                        nxt = peek_at(p, scan, 0, single_gt);
                    }
                }
                if (nxt.kind == TOK_LPAREN) {
                    size_t pend = 0;
                    if (skip_balanced(p, &nxt, &pend, 1, silent) != 0) {
                        return -1;
                    }
                    Tok arr = peek_at(p, pend, 0, single_gt);
                    if (arr.kind == TOK_ARROW) {
                        pos = arr.end;
                        is_ctor = 1;
                    }
                }
            }
            if (is_ctor) {
                (void)cpos;
                goto restart_type;
            }
        }

        /* ParenOrFunc: [ TypeArgs ] "(" Balanced ")" [ "=>" Type ] */
        if (t.kind == TOK_LT) {
            size_t gend = 0;
            if (skip_balanced(p, &t, &gend, 1, silent) != 0) {
                return -1;
            }
            Tok lp = peek_at(p, gend, 0, single_gt);
            if (lp.kind != TOK_LPAREN) {
                return silent ? -1 : fail_at(p, lp.start, ERR_BAD_TYPE);
            }
            size_t pend = 0;
            if (skip_balanced(p, &lp, &pend, 1, silent) != 0) {
                return -1;
            }
            Tok arr = peek_at(p, pend, 0, single_gt);
            if (arr.kind != TOK_ARROW) {
                return silent ? -1 : fail_at(p, arr.start, ERR_BAD_TYPE);
            }
            pos = arr.end;
            goto restart_type;
        }

        if (t.kind == TOK_LPAREN) {
            size_t pend = 0;
            if (skip_balanced(p, &t, &pend, 1, silent) != 0) {
                return -1;
            }
            pos = pend;
            Tok arr = peek_at(p, pos, 0, single_gt);
            if (arr.kind == TOK_ARROW) {
                pos = arr.end;
                goto restart_type;
            }
        } else if (t.kind == TOK_LBRACE || t.kind == TOK_LBRACKET) {
            size_t bend = 0;
            if (skip_balanced(p, &t, &bend, 1, silent) != 0) {
                return -1;
            }
            pos = bend;
        } else if (tok_is(p, &t, "typeof")) {
            /* "typeof" QName [ TypeArgs ] */
            pos = t.end;
            Tok q = peek_at(p, pos, 0, single_gt);
            if (q.kind == TOK_IDENT && tok_is(p, &q, "import")) {
                Tok lp = peek_at(p, q.end, 0, single_gt);
                if (lp.kind == TOK_LPAREN) {
                    size_t pend = 0;
                    if (skip_balanced(p, &lp, &pend, 1, silent) != 0) {
                        return -1;
                    }
                    pos = pend;
                } else {
                    pos = q.end;
                }
            } else if (q.kind == TOK_IDENT) {
                pos = q.end;
            } else {
                return silent ? -1 : fail_at(p, q.start, ERR_BAD_TYPE);
            }
            for (;;) {
                Tok dot = peek_at(p, pos, 0, single_gt);
                if (dot.kind != TOK_DOT) {
                    break;
                }
                Tok id = peek_at(p, dot.end, 0, single_gt);
                if (id.kind != TOK_IDENT) {
                    return silent ? -1 : fail_at(p, id.start, ERR_BAD_TYPE);
                }
                pos = id.end;
            }
            Tok lt = peek_at(p, pos, 0, single_gt);
            if (lt.kind == TOK_LT) {
                size_t gend = 0;
                if (skip_balanced(p, &lt, &gend, 1, 1) == 0) {
                    pos = gend;
                }
            }
        } else if (tok_is(p, &t, "asserts")) {
            /* "asserts" (Ident | "this") [ "is" Type ] */
            Tok id = peek_at(p, t.end, 0, single_gt);
            if (id.kind == TOK_IDENT && !id.newline_before) {
                pos = id.end;
                Tok nxt = peek_at(p, pos, 0, single_gt);
                if (tok_is(p, &nxt, "is") && !nxt.newline_before) {
                    pos = nxt.end;
                    goto restart_type;
                }
            } else {
                pos = t.end;
            }
        } else if (t.kind == TOK_IDENT) {
            /* QName [ TypeArgs ] [ "is" Type ]  or "this" [ "is" Type ] */
            int is_prim = is_primitive_type_kw(p, &t);
            int is_import = tok_is(p, &t, "import");
            pos = t.end;
            if (is_import) {
                Tok lp = peek_at(p, pos, 0, single_gt);
                if (lp.kind == TOK_LPAREN) {
                    size_t pend = 0;
                    if (skip_balanced(p, &lp, &pend, 1, silent) != 0) {
                        return -1;
                    }
                    pos = pend;
                }
            }
            int has_dot = 0;
            for (;;) {
                Tok dot = peek_at(p, pos, 0, single_gt);
                if (dot.kind != TOK_DOT) {
                    break;
                }
                Tok id = peek_at(p, dot.end, 0, single_gt);
                if (id.kind != TOK_IDENT) {
                    return silent ? -1 : fail_at(p, id.start, ERR_BAD_TYPE);
                }
                pos = id.end;
                has_dot = 1;
            }
            /* Optional TypeArgs <...> (only if non-primitive or dotted, and balanced) */
            if (!is_prim || has_dot) {
                Tok lt = peek_at(p, pos, 0, single_gt);
                if (lt.kind == TOK_LT && !lt.newline_before) {
                    /* Only consume <...> if it actually balances as type args,
                     * avoiding stealing '<' from `a as Foo < b`. */
                    size_t gend = 0;
                    if (skip_balanced(p, &lt, &gend, 1, 1) == 0) {
                        /* Quick sanity: verify contents inside <...> don't contain '&&' or '||' */
                        int ok = 1;
                        size_t scan = lt.end;
                        while (scan < gend - 1U) {
                            Tok inner = peek_at(p, scan, 0, 1);
                            if (inner.kind == TOK_EOF || inner.start >= gend - 1U) {
                                break;
                            }
                            if (inner.kind == TOK_AND_AND || inner.kind == TOK_OR_OR) {
                                ok = 0;
                                break;
                            }
                            if (inner.kind == TOK_LPAREN || inner.kind == TOK_LBRACKET ||
                                inner.kind == TOK_LBRACE) {
                                size_t sub_end = 0;
                                if (skip_balanced(p, &inner, &sub_end, 1, 1) != 0) {
                                    ok = 0;
                                    break;
                                }
                                scan = sub_end;
                                continue;
                            }
                            scan = inner.end;
                        }
                        if (ok) {
                            pos = gend;
                        }
                    } else if (!silent && lt.start == pos) {
                        /* Adjacent < with unclosed > like Array<number; -> error */
                        return fail_at(p, lt.start, ERR_BAD_TYPE);
                    }
                }
            }
            /* Optional type predicate: QName "is" Type (same line) */
            {
                Tok nxt = peek_at(p, pos, 0, single_gt);
                if (tok_is(p, &nxt, "is") && !nxt.newline_before) {
                    pos = nxt.end;
                    goto restart_type;
                }
            }
        } else if (t.kind == TOK_STRING || t.kind == TOK_NUMBER || t.kind == TOK_TMPL_NO_SUB) {
            pos = t.end;
        } else if (t.kind == TOK_PLUS || t.kind == TOK_MINUS) {
            Tok num = peek_at(p, t.end, 0, single_gt);
            if (num.kind != TOK_NUMBER) {
                return silent ? -1 : fail_at(p, t.start, ERR_BAD_TYPE);
            }
            pos = num.end;
        } else if (t.kind == TOK_TMPL_HEAD) {
            /* Template literal type: `...${Type}...` */
            size_t tpos = t.end;
            for (;;) {
                /* Skip balanced tokens until matching '}' */
                uint32_t d = 0;
                int found_rbrace = 0;
                while (tpos < p->len) {
                    Tok sub = peek_at(p, tpos, 0, 0);
                    if (sub.kind == TOK_EOF) {
                        return silent ? -1 : fail_at(p, t.start, ERR_BAD_TYPE);
                    }
                    if (sub.kind == TOK_LBRACE) {
                        d++;
                        tpos = sub.end;
                    } else if (sub.kind == TOK_RBRACE) {
                        if (d == 0) {
                            found_rbrace = 1;
                            Tok cont = lex_template_body(p->src, p->len, sub.start, 0, 0);
                            tpos = cont.end;
                            if (cont.kind == TOK_TMPL_TAIL) {
                                pos = tpos;
                                goto done_tmpl_type;
                            }
                            break; /* TOK_TMPL_MID: parse next ${...} */
                        }
                        d--;
                        tpos = sub.end;
                    } else {
                        tpos = sub.end;
                    }
                }
                if (!found_rbrace) {
                    return silent ? -1 : fail_at(p, t.start, ERR_BAD_TYPE);
                }
            }
        done_tmpl_type:;
        } else {
            return silent ? -1 : fail_at(p, t.start, ERR_BAD_TYPE);
        }

        /* Postfix: { "[" [ Type ] "]" } */
        for (;;) {
            Tok lb = peek_at(p, pos, 0, single_gt);
            if (lb.kind != TOK_LBRACKET) {
                break;
            }
            if (lb.newline_before && !allow_nl_bracket) {
                break;
            }
            size_t bend = 0;
            if (skip_balanced(p, &lb, &bend, 1, silent) != 0) {
                return -1;
            }
            pos = bend;
        }

        /* Union / Intersection continuation */
        {
            Tok nxt = peek_at(p, pos, 0, single_gt);
            if (nxt.kind == TOK_PIPE || nxt.kind == TOK_AMP) {
                pos = nxt.end;
                continue;
            }
        }

        /* Conditional: [ "extends" Union "?" Type ":" Type ] */
        if (!(flags & TYPE_FL_NO_COND)) {
            Tok ext = peek_at(p, pos, 0, single_gt);
            if (tok_is(p, &ext, "extends")) {
                /* Speculatively check if "extends Union ?" follows */
                size_t scan = ext.end;
                p->type_depth++;
                int rc = parse_type(p, &scan, (uint8_t)(flags | TYPE_FL_SILENT | TYPE_FL_NO_COND));
                p->type_depth--;
                if (rc == 0) {
                    Tok q = peek_at(p, scan, 0, single_gt);
                    if (q.kind == TOK_QUESTION) {
                        /* Confirmed conditional type! */
                        size_t true_pos = q.end;
                        p->type_depth++;
                        int trc = parse_type(p, &true_pos, (uint8_t)(flags & ~TYPE_FL_NO_COND));
                        p->type_depth--;
                        if (trc != 0) {
                            return -1;
                        }
                        Tok col = peek_at(p, true_pos, 0, single_gt);
                        if (col.kind != TOK_COLON) {
                            return silent ? -1 : fail_at(p, col.start, ERR_BAD_TYPE);
                        }
                        pos = col.end;
                        goto restart_type;
                    }
                }
            }
        }

        break;
    }

    *ppos = pos;
    return 0;
}

/* ---- Speculative helpers for generics, JSX, arrow types ----------------- */

/* Validate comma-separated type arguments inside <...> (spec §7.10.4 #7).
 * lt_tok is '<'. Returns 0 if valid balanced TypeArgs, with *out_end after '>'. */
static int try_parse_type_args(Parser* p, const Tok* lt_tok, size_t* out_end) {
    size_t pos = lt_tok->end;
    Tok first = peek_at(p, pos, 0, 1);
    if (first.kind == TOK_GT || first.kind == TOK_EOF) {
        return -1; /* empty <> is not valid TypeArgs */
    }
    p->type_depth++;
    for (;;) {
        if (parse_type(p, &pos, TYPE_FL_SILENT | TYPE_FL_IN_ANGLE) != 0) {
            p->type_depth--;
            return -1;
        }
        Tok sep = peek_at(p, pos, 0, 1);
        if (sep.kind == TOK_COMMA) {
            pos = sep.end;
            Tok after = peek_at(p, pos, 0, 1);
            if (after.kind == TOK_GT) {
                *out_end = after.end;
                p->type_depth--;
                return 0;
            }
            continue;
        }
        if (sep.kind == TOK_GT) {
            *out_end = sep.end;
            p->type_depth--;
            return 0;
        }
        p->type_depth--;
        return -1;
    }
}

/* Check if '<' at expression-start is a generic arrow `<T>(...) [: Ret] =>`.
 * If so, sets *out_gt_end to the byte right after '>' and returns 1. */
static int is_generic_arrow_at(Parser* p, const Tok* lt_tok, size_t* out_gt_end) {
    /* Must start with <Ident (or <const Ident) */
    Tok first = peek_at(p, lt_tok->end, 0, 1);
    if (first.kind != TOK_IDENT) {
        return 0;
    }
    size_t gt_end = 0;
    if (skip_balanced(p, lt_tok, &gt_end, 1, 1) != 0) {
        return 0;
    }
    /* Reject if inside <...> we had '/>' */
    if (gt_end >= 2U && p->src[gt_end - 2U] == '/') {
        return 0;
    }
    /* Must be immediately followed by '(' */
    Tok lp = peek_at(p, gt_end, 0, 0);
    if (lp.kind != TOK_LPAREN) {
        return 0;
    }
    size_t rp_end = 0;
    if (skip_balanced(p, &lp, &rp_end, 0, 1) != 0) {
        return 0;
    }
    /* Optional ': RetType' before '=>' */
    Tok after = peek_at(p, rp_end, 0, 0);
    if (after.kind == TOK_COLON) {
        size_t rpos = after.end;
        p->type_depth++;
        int rc = parse_type(p, &rpos, TYPE_FL_SILENT);
        p->type_depth--;
        if (rc != 0) {
            return 0;
        }
        after = peek_at(p, rpos, 0, 0);
    }
    if (after.kind == TOK_ARROW) {
        *out_gt_end = gt_end;
        return 1;
    }
    return 0;
}

/* Distinguish JSX from Angle-Bracket Assertion <T>expr when '<' is in
 * expression-start position and NOT a generic arrow. Returns 1 for JSX, 0 for cast. */
static int classify_jsx_vs_cast(Parser* p, const Tok* lt_tok) {
    Tok t1 = peek_at(p, lt_tok->end, 0, 1);
    /* <> fragment or </> closing tag */
    if (t1.kind == TOK_GT || t1.kind == TOK_SLASH) {
        return 1;
    }
    /* Scan balanced <...> to inspect tag syntax */
    size_t gt_end = 0;
    if (skip_balanced(p, lt_tok, &gt_end, 1, 1) != 0) {
        /* Unbalanced: check if it looks like <tag attr=...> */
        return 1;
    }
    /* Self-closing <Tag ... /> */
    if (gt_end >= 2U && p->src[gt_end - 2U] == '/') {
        return 1;
    }
    /* If <T> is a primitive TS type like <number>x, <any>x -> definitely cast */
    if (t1.kind == TOK_IDENT && is_primitive_type_kw(p, &t1)) {
        Tok t2 = peek_at(p, t1.end, 0, 1);
        if (t2.kind == TOK_GT) {
            return 0;
        }
    }
    /* Inspect tokens inside <...> for JSX attributes: Ident followed by Ident or '=' */
    if (t1.kind == TOK_IDENT) {
        Tok t2 = peek_at(p, t1.end, 0, 1);
        if (t2.kind == TOK_IDENT && !tok_is(p, &t2, "extends") && !tok_is(p, &t2, "is")) {
            return 1; /* e.g. <div className="x"> or <Comp disabled> */
        }
        if (t2.kind == TOK_GT) {
            /* Single <Tag>. Check if followed by </Tag> or another <tag or </ */
            Tok after = peek_at(p, gt_end, 0, 0);
            if (after.kind == TOK_LT) {
                Tok a2 = peek_at(p, after.end, 0, 1);
                if (a2.kind == TOK_SLASH || a2.kind == TOK_IDENT) {
                    return 1;
                }
            }
            /* Scan ahead boundedly for matching </Tag> */
            size_t tag_len = t1.end - t1.start;
            size_t scan = gt_end;
            size_t lim = (gt_end + 512U < p->len) ? (gt_end + 512U) : p->len;
            while (scan + 2U + tag_len <= lim) {
                if (p->src[scan] == '<' && p->src[scan + 1U] == '/' &&
                    memcmp(p->src + scan + 2U, p->src + t1.start, tag_len) == 0) {
                    return 1;
                }
                if (p->src[scan] == ';') {
                    break;
                }
                scan++;
            }
        }
    }
    return 0; /* Angle-bracket type assertion <T>expr */
}

/* Check if ': Type =>' follows a ')' when inside a ternary (to distinguish
 * `cond ? (x): number => x : y` from `cond ? (x) : y`). */
static int is_arrow_return_type_in_ternary(Parser* p, size_t colon_end) {
    size_t scan = colon_end;
    p->type_depth++;
    int rc = parse_type(p, &scan, TYPE_FL_SILENT);
    p->type_depth--;
    if (rc != 0) {
        return 0;
    }
    Tok arr = peek_at(p, scan, 0, 0);
    return (arr.kind == TOK_ARROW) ? 1 : 0;
}

/* ---- Statement / declaration helpers ------------------------------------ */

/* Skip 'interface [Name] [<...>] [extends ...] { ... }' and blank [stmt_start, end). */
static int handle_interface(Parser* p, size_t stmt_start, size_t after_kw) {
    size_t pos = after_kw;
    for (;;) {
        Tok t = peek_at(p, pos, 0, 0);
        if (t.kind == TOK_EOF) {
            return fail_at(p, stmt_start, ERR_BAD_TYPE);
        }
        if (t.kind == TOK_LBRACE) {
            size_t bend = 0;
            if (skip_balanced(p, &t, &bend, 1, 0) != 0) {
                return -1;
            }
            blank_range(p, stmt_start, bend);
            p->pos = bend;
            p->stmt_start = 1;
            p->prev_ended_expr = 0;
            p->can_start_regex = 1;
            return 0;
        }
        if (t.kind == TOK_LT) {
            size_t gend = 0;
            if (skip_balanced(p, &t, &gend, 1, 0) != 0) {
                return -1;
            }
            pos = gend;
            continue;
        }
        pos = t.end;
    }
}

/* Skip 'type Name [<...>] = Type [;]' and blank [stmt_start, end). */
static int handle_type_alias(Parser* p, size_t stmt_start, size_t after_eq) {
    size_t pos = after_eq;
    if (parse_type(p, &pos, TYPE_FL_TYPE_ALIAS) != 0) {
        return -1;
    }
    Tok semi = peek_at(p, pos, 0, 0);
    if (semi.kind == TOK_SEMI) {
        pos = semi.end;
    }
    blank_range(p, stmt_start, pos);
    p->pos = pos;
    p->stmt_start = 1;
    p->prev_ended_expr = 0;
    p->can_start_regex = 1;
    return 0;
}

/* Check if 'type' at tok starts a type alias `type Ident [<...>] =`.
 * If yes, sets *out_after_eq and returns 1. */
static int check_type_alias(Parser* p, const Tok* type_tok, size_t* out_after_eq) {
    Tok name = peek_at(p, type_tok->end, 0, 0);
    if (name.kind != TOK_IDENT || name.newline_before) {
        return 0;
    }
    size_t pos = name.end;
    Tok nxt = peek_at(p, pos, 0, 0);
    if (nxt.kind == TOK_LT) {
        size_t gend = 0;
        if (skip_balanced(p, &nxt, &gend, 1, 1) != 0) {
            return 0;
        }
        pos = gend;
        nxt = peek_at(p, pos, 0, 0);
    }
    if (nxt.kind == TOK_EQ) {
        *out_after_eq = nxt.end;
        return 1;
    }
    return 0;
}

/* Skip `declare ...` (spec section 7.10.4 #4) and blank [stmt_start, end). */
static int handle_declare(Parser* p, size_t stmt_start, const Tok* kw) {
    if (tok_is(p, kw, "interface")) {
        return handle_interface(p, stmt_start, kw->end);
    }
    if (tok_is(p, kw, "type")) {
        size_t after_eq = 0;
        if (check_type_alias(p, kw, &after_eq)) {
            return handle_type_alias(p, stmt_start, after_eq);
        }
        return fail_at(p, kw->start, ERR_BAD_TYPE);
    }

    size_t pos = kw->end;
    /* Handle `declare abstract class`, `declare async function`, `declare const enum` */
    if (tok_is(p, kw, "abstract") || tok_is(p, kw, "async") || tok_is(p, kw, "const")) {
        Tok nxt = peek_at(p, pos, 0, 0);
        if ((tok_is(p, kw, "abstract") && tok_is(p, &nxt, "class")) ||
            (tok_is(p, kw, "async") && tok_is(p, &nxt, "function")) ||
            (tok_is(p, kw, "const") && tok_is(p, &nxt, "enum"))) {
            kw = &nxt;
            pos = nxt.end;
        }
    }

    /* Block-bearing declarations: class, enum, namespace, global, module */
    if (tok_is(p, kw, "class") || tok_is(p, kw, "enum") ||
        tok_is(p, kw, "namespace") || tok_is(p, kw, "global") ||
        tok_is(p, kw, "module")) {
        int allow_semi = tok_is(p, kw, "module");
        for (;;) {
            Tok t = peek_at(p, pos, 0, 0);
            if (t.kind == TOK_EOF) {
                if (allow_semi) {
                    break;
                }
                return fail_at(p, stmt_start, ERR_BAD_TYPE);
            }
            if (t.kind == TOK_LBRACE) {
                size_t bend = 0;
                if (skip_balanced(p, &t, &bend, 1, 0) != 0) {
                    return -1;
                }
                pos = bend;
                break;
            }
            if (t.kind == TOK_SEMI && allow_semi) {
                pos = t.end;
                break;
            }
            if (t.kind == TOK_LT) {
                size_t gend = 0;
                if (skip_balanced(p, &t, &gend, 1, 0) != 0) {
                    return -1;
                }
                pos = gend;
                continue;
            }
            if (allow_semi && t.kind == TOK_STRING) {
                pos = t.end;
                Tok after = peek_at(p, pos, 0, 0);
                if (after.kind == TOK_SEMI) {
                    pos = after.end;
                    break;
                }
                if (after.kind != TOK_LBRACE) {
                    break; /* ASI after `declare module "foo"` */
                }
                continue;
            }
            pos = t.end;
        }
        blank_range(p, stmt_start, pos);
        p->pos = pos;
        p->stmt_start = 1;
        p->prev_ended_expr = 0;
        p->can_start_regex = 1;
        return 0;
    }

    /* declare function name<...>(...): T; */
    if (tok_is(p, kw, "function")) {
        Tok t = peek_at(p, pos, 0, 0);
        if (t.kind == TOK_STAR) {
            pos = t.end;
            t = peek_at(p, pos, 0, 0);
        }
        if (t.kind == TOK_IDENT) {
            pos = t.end;
            t = peek_at(p, pos, 0, 0);
        }
        if (t.kind == TOK_LT) {
            size_t gend = 0;
            if (skip_balanced(p, &t, &gend, 1, 0) != 0) {
                return -1;
            }
            pos = gend;
            t = peek_at(p, pos, 0, 0);
        }
        if (t.kind != TOK_LPAREN) {
            return fail_at(p, t.start, ERR_BAD_TYPE);
        }
        size_t pend = 0;
        if (skip_balanced(p, &t, &pend, 1, 0) != 0) {
            return -1;
        }
        pos = pend;
        t = peek_at(p, pos, 0, 0);
        if (t.kind == TOK_COLON) {
            pos = t.end;
            if (parse_type(p, &pos, TYPE_FL_TYPE_ALIAS) != 0) {
                return -1;
            }
            t = peek_at(p, pos, 0, 0);
        }
        if (t.kind == TOK_SEMI) {
            pos = t.end;
        }
        blank_range(p, stmt_start, pos);
        p->pos = pos;
        p->stmt_start = 1;
        p->prev_ended_expr = 0;
        p->can_start_regex = 1;
        return 0;
    }

    /* declare const/let/var x: T [, y: U]; */
    for (;;) {
        Tok id = peek_at(p, pos, 0, 0);
        if (id.kind == TOK_IDENT) {
            pos = id.end;
        } else if (id.kind == TOK_LBRACE || id.kind == TOK_LBRACKET) {
            size_t bend = 0;
            if (skip_balanced(p, &id, &bend, 0, 0) != 0) {
                return -1;
            }
            pos = bend;
        } else {
            return fail_at(p, id.start, ERR_BAD_TYPE);
        }
        Tok nxt = peek_at(p, pos, 0, 0);
        if (nxt.kind == TOK_COLON) {
            pos = nxt.end;
            if (parse_type(p, &pos, TYPE_FL_TYPE_ALIAS) != 0) {
                return -1;
            }
            nxt = peek_at(p, pos, 0, 0);
        }
        if (nxt.kind == TOK_EQ) {
            /* Rare `declare const X = 1;` */
            pos = nxt.end;
            Tok val = peek_at(p, pos, 1, 0);
            if (val.kind == TOK_MINUS || val.kind == TOK_PLUS) {
                pos = val.end;
                val = peek_at(p, pos, 0, 0);
            }
            if (val.kind != TOK_EOF) {
                pos = val.end;
            }
            nxt = peek_at(p, pos, 0, 0);
        }
        if (nxt.kind == TOK_COMMA) {
            pos = nxt.end;
            continue;
        }
        if (nxt.kind == TOK_SEMI) {
            pos = nxt.end;
        }
        break;
    }
    blank_range(p, stmt_start, pos);
    p->pos = pos;
    p->stmt_start = 1;
    p->prev_ended_expr = 0;
    p->can_start_regex = 1;
    return 0;
}

/* Strip inline `type X [as Y] [,]` specifiers inside `{ ... }` of import/export. */
static int handle_named_specifiers(Parser* p, const Tok* lbrace_tok, size_t* out_end) {
    size_t pos = lbrace_tok->end;
    for (;;) {
        Tok t = peek_at(p, pos, 0, 0);
        if (t.kind == TOK_EOF) {
            return fail_at(p, lbrace_tok->start, ERR_BAD_TYPE);
        }
        if (t.kind == TOK_RBRACE) {
            *out_end = t.end;
            return 0;
        }
        if (t.kind == TOK_COMMA) {
            pos = t.end;
            continue;
        }
        /* Check inline `type` modifier */
        if (tok_is(p, &t, "type")) {
            Tok t1 = peek_at(p, t.end, 0, 0);
            if ((t1.kind == TOK_IDENT || t1.kind == TOK_STRING) && !t1.newline_before) {
                int is_modifier = 1;
                if (tok_is(p, &t1, "as")) {
                    /* `import { type as Foo }` -> `type` is the name, unless `type as as Foo` */
                    Tok t2 = peek_at(p, t1.end, 0, 0);
                    if (!tok_is(p, &t2, "as")) {
                        is_modifier = 0;
                    }
                }
                if (is_modifier) {
                    size_t spec_start = t.start;
                    size_t spec_end = t1.end;
                    Tok nxt = peek_at(p, spec_end, 0, 0);
                    if (tok_is(p, &nxt, "as")) {
                        Tok alias = peek_at(p, nxt.end, 0, 0);
                        if (alias.kind == TOK_IDENT || alias.kind == TOK_STRING) {
                            spec_end = alias.end;
                            nxt = peek_at(p, spec_end, 0, 0);
                        }
                    }
                    if (nxt.kind == TOK_COMMA) {
                        spec_end = nxt.end;
                    }
                    blank_range(p, spec_start, spec_end);
                    pos = spec_end;
                    continue;
                }
            }
        }
        /* Regular specifier: Ident|String [as Ident|String] */
        pos = t.end;
        Tok nxt = peek_at(p, pos, 0, 0);
        if (tok_is(p, &nxt, "as")) {
            Tok alias = peek_at(p, nxt.end, 0, 0);
            if (alias.kind == TOK_IDENT || alias.kind == TOK_STRING) {
                pos = alias.end;
            }
        }
    }
}

/* Skip rest of a type-only import/export statement through `;` or end of string/clause. */
static int finish_type_only_imp_exp(Parser* p, size_t stmt_start, size_t pos) {
    for (;;) {
        Tok t = peek_at(p, pos, 0, 0);
        if (t.kind == TOK_EOF) {
            break;
        }
        if (t.kind == TOK_SEMI) {
            pos = t.end;
            break;
        }
        if (t.kind == TOK_LBRACE) {
            size_t bend = 0;
            if (skip_balanced(p, &t, &bend, 0, 0) != 0) {
                return -1;
            }
            pos = bend;
            Tok after = peek_at(p, pos, 0, 0);
            if (after.kind == TOK_SEMI) {
                pos = after.end;
                break;
            }
            if (!tok_is(p, &after, "from")) {
                break; /* `export type { A, B }` with ASI */
            }
            continue;
        }
        if (t.kind == TOK_STRING) {
            pos = t.end;
            Tok after = peek_at(p, pos, 0, 0);
            if (tok_is(p, &after, "with") || tok_is(p, &after, "assert")) {
                Tok lb = peek_at(p, after.end, 0, 0);
                if (lb.kind == TOK_LBRACE) {
                    size_t bend = 0;
                    if (skip_balanced(p, &lb, &bend, 0, 0) != 0) {
                        return -1;
                    }
                    pos = bend;
                    after = peek_at(p, pos, 0, 0);
                }
            }
            if (after.kind == TOK_SEMI) {
                pos = after.end;
            }
            break;
        }
        pos = t.end;
    }
    blank_range(p, stmt_start, pos);
    p->pos = pos;
    p->stmt_start = 1;
    p->prev_ended_expr = 0;
    p->can_start_regex = 1;
    return 0;
}

/* Handle `import ...` at statement start (spec §7.10.4 #5, §7.10.5). */
static int handle_import(Parser* p, const Tok* imp_tok) {
    Tok t1 = peek_at(p, imp_tok->end, 0, 0);
    /* Dynamic import(...) or import.meta -> leave alone */
    if (t1.kind == TOK_LPAREN || t1.kind == TOK_DOT) {
        p->pos = imp_tok->end;
        p->prev_ended_expr = 0;
        p->stmt_start = 0;
        p->can_start_regex = 0;
        return 0;
    }

    /* Check `import type ...` */
    if (tok_is(p, &t1, "type")) {
        Tok t2 = peek_at(p, t1.end, 0, 0);
        int is_type_import = 0;
        if (t2.kind == TOK_LBRACE || t2.kind == TOK_STAR) {
            is_type_import = 1;
        } else if (t2.kind == TOK_IDENT) {
            if (tok_is(p, &t2, "from")) {
                Tok t3 = peek_at(p, t2.end, 0, 0);
                if (t3.kind != TOK_STRING) {
                    is_type_import = 1;
                }
            } else {
                is_type_import = 1;
            }
        }
        if (is_type_import) {
            return finish_type_only_imp_exp(p, imp_tok->start, t1.end);
        }
    }

    /* Check `import x = ...` (forbidden §7.10.5) */
    if (t1.kind == TOK_IDENT) {
        Tok t2 = peek_at(p, t1.end, 0, 0);
        if (t2.kind == TOK_EQ) {
            return fail_at(p, imp_tok->start, ERR_IMP_EXP_EQ);
        }
    }

    /* Regular import: scan for optional `{ ... }` with inline `type` specifiers */
    size_t pos = imp_tok->end;
    for (;;) {
        Tok t = peek_at(p, pos, 0, 0);
        if (t.kind == TOK_EOF) {
            p->pos = pos;
            return 0;
        }
        if (t.kind == TOK_SEMI) {
            p->pos = t.end;
            p->stmt_start = 1;
            p->prev_ended_expr = 0;
            p->can_start_regex = 1;
            return 0;
        }
        if (t.kind == TOK_LBRACE) {
            size_t bend = 0;
            if (handle_named_specifiers(p, &t, &bend) != 0) {
                return -1;
            }
            pos = bend;
            continue;
        }
        if (t.kind == TOK_STRING) {
            pos = t.end;
            Tok after = peek_at(p, pos, 0, 0);
            if (after.kind == TOK_SEMI) {
                pos = after.end;
            }
            p->pos = pos;
            p->stmt_start = 1;
            p->prev_ended_expr = 0;
            p->can_start_regex = 1;
            return 0;
        }
        pos = t.end;
    }
}

/* ---- Frame stack helpers ------------------------------------------------ */

static int push_frame(Parser* p, uint8_t kind, uint8_t flags, uint8_t flags2,
                      uint32_t span_start, size_t err_pos) {
    if (p->frame_top + 1U > TS_MAX_DEPTH) {
        return fail_at(p, err_pos, ERR_TOO_DEEP);
    }
    p->frame_top++;
    Frame* f = &p->frames[p->frame_top];
    f->kind = kind;
    f->decl_state = DECL_NONE;
    f->flags = flags;
    f->flags2 = flags2;
    f->ternary_depth = 0;
    f->ptype = PTYPE_NORMAL;
    f->span_start = span_start;
    return 0;
}

/* Check if a token can continue an expression across a newline (no ASI). */
static int is_expr_cont_tok(const Parser* p, const Tok* t) {
    switch (t->kind) {
    case TOK_DOT:
    case TOK_QDOT:
    case TOK_PLUS:
    case TOK_MINUS:
    case TOK_STAR:
    case TOK_SLASH:
    case TOK_PIPE:
    case TOK_AMP:
    case TOK_OR_OR:
    case TOK_AND_AND:
    case TOK_QQ:
    case TOK_QUESTION:
    case TOK_COLON:
    case TOK_COMMA:
    case TOK_EQ:
    case TOK_LT:
    case TOK_GT:
    case TOK_OP:
    case TOK_LPAREN:
    case TOK_LBRACKET:
        return 1;
    case TOK_IDENT:
        return tok_is(p, t, "in") || tok_is(p, t, "instanceof") ||
               tok_is(p, t, "as") || tok_is(p, t, "satisfies");
    default:
        return 0;
    }
}

/* ---- Function header helper (called after `function` keyword) ----------- */

/* Parses `[*] [name] [<TypeParams>]` up to `(` and pushes CTX_PARAMS. */
static int handle_function_after_kw(Parser* p, size_t fn_start, int can_overload) {
    size_t pos = p->pos;
    Tok t = peek_at(p, pos, 0, 0);
    if (t.kind == TOK_STAR) {
        pos = t.end;
        t = peek_at(p, pos, 0, 0);
    }
    if (t.kind == TOK_IDENT) {
        pos = t.end;
        t = peek_at(p, pos, 0, 0);
    }
    if (t.kind == TOK_LT) {
        size_t gend = 0;
        if (skip_balanced(p, &t, &gend, 1, 0) != 0) {
            return -1;
        }
        blank_range(p, t.start, gend);
        pos = gend;
        t = peek_at(p, pos, 0, 0);
    }
    if (t.kind == TOK_LPAREN) {
        uint8_t fl = FL_PARAM_START | (can_overload ? FL_CAN_OVERLOAD : 0U);
        if (push_frame(p, CTX_PARAMS, fl, FL2_FIRST_PARAM, (uint32_t)fn_start, t.start) != 0) {
            return -1;
        }
        p->pos = t.end;
        p->prev_ended_expr = 0;
        p->stmt_start = 0;
        p->can_start_regex = 1;
        return 0;
    }
    p->pos = pos;
    return 0;
}

/* ---- Class body member header helper ------------------------------------ */

/* Processes the start of a class member inside CTX_CLASS.
 * Returns 1 if it consumed the member (or entered its params/init/block),
 * 0 if next token is '}' or ';'. */
static int handle_class_member_start(Parser* p, Frame* cf) {
    Tok t = peek_at(p, p->pos, 0, 0);
    if (t.kind == TOK_EOF || t.kind == TOK_RBRACE) {
        return 0;
    }
    if (t.kind == TOK_SEMI) {
        p->pos = t.end;
        return 1;
    }
    if (t.kind == TOK_AT) {
        return fail_at(p, t.start, ERR_DECORATOR);
    }

    size_t member_start = t.start;
    cf->span_start = (uint32_t)member_start;
    cf->flags &= (uint8_t)~(FL_DECLARE_ABSTRACT | FL_IN_FIELD_INIT);

    int has_non_ctor_mod = 0;

    /* Consume modifiers */
    for (;;) {
        t = peek_at(p, p->pos, 0, 0);
        if (t.kind == TOK_STAR) {
            has_non_ctor_mod = 1;
            p->pos = t.end;
            continue;
        }
        if (t.kind != TOK_IDENT) {
            break;
        }
        int ts_mod = is_ts_class_mod(p, &t);
        int js_mod = is_js_class_mod(p, &t);
        if (!ts_mod && !js_mod) {
            break;
        }

        /* Peek next token to see if this is a modifier or the member name itself */
        Tok nxt = peek_at(p, t.end, 0, 0);
        /* static { ... } is a static initialization block */
        if (tok_is(p, &t, "static") && nxt.kind == TOK_LBRACE) {
            p->pos = t.end;
            p->expect_fn_body = 1;
            cf->flags2 &= (uint8_t)~FL2_CLASS_MEM_START;
            return 1;
        }
        int followed_by_member = (!nxt.newline_before) &&
            (nxt.kind == TOK_IDENT || nxt.kind == TOK_PRIV_IDENT ||
             nxt.kind == TOK_LBRACKET || nxt.kind == TOK_STRING ||
             nxt.kind == TOK_NUMBER || nxt.kind == TOK_STAR);
        if (!followed_by_member) {
            break; /* It's the member name itself, e.g. `readonly = 1` or `private() {}` */
        }

        if (ts_mod) {
            if (tok_is(p, &t, "abstract") || tok_is(p, &t, "declare")) {
                cf->flags |= FL_DECLARE_ABSTRACT;
            }
            blank_range(p, t.start, t.end);
        } else {
            has_non_ctor_mod = 1;
        }
        p->pos = t.end;
    }

    /* Now parse member name or index signature */
    t = peek_at(p, p->pos, 0, 0);
    int is_ctor = 0;

    if (t.kind == TOK_LBRACKET) {
        /* Check for index signature: `[ ident : Type ]` */
        Tok k = peek_at(p, t.end, 0, 0);
        Tok col = (k.kind == TOK_IDENT) ? peek_at(p, k.end, 0, 0) : k;
        if (k.kind == TOK_IDENT && col.kind == TOK_COLON) {
            size_t bend = 0;
            if (skip_balanced(p, &t, &bend, 1, 0) != 0) {
                return -1;
            }
            size_t end = bend;
            Tok after = peek_at(p, end, 0, 0);
            if (after.kind == TOK_COLON) {
                end = after.end;
                if (parse_type(p, &end, TYPE_FL_TYPE_ALIAS) != 0) {
                    return -1;
                }
                after = peek_at(p, end, 0, 0);
            }
            if (after.kind == TOK_SEMI) {
                end = after.end;
            }
            blank_range(p, member_start, end);
            p->pos = end;
            return 1;
        }
        /* Computed property/method name: `[expr]` -> push bracket, handle rest after ']' */
        cf->flags2 &= (uint8_t)~FL2_CLASS_MEM_START;
        if (push_frame(p, CTX_BRACKET, 0, 0, (uint32_t)member_start, t.start) != 0) {
            return -1;
        }
        p->pos = t.end;
        p->prev_ended_expr = 0;
        p->stmt_start = 0;
        p->can_start_regex = 1;
        return 1;
    }

    if (t.kind == TOK_IDENT || t.kind == TOK_PRIV_IDENT ||
        t.kind == TOK_STRING || t.kind == TOK_NUMBER) {
        if (!has_non_ctor_mod && tok_is(p, &t, "constructor")) {
            is_ctor = 1;
        }
        p->pos = t.end;
    } else {
        /* Unexpected token in class body: advance to avoid infinite loop */
        cf->flags2 &= (uint8_t)~FL2_CLASS_MEM_START;
        return 0;
    }

    /* After member name: optional '?' or '!', then method '<'/'(' or field ':'/'='/';' */
    t = peek_at(p, p->pos, 0, 0);
    if (t.kind == TOK_QUESTION || t.kind == TOK_BANG) {
        blank_range(p, t.start, t.end);
        p->pos = t.end;
        t = peek_at(p, p->pos, 0, 0);
    }

    /* Method type parameters <...> */
    if (t.kind == TOK_LT && !t.newline_before) {
        size_t gend = 0;
        if (skip_balanced(p, &t, &gend, 1, 0) != 0) {
            return -1;
        }
        blank_range(p, t.start, gend);
        p->pos = gend;
        t = peek_at(p, p->pos, 0, 0);
    }

    /* Method parameter list (...) */
    if (t.kind == TOK_LPAREN && !t.newline_before) {
        uint8_t pfl = FL_PARAM_START | FL_CAN_OVERLOAD | (is_ctor ? FL_IS_CTOR : 0U);
        cf->flags2 &= (uint8_t)~FL2_CLASS_MEM_START;
        if (push_frame(p, CTX_PARAMS, pfl, FL2_FIRST_PARAM, (uint32_t)member_start, t.start) != 0) {
            return -1;
        }
        p->pos = t.end;
        p->prev_ended_expr = 0;
        p->stmt_start = 0;
        p->can_start_regex = 1;
        return 1;
    }

    /* Class field: optional `: Type` */
    if (t.kind == TOK_COLON) {
        size_t tpos = t.end;
        if (parse_type(p, &tpos, 0) != 0) {
            return -1;
        }
        blank_range(p, t.start, tpos);
        p->pos = tpos;
        t = peek_at(p, p->pos, 0, 0);
    }

    /* Optional initializer `= expr` */
    if (t.kind == TOK_EQ) {
        p->pos = t.end;
        cf->flags |= FL_IN_FIELD_INIT;
        cf->flags2 &= (uint8_t)~FL2_CLASS_MEM_START;
        p->prev_ended_expr = 0;
        p->stmt_start = 0;
        p->can_start_regex = 1;
        return 1;
    }

    /* Field without initializer */
    if (t.kind == TOK_SEMI) {
        p->pos = t.end;
    }
    if (cf->flags & FL_DECLARE_ABSTRACT) {
        blank_range(p, member_start, p->pos);
        cf->flags &= (uint8_t)~FL_DECLARE_ABSTRACT;
    }
    return 1;
}

/* ---- Main ts_strip entry point ------------------------------------------ */

int ts_strip(const char* src, size_t len, char* out, size_t cap, ts_strip_error_t* err) {
    if (src == NULL || out == NULL || cap < len + 1U) {
        return -2;
    }

    if (len > 0) {
        memcpy(out, src, len);
    }
    out[len] = '\0';
    if (len == 0) {
        return 0;
    }

    Parser p;
    memset(&p, 0, sizeof(p));
    p.src = src;
    p.len = len;
    p.out = out;
    p.err = err;
    p.can_start_regex = 1;
    p.stmt_start = 1;
    p.frames[0].kind = CTX_TOP;

    while (!p.failed) {
        Frame* f = &p.frames[p.frame_top];

        /* Class body member start dispatcher */
        if (f->kind == CTX_CLASS && (f->flags2 & FL2_CLASS_MEM_START)) {
            int handled = handle_class_member_start(&p, f);
            if (p.failed) {
                return -1;
            }
            if (handled > 0) {
                continue;
            }
        }

        Tok t = peek_at(&p, p.pos, p.can_start_regex, 0);
        if (t.kind == TOK_EOF) {
            break;
        }

        /* Clear one-shot lookahead expectations if the next token doesn't match */
        if (t.kind != TOK_LBRACE) {
            p.expect_fn_body = 0;
            p.expect_fn_expr_block = 0;
            p.expect_switch_body = 0;
        }
        if (t.kind != TOK_LPAREN) {
            p.expect_control_paren = 0;
            p.expect_for_paren = 0;
            p.expect_paren_type = PTYPE_NORMAL;
        }

        /* Check ASI termination for class field initializers */
        if (f->kind == CTX_CLASS && (f->flags & FL_IN_FIELD_INIT)) {
            if (t.kind == TOK_SEMI) {
                p.pos = t.end;
                if (f->flags & FL_DECLARE_ABSTRACT) {
                    blank_range(&p, f->span_start, p.pos);
                }
                f->flags &= (uint8_t)~(FL_IN_FIELD_INIT | FL_DECLARE_ABSTRACT);
                f->flags2 |= FL2_CLASS_MEM_START;
                p.prev_ended_expr = 0;
                p.can_start_regex = 1;
                continue;
            }
            if (t.kind == TOK_RBRACE) {
                if (f->flags & FL_DECLARE_ABSTRACT) {
                    blank_range(&p, f->span_start, t.start);
                }
                f->flags &= (uint8_t)~(FL_IN_FIELD_INIT | FL_DECLARE_ABSTRACT);
                /* Fall through to close CTX_CLASS */
            } else if (t.newline_before && p.prev_ended_expr && !is_expr_cont_tok(&p, &t)) {
                if (f->flags & FL_DECLARE_ABSTRACT) {
                    blank_range(&p, f->span_start, p.prev_end);
                }
                f->flags &= (uint8_t)~(FL_IN_FIELD_INIT | FL_DECLARE_ABSTRACT);
                f->flags2 |= FL2_CLASS_MEM_START;
                p.prev_ended_expr = 0;
                p.can_start_regex = 1;
                continue;
            }
        }

        /* Check ASI termination for let/const/var declarations */
        if (f->decl_state == DECL_INIT && t.newline_before && p.prev_ended_expr &&
            !is_expr_cont_tok(&p, &t)) {
            f->decl_state = DECL_NONE;
            p.stmt_start = 1;
            p.prev_ended_expr = 0;
            p.can_start_regex = 1;
        } else if (f->decl_state == DECL_AFTER_BINDING && t.newline_before &&
                   t.kind != TOK_EQ && t.kind != TOK_COMMA && t.kind != TOK_COLON &&
                   t.kind != TOK_BANG && !tok_is(&p, &t, "in") && !tok_is(&p, &t, "of")) {
            f->decl_state = DECL_NONE;
            p.stmt_start = 1;
            p.prev_ended_expr = 0;
            p.can_start_regex = 1;
        }

        /* Decorators are forbidden everywhere outside strings/comments/regex */
        if (t.kind == TOK_AT) {
            return fail_at(&p, t.start, ERR_DECORATOR);
        }

        /* Template literal expression closing '}' -> resume template literal */
        if (t.kind == TOK_RBRACE && f->kind == CTX_TMPL_EXPR) {
            Tok cont = lex_template_body(p.src, p.len, t.start, 0, 0);
            p.pos = cont.end;
            p.prev_end = cont.end;
            if (cont.kind == TOK_TMPL_TAIL) {
                p.frame_top--;
                p.prev_ended_expr = 1;
                p.can_start_regex = 0;
                p.stmt_start = 0;
                p.after_dot = 0;
                p.prev_was_ident_or_rparen_rbrack = 0;
                p.prev_was_ident = 0;
            } else {
                /* TOK_TMPL_MID: stay in CTX_TMPL_EXPR, reset ternary_depth */
                f->ternary_depth = 0;
                f->decl_state = DECL_NONE;
                p.prev_ended_expr = 0;
                p.can_start_regex = 1;
                p.stmt_start = 0;
                p.after_dot = 0;
                p.prev_was_ident_or_rparen_rbrack = 0;
                p.prev_was_ident = 0;
            }
            continue;
        }

        /* Template literal start with ${ */
        if (t.kind == TOK_TMPL_HEAD) {
            if (push_frame(&p, CTX_TMPL_EXPR, 0, 0, 0, t.start) != 0) {
                return -1;
            }
            p.pos = t.end;
            p.prev_end = t.end;
            p.prev_ended_expr = 0;
            p.can_start_regex = 1;
            p.stmt_start = 0;
            p.after_dot = 0;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            continue;
        }

        /* Parameter-list special checks: `this: T [,]` and constructor param props */
        if (f->kind == CTX_PARAMS && (f->flags & FL_PARAM_START)) {
            if (t.kind != TOK_RPAREN && t.kind != TOK_COMMA) {
                /* Leading `this: T [,]` parameter (spec §7.10.4 #12) */
                if ((f->flags2 & FL2_FIRST_PARAM) && tok_is(&p, &t, "this")) {
                    Tok col = peek_at(&p, t.end, 0, 0);
                    if (col.kind == TOK_COLON) {
                        size_t tpos = col.end;
                        if (parse_type(&p, &tpos, 0) != 0) {
                            return -1;
                        }
                        Tok comma = peek_at(&p, tpos, 0, 0);
                        if (comma.kind == TOK_COMMA) {
                            tpos = comma.end;
                        }
                        blank_range(&p, t.start, tpos);
                        p.pos = tpos;
                        f->flags2 &= (uint8_t)~FL2_FIRST_PARAM;
                        continue;
                    }
                }
                /* Constructor parameter property (spec §7.10.5) */
                if ((f->flags & FL_IS_CTOR) && is_param_prop_mod(&p, &t)) {
                    Tok nxt = peek_at(&p, t.end, 0, 0);
                    if (nxt.kind == TOK_IDENT && !nxt.newline_before) {
                        return fail_at(&p, t.start, ERR_PARAM_PROP);
                    }
                }
                f->flags &= (uint8_t)~FL_PARAM_START;
                f->flags2 &= (uint8_t)~FL2_FIRST_PARAM;
            }
        }

        /* ---- Class header `implements A, B<...>` (spec §7.10.4 #10) ----- */
        if ((f->flags2 & FL2_CLASS_HDR) && tok_is(&p, &t, "implements") && !p.after_dot) {
            size_t imp_start = t.start;
            size_t pos = t.end;
            f->flags2 &= (uint8_t)~FL2_AFTER_EXTENDS;
            for (;;) {
                if (parse_type(&p, &pos, 0) != 0) {
                    return -1;
                }
                Tok sep = peek_at(&p, pos, 0, 0);
                if (sep.kind == TOK_COMMA) {
                    pos = sep.end;
                    continue;
                }
                break;
            }
            blank_range(&p, imp_start, pos);
            p.pos = pos;
            continue;
        }

        if ((f->flags2 & FL2_CLASS_HDR) && tok_is(&p, &t, "extends") && !p.after_dot) {
            f->flags2 |= FL2_AFTER_EXTENDS;
            p.pos = t.end;
            p.prev_end = t.end;
            p.prev_ended_expr = 0;
            p.can_start_regex = 1;
            p.after_dot = 0;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            continue;
        }

        /* ---- Statement-level keywords (not after '.' / '?.' and not obj key) */
        int is_obj_key_pos = (f->kind == CTX_OBJ) && (f->flags & FL_OBJ_EXPECT_KEY);
        if (!p.after_dot && !is_obj_key_pos && t.kind == TOK_IDENT) {
            /* Statement-start constructs */
            if (p.stmt_start && (f->kind == CTX_TOP || f->kind == CTX_BLOCK || f->kind == CTX_SWITCH)) {
                /* import */
                if (tok_is(&p, &t, "import")) {
                    if (handle_import(&p, &t) != 0) {
                        return -1;
                    }
                    continue;
                }

                /* export */
                if (tok_is(&p, &t, "export")) {
                    Tok t1 = peek_at(&p, t.end, 0, 0);
                    /* export = ... (forbidden) */
                    if (t1.kind == TOK_EQ) {
                        return fail_at(&p, t.start, ERR_IMP_EXP_EQ);
                    }
                    /* export as namespace ... (forbidden) */
                    if (tok_is(&p, &t1, "as")) {
                        Tok t2 = peek_at(&p, t1.end, 0, 0);
                        if (tok_is(&p, &t2, "namespace")) {
                            return fail_at(&p, t.start, ERR_IMP_EXP_EQ);
                        }
                    }
                    /* export declare ... */
                    if (tok_is(&p, &t1, "declare")) {
                        Tok t2 = peek_at(&p, t1.end, 0, 0);
                        if (is_declare_kw(&p, &t2) && !t2.newline_before) {
                            if (handle_declare(&p, t.start, &t2) != 0) {
                                return -1;
                            }
                            continue;
                        }
                    }
                    /* export interface ... */
                    if (tok_is(&p, &t1, "interface")) {
                        Tok t2 = peek_at(&p, t1.end, 0, 0);
                        if ((t2.kind == TOK_IDENT || t2.kind == TOK_LBRACE) && !t2.newline_before) {
                            if (handle_interface(&p, t.start, t1.end) != 0) {
                                return -1;
                            }
                            continue;
                        }
                    }
                    /* export default interface / function / abstract class */
                    if (tok_is(&p, &t1, "default")) {
                        Tok t2 = peek_at(&p, t1.end, 0, 0);
                        if (tok_is(&p, &t2, "interface") && !t2.newline_before) {
                            if (handle_interface(&p, t.start, t2.end) != 0) {
                                return -1;
                            }
                            continue;
                        }
                        if (tok_is(&p, &t2, "abstract") && !t2.newline_before) {
                            Tok t3 = peek_at(&p, t2.end, 0, 0);
                            if (tok_is(&p, &t3, "class") && !t3.newline_before) {
                                blank_range(&p, t2.start, t2.end);
                                p.pos = t2.end;
                                p.stmt_start = 0;
                                p.prev_ended_expr = 0;
                                continue;
                            }
                        }
                        if (tok_is(&p, &t2, "function")) {
                            p.pos = t2.end;
                            if (handle_function_after_kw(&p, t.start, 1) != 0) {
                                return -1;
                            }
                            continue;
                        }
                        if (tok_is(&p, &t2, "async")) {
                            Tok t3 = peek_at(&p, t2.end, 0, 0);
                            if (tok_is(&p, &t3, "function") && !t3.newline_before) {
                                p.pos = t3.end;
                                if (handle_function_after_kw(&p, t.start, 1) != 0) {
                                    return -1;
                                }
                                continue;
                            }
                        }
                        /* Regular export default <expr> */
                        p.pos = t1.end;
                        p.prev_end = t1.end;
                        p.stmt_start = 0;
                        p.prev_ended_expr = 0;
                        p.can_start_regex = 1;
                        continue;
                    }
                    /* export type ... */
                    if (tok_is(&p, &t1, "type")) {
                        Tok t2 = peek_at(&p, t1.end, 0, 0);
                        if (t2.kind == TOK_LBRACE || t2.kind == TOK_STAR) {
                            if (finish_type_only_imp_exp(&p, t.start, t1.end) != 0) {
                                return -1;
                            }
                            continue;
                        }
                        size_t after_eq = 0;
                        if (check_type_alias(&p, &t1, &after_eq)) {
                            if (handle_type_alias(&p, t.start, after_eq) != 0) {
                                return -1;
                            }
                            continue;
                        }
                    }
                    /* export { [type] A, B } [from ...] */
                    if (t1.kind == TOK_LBRACE) {
                        size_t bend = 0;
                        if (handle_named_specifiers(&p, &t1, &bend) != 0) {
                            return -1;
                        }
                        p.pos = bend;
                        Tok after = peek_at(&p, p.pos, 0, 0);
                        if (tok_is(&p, &after, "from")) {
                            Tok s = peek_at(&p, after.end, 0, 0);
                            if (s.kind == TOK_STRING) {
                                p.pos = s.end;
                                after = peek_at(&p, p.pos, 0, 0);
                            }
                        }
                        if (after.kind == TOK_SEMI) {
                            p.pos = after.end;
                        }
                        p.stmt_start = 1;
                        p.prev_ended_expr = 0;
                        p.can_start_regex = 1;
                        continue;
                    }
                    /* export * [as ns] from "..." */
                    if (t1.kind == TOK_STAR) {
                        size_t pos = t1.end;
                        for (;;) {
                            Tok s = peek_at(&p, pos, 0, 0);
                            if (s.kind == TOK_EOF) {
                                pos = s.end;
                                break;
                            }
                            if (s.kind == TOK_STRING) {
                                pos = s.end;
                                Tok semi = peek_at(&p, pos, 0, 0);
                                if (semi.kind == TOK_SEMI) {
                                    pos = semi.end;
                                }
                                break;
                            }
                            if (s.kind == TOK_SEMI) {
                                pos = s.end;
                                break;
                            }
                            pos = s.end;
                        }
                        p.pos = pos;
                        p.stmt_start = 1;
                        p.prev_ended_expr = 0;
                        p.can_start_regex = 1;
                        continue;
                    }
                    /* export function / async function (may be overload!) */
                    if (tok_is(&p, &t1, "function")) {
                        p.pos = t1.end;
                        if (handle_function_after_kw(&p, t.start, 1) != 0) {
                            return -1;
                        }
                        continue;
                    }
                    if (tok_is(&p, &t1, "async")) {
                        Tok t2 = peek_at(&p, t1.end, 0, 0);
                        if (tok_is(&p, &t2, "function") && !t2.newline_before) {
                            p.pos = t2.end;
                            if (handle_function_after_kw(&p, t.start, 1) != 0) {
                                return -1;
                            }
                            continue;
                        }
                    }
                    /* export abstract class */
                    if (tok_is(&p, &t1, "abstract")) {
                        Tok t2 = peek_at(&p, t1.end, 0, 0);
                        if (tok_is(&p, &t2, "class") && !t2.newline_before) {
                            blank_range(&p, t1.start, t1.end);
                            p.pos = t1.end;
                            p.stmt_start = 1;
                            continue;
                        }
                    }
                    /* export enum / export const enum / export namespace / export const/let/var/class */
                    p.pos = t.end;
                    p.stmt_start = 1;
                    p.prev_ended_expr = 0;
                    continue;
                }

                /* declare ... */
                if (tok_is(&p, &t, "declare")) {
                    Tok t1 = peek_at(&p, t.end, 0, 0);
                    if (is_declare_kw(&p, &t1) && !t1.newline_before) {
                        if (handle_declare(&p, t.start, &t1) != 0) {
                            return -1;
                        }
                        continue;
                    }
                }

                /* interface ... */
                if (tok_is(&p, &t, "interface")) {
                    Tok t1 = peek_at(&p, t.end, 0, 0);
                    if (t1.kind == TOK_IDENT && !t1.newline_before) {
                        if (handle_interface(&p, t.start, t.end) != 0) {
                            return -1;
                        }
                        continue;
                    }
                }

                /* type X<...> = ... */
                if (tok_is(&p, &t, "type")) {
                    size_t after_eq = 0;
                    if (check_type_alias(&p, &t, &after_eq)) {
                        if (handle_type_alias(&p, t.start, after_eq) != 0) {
                            return -1;
                        }
                        continue;
                    }
                }

                /* enum (forbidden §7.10.5) */
                if (tok_is(&p, &t, "enum")) {
                    Tok t1 = peek_at(&p, t.end, 0, 0);
                    if ((t1.kind == TOK_IDENT || t1.kind == TOK_LBRACE) && !t1.newline_before) {
                        return fail_at(&p, t.start, ERR_ENUM);
                    }
                }

                /* namespace / module X { ... } (forbidden §7.10.5) */
                if (tok_is(&p, &t, "namespace") || tok_is(&p, &t, "module")) {
                    Tok t1 = peek_at(&p, t.end, 0, 0);
                    if (t1.kind == TOK_IDENT && !t1.newline_before) {
                        Tok t2 = peek_at(&p, t1.end, 0, 0);
                        if (t2.kind == TOK_LBRACE || t2.kind == TOK_DOT) {
                            return fail_at(&p, t.start, ERR_NAMESPACE);
                        }
                    }
                }

                /* abstract class ... */
                if (tok_is(&p, &t, "abstract")) {
                    Tok t1 = peek_at(&p, t.end, 0, 0);
                    if (tok_is(&p, &t1, "class") && !t1.newline_before) {
                        blank_range(&p, t.start, t.end);
                        p.pos = t.end;
                        continue;
                    }
                }

                /* case / default */
                if (tok_is(&p, &t, "case")) {
                    f->flags |= FL_IN_CASE;
                    p.pos = t.end;
                    p.prev_end = t.end;
                    p.stmt_start = 0;
                    p.prev_ended_expr = 0;
                    p.can_start_regex = 1;
                    p.prev_was_ident_or_rparen_rbrack = 0;
                    p.prev_was_ident = 0;
                    continue;
                }
                if (tok_is(&p, &t, "default")) {
                    Tok col = peek_at(&p, t.end, 0, 0);
                    if (col.kind == TOK_COLON) {
                        p.pos = col.end;
                        p.prev_end = col.end;
                        p.stmt_start = 1;
                        p.prev_ended_expr = 0;
                        p.can_start_regex = 1;
                        p.prev_was_ident_or_rparen_rbrack = 0;
                        p.prev_was_ident = 0;
                        continue;
                    }
                }
            }

            /* `const enum` (forbidden §7.10.5) */
            if (tok_is(&p, &t, "const")) {
                Tok nxt = peek_at(&p, t.end, 0, 0);
                if (tok_is(&p, &nxt, "enum") && !nxt.newline_before) {
                    return fail_at(&p, nxt.start, ERR_ENUM);
                }
            }

            /* `let` / `const` / `var` variable declarations */
            if ((tok_is(&p, &t, "let") || tok_is(&p, &t, "const") || tok_is(&p, &t, "var")) &&
                (f->kind == CTX_TOP || f->kind == CTX_BLOCK || f->kind == CTX_SWITCH ||
                 (f->kind == CTX_PAREN && (f->flags2 & FL2_FOR_PAREN)))) {
                Tok nxt = peek_at(&p, t.end, 0, 0);
                if (nxt.kind == TOK_IDENT || nxt.kind == TOK_LBRACE || nxt.kind == TOK_LBRACKET) {
                    f->decl_state = DECL_BINDING;
                    p.pos = t.end;
                    p.prev_end = t.end;
                    p.stmt_start = 0;
                    p.prev_ended_expr = 0;
                    p.can_start_regex = 0;
                    p.prev_was_ident_or_rparen_rbrack = 0;
                    p.prev_was_ident = 0;
                    continue;
                }
            }

            /* `function` (declaration or expression) */
            if (tok_is(&p, &t, "function")) {
                int can_ov = p.stmt_start &&
                             (f->kind == CTX_TOP || f->kind == CTX_BLOCK || f->kind == CTX_SWITCH);
                p.expect_fn_expr_block = can_ov ? 0U : 1U;
                p.pos = t.end;
                if (handle_function_after_kw(&p, t.start, can_ov) != 0) {
                    return -1;
                }
                continue;
            }

            /* `async function` or `async <T>(...) =>` */
            if (tok_is(&p, &t, "async")) {
                Tok nxt = peek_at(&p, t.end, 0, 0);
                if (tok_is(&p, &nxt, "function") && !nxt.newline_before) {
                    int can_ov = p.stmt_start &&
                                 (f->kind == CTX_TOP || f->kind == CTX_BLOCK || f->kind == CTX_SWITCH);
                    p.expect_fn_expr_block = can_ov ? 0U : 1U;
                    p.pos = nxt.end;
                    if (handle_function_after_kw(&p, t.start, can_ov) != 0) {
                        return -1;
                    }
                    continue;
                }
                if (nxt.kind == TOK_LT && !nxt.newline_before) {
                    size_t gt_end = 0;
                    if (is_generic_arrow_at(&p, &nxt, &gt_end)) {
                        blank_range(&p, nxt.start, gt_end);
                        p.pos = gt_end;
                        p.prev_end = gt_end;
                        p.stmt_start = 0;
                        p.prev_ended_expr = 0;
                        p.can_start_regex = 0;
                        continue;
                    }
                }
            }

            /* `class` (declaration or expression) */
            if (tok_is(&p, &t, "class")) {
                size_t pos = t.end;
                Tok nxt = peek_at(&p, pos, 0, 0);
                if (nxt.kind == TOK_IDENT && !tok_is(&p, &nxt, "extends") &&
                    !tok_is(&p, &nxt, "implements")) {
                    pos = nxt.end;
                    nxt = peek_at(&p, pos, 0, 0);
                }
                if (nxt.kind == TOK_LT) {
                    size_t gend = 0;
                    if (skip_balanced(&p, &nxt, &gend, 1, 0) != 0) {
                        return -1;
                    }
                    blank_range(&p, nxt.start, gend);
                    pos = gend;
                }
                f->flags2 |= FL2_CLASS_HDR;
                p.expect_class_body = 1;
                p.pos = pos;
                p.prev_end = pos;
                p.stmt_start = 0;
                p.prev_ended_expr = 0;
                p.can_start_regex = 0;
                p.prev_was_ident_or_rparen_rbrack = 0;
                p.prev_was_ident = 0;
                continue;
            }

            /* Control statements whose `(...)` is followed by a statement, not an expression */
            if (tok_is(&p, &t, "if") || tok_is(&p, &t, "while") ||
                tok_is(&p, &t, "with") || tok_is(&p, &t, "for") ||
                tok_is(&p, &t, "switch")) {
                p.expect_control_paren = 1;
                if (tok_is(&p, &t, "for")) {
                    p.expect_for_paren = 1;
                }
                if (tok_is(&p, &t, "switch")) {
                    p.expect_paren_type = PTYPE_SWITCH;
                }
                p.pos = t.end;
                p.prev_end = t.end;
                p.stmt_start = 0;
                p.prev_ended_expr = 0;
                p.can_start_regex = 0;
                p.prev_was_ident_or_rparen_rbrack = 0;
                p.prev_was_ident = 0;
                continue;
            }

            if (tok_is(&p, &t, "else") || tok_is(&p, &t, "do") ||
                tok_is(&p, &t, "try") || tok_is(&p, &t, "finally")) {
                p.pos = t.end;
                p.prev_end = t.end;
                p.stmt_start = 1;
                p.prev_ended_expr = 0;
                p.can_start_regex = 1;
                p.prev_was_ident_or_rparen_rbrack = 0;
                p.prev_was_ident = 0;
                continue;
            }

            if (tok_is(&p, &t, "catch")) {
                p.expect_fn_body = 1;
                p.expect_paren_type = PTYPE_CATCH;
                p.pos = t.end;
                p.prev_end = t.end;
                p.stmt_start = 0;
                p.prev_ended_expr = 0;
                p.can_start_regex = 0;
                p.prev_was_ident_or_rparen_rbrack = 0;
                p.prev_was_ident = 0;
                continue;
            }

            /* `new` -> mark AFTER_NEW for Item 7 `new Name<T>` without parens */
            if (tok_is(&p, &t, "new")) {
                f->flags2 |= FL2_AFTER_NEW;
                p.pos = t.end;
                p.prev_end = t.end;
                p.stmt_start = 0;
                p.prev_ended_expr = 0;
                p.can_start_regex = 1;
                p.prev_was_ident_or_rparen_rbrack = 0;
                p.prev_was_ident = 0;
                continue;
            }

            /* `as T`, `as const`, `satisfies T` (spec §7.10.4 #8) */
            if ((tok_is(&p, &t, "as") || tok_is(&p, &t, "satisfies")) &&
                p.prev_ended_expr && !t.newline_before) {
                Tok nxt = peek_at(&p, t.end, 0, 0);
                /* Ensure it's not an identifier use like `as = 1` or `as(` */
                if (nxt.kind != TOK_EQ && nxt.kind != TOK_SEMI &&
                    nxt.kind != TOK_COMMA && nxt.kind != TOK_RPAREN &&
                    nxt.kind != TOK_RBRACKET && nxt.kind != TOK_RBRACE &&
                    nxt.kind != TOK_COLON && nxt.kind != TOK_DOT) {
                    size_t end = t.end;
                    if (tok_is(&p, &t, "as") && tok_is(&p, &nxt, "const")) {
                        end = nxt.end;
                    } else {
                        if (parse_type(&p, &end, 0) != 0) {
                            return -1;
                        }
                    }
                    blank_range(&p, t.start, end);
                    p.pos = end;
                    p.prev_end = end;
                    /* Expression still ended; division '/' and chained 'as' remain valid */
                    p.prev_ended_expr = 1;
                    p.can_start_regex = 0;
                    p.prev_was_ident_or_rparen_rbrack = 0;
                    p.prev_was_ident = 0;
                    continue;
                }
            }

            /* `in` / `of` inside `for (const x: T of arr)` ends DECL_AFTER_BINDING */
            if (f->decl_state == DECL_AFTER_BINDING &&
                (tok_is(&p, &t, "in") || tok_is(&p, &t, "of"))) {
                f->decl_state = DECL_INIT;
                p.pos = t.end;
                p.prev_end = t.end;
                p.stmt_start = 0;
                p.prev_ended_expr = 0;
                p.can_start_regex = 1;
                p.prev_was_ident_or_rparen_rbrack = 0;
                p.prev_was_ident = 0;
                continue;
            }
        }

        /* ---- Object literal key/method handling ------------------------- */
        if (f->kind == CTX_OBJ && (f->flags & FL_OBJ_EXPECT_KEY)) {
            if (t.kind == TOK_ELLIPSIS) {
                /* Spread `{ ...obj }` -> expression follows */
                f->flags &= (uint8_t)~FL_OBJ_EXPECT_KEY;
                p.pos = t.end;
                p.prev_end = t.end;
                p.prev_ended_expr = 0;
                p.can_start_regex = 1;
                p.after_dot = 0;
                continue;
            }
            if (t.kind == TOK_STAR ||
                (t.kind == TOK_IDENT &&
                 (tok_is(&p, &t, "get") || tok_is(&p, &t, "set") || tok_is(&p, &t, "async")))) {
                Tok nxt = peek_at(&p, t.end, 0, 0);
                if (!nxt.newline_before &&
                    (nxt.kind == TOK_IDENT || nxt.kind == TOK_STRING ||
                     nxt.kind == TOK_NUMBER || nxt.kind == TOK_LBRACKET ||
                     nxt.kind == TOK_STAR)) {
                    /* Method modifier in object literal: keep modifier and stay in EXPECT_KEY */
                    p.pos = t.end;
                    p.prev_end = t.end;
                    p.after_dot = 0;
                    continue;
                }
            }
            if (t.kind == TOK_IDENT || t.kind == TOK_STRING || t.kind == TOK_NUMBER) {
                Tok nxt = peek_at(&p, t.end, 0, 0);
                if (nxt.kind == TOK_LT && !nxt.newline_before) {
                    /* Generic object method: `{ m<T>(x: T): T {} }` */
                    size_t gend = 0;
                    if (skip_balanced(&p, &nxt, &gend, 1, 1) == 0) {
                        Tok lp = peek_at(&p, gend, 0, 0);
                        if (lp.kind == TOK_LPAREN) {
                            blank_range(&p, nxt.start, gend);
                            f->flags &= (uint8_t)~FL_OBJ_EXPECT_KEY;
                            if (push_frame(&p, CTX_PARAMS, FL_PARAM_START, FL2_FIRST_PARAM, 0, lp.start) != 0) {
                                return -1;
                            }
                            p.pos = lp.end;
                            p.prev_end = lp.end;
                            p.prev_ended_expr = 0;
                            p.can_start_regex = 1;
                            continue;
                        }
                    }
                }
                if (nxt.kind == TOK_LPAREN) {
                    /* Object method: `{ m(x: number): number {} }` */
                    f->flags &= (uint8_t)~FL_OBJ_EXPECT_KEY;
                    if (push_frame(&p, CTX_PARAMS, FL_PARAM_START, FL2_FIRST_PARAM, 0, nxt.start) != 0) {
                        return -1;
                    }
                    p.pos = nxt.end;
                    p.prev_end = nxt.end;
                    p.prev_ended_expr = 0;
                    p.can_start_regex = 1;
                    continue;
                }
                if (nxt.kind == TOK_COLON) {
                    /* Normal object property `key: value` */
                    f->flags &= (uint8_t)~FL_OBJ_EXPECT_KEY;
                    p.pos = nxt.end;
                    p.prev_end = nxt.end;
                    p.prev_ended_expr = 0;
                    p.can_start_regex = 1;
                    p.stmt_start = 0;
                    p.after_dot = 0;
                    p.prev_was_ident_or_rparen_rbrack = 0;
                    p.prev_was_ident = 0;
                    continue;
                }
                /* Shorthand property `{ a, b }` or destructuring default `{ a = 1 }` */
                f->flags &= (uint8_t)~FL_OBJ_EXPECT_KEY;
                p.pos = t.end;
                p.prev_end = t.end;
                p.prev_ended_expr = 1;
                p.can_start_regex = 0;
                p.after_dot = 0;
                p.prev_was_ident_or_rparen_rbrack = (t.kind == TOK_IDENT) ? 1U : 0U;
                p.prev_was_ident = (t.kind == TOK_IDENT) ? 1U : 0U;
                continue;
            }
            if (t.kind == TOK_LBRACKET) {
                /* Computed property `{ [expr]: val }` or `{ [expr]() {} }` */
                f->flags &= (uint8_t)~FL_OBJ_EXPECT_KEY;
                f->flags2 |= FL2_OBJ_METHOD_KEY;
                if (push_frame(&p, CTX_BRACKET, 0, 0, 0, t.start) != 0) {
                    return -1;
                }
                p.pos = t.end;
                p.prev_end = t.end;
                p.prev_ended_expr = 0;
                p.can_start_regex = 1;
                continue;
            }
        }

        /* ---- Non-null assertion / definite-assignment '!' (spec §7.10.4 #2, #9) */
        if (t.kind == TOK_BANG) {
            /* Definite assignment in let/const/var: `let x!: T` */
            if (f->decl_state == DECL_AFTER_BINDING) {
                Tok col = peek_at(&p, t.end, 0, 0);
                if (col.kind == TOK_COLON) {
                    size_t tpos = col.end;
                    if (parse_type(&p, &tpos, 0) != 0) {
                        return -1;
                    }
                    blank_range(&p, t.start, tpos);
                    p.pos = tpos;
                    p.prev_end = tpos;
                    continue;
                }
            }
            /* Postfix non-null assertion: adjacent to ident, ')' or ']', next byte != '=' */
            if (p.prev_was_ident_or_rparen_rbrack && p.prev_end == t.start) {
                blank_range(&p, t.start, t.end);
                p.pos = t.end;
                p.prev_end = t.end;
                p.prev_ended_expr = 1;
                p.can_start_regex = 0;
                /* Allow chained x!! */
                p.prev_was_ident_or_rparen_rbrack = 1;
                p.prev_was_ident = 0;
                continue;
            }
        }

        /* ---- Optional marker '?' vs ternary '?' (spec §7.10.4 #2) ------- */
        if (t.kind == TOK_QUESTION) {
            Tok nxt = peek_at(&p, t.end, 0, 0);
            if ((f->kind == CTX_PARAMS || f->kind == CTX_PAREN) &&
                f->ternary_depth == 0 &&
                (nxt.kind == TOK_COLON || nxt.kind == TOK_COMMA ||
                 nxt.kind == TOK_RPAREN || nxt.kind == TOK_EQ)) {
                /* Optional parameter marker `?` (and optional `: Type`) */
                size_t end = t.end;
                if (nxt.kind == TOK_COLON) {
                    end = nxt.end;
                    if (parse_type(&p, &end, 0) != 0) {
                        return -1;
                    }
                }
                blank_range(&p, t.start, end);
                p.pos = end;
                p.prev_end = end;
                continue;
            }
            /* Ternary operator '?' */
            if (f->ternary_depth < 255U) {
                f->ternary_depth++;
            }
            p.pos = t.end;
            p.prev_end = t.end;
            p.prev_ended_expr = 0;
            p.stmt_start = 0;
            p.can_start_regex = 1;
            p.after_dot = 0;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            continue;
        }

        /* ---- Colon ':' disambiguation (spec §7.10.4 #1) ----------------- */
        if (t.kind == TOK_COLON) {
            /* 1. Ternary ':' on same nesting depth */
            if (f->ternary_depth > 0) {
                f->ternary_depth--;
                p.pos = t.end;
                p.prev_end = t.end;
                p.prev_ended_expr = 0;
                p.stmt_start = 0;
                p.can_start_regex = 1;
                p.after_dot = 0;
                p.prev_was_ident_or_rparen_rbrack = 0;
                p.prev_was_ident = 0;
                continue;
            }
            /* 2. switch case ':' */
            if (f->flags & FL_IN_CASE) {
                f->flags &= (uint8_t)~FL_IN_CASE;
                p.pos = t.end;
                p.prev_end = t.end;
                p.prev_ended_expr = 0;
                p.stmt_start = 1;
                p.can_start_regex = 1;
                p.after_dot = 0;
                p.prev_was_ident_or_rparen_rbrack = 0;
                p.prev_was_ident = 0;
                continue;
            }
            /* 3. Variable declaration type annotation (`let x: T`, `const {a}: T`) */
            if (f->decl_state == DECL_AFTER_BINDING) {
                size_t tpos = t.end;
                if (parse_type(&p, &tpos, 0) != 0) {
                    return -1;
                }
                blank_range(&p, t.start, tpos);
                p.pos = tpos;
                p.prev_end = tpos;
                continue;
            }
            /* 4. Parameter type annotation inside CTX_PARAMS or CTX_PAREN (arrow params) */
            if (f->kind == CTX_PARAMS ||
                (f->kind == CTX_PAREN && !(f->flags2 & FL2_FOR_PAREN))) {
                size_t tpos = t.end;
                if (parse_type(&p, &tpos, 0) != 0) {
                    return -1;
                }
                blank_range(&p, t.start, tpos);
                p.pos = tpos;
                p.prev_end = tpos;
                continue;
            }
            /* 5. Otherwise: label `outer:` in block, or computed key `[k]: val` in obj */
            p.pos = t.end;
            p.prev_end = t.end;
            p.prev_ended_expr = 0;
            p.stmt_start = (f->kind == CTX_TOP || f->kind == CTX_BLOCK || f->kind == CTX_SWITCH) ? 1U : 0U;
            p.can_start_regex = 1;
            p.after_dot = 0;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            continue;
        }

        /* ---- '<': TypeArgs, Generic Arrow, JSX, Cast, or Comparison ----- */
        if (t.kind == TOK_LT) {
            /* Case A: Type arguments directly after identifier (spec §7.10.4 #7) */
            if (p.prev_was_ident && p.prev_end == t.start) {
                size_t gt_end = 0;
                if (try_parse_type_args(&p, &t, &gt_end) == 0) {
                    Tok after = peek_at(&p, gt_end, 0, 0);
                    int is_type_args = 0;
                    if (after.kind == TOK_LPAREN) {
                        is_type_args = 1;
                    } else if (f->flags2 & FL2_AFTER_NEW) {
                        if (after.kind == TOK_LBRACE || after.kind == TOK_SEMI ||
                            after.kind == TOK_COMMA || after.kind == TOK_RPAREN ||
                            after.kind == TOK_RBRACKET || after.kind == TOK_RBRACE ||
                            after.kind == TOK_COLON || after.kind == TOK_DOT ||
                            after.kind == TOK_QDOT || after.newline_before ||
                            after.kind == TOK_EOF) {
                            is_type_args = 1;
                        }
                    } else if (f->flags2 & FL2_AFTER_EXTENDS) {
                        if (after.kind == TOK_LBRACE || after.kind == TOK_SEMI ||
                            after.kind == TOK_COMMA || after.kind == TOK_RPAREN ||
                            tok_is(&p, &after, "implements") || after.newline_before) {
                            is_type_args = 1;
                        }
                    }
                    if (is_type_args) {
                        blank_range(&p, t.start, gt_end);
                        p.pos = gt_end;
                        p.prev_end = gt_end;
                        p.prev_was_ident = 0;
                        p.prev_was_ident_or_rparen_rbrack = 0;
                        f->flags2 &= (uint8_t)~(FL2_AFTER_NEW | FL2_AFTER_EXTENDS);
                        continue;
                    }
                }
            }
            /* Case B: '<' in expression-start position -> Generic Arrow, JSX, or <T>cast */
            if (!p.prev_ended_expr) {
                size_t gt_end = 0;
                if (is_generic_arrow_at(&p, &t, &gt_end)) {
                    blank_range(&p, t.start, gt_end);
                    p.pos = gt_end;
                    p.prev_end = gt_end;
                    p.stmt_start = 0;
                    p.prev_ended_expr = 0;
                    p.can_start_regex = 0;
                    continue;
                }
                if (classify_jsx_vs_cast(&p, &t)) {
                    return fail_at(&p, t.start, ERR_JSX);
                }
                return fail_at(&p, t.start, ERR_ANGLE_CAST);
            }
            /* Otherwise: binary comparison '<' -> leave intact */
        }

        /* ---- Delimiters: ( ) [ ] { } ------------------------------------ */
        if (t.kind == TOK_LPAREN) {
            uint8_t fl = p.expect_control_paren ? FL_CONTROL_PAREN : 0U;
            uint8_t fl2 = p.expect_for_paren ? FL2_FOR_PAREN : 0U;
            uint8_t pt = p.expect_paren_type;
            p.expect_control_paren = 0;
            p.expect_for_paren = 0;
            p.expect_paren_type = PTYPE_NORMAL;
            if (push_frame(&p, CTX_PAREN, fl, fl2, 0, t.start) != 0) {
                return -1;
            }
            p.frames[p.frame_top].ptype = pt;
            p.pos = t.end;
            p.prev_end = t.end;
            p.stmt_start = 0;
            p.prev_ended_expr = 0;
            p.can_start_regex = 1;
            p.after_dot = 0;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            continue;
        }

        if (t.kind == TOK_RPAREN) {
            uint8_t popped_kind = f->kind;
            uint8_t popped_fl = f->flags;
            uint8_t popped_pt = f->ptype;
            uint32_t popped_span = f->span_start;
            if (p.frame_top > 0) {
                p.frame_top--;
            }
            Frame* pf = &p.frames[p.frame_top];
            p.pos = t.end;
            p.prev_end = t.end;
            p.after_dot = 0;

            if (popped_kind == CTX_PARAMS) {
                /* Function/method return type annotation `: RetType` */
                Tok after = peek_at(&p, p.pos, 0, 0);
                if (after.kind == TOK_COLON) {
                    size_t rpos = after.end;
                    if (parse_type(&p, &rpos, 0) != 0) {
                        return -1;
                    }
                    blank_range(&p, after.start, rpos);
                    p.pos = rpos;
                    p.prev_end = rpos;
                    after = peek_at(&p, p.pos, 0, 0);
                }
                if (after.kind == TOK_LBRACE) {
                    p.expect_fn_body = 1;
                    p.stmt_start = 0;
                    p.prev_ended_expr = 0;
                    p.can_start_regex = 0;
                } else if (popped_fl & FL_CAN_OVERLOAD) {
                    /* Overload or abstract method signature without body -> blank entire decl */
                    if (after.kind == TOK_SEMI) {
                        p.pos = after.end;
                    }
                    blank_range(&p, popped_span, p.pos);
                    if (pf->kind == CTX_CLASS) {
                        pf->flags &= (uint8_t)~FL_DECLARE_ABSTRACT;
                        pf->flags2 |= FL2_CLASS_MEM_START;
                    } else {
                        p.stmt_start = 1;
                    }
                    p.prev_ended_expr = 0;
                    p.can_start_regex = 1;
                }
                p.prev_was_ident_or_rparen_rbrack = 0;
                p.prev_was_ident = 0;
                continue;
            }

            if ((popped_fl & FL_CONTROL_PAREN) || popped_pt == PTYPE_CATCH) {
                /* After `if (...)`, `while (...)`, `for (...)`, `switch (...)`, `catch (...)` */
                if (popped_pt == PTYPE_SWITCH) {
                    p.expect_switch_body = 1;
                } else if (popped_pt == PTYPE_CATCH) {
                    p.expect_fn_body = 1;
                }
                p.stmt_start = 1;
                p.prev_ended_expr = 0;
                p.can_start_regex = 1;
                p.prev_was_ident_or_rparen_rbrack = 0;
                p.prev_was_ident = 0;
                continue;
            }

            /* Normal `)`: check for arrow function return type `): Type =>` */
            {
                Tok after = peek_at(&p, p.pos, 0, 0);
                if (after.kind == TOK_COLON && !(pf->flags & FL_IN_CASE)) {
                    int do_strip = 0;
                    if (pf->ternary_depth == 0) {
                        do_strip = 1;
                    } else if (is_arrow_return_type_in_ternary(&p, after.end)) {
                        do_strip = 1;
                    }
                    if (do_strip) {
                        size_t rpos = after.end;
                        if (parse_type(&p, &rpos, 0) != 0) {
                            return -1;
                        }
                        blank_range(&p, after.start, rpos);
                        p.pos = rpos;
                        p.prev_end = rpos;
                        p.stmt_start = 0;
                        p.prev_ended_expr = 1;
                        p.can_start_regex = 0;
                        p.prev_was_ident_or_rparen_rbrack = 0;
                        p.prev_was_ident = 0;
                        continue;
                    }
                }
            }

            p.stmt_start = 0;
            p.prev_ended_expr = 1;
            p.can_start_regex = 0;
            p.prev_was_ident_or_rparen_rbrack = 1;
            p.prev_was_ident = 0;
            continue;
        }

        if (t.kind == TOK_LBRACKET) {
            if (push_frame(&p, CTX_BRACKET, 0, 0, 0, t.start) != 0) {
                return -1;
            }
            p.pos = t.end;
            p.prev_end = t.end;
            p.stmt_start = 0;
            p.prev_ended_expr = 0;
            p.can_start_regex = 1;
            p.after_dot = 0;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            continue;
        }

        if (t.kind == TOK_RBRACKET) {
            uint32_t popped_span = f->span_start;
            if (p.frame_top > 0) {
                p.frame_top--;
            }
            Frame* pf = &p.frames[p.frame_top];
            p.pos = t.end;
            p.prev_end = t.end;
            p.after_dot = 0;

            /* Destructuring array binding `let [a, b]: T = ...` */
            if (pf->decl_state == DECL_BINDING) {
                pf->decl_state = DECL_AFTER_BINDING;
            }

            /* Computed member in class body `[expr]...` */
            if (pf->kind == CTX_CLASS && !(pf->flags & FL_IN_FIELD_INIT)) {
                Tok nxt = peek_at(&p, p.pos, 0, 0);
                if (nxt.kind == TOK_QUESTION || nxt.kind == TOK_BANG) {
                    blank_range(&p, nxt.start, nxt.end);
                    p.pos = nxt.end;
                    nxt = peek_at(&p, p.pos, 0, 0);
                }
                if (nxt.kind == TOK_LT && !nxt.newline_before) {
                    size_t gend = 0;
                    if (skip_balanced(&p, &nxt, &gend, 1, 0) != 0) {
                        return -1;
                    }
                    blank_range(&p, nxt.start, gend);
                    p.pos = gend;
                    nxt = peek_at(&p, p.pos, 0, 0);
                }
                if (nxt.kind == TOK_LPAREN) {
                    if (push_frame(&p, CTX_PARAMS, FL_PARAM_START | FL_CAN_OVERLOAD,
                                   FL2_FIRST_PARAM, popped_span, nxt.start) != 0) {
                        return -1;
                    }
                    p.pos = nxt.end;
                    p.prev_end = nxt.end;
                    p.prev_ended_expr = 0;
                    p.can_start_regex = 1;
                    continue;
                }
                if (nxt.kind == TOK_COLON) {
                    size_t tpos = nxt.end;
                    if (parse_type(&p, &tpos, 0) != 0) {
                        return -1;
                    }
                    blank_range(&p, nxt.start, tpos);
                    p.pos = tpos;
                    nxt = peek_at(&p, p.pos, 0, 0);
                }
                if (nxt.kind == TOK_EQ) {
                    p.pos = nxt.end;
                    pf->flags |= FL_IN_FIELD_INIT;
                } else {
                    if (nxt.kind == TOK_SEMI) {
                        p.pos = nxt.end;
                    }
                    if (pf->flags & FL_DECLARE_ABSTRACT) {
                        blank_range(&p, popped_span, p.pos);
                        pf->flags &= (uint8_t)~FL_DECLARE_ABSTRACT;
                    }
                    pf->flags2 |= FL2_CLASS_MEM_START;
                }
                p.prev_ended_expr = 0;
                p.can_start_regex = 1;
                continue;
            }

            /* Computed key in object literal `{ [expr](x: T): U {} }` */
            if (pf->kind == CTX_OBJ && (pf->flags2 & FL2_OBJ_METHOD_KEY)) {
                pf->flags2 &= (uint8_t)~FL2_OBJ_METHOD_KEY;
                Tok nxt = peek_at(&p, p.pos, 0, 0);
                if (nxt.kind == TOK_LT && !nxt.newline_before) {
                    size_t gend = 0;
                    if (skip_balanced(&p, &nxt, &gend, 1, 1) == 0) {
                        Tok lp = peek_at(&p, gend, 0, 0);
                        if (lp.kind == TOK_LPAREN) {
                            blank_range(&p, nxt.start, gend);
                            if (push_frame(&p, CTX_PARAMS, FL_PARAM_START, FL2_FIRST_PARAM, 0, lp.start) != 0) {
                                return -1;
                            }
                            p.pos = lp.end;
                            p.prev_end = lp.end;
                            p.prev_ended_expr = 0;
                            p.can_start_regex = 1;
                            continue;
                        }
                    }
                }
                if (nxt.kind == TOK_LPAREN) {
                    if (push_frame(&p, CTX_PARAMS, FL_PARAM_START, FL2_FIRST_PARAM, 0, nxt.start) != 0) {
                        return -1;
                    }
                    p.pos = nxt.end;
                    p.prev_end = nxt.end;
                    p.prev_ended_expr = 0;
                    p.can_start_regex = 1;
                    continue;
                }
            }

            p.stmt_start = 0;
            p.prev_ended_expr = 1;
            p.can_start_regex = 0;
            p.prev_was_ident_or_rparen_rbrack = 1;
            p.prev_was_ident = 0;
            continue;
        }

        if (t.kind == TOK_LBRACE) {
            uint8_t new_kind = CTX_OBJ;
            uint8_t new_fl = 0;
            uint8_t new_fl2 = 0;

            if (p.expect_class_body) {
                new_kind = CTX_CLASS;
                new_fl2 = FL2_CLASS_MEM_START;
                f->flags2 &= (uint8_t)~(FL2_CLASS_HDR | FL2_AFTER_EXTENDS);
                p.expect_class_body = 0;
            } else if (p.expect_switch_body) {
                new_kind = CTX_SWITCH;
                p.expect_switch_body = 0;
            } else if (p.expect_fn_body) {
                new_kind = CTX_BLOCK;
                if (p.expect_fn_expr_block) {
                    new_fl2 |= FL2_EXPR_BLOCK;
                    p.expect_fn_expr_block = 0;
                }
                p.expect_fn_body = 0;
            } else if (p.stmt_start &&
                       (f->kind == CTX_TOP || f->kind == CTX_BLOCK || f->kind == CTX_SWITCH)) {
                new_kind = CTX_BLOCK;
            } else {
                new_kind = CTX_OBJ;
                new_fl = FL_OBJ_EXPECT_KEY;
            }

            if (push_frame(&p, new_kind, new_fl, new_fl2, 0, t.start) != 0) {
                return -1;
            }
            p.pos = t.end;
            p.prev_end = t.end;
            p.stmt_start = (new_kind == CTX_BLOCK || new_kind == CTX_SWITCH) ? 1U : 0U;
            p.prev_ended_expr = 0;
            p.can_start_regex = 1;
            p.after_dot = 0;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            continue;
        }

        if (t.kind == TOK_RBRACE) {
            uint8_t popped_kind = f->kind;
            uint8_t popped_fl2 = f->flags2;
            if (p.frame_top > 0) {
                p.frame_top--;
            }
            Frame* pf = &p.frames[p.frame_top];
            p.pos = t.end;
            p.prev_end = t.end;
            p.after_dot = 0;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;

            if (popped_kind == CTX_OBJ) {
                if (pf->decl_state == DECL_BINDING) {
                    pf->decl_state = DECL_AFTER_BINDING;
                }
                p.stmt_start = 0;
                p.prev_ended_expr = 1;
                p.can_start_regex = 0;
            } else if (popped_kind == CTX_BLOCK && pf->kind == CTX_CLASS &&
                       !(pf->flags & FL_IN_FIELD_INIT)) {
                /* Method or static{} block inside class body finished */
                pf->flags2 |= FL2_CLASS_MEM_START;
                p.stmt_start = 0;
                p.prev_ended_expr = 0;
                p.can_start_regex = 1;
            } else if (popped_kind == CTX_BLOCK && (popped_fl2 & FL2_EXPR_BLOCK)) {
                /* Function expression or arrow function body */
                p.stmt_start = 0;
                p.prev_ended_expr = 1;
                p.can_start_regex = 1;
            } else {
                p.stmt_start = 1;
                p.prev_ended_expr = 0;
                p.can_start_regex = 1;
            }
            continue;
        }

        /* ---- Punctuation & state transitions ---------------------------- */
        if (t.kind == TOK_SEMI) {
            f->decl_state = DECL_NONE;
            f->ternary_depth = 0;
            f->flags &= (uint8_t)~FL_IN_CASE;
            f->flags2 &= (uint8_t)~FL2_AFTER_NEW;
            p.pos = t.end;
            p.prev_end = t.end;
            p.stmt_start = 1;
            p.prev_ended_expr = 0;
            p.can_start_regex = 1;
            p.after_dot = 0;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            continue;
        }

        if (t.kind == TOK_COMMA) {
            f->flags2 &= (uint8_t)~FL2_AFTER_NEW;
            if (f->kind == CTX_OBJ) {
                f->flags |= FL_OBJ_EXPECT_KEY;
            }
            if (f->kind == CTX_PARAMS) {
                f->flags |= FL_PARAM_START;
                f->flags2 &= (uint8_t)~FL2_FIRST_PARAM;
            }
            if (f->decl_state == DECL_INIT || f->decl_state == DECL_AFTER_BINDING) {
                f->decl_state = DECL_BINDING;
            }
            p.pos = t.end;
            p.prev_end = t.end;
            p.stmt_start = 0;
            p.prev_ended_expr = 0;
            p.can_start_regex = 1;
            p.after_dot = 0;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            continue;
        }

        if (t.kind == TOK_ARROW) {
            p.expect_fn_body = 1;
            p.expect_fn_expr_block = 1;
            p.pos = t.end;
            p.prev_end = t.end;
            p.stmt_start = 0;
            p.prev_ended_expr = 0;
            p.can_start_regex = 1;
            p.after_dot = 0;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            continue;
        }

        if (t.kind == TOK_EQ) {
            if (f->decl_state == DECL_AFTER_BINDING) {
                f->decl_state = DECL_INIT;
            }
            p.pos = t.end;
            p.prev_end = t.end;
            p.stmt_start = 0;
            p.prev_ended_expr = 0;
            p.can_start_regex = 1;
            p.after_dot = 0;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            continue;
        }

        if (t.kind == TOK_DOT || t.kind == TOK_QDOT) {
            p.pos = t.end;
            p.prev_end = t.end;
            p.stmt_start = 0;
            p.prev_ended_expr = 0;
            p.can_start_regex = 0;
            p.after_dot = 1;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            continue;
        }

        /* ---- Default token consumption ---------------------------------- */
        p.pos = t.end;
        p.prev_end = t.end;
        p.stmt_start = 0;

        if (t.kind == TOK_IDENT || t.kind == TOK_PRIV_IDENT) {
            int non_end = (!p.after_dot && t.kind == TOK_IDENT && is_expr_non_ending_kw(&p, &t));
            int re_kw = (!p.after_dot && t.kind == TOK_IDENT && is_regex_prev_kw(&p, &t));
            if (f->decl_state == DECL_BINDING && !p.after_dot) {
                f->decl_state = DECL_AFTER_BINDING;
            }
            p.prev_ended_expr = non_end ? 0U : 1U;
            p.can_start_regex = re_kw ? 1U : 0U;
            p.prev_was_ident_or_rparen_rbrack = non_end ? 0U : 1U;
            p.prev_was_ident = non_end ? 0U : 1U;
            p.after_dot = 0;
        } else if (t.kind == TOK_NUMBER || t.kind == TOK_STRING ||
                   t.kind == TOK_REGEX || t.kind == TOK_TMPL_NO_SUB) {
            f->flags2 &= (uint8_t)~FL2_AFTER_NEW;
            p.prev_ended_expr = 1;
            p.can_start_regex = 0;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            p.after_dot = 0;
        } else if (t.kind == TOK_INCDEC) {
            f->flags2 &= (uint8_t)~FL2_AFTER_NEW;
            p.prev_ended_expr = 1;
            p.can_start_regex = 0;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            p.after_dot = 0;
        } else {
            f->flags2 &= (uint8_t)~FL2_AFTER_NEW;
            p.prev_ended_expr = 0;
            p.can_start_regex = 1;
            p.prev_was_ident_or_rparen_rbrack = 0;
            p.prev_was_ident = 0;
            p.after_dot = 0;
        }
    }

    return p.failed ? -1 : 0;
}
