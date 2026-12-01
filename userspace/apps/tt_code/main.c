#include "ttos.h"
#include "tt_ui.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

typedef enum {
    AFTER_NONE = 0,
    AFTER_NEW,
    AFTER_OPEN_DIALOG,
    AFTER_OPEN_PATH,
    AFTER_RUN,
    AFTER_CLOSE,
} after_action_t;

static struct {
    ttui_window_t* win;
    ttui_id_t      menu_btn;
    ttui_id_t      run_btn;
    ttui_id_t      path_lbl;
    ttui_id_t      editor;
    ttui_id_t      status_lbl;
    ttui_id_t      mod_lbl;

    bool           has_path;
    char           path[TTOS_PATH_MAX];
    char           pending_path[TTOS_PATH_MAX];
    after_action_t after_action;
    uint32_t       lang;

    int32_t        last_line;
    int32_t        last_col;
    int64_t        last_bytes;
    int64_t        last_mod;
    uint32_t       last_lang;

    char                file_buf[TTUI_EDITOR_MAX + 1];
    ttos_desk_handoff_t handoff_tmp;
} g;

static int ci_eq(const char* a, const char* b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        ++a;
        ++b;
    }
    return *a == *b;
}

static const char* path_basename(const char* p) {
    if (!p || !*p) return "Neu";
    const char* last = p;
    for (const char* s = p; *s; ++s) {
        if (*s == '/') last = s + 1;
    }
    return (*last) ? last : p;
}

static void path_dirname(const char* p, char* out, size_t cap) {
    if (!p || p[0] != '/') {
        strlcpy(out, "/home/projects", cap);
        return;
    }
    size_t len = strlen(p);
    while (len > 1 && p[len - 1] == '/') --len;
    size_t slash = 0;
    for (size_t i = 0; i < len; ++i) {
        if (p[i] == '/') slash = i;
    }
    if (slash == 0) {
        strlcpy(out, "/", cap);
        return;
    }
    size_t take = (slash < cap - 1) ? slash : (cap - 1);
    memcpy(out, p, take);
    out[take] = '\0';
}

static const char* path_ext(const char* p) {
    if (!p || !*p) return NULL;
    const char* base = path_basename(p);
    const char* dot = NULL;
    for (const char* s = base; *s; ++s) {
        if (*s == '.' && s != base) dot = s + 1;
    }
    return (dot && *dot) ? dot : NULL;
}

static uint32_t detect_lang_for_path(const char* p) {
    const char* ext = path_ext(p);
    if (!ext) return TTUI_LANG_NONE;
    if (ci_eq(ext, "py")) return TTUI_LANG_PY;
    if (ci_eq(ext, "js") || ci_eq(ext, "ts") || ci_eq(ext, "mjs")) return TTUI_LANG_JS;
    if (ci_eq(ext, "c") || ci_eq(ext, "h") || ci_eq(ext, "cpp") || ci_eq(ext, "hpp")) {
        return TTUI_LANG_C;
    }
    if (ci_eq(ext, "rs")) return TTUI_LANG_RS;
    if (ci_eq(ext, "ttsh")) return TTUI_LANG_TTSH;
    return TTUI_LANG_NONE;
}

static const char* lang_label(uint32_t lang) {
    switch (lang) {
        case TTUI_LANG_PY:   return "Python";
        case TTUI_LANG_JS:   return "JS/TS";
        case TTUI_LANG_C:    return "C/C++";
        case TTUI_LANG_RS:   return "Rust";
        case TTUI_LANG_TTSH: return "TTSH";
        default:             return "Text";
    }
}

static void normalize_path(const char* raw, char* out, size_t cap) {
    if (!raw || !*raw) {
        strlcpy(out, "/home/projects", cap);
        return;
    }
    char tmp[TTOS_PATH_MAX];
    if (raw[0] == '/') {
        strlcpy(tmp, raw, sizeof(tmp));
    } else {
        snprintf(tmp, sizeof(tmp), "/home/projects/%s", raw);
    }
    const char* segs[64];
    size_t nseg = 0;
    char* p = tmp;
    while (*p) {
        while (*p == '/') ++p;
        if (!*p) break;
        char* start = p;
        while (*p && *p != '/') ++p;
        if (*p) *p++ = '\0';
        if (strcmp(start, ".") == 0) continue;
        if (strcmp(start, "..") == 0) {
            if (nseg > 0) --nseg;
            continue;
        }
        if (nseg < 64) segs[nseg++] = start;
    }
    if (nseg == 0) {
        strlcpy(out, "/", cap);
        return;
    }
    size_t pos = 0;
    for (size_t i = 0; i < nseg; ++i) {
        size_t sl = strlen(segs[i]);
        if (pos + 1 + sl >= cap) break;
        out[pos++] = '/';
        memcpy(out + pos, segs[i], sl);
        pos += sl;
    }
    out[pos] = '\0';
}

