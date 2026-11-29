#include "apps/app_factories.hpp"
#include "apps/common/util.hpp"
#include "fs/vfs.hpp"
#include "gui/ui.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "ttos/abi/types.h"

namespace ttos::apps {

namespace {

using ttos::drivers::KeyEvent;
using ttos::drivers::KeySpecial;
using ttos::fs::Vfs;
using ttos::fs::VfsStat;
using ttos::gui::COLOR_STATUS_WARN;
using ttos::gui::NotifyLevel;
using ttos::gui::ThemePalette;
using ttos::gui::Wm;
using ttos::ui::App;
using ttos::ui::ButtonKind;
using ttos::ui::Canvas;
using ttos::ui::Highlighter;
using ttos::ui::LineEdit;
using ttos::ui::MouseEvent;
using ttos::ui::MouseKind;
using ttos::ui::PAD;
using ttos::ui::Rect;
using ttos::ui::ROW_H;
using ttos::ui::TextBuffer;
using ttos::ui::Window;

enum class CodeLang : uint8_t {
    NONE = 0,
    PY   = 1,
    JS   = 2,
    C    = 3,
    RS   = 4,
    TTSH = 5,
};

bool word_in_list(const char* word, size_t wlen, const char* const* list, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        size_t kwlen = util::str_len(list[i]);
        if (kwlen != wlen) {
            continue;
        }
        bool eq = true;
        for (size_t j = 0; j < wlen; ++j) {
            if (word[j] != list[i][j]) {
                eq = false;
                break;
            }
        }
        if (eq) {
            return true;
        }
    }
    return false;
}

const char* const PY_KEYWORDS[] = {
    "False", "None", "True", "and", "as", "async", "await", "break",
    "class", "continue", "def", "elif", "else", "except", "finally",
    "for", "from", "if", "import", "in", "is", "lambda", "not", "or",
    "pass", "print", "raise", "return", "try", "while", "with", "yield",
};

const char* const JS_KEYWORDS[] = {
    "abstract", "as", "async", "await", "break", "case", "catch", "class",
    "const", "continue", "declare", "default", "else", "enum", "export",
    "extends", "false", "finally", "for", "from", "function", "if",
    "implements", "import", "interface", "keyof", "let", "namespace",
    "new", "null", "private", "protected", "public", "readonly", "return",
    "satisfies", "switch", "this", "throw", "true", "try", "type",
    "typeof", "undefined", "var", "while",
};

const char* const C_KEYWORDS[] = {
    "auto", "bool", "break", "case", "char", "class", "const",
    "continue", "default", "do", "double", "else", "enum", "extern",
    "false", "float", "for", "if", "inline", "int", "int32_t",
    "int64_t", "long", "namespace", "nullptr", "NULL", "override",
    "private", "protected", "public", "return", "short", "signed",
    "size_t", "sizeof", "static", "struct", "switch", "true",
    "typedef", "uint16_t", "uint32_t", "uint64_t", "uint8_t", "union",
    "unsigned", "using", "virtual", "void", "volatile", "while",
};

const char* const RS_KEYWORDS[] = {
    "Err", "None", "Ok", "Self", "Some", "as", "bool", "break",
    "const", "continue", "crate", "else", "enum", "extern", "false",
    "fn", "for", "i32", "i64", "if", "impl", "in", "let", "loop",
    "match", "mod", "mut", "pub", "return", "self", "static",
    "struct", "trait", "true", "type", "u16", "u32", "u64", "u8",
    "unsafe", "use", "usize", "where", "while",
};

const char* const TTSH_KEYWORDS[] = {
    "caps", "cat", "cd", "clear", "cp", "date", "echo", "exit",
    "help", "history", "kill", "lock", "ls", "mkdir", "mv", "open",
    "ps", "pwd", "rm", "run", "sha256", "stat", "sysinfo", "theme",
    "touch",
};

void highlight_line_impl(const char* line, size_t len, uint32_t* colors,
                         const ThemePalette& theme, bool dark, CodeLang lang) {
    if (!line || !colors || len == 0) {
        return;
    }

    uint32_t col_text    = theme.text_primary;
    uint32_t col_kw      = dark ? 0xFFC792EAU : 0xFF7C3AEDU;
    uint32_t col_str     = dark ? 0xFFA5E844U : 0xFF15803DU;
    uint32_t col_comment = theme.text_secondary;
    uint32_t col_num     = dark ? 0xFFF78C6CU : 0xFFB45309U;
    uint32_t col_pre     = dark ? 0xFF82AAFFU : theme.accent;

    for (size_t i = 0; i < len; ++i) {
        colors[i] = col_text;
    }

    bool hash_comment = (lang == CodeLang::PY || lang == CodeLang::TTSH);
    bool slash_comment = (lang == CodeLang::JS || lang == CodeLang::C || lang == CodeLang::RS);

    size_t i = 0;
    while (i < len) {
        char c = line[i];

        if (hash_comment && c == '#') {
            for (size_t j = i; j < len; ++j) colors[j] = col_comment;
            break;
        }
        if (slash_comment && c == '/' && i + 1 < len && line[i + 1] == '/') {
            for (size_t j = i; j < len; ++j) colors[j] = col_comment;
            break;
        }
        if (lang == CodeLang::C && c == '#') {
            size_t j = i + 1;
            while (j < len && util::is_alpha(line[j])) ++j;
            for (size_t k = i; k < j; ++k) colors[k] = col_pre;
            i = j;
            continue;
        }
        if (c == '"' || c == '\'') {
            // In Rust, only treat '\'' as a char literal if a closing quote follows soon
            if (lang == CodeLang::RS && c == '\'') {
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
            colors[i++] = col_str;
            while (i < len) {
                colors[i] = col_str;
                if (line[i] == '\\' && i + 1 < len) {
                    ++i;
                    colors[i++] = col_str;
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
        if (util::is_digit(c)) {
            size_t j = i;
            if (c == '0' && j + 1 < len && (line[j + 1] == 'x' || line[j + 1] == 'X')) {
                j += 2;
                while (j < len && (util::is_digit(line[j]) ||
                       (line[j] >= 'a' && line[j] <= 'f') ||
                       (line[j] >= 'A' && line[j] <= 'F') || line[j] == '_')) {
                    ++j;
                }
            } else {
                while (j < len && (util::is_digit(line[j]) || line[j] == '_')) {
                    ++j;
                }
            }
            for (size_t k = i; k < j; ++k) colors[k] = col_num;
            i = j;
            continue;
        }
        if (util::is_alpha(c)) {
            size_t j = i + 1;
            while (j < len && util::is_alnum(line[j])) {
                ++j;
            }
            size_t wlen = j - i;
            bool is_kw = false;
            switch (lang) {
                case CodeLang::PY:
                    is_kw = word_in_list(line + i, wlen, PY_KEYWORDS, sizeof(PY_KEYWORDS) / sizeof(PY_KEYWORDS[0]));
                    break;
                case CodeLang::JS:
                    is_kw = word_in_list(line + i, wlen, JS_KEYWORDS, sizeof(JS_KEYWORDS) / sizeof(JS_KEYWORDS[0]));
                    break;
                case CodeLang::C:
                    is_kw = word_in_list(line + i, wlen, C_KEYWORDS, sizeof(C_KEYWORDS) / sizeof(C_KEYWORDS[0]));
                    break;
                case CodeLang::RS:
                    is_kw = word_in_list(line + i, wlen, RS_KEYWORDS, sizeof(RS_KEYWORDS) / sizeof(RS_KEYWORDS[0]));
                    break;
                case CodeLang::TTSH:
                    is_kw = word_in_list(line + i, wlen, TTSH_KEYWORDS, sizeof(TTSH_KEYWORDS) / sizeof(TTSH_KEYWORDS[0]));
                    break;
                default:
                    break;
            }
            if (is_kw) {
                for (size_t k = i; k < j; ++k) colors[k] = col_kw;
            }
            i = j;
            continue;
        }
        ++i;
    }
}

void hl_py(const char* l, size_t n, uint32_t* c, const ThemePalette& t, bool d)   { highlight_line_impl(l, n, c, t, d, CodeLang::PY); }
void hl_js(const char* l, size_t n, uint32_t* c, const ThemePalette& t, bool d)   { highlight_line_impl(l, n, c, t, d, CodeLang::JS); }
void hl_c(const char* l, size_t n, uint32_t* c, const ThemePalette& t, bool d)    { highlight_line_impl(l, n, c, t, d, CodeLang::C); }
void hl_rs(const char* l, size_t n, uint32_t* c, const ThemePalette& t, bool d)   { highlight_line_impl(l, n, c, t, d, CodeLang::RS); }
void hl_ttsh(const char* l, size_t n, uint32_t* c, const ThemePalette& t, bool d) { highlight_line_impl(l, n, c, t, d, CodeLang::TTSH); }

class CodeApp final : public App {
public:
    CodeApp();
    ~CodeApp() override = default;

    void on_create(Window& win) override;
    void paint(Canvas& c) override;
    void on_mouse(const MouseEvent& ev) override;
    void on_key(const KeyEvent& ev) override;
    void on_resize(int content_w, int content_h) override;
    void on_open_path(const char* abs_path) override;
    bool on_close_request() override;

private:
    Window*    win_;
    TextBuffer buf_;
    LineEdit   path_edit_;
    bool       focus_path_;
    bool       confirm_close_;
    bool       opened_explicit_;
    bool       dragging_scroll_;

    Rect       path_rect() const;
    Rect       btn_open_rect() const;
    Rect       btn_new_rect() const;
    Rect       btn_save_rect() const;
    Rect       btn_run_rect() const;
    Rect       editor_rect() const;
    Rect       modal_rect() const;
    Rect       modal_save_rect(const Rect& m) const;
    Rect       modal_discard_rect(const Rect& m) const;
    Rect       modal_cancel_rect(const Rect& m) const;

    CodeLang   detect_lang() const;
    const char* lang_label(CodeLang lang) const;
    Highlighter highlighter_for(CodeLang lang) const;

    void       update_title();
    bool       open_file(const char* path);
    bool       save_file();
    void       new_file();
    void       run_with_runtime(const char* runtime_name);
    void       run_current();
};

CodeApp::CodeApp()
    : win_(nullptr),
      focus_path_(false),
      confirm_close_(false),
      opened_explicit_(false),
      dragging_scroll_(false) {
    path_edit_.set_text("/home/projects/scanner.py");
}

Rect CodeApp::path_rect() const {
    int w = win_ ? win_->content_width() : 820;
    int right_btns = 76 + 8 + 60 + 8 + 90 + 8 + 92 + PAD;
    int pw = w - PAD - right_btns;
    if (pw < 120) pw = 120;
    return Rect{PAD, 10, pw, 26};
}

Rect CodeApp::btn_open_rect() const { Rect p = path_rect(); return Rect{p.x + p.w + 8, 10, 76, 26}; }
Rect CodeApp::btn_new_rect() const  { Rect b = btn_open_rect(); return Rect{b.x + b.w + 8, 10, 60, 26}; }
Rect CodeApp::btn_save_rect() const { Rect b = btn_new_rect(); return Rect{b.x + b.w + 8, 10, 90, 26}; }
Rect CodeApp::btn_run_rect() const  { Rect b = btn_save_rect(); return Rect{b.x + b.w + 8, 10, 92, 26}; }

Rect CodeApp::editor_rect() const {
    int w = win_ ? win_->content_width() : 820;
    int h = win_ ? win_->content_height() : 540;
    return Rect{PAD, 44, w - PAD * 2, h - 44 - 30};
}

Rect CodeApp::modal_rect() const {
    int w = win_ ? win_->content_width() : 820;
    int h = win_ ? win_->content_height() : 540;
    int mw = 430;
    int mh = 136;
    return Rect{(w - mw) / 2, (h - mh) / 2, mw, mh};
}

Rect CodeApp::modal_save_rect(const Rect& m) const    { return Rect{m.x + 18,  m.y + m.h - 44, 130, 28}; }
Rect CodeApp::modal_discard_rect(const Rect& m) const { return Rect{m.x + 158, m.y + m.h - 44, 120, 28}; }
Rect CodeApp::modal_cancel_rect(const Rect& m) const  { return Rect{m.x + 288, m.y + m.h - 44, 124, 28}; }

CodeLang CodeApp::detect_lang() const {
    const char* ext = util::extname_ptr(path_edit_.text());
    if (!ext) {
        return CodeLang::NONE;
    }
    if (util::str_eq_ci(ext, "py")) return CodeLang::PY;
    if (util::str_eq_ci(ext, "js") || util::str_eq_ci(ext, "ts")) return CodeLang::JS;
    if (util::str_eq_ci(ext, "c") || util::str_eq_ci(ext, "h") ||
        util::str_eq_ci(ext, "cpp") || util::str_eq_ci(ext, "hpp")) {
        return CodeLang::C;
    }
    if (util::str_eq_ci(ext, "rs")) return CodeLang::RS;
    if (util::str_eq_ci(ext, "ttsh")) return CodeLang::TTSH;
    return CodeLang::NONE;
}

const char* CodeApp::lang_label(CodeLang lang) const {
    switch (lang) {
        case CodeLang::PY:   return "Python";
        case CodeLang::JS:   return "JS/TS";
        case CodeLang::C:    return "C/C++";
        case CodeLang::RS:   return "Rust";
        case CodeLang::TTSH: return "TTSH";
        default:             return "Text";
    }
}

Highlighter CodeApp::highlighter_for(CodeLang lang) const {
    switch (lang) {
        case CodeLang::PY:   return hl_py;
        case CodeLang::JS:   return hl_js;
        case CodeLang::C:    return hl_c;
        case CodeLang::RS:   return hl_rs;
        case CodeLang::TTSH: return hl_ttsh;
        default:             return nullptr;
    }
}

void CodeApp::update_title() {
    if (!win_) {
        return;
    }
    char title[64];
    size_t p = util::str_copy(title, sizeof(title), "TT-Code - ");
    const char* path = path_edit_.text();
    p = util::str_append(title, p, sizeof(title), (path && path[0]) ? util::basename_ptr(path) : "Neu");
    if (buf_.modified()) {
        util::str_append(title, p, sizeof(title), " *");
    }
    win_->set_title(title);
}

void CodeApp::on_create(Window& win) {
    win_ = &win;
    if (!opened_explicit_ && Vfs::is_unlocked()) {
        if (!open_file("/home/projects/scanner.py")) {
            path_edit_.set_text("/home/projects/neu.txt");
            buf_.set_text("", 0);
        }
    }
    update_title();
    win_->invalidate();
}

void CodeApp::on_open_path(const char* abs_path) {
    opened_explicit_ = true;
    if (abs_path && abs_path[0] != '\0') {
        open_file(abs_path);
    }
}

bool CodeApp::open_file(const char* path) {
    if (!buf_.ok() || !path || path[0] == '\0') {
        return false;
    }
    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize("/home", path, norm, sizeof(norm));
    if (rc != TTOS_OK) {
        Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
        return false;
    }
    VfsStat st{};
    rc = Vfs::stat(norm, &st);
    if (rc != TTOS_OK) {
        Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
        return false;
    }
    if (st.file_type == fs::VFS_TYPE_DIR) {
        Wm::notify(NotifyLevel::WARN, "Pfad ist ein Verzeichnis");
        return false;
    }
    if (st.size_bytes > Vfs::FILE_MAX) {
        Wm::notify(NotifyLevel::ERROR, "Datei groesser als 48 KiB");
        return false;
    }

    char* raw = static_cast<char*>(kmalloc(Vfs::FILE_MAX + 1));
    if (!raw) {
        Wm::notify(NotifyLevel::ERROR, "Kein Speicher");
        return false;
    }
    int64_t n = Vfs::read_all(norm, raw, Vfs::FILE_MAX + 1);
    if (n < 0) {
        kfree(raw);
        Wm::notify(NotifyLevel::ERROR, Vfs::strerror(static_cast<int>(n)));
        return false;
    }

    // Strip '\r' and replace embedded NULs for clean text editing
    size_t w = 0;
    for (size_t i = 0; i < static_cast<size_t>(n); ++i) {
        char ch = raw[i];
        if (ch == '\r') continue;
        if (ch == '\0') ch = ' ';
        raw[w++] = ch;
    }
    raw[w] = '\0';

    buf_.set_text(raw, w);
    kfree(raw);

    path_edit_.set_text(norm);
    focus_path_ = false;
    confirm_close_ = false;
    update_title();
    if (win_) {
        win_->invalidate();
    }
    return true;
}

bool CodeApp::save_file() {
    if (!buf_.ok()) {
        return false;
    }
    const char* raw_path = path_edit_.text();
    if (!raw_path || raw_path[0] == '\0') {
        focus_path_ = true;
        Wm::notify(NotifyLevel::WARN, "Bitte Dateipfad angeben");
        if (win_) win_->invalidate();
        return false;
    }
    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize("/home", raw_path, norm, sizeof(norm));
    if (rc != TTOS_OK) {
        Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
        return false;
    }
    rc = Vfs::write_all(norm, buf_.data(), buf_.size());
    if (rc != TTOS_OK) {
        Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
        return false;
    }
    path_edit_.set_text(norm);
    buf_.set_modified(false);
    update_title();
    Wm::notify(NotifyLevel::OK, "Gespeichert");
    if (win_) {
        win_->invalidate();
    }
    return true;
}

void CodeApp::new_file() {
    if (!buf_.ok()) {
        return;
    }
    buf_.set_text("", 0);
    path_edit_.set_text("/home/projects/neu.txt");
    focus_path_ = true;
    confirm_close_ = false;
    update_title();
    if (win_) {
        win_->invalidate();
    }
}

void CodeApp::run_with_runtime(const char* runtime_name) {
    const char* path = path_edit_.text();
    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize("/home", path, norm, sizeof(norm));
    if (rc != TTOS_OK) {
        Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
        return;
    }
    VfsStat st{};
    bool need_save = buf_.modified() || (Vfs::stat(norm, &st) != TTOS_OK);
    if (need_save) {
        rc = Vfs::write_all(norm, buf_.data(), buf_.size());
        if (rc != TTOS_OK) {
            Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
            return;
        }
        path_edit_.set_text(norm);
        buf_.set_modified(false);
        update_title();
        if (win_) {
            win_->invalidate();
        }
    }
    for (size_t i = 0; norm[i] != '\0'; ++i) {
        if (norm[i] == ' ' || norm[i] == '\t') {
            Wm::notify(NotifyLevel::ERROR, "Pfad mit Leerzeichen wird nicht unterstuetzt");
            return;
        }
    }
    char cmd[Vfs::PATH_MAX + 16];
    size_t cp = util::str_copy(cmd, sizeof(cmd), runtime_name);
    cp = util::str_append_char(cmd, cp, sizeof(cmd), ' ');
    util::str_append(cmd, cp, sizeof(cmd), norm);
    util::enqueue_term_command(cmd);
    Wm::launch("term", nullptr);
}

void CodeApp::run_current() {
    const char* path = path_edit_.text();
    if (!path || path[0] == '\0') {
        save_file();
        return;
    }

    const char* ext = util::extname_ptr(path);
    if (ext && util::str_eq_ci(ext, "ttsh")) {
        char norm[Vfs::PATH_MAX];
        if (Vfs::normalize("/home", path, norm, sizeof(norm)) != TTOS_OK) {
            Wm::notify(NotifyLevel::ERROR, "Ungueltiger Pfad");
            return;
        }
        if (buf_.modified()) {
            VfsStat st{};
            bool ro = (Vfs::stat(norm, &st) == TTOS_OK && st.in_initrd);
            if (!ro && !save_file()) {
                return;
            }
        }
        Wm::launch("term", norm);
        return;
    }

    if (ext && util::str_eq_ci(ext, "py")) {
        run_with_runtime("python");
        return;
    }

    if (ext && (util::str_eq_ci(ext, "js") || util::str_eq_ci(ext, "ts"))) {
        run_with_runtime("qjs");
        return;
    }
    Wm::notify(NotifyLevel::INFO, "Ausfuehren nur fuer .ttsh, .py, .js und .ts");
}

void CodeApp::paint(Canvas& c) {
    const ThemePalette& theme = c.theme();
    int cw = c.width();
    int ch = c.height();

    c.fill_rect(0, 0, cw, ch, theme.win_bg);

    bool win_focused = win_ ? win_->focused() : true;
    ui::draw_line_edit(c, path_rect(), path_edit_, win_focused && focus_path_ && !confirm_close_, "/home/projects/...", false);
    ui::draw_button(c, btn_open_rect(), "Oeffnen", ButtonKind::SECONDARY, true);
    ui::draw_button(c, btn_new_rect(), "Neu", ButtonKind::SECONDARY, true);
    ui::draw_button(c, btn_save_rect(), "Speichern", ButtonKind::SECONDARY, buf_.ok());
    ui::draw_button(c, btn_run_rect(), "> Run", ButtonKind::PRIMARY, true);

    Rect er = editor_rect();
    CodeLang lang = detect_lang();
    if (buf_.ok()) {
        ui::draw_text_area(c, er, buf_, win_focused && !focus_path_ && !confirm_close_, true, highlighter_for(lang));
    } else {
        ui::draw_panel(c, er);
        ui::draw_label(c, er.x + 14, er.y + 14, "TextBuffer-Allokation fehlgeschlagen", false, true);
    }

    // Status bar
    int sy = ch - 22;
    ui::draw_separator(c, PAD, sy - 4, cw - PAD * 2);

    char st_left[128];
    size_t sp = util::str_copy(st_left, sizeof(st_left), "Zeile ");
    sp = util::str_append_uint(st_left, sp, sizeof(st_left), buf_.cursor_line() + 1);
    sp = util::str_append(st_left, sp, sizeof(st_left), ", Spalte ");
    sp = util::str_append_uint(st_left, sp, sizeof(st_left), buf_.cursor_col() + 1);
    sp = util::str_append(st_left, sp, sizeof(st_left), "  |  ");
    sp = util::str_append_uint(st_left, sp, sizeof(st_left), buf_.size());
    util::str_append(st_left, sp, sizeof(st_left), " B");
    ui::draw_label(c, PAD, sy, st_left, true, false);

    ui::draw_badge(c, cw - PAD - 74, sy - 1, lang_label(lang), theme.accent);
    if (buf_.modified()) {
        ui::draw_badge(c, cw - PAD - 164, sy - 1, "Geaendert", COLOR_STATUS_WARN);
    }

    if (confirm_close_) {
        c.fill_rect(0, 0, cw, ch, 0x70000000U);
        Rect m = modal_rect();
        c.fill_round_rect(m.x, m.y, m.w, m.h, 10, theme.win_bg);
        c.stroke_round_rect(m.x, m.y, m.w, m.h, 10, 2, theme.accent);
        ui::draw_label(c, m.x + 18, m.y + 18, "Ungesicherte Aenderungen", false, true);
        ui::draw_label(c, m.x + 18, m.y + 46, "Aenderungen vor dem Schliessen speichern?", true, false);
        ui::draw_button(c, modal_save_rect(m), "Speichern", ButtonKind::PRIMARY, true);
        ui::draw_button(c, modal_discard_rect(m), "Verwerfen", ButtonKind::DANGER, true);
        ui::draw_button(c, modal_cancel_rect(m), "Abbrechen", ButtonKind::SECONDARY, true);
    }
}

void CodeApp::on_mouse(const MouseEvent& ev) {
    if (confirm_close_) {
        if (ev.kind == MouseKind::DOWN && (ev.button & ui::MOUSE_LEFT)) {
            Rect m = modal_rect();
            if (ui::rect_contains(modal_save_rect(m), ev.x, ev.y)) {
                if (save_file() && win_) {
                    confirm_close_ = false;
                    win_->close();
                }
            } else if (ui::rect_contains(modal_discard_rect(m), ev.x, ev.y)) {
                buf_.set_modified(false);
                confirm_close_ = false;
                if (win_) win_->close();
            } else if (ui::rect_contains(modal_cancel_rect(m), ev.x, ev.y)) {
                confirm_close_ = false;
                if (win_) win_->invalidate();
            }
        }
        return;
    }

    Rect er = editor_rect();
    if (ev.kind == MouseKind::WHEEL && ui::rect_contains(er, ev.x, ev.y)) {
        size_t cur = buf_.scroll_line();
        if (ev.wheel > 0) {
            buf_.set_scroll_line((cur >= 3) ? (cur - 3) : 0);
        } else if (ev.wheel < 0) {
            size_t total = buf_.line_count();
            size_t vis = ui::text_area_visible_lines(er);
            size_t max_sc = (total > vis) ? (total - vis) : 0;
            size_t nxt = cur + 3;
            buf_.set_scroll_line((nxt > max_sc) ? max_sc : nxt);
        }
        if (win_) win_->invalidate();
        return;
    }

    Rect sb{er.x + er.w - 14, er.y + 2, 12, er.h - 4};
    if (ev.kind == MouseKind::UP && (ev.button & ui::MOUSE_LEFT)) {
        dragging_scroll_ = false;
    }
    if ((ev.kind == MouseKind::DOWN && (ev.button & ui::MOUSE_LEFT) && ui::rect_contains(sb, ev.x, ev.y)) ||
        (ev.kind == MouseKind::MOVE && dragging_scroll_)) {
        dragging_scroll_ = true;
        size_t total = buf_.line_count();
        size_t vis = ui::text_area_visible_lines(er);
        buf_.set_scroll_line(ui::scrollbar_first_for(sb, total, vis, ev.y));
        if (win_) win_->invalidate();
        return;
    }

    if (ev.kind != MouseKind::DOWN || !(ev.button & ui::MOUSE_LEFT)) {
        return;
    }

    if (ui::rect_contains(path_rect(), ev.x, ev.y)) {
        focus_path_ = true;
        ui::line_edit_click(path_edit_, path_rect(), ev.x);
        if (win_) win_->invalidate();
        return;
    }
    if (ui::rect_contains(btn_open_rect(), ev.x, ev.y)) {
        open_file(path_edit_.text());
        return;
    }
    if (ui::rect_contains(btn_new_rect(), ev.x, ev.y)) {
        new_file();
        return;
    }
    if (ui::rect_contains(btn_save_rect(), ev.x, ev.y)) {
        save_file();
        return;
    }
    if (ui::rect_contains(btn_run_rect(), ev.x, ev.y)) {
        run_current();
        return;
    }
    if (ui::rect_contains(er, ev.x, ev.y)) {
        focus_path_ = false;
        size_t line = 0, col = 0;
        if (ui::text_area_hit(er, buf_, true, ev.x, ev.y, &line, &col)) {
            buf_.set_cursor_line_col(line, col);
        }
        if (win_) win_->invalidate();
    }
}

void CodeApp::on_key(const KeyEvent& ev) {
    if (!ev.pressed) {
        return;
    }

    if (confirm_close_) {
        if (ev.special == KeySpecial::ESCAPE) {
            confirm_close_ = false;
            if (win_) win_->invalidate();
        }
        return;
    }

    if (ev.ctrl && (ev.ch == 's' || ev.ch == 'S')) {
        save_file();
        return;
    }
    if (ev.ctrl && (ev.ch == 'n' || ev.ch == 'N')) {
        new_file();
        return;
    }

    if (focus_path_) {
        if (ev.special == KeySpecial::ENTER) {
            open_file(path_edit_.text());
            return;
        }
        if (ev.special == KeySpecial::TAB || ev.special == KeySpecial::ESCAPE) {
            focus_path_ = false;
            if (win_) win_->invalidate();
            return;
        }
        if (path_edit_.handle_key(ev) && win_) {
            win_->invalidate();
        }
        return;
    }

    if (buf_.ok()) {
        bool was_mod = buf_.modified();
        size_t page_lines = ui::text_area_visible_lines(editor_rect());
        if (page_lines == 0) page_lines = 10;
        if (buf_.handle_key(ev, page_lines)) {
            buf_.ensure_cursor_visible(page_lines);
            if (buf_.modified() != was_mod) {
                update_title();
            }
            if (win_) win_->invalidate();
        }
    }
}

void CodeApp::on_resize(int, int) {
    if (win_) {
        win_->invalidate();
    }
}

bool CodeApp::on_close_request() {
    if (buf_.ok() && buf_.modified()) {
        confirm_close_ = true;
        if (win_) {
            win_->invalidate();
        }
        return false;
    }
    return true;
}

} // namespace

App* create_code_app() {
    return new CodeApp();
}

} // namespace ttos::apps