static void update_title_and_status(bool force) {
    if (!g.win) return;
    int32_t line = 0, col = 0;
    ttui_editor_get_cursor(g.win, g.editor, &line, &col);
    int64_t bytes = ttui_editor_get_text(g.win, g.editor, NULL, 0);
    if (bytes < 0) bytes = 0;
    int64_t mod = ttui_editor_modified(g.win, g.editor);
    if (mod < 0) mod = 0;

    if (!force &&
        line == g.last_line &&
        col == g.last_col &&
        bytes == g.last_bytes &&
        mod == g.last_mod &&
        g.lang == g.last_lang) {
        return;
    }

    if (force || mod != g.last_mod) {
        char title[96];
        const char* name = g.has_path ? path_basename(g.path) : "Neu";
        snprintf(title, sizeof(title), "TT-Code - %s%s", name, mod ? " *" : "");
        ttui_set_title(g.win, title);
    }

    if (force) {
        ttui_set_text(g.win, g.path_lbl, g.has_path ? g.path : "Neu (/home/projects)");
    }

    char st[128];
    snprintf(st, sizeof(st), "Zeile %d, Spalte %d  |  %lld B  |  %s",
             (int)(line + 1), (int)(col + 1), (long long)bytes, lang_label(g.lang));
    ttui_set_text(g.win, g.status_lbl, st);
    ttui_set_text(g.win, g.mod_lbl, mod ? "Geaendert" : "");

    g.last_line  = line;
    g.last_col   = col;
    g.last_bytes = bytes;
    g.last_mod   = mod;
    g.last_lang  = g.lang;
}

static bool open_file(const char* raw_path) {
    if (!raw_path || !*raw_path) return false;

    char norm[TTOS_PATH_MAX];
    normalize_path(raw_path, norm, sizeof(norm));

    ttos_stat_t st;
    memset(&st, 0, sizeof(st));
    int64_t rc = ttos_stat(norm, &st);
    if (rc != TTOS_OK) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(rc));
        return false;
    }
    if (st.type == TTOS_FT_DIR) {
        ttos_desk_notify(TTOS_NOTIFY_WARN, "Pfad ist ein Verzeichnis");
        return false;
    }
    if (st.size > TTUI_EDITOR_MAX) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, "Datei groesser als 48 KiB");
        return false;
    }

    int64_t fd = ttos_open(norm, TTOS_O_READ);
    if (fd < 3) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(fd));
        return false;
    }

    size_t total = 0;
    while (total < TTUI_EDITOR_MAX) {
        int64_t r = ttos_read((int)fd, g.file_buf + total, TTUI_EDITOR_MAX - total);
        if (r > 0) {
            total += (size_t)r;
        } else if (r == 0) {
            break;
        } else {
            ttos_close((int)fd);
            ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(r));
            return false;
        }
    }
    ttos_close((int)fd);

    size_t w = 0;
    for (size_t i = 0; i < total; ++i) {
        char ch = g.file_buf[i];
        if (ch == '\r') continue;
        if (ch == '\0') ch = ' ';
        g.file_buf[w++] = ch;
    }
    g.file_buf[w] = '\0';

    int64_t sr = ttui_editor_set_text(g.win, g.editor, g.file_buf, w);
    if (sr < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(sr));
        return false;
    }

    g.has_path = true;
    strlcpy(g.path, norm, sizeof(g.path));
    g.lang = detect_lang_for_path(g.path);
    ttui_editor_set_language(g.win, g.editor, g.lang);
    ttui_focus(g.win, g.editor);
    update_title_and_status(true);
    return true;
}

static void new_document(void) {
    ttui_editor_set_text(g.win, g.editor, "", 0);
    g.has_path = false;
    g.path[0] = '\0';
    g.lang = TTUI_LANG_NONE;
    ttui_editor_set_language(g.win, g.editor, TTUI_LANG_NONE);
    ttui_focus(g.win, g.editor);
    update_title_and_status(true);
}

static bool write_to_path(const char* raw_path) {
    if (!raw_path || !*raw_path) return false;

    char norm[TTOS_PATH_MAX];
    normalize_path(raw_path, norm, sizeof(norm));

    int64_t len = ttui_editor_get_text(g.win, g.editor, g.file_buf, sizeof(g.file_buf));
    if (len < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(len));
        return false;
    }
    if (len > (int64_t)TTUI_EDITOR_MAX) {
        len = (int64_t)TTUI_EDITOR_MAX;
    }

    int64_t fd = ttos_open(norm, TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_TRUNC);
    if (fd < 3) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(fd));
        return false;
    }

    size_t off = 0;
    size_t ulen = (size_t)len;
    while (off < ulen) {
        int64_t wr = ttos_write((int)fd, g.file_buf + off, ulen - off);
        if (wr <= 0) {
            ttos_close((int)fd);
            ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(wr < 0 ? wr : TTOS_ERR_IO));
            return false;
        }
        off += (size_t)wr;
    }
    int64_t crc = ttos_close((int)fd);
    if (crc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(crc));
        return false;
    }

    g.has_path = true;
    strlcpy(g.path, norm, sizeof(g.path));
    g.lang = detect_lang_for_path(g.path);
    ttui_editor_set_language(g.win, g.editor, g.lang);
    ttui_editor_set_modified(g.win, g.editor, false);
    update_title_and_status(true);

    ttos_desk_notify(TTOS_NOTIFY_OK, "Gespeichert");
    char lbuf[TTOS_PATH_MAX + 48];
    snprintf(lbuf, sizeof(lbuf), "[tt_code] saved path=%s bytes=%llu",
             g.path, (unsigned long long)ulen);
    ttos_log(lbuf);
    return true;
}

static void run_after_save(void);
static void start_open_dialog(void);

static void execute_pending_action(void) {
    after_action_t act = g.after_action;
    g.after_action = AFTER_NONE;
    switch (act) {
        case AFTER_NEW:
            new_document();
            break;
        case AFTER_OPEN_DIALOG:
            start_open_dialog();
            break;
        case AFTER_OPEN_PATH:
            open_file(g.pending_path);
            g.pending_path[0] = '\0';
            break;
        case AFTER_RUN:
            run_after_save();
            break;
        case AFTER_CLOSE:
            ttui_editor_set_modified(g.win, g.editor, false);
            ttui_close(g.win);
            break;
        default:
            break;
    }
}

static void on_save_dialog_done(ttui_window_t* win, const char* path_or_null, void* user) {
    (void)win; (void)user;
    if (!path_or_null || !*path_or_null) {
        g.after_action = AFTER_NONE;
        g.pending_path[0] = '\0';
        return;
    }
    if (write_to_path(path_or_null)) {
        execute_pending_action();
    } else {
        g.after_action = AFTER_NONE;
        g.pending_path[0] = '\0';
    }
}

static void save_or_save_as(bool force_dialog, after_action_t next) {
    g.after_action = next;
    if (!force_dialog && g.has_path) {
        if (write_to_path(g.path)) {
            execute_pending_action();
        } else {
            g.after_action = AFTER_NONE;
        }
        return;
    }
    char dir[TTOS_PATH_MAX];
    if (g.has_path) {
        path_dirname(g.path, dir, sizeof(dir));
    } else {
        strlcpy(dir, "/home/projects", sizeof(dir));
    }
    int64_t drc = ttui_file_dialog(g.win, TTUI_FD_SAVE, "Speichern unter",
                                   dir, NULL, on_save_dialog_done, NULL);
    if (drc < 0) {
        g.after_action = AFTER_NONE;
        ttos_desk_notify(TTOS_NOTIFY_WARN, ttos_strerror(drc));
    }
}

static void on_open_dialog_done(ttui_window_t* win, const char* path_or_null, void* user) {
    (void)win; (void)user;
    if (path_or_null && *path_or_null) {
        open_file(path_or_null);
    }
}

static void start_open_dialog(void) {
    char dir[TTOS_PATH_MAX];
    if (g.has_path) {
        path_dirname(g.path, dir, sizeof(dir));
    } else {
        strlcpy(dir, "/home/projects", sizeof(dir));
    }
    int64_t drc = ttui_file_dialog(g.win, TTUI_FD_OPEN, "Datei oeffnen",
                                   dir, NULL, on_open_dialog_done, NULL);
    if (drc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_WARN, ttos_strerror(drc));
    }
}

static void on_unsaved_confirm(ttui_window_t* win, int32_t button, void* user) {
    (void)win; (void)user;
    if (button == 1) {
        /* Verwerfen */
        execute_pending_action();
    } else if (button == 2) {
        /* Speichern */
        save_or_save_as(false, g.after_action);
    } else {
        /* Abbrechen (-1 or 0) */
        g.after_action = AFTER_NONE;
        g.pending_path[0] = '\0';
    }
}

static void prompt_unsaved_then(after_action_t next) {
    if (ttui_editor_modified(g.win, g.editor) != 1) {
        g.after_action = next;
        execute_pending_action();
        return;
    }
    g.after_action = next;
    static const char* const buttons[3] = { "Abbrechen", "Verwerfen", "Speichern" };
    int64_t crc = ttui_confirm(g.win, "Ungesicherte Aenderungen",
                               "Aenderungen verwerfen?", buttons, 3,
                               on_unsaved_confirm, NULL);
    if (crc < 0) {
        g.after_action = AFTER_NONE;
        ttos_desk_notify(TTOS_NOTIFY_WARN, ttos_strerror(crc));
    }
}

static void run_after_save(void) {
    if (!g.has_path) return;
    for (size_t i = 0; g.path[i] != '\0'; ++i) {
        if (g.path[i] == ' ' || g.path[i] == '\t') {
            ttos_desk_notify(TTOS_NOTIFY_ERROR, "Pfad mit Leerzeichen wird nicht unterstuetzt");
            return;
        }
    }

    const char* ext = path_ext(g.path);
    if (ext && (ci_eq(ext, "py") || ci_eq(ext, "js") || ci_eq(ext, "mjs") ||
                ci_eq(ext, "ts") || ci_eq(ext, "elf"))) {
        int64_t lrc = ttos_desk_launch("term", g.path);
        if (lrc < 0) {
            ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(lrc));
            return;
        }
        char lbuf[TTOS_PATH_MAX + 32];
        snprintf(lbuf, sizeof(lbuf), "[tt_code] run path=%s", g.path);
        ttos_log(lbuf);
        return;
    }

    if (ext && ci_eq(ext, "ttsh")) {
        char line[TTOS_PATH_MAX + 8];
        int n = snprintf(line, sizeof(line), "run %s", g.path);
        if (n <= 0 || (size_t)n > 255u) {
            ttos_desk_notify(TTOS_NOTIFY_ERROR, "Pfad zu lang");
            return;
        }
        memset(&g.handoff_tmp, 0, sizeof(g.handoff_tmp));
        strlcpy(g.handoff_tmp.app_id, "term", sizeof(g.handoff_tmp.app_id));
        g.handoff_tmp.kind = TTOS_HANDOFF_TERM_LINE;
        g.handoff_tmp.text_len = (uint32_t)n;
        memcpy(g.handoff_tmp.text, line, (size_t)n);
        int64_t hrc = ttos_desk_handoff(&g.handoff_tmp);
        memset(&g.handoff_tmp, 0, sizeof(g.handoff_tmp));
        if (hrc < 0) {
            ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(hrc));
            return;
        }
        ttos_desk_notify(TTOS_NOTIFY_INFO, "In TT-Term vorbereitet - Enter startet");
        return;
    }

    ttos_desk_notify(TTOS_NOTIFY_INFO, "Ausfuehren nur fuer .ttsh, .py, .js und .ts");
}

static void trigger_run(void) {
    if (!g.has_path) {
        save_or_save_as(true, AFTER_RUN);
        return;
    }
    if (ttui_editor_modified(g.win, g.editor) == 1) {
        if (!write_to_path(g.path)) {
            return;
        }
    }
    run_after_save();
}

static void on_run_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    trigger_run();
}

static void on_editor_change(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    update_title_and_status(false);
}

static void on_file_menu(ttui_window_t* win, int32_t item, void* user) {
    (void)win; (void)user;
    switch (item) {
        case 0: /* Neu */
            prompt_unsaved_then(AFTER_NEW);
            break;
        case 1: /* Oeffnen... */
            prompt_unsaved_then(AFTER_OPEN_DIALOG);
            break;
        case 2: /* Speichern */
            save_or_save_as(false, AFTER_NONE);
            break;
        case 3: /* Speichern unter... */
            save_or_save_as(true, AFTER_NONE);
            break;
        case 5: /* Schliessen */
            prompt_unsaved_then(AFTER_CLOSE);
            break;
        default:
            break;
    }
}

static void on_key(ttui_window_t* win, const ttos_event_t* ev, void* user) {
    (void)win; (void)user;
    if (!ev || ev->type != TTOS_EV_KEY_DOWN) return;

    if (ev->key == TTOS_KEY_F5) {
        trigger_run();
        return;
    }
    if ((ev->mods & TTOS_MOD_CTRL) != 0 && (ev->mods & TTOS_MOD_ALT) == 0) {
        uint32_t lc = (ev->ch >= 'A' && ev->ch <= 'Z') ? (ev->ch - 'A' + 'a') : ev->ch;
        if (lc == 's') {
            save_or_save_as(false, AFTER_NONE);
        } else if (lc == 'o') {
            prompt_unsaved_then(AFTER_OPEN_DIALOG);
        } else if (lc == 'n') {
            prompt_unsaved_then(AFTER_NEW);
        } else if (lc == 'r') {
            trigger_run();
        }
    }
}

static bool on_close(ttui_window_t* win, void* user) {
    (void)win; (void)user;
    if (ttui_editor_modified(g.win, g.editor) == 1) {
        prompt_unsaved_then(AFTER_CLOSE);
        return false;
    }
    return true;
}

static void on_timer(ttui_window_t* win, int64_t timer_id, void* user) {
    (void)win; (void)timer_id; (void)user;
    update_title_and_status(false);
}

static void check_pending_ipc(void) {
    char open_p[TTOS_PATH_MAX];
    if (ttos_desk_take_path(open_p, sizeof(open_p)) > 0) {
        strlcpy(g.pending_path, open_p, sizeof(g.pending_path));
        prompt_unsaved_then(AFTER_OPEN_PATH);
    }
    (void)ttos_desk_take_handoff(&g.handoff_tmp);
}

int main(void) {
    memset(&g, 0, sizeof(g));
    g.last_line = -1;
    g.last_col  = -1;
    g.last_bytes = -1;
    g.last_mod  = -1;

    g.win = ttui_window_create_ex("TT-Code - Neu", 820, 540, TTUI_WIN_RESIZABLE);
    if (!g.win) {
        char msg[80];
        snprintf(msg, sizeof(msg), "[tt_code] FAIL window_create err=%lld", (long long)ttui_last_error());
        ttos_log(msg);
        return 1;
    }

    static const char* const menu_items[6] = {
        "Neu  Ctrl+N",
        "Oeffnen...  Ctrl+O",
        "Speichern  Ctrl+S",
        "Speichern unter...",
        "-",
        "Schliessen",
    };
    g.menu_btn = ttui_add_menu_button(g.win, "Datei", 8, 8, 88, menu_items, 6, on_file_menu, NULL);
    g.run_btn  = ttui_add_button(g.win, "> Run", 104, 8, 76, on_run_click, NULL);
    g.path_lbl = ttui_add_label(g.win, "Neu (/home/projects)", 192, 14);
    ttui_set_anchor(g.win, g.path_lbl, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT);

    g.editor = ttui_add_editor(g.win, 8, 44, 804, 466, 0, on_editor_change, NULL);
    if (g.editor < 1) {
        char msg[80];
        snprintf(msg, sizeof(msg), "[tt_code] FAIL editor_create err=%d", (int)g.editor);
        ttos_log(msg);
        ttui_window_destroy(g.win);
        return 1;
    }
    ttui_set_anchor(g.win, g.editor,
                    TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);

    g.status_lbl = ttui_add_label(g.win, "Zeile 1, Spalte 1  |  0 B  |  Text", 8, 516);
    ttui_set_anchor(g.win, g.status_lbl, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);

    g.mod_lbl = ttui_add_label(g.win, "", 720, 516);
    ttui_set_anchor(g.win, g.mod_lbl, TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);

    ttui_on_key(g.win, on_key, NULL);
    ttui_on_close(g.win, on_close, NULL);
    ttui_add_timer(g.win, 100, on_timer, NULL);

    char start_path[TTOS_PATH_MAX];
    if (ttos_desk_take_path(start_path, sizeof(start_path)) > 0) {
        open_file(start_path);
    } else {
        new_document();
    }
    (void)ttos_desk_take_handoff(&g.handoff_tmp);

    ttui_focus(g.win, g.editor);
    update_title_and_status(true);

    ttui_pump(0);
    {
        char msg[TTOS_PATH_MAX + 32];
        snprintf(msg, sizeof(msg), "[tt_code] ready path=%s", g.has_path ? g.path : "-");
        ttos_log(msg);
    }

    while (ttui_is_open(g.win)) {
        int64_t r = ttui_pump(250);
        if (r < 0) {
            break;
        }
        check_pending_ipc();
    }

    ttui_window_destroy(g.win);
    return 0;
}
