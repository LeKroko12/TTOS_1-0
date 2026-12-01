#include "ttos.h"
#include "tt_ui.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define CHAT_TRIM_THRESHOLD 40960u
#define CHAT_TRIM_TARGET    32768u
#define SEARCH_MAX_DIRS     256u
#define SEARCH_MAX_DEPTH    4u
#define SEARCH_MAX_HITS     8u

typedef struct {
    char id[16];
    char title[32];
} app_hit_t;

static struct {
    ttui_window_t* win;
    ttui_id_t      badge_lbl;
    ttui_id_t      status_lbl;
    ttui_id_t      chat_ed;
    ttui_id_t      input;
    ttui_id_t      send_btn;
    ttui_id_t      more_btn;

    /* Active AI stream */
    int64_t        active_req_id;
    int32_t        watch_id;
    uint8_t        active_route;
    bool           active_flag_log;
    uint64_t       stream_chunks;
    uint64_t       stream_bytes;
    uint32_t       stream_fnv;
    uint8_t        utf8_carry[4];
    size_t         utf8_carry_len;

    /* Code snippet from last answer */
    bool           has_snippet;
    char           snippet_ext[8];
    size_t         snippet_len;

    /* Last polled info for status bar */
    ttos_ai_info_t last_info;

    /* Queued handoff if a stream is already active */
    bool                has_pending_handoff;
    ttos_desk_handoff_t pending_handoff;

    /* Large buffers in .bss (never on 64-KiB user stack) */
    char                raw_answer[TTOS_AI_ANSWER_MAX + 1];
    size_t              raw_answer_len;
    char                snippet_code[TTOS_AI_ANSWER_MAX + 1];
    char                chat_buf[TTUI_EDITOR_MAX + 1];
    char                stream_disp[2048];
    char                stream_raw_chunk[1024];
    char                q_buf[TTOS_AI_PROMPT_MAX + 1];
    char                trimmed_buf[TTOS_AI_PROMPT_MAX + 1];
    ttos_desk_handoff_t handoff_in;
    ttos_desk_handoff_t handoff_out;
    ttos_proc_info_t    procs[32];
    ttos_app_entry_t    apps[16];
    ttos_ai_model_t     models[16];

    /* BFS state for "suche <text>" */
    char                search_dirs[SEARCH_MAX_DIRS][TTOS_PATH_MAX];
    uint8_t             search_depth[SEARCH_MAX_DIRS];
    ttos_dirent_t       search_ents[64];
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

static int ci_starts_with(const char* s, const char* prefix) {
    if (!s || !prefix) return 0;
    while (*prefix) {
        if (!*s || tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return 0;
        ++s;
        ++prefix;
    }
    return 1;
}

static int ci_contains(const char* hay, const char* needle) {
    if (!hay || !needle) return 0;
    if (!*needle) return 1;
    for (size_t i = 0; hay[i] != '\0'; ++i) {
        size_t j = 0;
        while (needle[j] && hay[i + j] &&
               tolower((unsigned char)hay[i + j]) == tolower((unsigned char)needle[j])) {
            ++j;
        }
        if (!needle[j]) return 1;
    }
    return 0;
}

static int ci_ends_with(const char* s, const char* suffix) {
    if (!s || !suffix) return 0;
    size_t sl = strlen(s);
    size_t xl = strlen(suffix);
    if (xl > sl) return 0;
    return ci_eq(s + sl - xl, suffix);
}

static void normalize_home_path(const char* raw, char* out, size_t cap) {
    if (!raw || !*raw) {
        strlcpy(out, "/home", cap);
        return;
    }
    char tmp[TTOS_PATH_MAX];
    if (raw[0] == '/') {
        strlcpy(tmp, raw, sizeof(tmp));
    } else {
        snprintf(tmp, sizeof(tmp), "/home/%s", raw);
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

static void chat_highlight(const char* line, size_t len, uint8_t* classes, void* user) {
    (void)user;
    if (!line || !classes || len == 0) return;
    if (len >= 3 && memcmp(line, "Du:", 3) == 0) {
        classes[0] = TTUI_HL_ACCENT;
        classes[1] = TTUI_HL_ACCENT;
        classes[2] = TTUI_HL_ACCENT;
    } else if (len >= 6 && memcmp(line, "TT-AI:", 6) == 0) {
        for (size_t i = 0; i < 6; ++i) {
            classes[i] = TTUI_HL_KEYWORD;
        }
    }
}

static void trim_chat_if_needed(void) {
    int64_t cur_len = ttui_editor_get_text(g.win, g.chat_ed, NULL, 0);
    if (cur_len <= (int64_t)CHAT_TRIM_THRESHOLD) return;

    int64_t got = ttui_editor_get_text(g.win, g.chat_ed, g.chat_buf, sizeof(g.chat_buf));
    if (got <= (int64_t)CHAT_TRIM_THRESHOLD) return;
    size_t ulen = (size_t)got;
    if (ulen > TTUI_EDITOR_MAX) ulen = TTUI_EDITOR_MAX;
    g.chat_buf[ulen] = '\0';

    size_t start = 0;
    while (ulen - start > CHAT_TRIM_TARGET) {
        const char* sep = strstr(g.chat_buf + start, "\n\n");
        if (!sep) {
            start = ulen - CHAT_TRIM_TARGET;
            while (start < ulen && (((uint8_t)g.chat_buf[start] & 0xC0u) == 0x80u)) {
                ++start;
            }
            break;
        }
        start = (size_t)(sep - g.chat_buf) + 2;
    }
    ttui_editor_set_text(g.win, g.chat_ed, g.chat_buf + start, ulen - start);
    ttui_editor_scroll_to_end(g.win, g.chat_ed);
}

static void chat_append(const char* text) {
    if (!text || !*text || !g.win) return;
    trim_chat_if_needed();
    ttui_append_text(g.win, g.chat_ed, text);
    ttui_editor_scroll_to_end(g.win, g.chat_ed);
}

static void chat_add_para(const char* prefix, const char* body) {
    chat_append(prefix);
    chat_append(body ? body : "");
    chat_append("\n\n");
}

static const char* local_state_word(uint8_t st) {
    switch (st) {
        case TTOS_AI_LOCAL_NONE:     return "aus";
        case TTOS_AI_LOCAL_IDLE:     return "bereit";
        case TTOS_AI_LOCAL_STARTING: return "startet";
        case TTOS_AI_LOCAL_READY:    return "laeuft";
        case TTOS_AI_LOCAL_BUSY:     return "belegt";
        default:                     return "aus";
    }
}

static void update_status_bar(bool force) {
    ttos_ai_info_t info;
    memset(&info, 0, sizeof(info));
    if (ttos_ai_info(&info) != 0) return;

    if (!force && memcmp(&info, &g.last_info, sizeof(info)) == 0) {
        return;
    }
    g.last_info = info;

    ttui_set_text(g.win, g.badge_lbl,
                  (info.route == TTOS_AI_ROUTE_HOST) ? "[Host]" : "[Lokal]");

    char model[TTOS_AI_MODEL_NAME_MAX];
    strlcpy(model, info.local_model, sizeof(model));
    if (!model[0] && info.local_state != TTOS_AI_LOCAL_NONE) {
        int64_t mc = ttos_sys_config(TTOS_CFG_AI_MODELS, 0, g.models, sizeof(g.models));
        for (int64_t i = 0; i < mc; ++i) {
            if (g.models[i].flags & TTOS_AI_MODEL_F_DEFAULT) {
                strlcpy(model, g.models[i].name, sizeof(model));
                break;
            }
        }
        if (!model[0] && mc > 0) {
            strlcpy(model, g.models[0].name, sizeof(model));
        }
    }
    if (!model[0]) {
        strlcpy(model, "-", sizeof(model));
    }

    char line[192];
    if (info.route == TTOS_AI_ROUTE_HOST) {
        const char* hmod = (info.host_state == 2 && info.host_model[0])
            ? info.host_model : "nicht verbunden";
        snprintf(line, sizeof(line),
                 "Engine: %s %s, %u.%u tok/s | Host: %s",
                 local_state_word(info.local_state), model,
                 (unsigned)(info.local_tok_s_x10 / 10u),
                 (unsigned)(info.local_tok_s_x10 % 10u),
                 hmod);
    } else {
        snprintf(line, sizeof(line),
                 "Engine: %s %s, %u.%u tok/s",
                 local_state_word(info.local_state), model,
                 (unsigned)(info.local_tok_s_x10 / 10u),
                 (unsigned)(info.local_tok_s_x10 % 10u));
    }
    ttui_set_text(g.win, g.status_lbl, line);
}

static size_t sanitize_display_chunk(const uint8_t* raw, size_t len,
                                     char* out, size_t cap, bool flush) {
    /* Carry over up to 3 bytes if an incomplete valid UTF-8 tail spans chunks. */
    uint8_t combined[1028];
    size_t clen = g.utf8_carry_len;
    if (clen > 3) clen = 0;
    if (clen > 0) {
        memcpy(combined, g.utf8_carry, clen);
    }
    size_t take_in = len;
    if (clen + take_in > sizeof(combined)) {
        take_in = sizeof(combined) - clen;
    }
    if (take_in > 0) {
        memcpy(combined + clen, raw, take_in);
        clen += take_in;
    }
    g.utf8_carry_len = 0;

    size_t i = 0;
    size_t o = 0;
    while (i < clen && o + 4 < cap) {
        uint8_t b0 = combined[i];
        if (b0 < 0x80u) {
            if (b0 == '\n' || b0 == '\t' || (b0 >= 0x20u && b0 <= 0x7Eu)) {
                out[o++] = (char)b0;
            }
            ++i;
            continue;
        }
        size_t need = 0;
        if ((b0 & 0xE0u) == 0xC0u) need = 2;
        else if ((b0 & 0xF0u) == 0xE0u) need = 3;
        else if ((b0 & 0xF8u) == 0xF0u) need = 4;

        if (need == 0) {
            /* Invalid leading byte -> U+FFFD */
            out[o++] = (char)0xEF;
            out[o++] = (char)0xBF;
            out[o++] = (char)0xBD;
            ++i;
            continue;
        }
        if (i + need > clen) {
            int partial_ok = 1;
            for (size_t k = i + 1; k < clen; ++k) {
                if ((combined[k] & 0xC0u) != 0x80u) {
                    partial_ok = 0;
                    break;
                }
            }
            if (partial_ok && !flush) {
                g.utf8_carry_len = clen - i;
                memcpy(g.utf8_carry, combined + i, g.utf8_carry_len);
                break;
            }
            out[o++] = (char)0xEF;
            out[o++] = (char)0xBF;
            out[o++] = (char)0xBD;
            ++i;
            continue;
        }
        int valid = 1;
        for (size_t k = 1; k < need; ++k) {
            if ((combined[i + k] & 0xC0u) != 0x80u) {
                valid = 0;
                break;
            }
        }
        if (valid) {
            for (size_t k = 0; k < need; ++k) {
                out[o++] = (char)combined[i + k];
            }
            i += need;
        } else {
            out[o++] = (char)0xEF;
            out[o++] = (char)0xBF;
            out[o++] = (char)0xBD;
            ++i;
        }
    }
    out[o] = '\0';
    return o;
}

static void extract_first_code_block(void) {
    g.has_snippet = false;
    g.snippet_ext[0] = '\0';
    g.snippet_len = 0;
    if (g.raw_answer_len == 0) return;

    const char* s = g.raw_answer;
    size_t len = g.raw_answer_len;
    size_t i = 0;
    while (i + 3 <= len) {
        if (s[i] == '`' && s[i + 1] == '`' && s[i + 2] == '`') {
            size_t lang_start = i + 3;
            size_t lang_end = lang_start;
            while (lang_end < len && s[lang_end] != '\n' && s[lang_end] != '\r') {
                ++lang_end;
            }
            if (lang_end >= len) return;

            char lang[16];
            size_t lp = 0;
            for (size_t k = lang_start; k < lang_end && lp + 1 < sizeof(lang); ++k) {
                if (!isspace((unsigned char)s[k])) lang[lp++] = s[k];
            }
            lang[lp] = '\0';

            size_t code_start = lang_end;
            if (code_start < len && s[code_start] == '\r') ++code_start;
            if (code_start < len && s[code_start] == '\n') ++code_start;

            size_t close_pos = code_start;
            int found_close = 0;
            while (close_pos + 3 <= len) {
                if (s[close_pos] == '`' && s[close_pos + 1] == '`' && s[close_pos + 2] == '`') {
                    found_close = 1;
                    break;
                }
                ++close_pos;
            }
            if (!found_close) return;

            if (ci_eq(lang, "python") || ci_eq(lang, "py")) {
                strlcpy(g.snippet_ext, "py", sizeof(g.snippet_ext));
            } else if (ci_eq(lang, "js") || ci_eq(lang, "javascript")) {
                strlcpy(g.snippet_ext, "js", sizeof(g.snippet_ext));
            } else if (ci_eq(lang, "ts") || ci_eq(lang, "typescript")) {
                strlcpy(g.snippet_ext, "ts", sizeof(g.snippet_ext));
            } else if (ci_eq(lang, "c") || ci_eq(lang, "cpp")) {
                strlcpy(g.snippet_ext, "c", sizeof(g.snippet_ext));
            } else if (ci_eq(lang, "rs") || ci_eq(lang, "rust")) {
                strlcpy(g.snippet_ext, "rs", sizeof(g.snippet_ext));
            } else if (ci_eq(lang, "ttsh")) {
                strlcpy(g.snippet_ext, "ttsh", sizeof(g.snippet_ext));
            } else {
                strlcpy(g.snippet_ext, "txt", sizeof(g.snippet_ext));
            }

            size_t clen = close_pos - code_start;
            if (clen > TTOS_AI_ANSWER_MAX) clen = TTOS_AI_ANSWER_MAX;
            memcpy(g.snippet_code, s + code_start, clen);
            g.snippet_code[clen] = '\0';
            g.snippet_len = clen;
            g.has_snippet = true;
            return;
        }
        ++i;
    }
}

static void handle_handoff(const ttos_desk_handoff_t* h);

static void finish_stream(int64_t err_code, bool cancelled) {
    if (g.watch_id > 0) {
        ttui_unwatch(g.watch_id);
        g.watch_id = 0;
    }
    g.active_req_id = 0;

    if (g.utf8_carry_len > 0) {
        sanitize_display_chunk(NULL, 0, g.stream_disp, sizeof(g.stream_disp), true);
        if (g.stream_disp[0]) {
            chat_append(g.stream_disp);
        }
    }

    if (cancelled) {
        chat_append(" (abgebrochen)\n\n");
    } else if (err_code < 0) {
        chat_append("\n");
        chat_append(ttos_strerror(err_code));
        chat_append("\n\n");
    } else {
        chat_append("\n\n");
        extract_first_code_block();
    }

    ttui_set_text(g.win, g.send_btn, "Senden");
    update_status_bar(true);

    if (g.active_flag_log) {
        char lbuf[160];
        if (err_code < 0 && !cancelled) {
            snprintf(lbuf, sizeof(lbuf), "[tt_ai] answer error=%lld", (long long)err_code);
        } else {
            const char* rstr = (g.active_route == TTOS_AI_ROUTE_HOST) ? "host" : "local";
            snprintf(lbuf, sizeof(lbuf),
                     "[tt_ai] answer route=%s chunks=%llu bytes=%llu fnv=%08x",
                     rstr,
                     (unsigned long long)g.stream_chunks,
                     (unsigned long long)g.stream_bytes,
                     (unsigned)g.stream_fnv);
        }
        ttos_log(lbuf);
    }
    g.active_flag_log = false;

    if (g.has_pending_handoff) {
        g.handoff_in = g.pending_handoff;
        memset(&g.pending_handoff, 0, sizeof(g.pending_handoff));
        g.has_pending_handoff = false;
        handle_handoff(&g.handoff_in);
        memset(&g.handoff_in, 0, sizeof(g.handoff_in));
    }
}

static void on_ai_watch(int32_t watch_id, uint32_t revents, void* user) {
    (void)watch_id; (void)user;
    if (g.active_req_id <= 0) return;

    for (;;) {
        int64_t n = ttos_ai_read(g.active_req_id, g.stream_raw_chunk, sizeof(g.stream_raw_chunk), 0);
        if (n > 0) {
            size_t un = (size_t)n;
            for (size_t i = 0; i < un; ++i) {
                g.stream_fnv ^= (uint8_t)g.stream_raw_chunk[i];
                g.stream_fnv *= 0x01000193u;
            }
            ++g.stream_chunks;
            g.stream_bytes += (uint64_t)un;

            size_t cp = un;
            if (g.raw_answer_len + cp > TTOS_AI_ANSWER_MAX) {
                cp = TTOS_AI_ANSWER_MAX - g.raw_answer_len;
            }
            if (cp > 0) {
                memcpy(g.raw_answer + g.raw_answer_len, g.stream_raw_chunk, cp);
                g.raw_answer_len += cp;
                g.raw_answer[g.raw_answer_len] = '\0';
            }

            sanitize_display_chunk((const uint8_t*)g.stream_raw_chunk, un,
                                   g.stream_disp, sizeof(g.stream_disp), false);
            if (g.stream_disp[0]) {
                chat_append(g.stream_disp);
            }
            continue;
        }
        if (n == TTOS_ERR_AGAIN) {
            if (revents & TTOS_POLL_NVAL) {
                g.watch_id = 0;
                finish_stream(TTOS_ERR_IO, false);
            }
            return;
        }
        if (n == 0) {
            if (revents & TTOS_POLL_NVAL) g.watch_id = 0;
            finish_stream(0, false);
            return;
        }
        if (revents & TTOS_POLL_NVAL) g.watch_id = 0;
        finish_stream(n, false);
        return;
    }
}

static const char* ai_submit_err_text(int64_t err) {
    switch (err) {
        case TTOS_ERR_AGAIN:
            return "KI belegt, bitte gleich nochmal";
        case TTOS_ERR_NOENT:
            return "Das habe ich im Offline-Regelmodus nicht als Befehl erkannt.\n"
                   "Tippe 'hilfe' fuer Befehle (z.B. 'oeffne code', 'scanne 10.0.2.2', 'ping 10.0.2.2').\n"
                   "Lokale Engine nicht verfuegbar.";
        case TTOS_ERR_NETDOWN:
            return "Das habe ich im Offline-Regelmodus nicht als Befehl erkannt.\n"
                   "Tippe 'hilfe' fuer Befehle (z.B. 'oeffne code', 'scanne 10.0.2.2', 'ping 10.0.2.2').\n"
                   "Host-Bridge nicht verbunden.";
        case TTOS_ERR_PERM:
            return "Host-Route gesperrt (Einstellung: lokal).";
        default:
            return ttos_strerror(err);
    }
}

static void submit_ai_query(const char* text, size_t len,
                            const ttos_ai_params_t* custom_params, bool flag_log) {
    ttos_ai_params_t p;
    if (custom_params) {
        p = *custom_params;
    } else {
        ttos_ai_params_init(&p);
    }

    ttos_ai_info_t info;
    memset(&info, 0, sizeof(info));
    ttos_ai_info(&info);
    uint8_t eff_route = (p.route == TTOS_AI_ROUTE_DEFAULT) ? info.route : p.route;

    int64_t id = ttos_ai_submit(&p, text, len, 0);
    if (id < 1) {
        chat_add_para("TT-AI: ", ai_submit_err_text(id));
        if (flag_log) {
            char lbuf[64];
            snprintf(lbuf, sizeof(lbuf), "[tt_ai] answer error=%lld", (long long)id);
            ttos_log(lbuf);
        }
        return;
    }

    g.active_req_id = id;
    g.active_route = eff_route;
    g.active_flag_log = flag_log;
    g.stream_chunks = 0;
    g.stream_bytes = 0;
    g.stream_fnv = 0x811c9dc5u;
    g.raw_answer_len = 0;
    g.raw_answer[0] = '\0';
    g.utf8_carry_len = 0;
    g.has_snippet = false;

    chat_append("TT-AI: ");
    ttui_set_text(g.win, g.send_btn, "Stopp");

    g.watch_id = ttui_watch(TTOS_POLL_AI, id, TTOS_POLL_IN, on_ai_watch, NULL);
    if (g.watch_id < 1) {
        ttos_ai_cancel(id);
        g.watch_id = 0;
        finish_stream(g.watch_id < 0 ? g.watch_id : TTOS_ERR_LIMIT, false);
    }
}

static void handle_search(const char* query) {
    char reply[2048];
    size_t rp = (size_t)snprintf(reply, sizeof(reply), "Suchergebnisse fuer '%s':\n", query);
    size_t shown = 0;

    int64_t acnt = ttos_desk_list_apps(g.apps, 16);
    for (int64_t i = 0; i < acnt && shown < SEARCH_MAX_HITS && rp + 80 < sizeof(reply); ++i) {
        if (ci_contains(g.apps[i].id, query) || ci_contains(g.apps[i].title, query)) {
            int w = snprintf(reply + rp, sizeof(reply) - rp,
                             "  [APP ] %s (%s)\n", g.apps[i].title, g.apps[i].id);
            if (w > 0) rp += (size_t)w;
            ++shown;
        }
    }

    int64_t bcnt = ttos_readdir("/bin", g.search_ents, 64, 0);
    for (int64_t i = 0; i < bcnt && shown < SEARCH_MAX_HITS && rp + 80 < sizeof(reply); ++i) {
        if (g.search_ents[i].type == TTOS_FT_DIR) continue;
        if (!ci_ends_with(g.search_ents[i].name, ".elf")) continue;
        if (!ci_contains(g.search_ents[i].name, query)) continue;
        char stem[48];
        strlcpy(stem, g.search_ents[i].name, sizeof(stem));
        size_t sl = strlen(stem);
        if (sl > 4) stem[sl - 4] = '\0';
        int w = snprintf(reply + rp, sizeof(reply) - rp,
                         "  [PROG] %s (/bin/%s)\n", stem, g.search_ents[i].name);
        if (w > 0) rp += (size_t)w;
        ++shown;
    }

    ttos_sysinfo_t si;
    memset(&si, 0, sizeof(si));
    if (ttos_sysinfo(&si) == 0 && si.ttfs_unlocked && shown < SEARCH_MAX_HITS) {
        size_t qhead = 0, qtail = 0;
        strlcpy(g.search_dirs[qtail], "/home", TTOS_PATH_MAX);
        g.search_depth[qtail] = 0;
        ++qtail;

        while (qhead < qtail && qhead < SEARCH_MAX_DIRS && shown < SEARCH_MAX_HITS) {
            const char* cur = g.search_dirs[qhead];
            uint8_t depth = g.search_depth[qhead];
            ++qhead;
            if (depth > SEARCH_MAX_DEPTH) continue;

            size_t start = 0;
            for (;;) {
                int64_t cnt = ttos_readdir(cur, g.search_ents, 64, start);
                if (cnt <= 0) break;
                for (int64_t i = 0; i < cnt && shown < SEARCH_MAX_HITS; ++i) {
                    char full[TTOS_PATH_MAX];
                    if (strcmp(cur, "/") == 0) {
                        snprintf(full, sizeof(full), "/%s", g.search_ents[i].name);
                    } else {
                        snprintf(full, sizeof(full), "%s/%s", cur, g.search_ents[i].name);
                    }
                    if (ci_contains(g.search_ents[i].name, query) && rp + 96 < sizeof(reply)) {
                        int w = snprintf(reply + rp, sizeof(reply) - rp,
                                         "  [FILE] %s (%s)\n", g.search_ents[i].name, full);
                        if (w > 0) rp += (size_t)w;
                        ++shown;
                    }
                    if (g.search_ents[i].type == TTOS_FT_DIR &&
                        depth + 1 <= SEARCH_MAX_DEPTH &&
                        qtail < SEARCH_MAX_DIRS) {
                        strlcpy(g.search_dirs[qtail], full, TTOS_PATH_MAX);
                        g.search_depth[qtail] = (uint8_t)(depth + 1);
                        ++qtail;
                    }
                }
                if (cnt < 64) break;
                start += (size_t)cnt;
            }
        }
    }

    if (shown == 0) {
        strlcpy(reply + rp, "  Keine passenden Eintraege gefunden.", sizeof(reply) - rp);
    } else if (rp > 0 && reply[rp - 1] == '\n') {
        reply[rp - 1] = '\0';
    }
    chat_add_para("TT-AI: ", reply);
}

static void send_term_handoff(const char* line) {
    size_t len = strlen(line);
    if (len == 0 || len > 255) return;
    memset(&g.handoff_out, 0, sizeof(g.handoff_out));
    strlcpy(g.handoff_out.app_id, "term", sizeof(g.handoff_out.app_id));
    g.handoff_out.kind = TTOS_HANDOFF_TERM_LINE;
    g.handoff_out.text_len = (uint32_t)len;
    memcpy(g.handoff_out.text, line, len);
    ttos_desk_handoff(&g.handoff_out);
    memset(&g.handoff_out, 0, sizeof(g.handoff_out));
}

static void process_query(const char* raw, const ttos_ai_params_t* custom_params, bool flag_log) {
    if (!raw) return;
    while (*raw && isspace((unsigned char)*raw)) ++raw;
    size_t raw_len = strlen(raw);
    while (raw_len > 0 && isspace((unsigned char)raw[raw_len - 1])) --raw_len;
    if (raw_len == 0) return;

    if (raw_len > TTOS_AI_PROMPT_MAX) raw_len = TTOS_AI_PROMPT_MAX;
    memcpy(g.trimmed_buf, raw, raw_len);
    g.trimmed_buf[raw_len] = '\0';
    const char* trimmed = g.trimmed_buf;

    chat_add_para("Du: ", trimmed);

    if (!custom_params) {
        if (ci_eq(trimmed, "hilfe") || ci_eq(trimmed, "help") || ci_eq(trimmed, "?")) {
            chat_add_para("TT-AI: ",
                          "Lokale Systemregeln:\n"
                          "- oeffne <app>               (z.B. oeffne term, code, sec)\n"
                          "- dunkel / hell              (Farbschema wechseln)\n"
                          "- starte <prog>              (z.B. starte hello, python, qjs)\n"
                          "- zeige prozesse             (laufende Prozesse anzeigen)\n"
                          "- suche <text>               (Apps, /bin und /home durchsuchen)\n"
                          "- scanne <ip>[/<p>] [ports]  (vorbereitet, Start im Zielfenster)\n"
                          "- ping <ip>                  (vorbereitet, Start im Zielfenster)\n"
                          "- netz status / ip           (Netzwerkstatus anzeigen)\n"
                          "- netz aus / offline         (Kill-Switch aktivieren)");
            return;
        }

        if (ci_eq(trimmed, "dunkel") || ci_eq(trimmed, "dark") || ci_eq(trimmed, "dark mode")) {
            int64_t rc = ttos_sys_config(TTOS_CFG_SET_THEME, 1, NULL, 0);
            if (rc == TTOS_ERR_PERM) {
                chat_add_para("TT-AI: ", "Design nicht geaendert (abgelehnt).");
            } else if (rc < 0) {
                chat_add_para("TT-AI: ", ttos_strerror(rc));
            } else {
                chat_add_para("TT-AI: ", "Dunkles Design (Clean Dark) aktiviert.");
            }
            return;
        }

        if (ci_eq(trimmed, "hell") || ci_eq(trimmed, "light") || ci_eq(trimmed, "light mode")) {
            int64_t rc = ttos_sys_config(TTOS_CFG_SET_THEME, 0, NULL, 0);
            if (rc == TTOS_ERR_PERM) {
                chat_add_para("TT-AI: ", "Design nicht geaendert (abgelehnt).");
            } else if (rc < 0) {
                chat_add_para("TT-AI: ", ttos_strerror(rc));
            } else {
                chat_add_para("TT-AI: ", "Helles Design (Clean Light) aktiviert.");
            }
            return;
        }

        if (ci_eq(trimmed, "netz aus") || ci_eq(trimmed, "kill-switch") || ci_eq(trimmed, "offline")) {
            int64_t rc = ttos_net_killswitch(TTOS_NET_KILL_ON);
            if (rc == TTOS_ERR_PERM) {
                chat_add_para("TT-AI: ", "Kill-Switch nicht aktiviert (abgelehnt).");
            } else if (rc < 0) {
                chat_add_para("TT-AI: ", ttos_strerror(rc));
            } else {
                chat_add_para("TT-AI: ", "Kill-Switch aktiv.");
            }
            return;
        }

        if (ci_eq(trimmed, "netz an")) {
            chat_add_para("TT-AI: ",
                          "Den Kill-Switch kann nur der Nutzer abschalten: Top-Bar, TT-Sec oder TT-Settings.");
            return;
        }

        if (ci_eq(trimmed, "netz status") || ci_eq(trimmed, "ip")) {
            ttos_net_info_t info;
            memset(&info, 0, sizeof(info));
            if (ttos_net_info(&info) != 0 || !info.present) {
                chat_add_para("TT-AI: ", "Keine Netzwerkkarte erkannt.");
                return;
            }
            char ip_s[20], gw_s[20], dns_s[20], reply[256];
            ttos_net_format_ipv4(info.ip, ip_s, sizeof(ip_s));
            ttos_net_format_ipv4(info.gateway, gw_s, sizeof(gw_s));
            ttos_net_format_ipv4(info.dns, dns_s, sizeof(dns_s));
            char ip_part[32];
            if (info.configured) {
                snprintf(ip_part, sizeof(ip_part), "%s/%u", ip_s, (unsigned)info.prefix_len);
            } else {
                strlcpy(ip_part, "nicht konfiguriert", sizeof(ip_part));
            }
            snprintf(reply, sizeof(reply),
                     "Netz: %s | Kill-Switch %s\nIP: %s | GW: %s | DNS: %s\nVerbindungen: %u",
                     info.nic[0] ? info.nic : "e1000",
                     info.killswitch ? "AN" : "AUS",
                     ip_part, gw_s, dns_s,
                     (unsigned)info.active_conns);
            chat_add_para("TT-AI: ", reply);
            return;
        }

        if (ci_starts_with(trimmed, "scanne ")) {
            const char* arg = trimmed + 7;
            while (*arg && isspace((unsigned char)*arg)) ++arg;
            char target[64];
            size_t ti = 0;
            while (arg[ti] && !isspace((unsigned char)arg[ti]) && ti + 1 < sizeof(target)) {
                target[ti] = arg[ti];
                ++ti;
            }
            target[ti] = '\0';
            if (!target[0]) {
                chat_add_para("TT-AI: ", "Verwendung: scanne <ip>[/<p>] [ports]");
                return;
            }
            const char* ports = arg + ti;
            while (*ports && isspace((unsigned char)*ports)) ++ports;
            char text[192];
            int n = ports[0]
                ? snprintf(text, sizeof(text), "%s %s", target, ports)
                : snprintf(text, sizeof(text), "%s", target);
            if (n > 0 && n <= 191) {
                memset(&g.handoff_out, 0, sizeof(g.handoff_out));
                strlcpy(g.handoff_out.app_id, "sec", sizeof(g.handoff_out.app_id));
                g.handoff_out.kind = TTOS_HANDOFF_SEC_SCAN;
                g.handoff_out.text_len = (uint32_t)n;
                memcpy(g.handoff_out.text, text, (size_t)n);
                ttos_desk_handoff(&g.handoff_out);
                memset(&g.handoff_out, 0, sizeof(g.handoff_out));
            }
            chat_add_para("TT-AI: ", "Scanner in TT-Sec vorbereitet - Start dort.");
            return;
        }

        if (ci_starts_with(trimmed, "ping ")) {
            const char* arg = trimmed + 5;
            while (*arg && isspace((unsigned char)*arg)) ++arg;
            if (!*arg) {
                chat_add_para("TT-AI: ", "Verwendung: ping <ip|name>");
                return;
            }
            char line[256];
            snprintf(line, sizeof(line), "ping %s", arg);
            send_term_handoff(line);
            chat_add_para("TT-AI: ", "Ping in TT-Term vorbereitet - Enter startet.");
            return;
        }

        if (ci_eq(trimmed, "zeige prozesse") || ci_eq(trimmed, "prozesse") || ci_eq(trimmed, "ps")) {
            int64_t n = ttos_proc_list(g.procs, 32);
            if (n < 0) {
                chat_add_para("TT-AI: ", ttos_strerror(n));
                return;
            }
            char reply[2048];
            size_t rp = (size_t)snprintf(reply, sizeof(reply), "Aktive Prozesse (%lld):\n", (long long)n);
            for (int64_t i = 0; i < n && rp + 48 < sizeof(reply); ++i) {
                int w = snprintf(reply + rp, sizeof(reply) - rp,
                                 "  PID %u: %s\n", (unsigned)g.procs[i].pid, g.procs[i].name);
                if (w > 0) rp += (size_t)w;
            }
            if (rp > 0 && reply[rp - 1] == '\n') reply[rp - 1] = '\0';
            chat_add_para("TT-AI: ", reply);
            return;
        }

        if (ci_starts_with(trimmed, "oeffne ") || ci_starts_with(trimmed, "open ")) {
            const char* arg = trimmed + (ci_starts_with(trimmed, "oeffne ") ? 7 : 5);
            while (*arg && isspace((unsigned char)*arg)) ++arg;

            int64_t cnt = ttos_desk_list_apps(g.apps, 16);
            const ttos_app_entry_t* match = NULL;
            for (int64_t i = 0; i < cnt; ++i) {
                if (ci_eq(g.apps[i].id, arg) || ci_eq(g.apps[i].title, arg) ||
                    ci_contains(g.apps[i].title, arg)) {
                    match = &g.apps[i];
                    break;
                }
            }
            if (match) {
                ttos_desk_launch(match->id, NULL);
                char reply[96];
                snprintf(reply, sizeof(reply), "Oeffne %s.", match->title);
                chat_add_para("TT-AI: ", reply);
            } else {
                char reply[192];
                snprintf(reply, sizeof(reply),
                         "Unbekannte App: '%s'. Verfuegbar: term, code, files, sec, ai, monitor, settings.",
                         arg);
                chat_add_para("TT-AI: ", reply);
            }
            return;
        }

        if (ci_starts_with(trimmed, "starte ") || ci_starts_with(trimmed, "run ")) {
            const char* arg = trimmed + (ci_starts_with(trimmed, "starte ") ? 7 : 4);
            while (*arg && isspace((unsigned char)*arg)) ++arg;

            char prog[TTOS_PATH_MAX];
            size_t pi = 0;
            while (arg[pi] && !isspace((unsigned char)arg[pi]) && pi + 1 < sizeof(prog)) {
                prog[pi] = arg[pi];
                ++pi;
            }
            prog[pi] = '\0';

            const char* rest = arg + pi;
            while (*rest && isspace((unsigned char)*rest)) ++rest;

            char path[TTOS_PATH_MAX];
            bool is_py = ci_ends_with(prog, ".py");
            bool is_js = ci_ends_with(prog, ".js") || ci_ends_with(prog, ".mjs") || ci_ends_with(prog, ".ts");
            bool is_ttsh = ci_ends_with(prog, ".ttsh");

            if (is_py || is_js) {
                const char* rt_bin = is_py ? "/bin/python.elf" : "/bin/qjs.elf";
                const char* rt_cmd = is_py ? "python" : "qjs";
                const char* rt_lbl = is_py ? "Python" : "QuickJS";
                normalize_home_path(prog, path, sizeof(path));
                ttos_stat_t st, rt_st;
                if (ttos_stat(path, &st) == 0 && st.type != TTOS_FT_DIR &&
                    ttos_stat(rt_bin, &rt_st) == 0) {
                    char reply[320];
                    if (rest[0]) {
                        char line[256];
                        snprintf(line, sizeof(line), "%s %s %s", rt_cmd, path, rest);
                        send_term_handoff(line);
                        snprintf(reply, sizeof(reply),
                                 "%s %s in TT-Term vorbereitet - Enter startet.", rt_lbl, path);
                    } else {
                        ttos_desk_launch("term", path);
                        snprintf(reply, sizeof(reply), "Starte %s mit %s in TT-Term.", path, rt_lbl);
                    }
                    chat_add_para("TT-AI: ", reply);
                    return;
                }
                char reply[320];
                snprintf(reply, sizeof(reply), "%s-Skript oder Runtime nicht gefunden: %s",
                         is_py ? "Python" : "JS/TS", path);
                chat_add_para("TT-AI: ", reply);
                return;
            }

            if (is_ttsh) {
                normalize_home_path(prog, path, sizeof(path));
                ttos_stat_t st;
                if (ttos_stat(path, &st) == 0 && st.type != TTOS_FT_DIR) {
                    char line[256];
                    if (rest[0]) {
                        snprintf(line, sizeof(line), "run %s %s", path, rest);
                    } else {
                        snprintf(line, sizeof(line), "run %s", path);
                    }
                    send_term_handoff(line);
                    char reply[320];
                    snprintf(reply, sizeof(reply),
                             "%s in TT-Term vorbereitet - Enter startet.", path);
                    chat_add_para("TT-AI: ", reply);
                    return;
                }
            }

            if (prog[0] == '/') {
                strlcpy(path, prog, sizeof(path));
            } else {
                snprintf(path, sizeof(path), "/bin/%s%s",
                         prog, ci_ends_with(prog, ".elf") ? "" : ".elf");
            }
            ttos_stat_t st;
            if (ttos_stat(path, &st) == 0 && st.type != TTOS_FT_DIR) {
                char reply[320];
                if (rest[0]) {
                    char line[256];
                    snprintf(line, sizeof(line), "%s %s", prog, rest);
                    send_term_handoff(line);
                    snprintf(reply, sizeof(reply),
                             "%s in TT-Term vorbereitet - Enter startet.", path);
                } else {
                    ttos_desk_launch("term", path);
                    snprintf(reply, sizeof(reply), "Starte %s in TT-Term.", path);
                }
                chat_add_para("TT-AI: ", reply);
            } else {
                char reply[320];
                snprintf(reply, sizeof(reply), "Programm nicht gefunden: %s", path);
                chat_add_para("TT-AI: ", reply);
            }
            return;
        }

        if (ci_starts_with(trimmed, "suche ") || ci_starts_with(trimmed, "find ")) {
            const char* arg = trimmed + (ci_starts_with(trimmed, "suche ") ? 6 : 5);
            while (*arg && isspace((unsigned char)*arg)) ++arg;
            handle_search(arg);
            return;
        }
    }

    submit_ai_query(trimmed, raw_len, custom_params, flag_log);
}

static void handle_handoff(const ttos_desk_handoff_t* h) {
    if (!h) return;
    if (h->kind == TTOS_HANDOFF_AI_QUERY) {
        size_t len = h->text_len;
        if (len > TTOS_AI_PROMPT_MAX) len = TTOS_AI_PROMPT_MAX;
        memcpy(g.q_buf, h->text, len);
        g.q_buf[len] = '\0';
        const ttos_ai_params_t* p = (h->flags & TTOS_HANDOFF_F_PARAMS) ? &h->params : NULL;
        bool log_flag = (h->flags & TTOS_HANDOFF_F_LOG) != 0;
        process_query(g.q_buf, p, log_flag);
    } else if (h->kind == TTOS_HANDOFF_AI_ANSWER) {
        size_t split = h->split;
        size_t tlen = h->text_len;
        if (split == 0 || split >= tlen || tlen > TTOS_HANDOFF_TEXT_MAX) return;
        char qbuf[260];
        size_t ql = (split < sizeof(qbuf) - 1) ? split : (sizeof(qbuf) - 1);
        memcpy(qbuf, h->text, ql);
        qbuf[ql] = '\0';
        chat_add_para("Du: ", qbuf);

        size_t al = tlen - split;
        if (al > TTOS_AI_ANSWER_MAX) al = TTOS_AI_ANSWER_MAX;
        memcpy(g.raw_answer, h->text + split, al);
        g.raw_answer[al] = '\0';
        g.raw_answer_len = al;

        if (h->flags & TTOS_HANDOFF_F_COMPLETE) {
            sanitize_display_chunk((const uint8_t*)g.raw_answer, al,
                                   g.stream_disp, sizeof(g.stream_disp), true);
            chat_add_para("TT-AI: ", g.stream_disp);
            extract_first_code_block();
        } else {
            /* Incomplete handoff from Spotlight: show existing part and re-ask. */
            if (al > 0) {
                sanitize_display_chunk((const uint8_t*)g.raw_answer, al,
                                       g.stream_disp, sizeof(g.stream_disp), true);
                chat_add_para("TT-AI: ", g.stream_disp);
            }
            submit_ai_query(qbuf, ql, NULL, false);
        }
    }
}

static void on_send_or_submit(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)user;
    if (g.active_req_id > 0) {
        if (id == g.send_btn) {
            ttos_ai_cancel(g.active_req_id);
            finish_stream(0, true);
        }
        return;
    }
    char q[256];
    ttui_get_text(g.win, g.input, q, sizeof(q));
    ttui_set_text(g.win, g.input, "");
    process_query(q, NULL, false);
}

static void open_snippet_in_code(void) {
    if (!g.has_snippet) return;
    char path[64];
    snprintf(path, sizeof(path), "/tmp/ai_snippet.%s",
             g.snippet_ext[0] ? g.snippet_ext : "txt");
    int64_t fd = ttos_open(path, TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_TRUNC);
    if (fd < 3) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(fd));
        return;
    }
    size_t off = 0;
    while (off < g.snippet_len) {
        int64_t wr = ttos_write((int)fd, g.snippet_code + off, g.snippet_len - off);
        if (wr <= 0) {
            ttos_close((int)fd);
            ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(wr < 0 ? wr : TTOS_ERR_IO));
            return;
        }
        off += (size_t)wr;
    }
    int64_t crc = ttos_close((int)fd);
    if (crc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(crc));
        return;
    }
    ttos_desk_launch("code", path);
}

static void copy_snippet_to_clipboard(void) {
    if (!g.has_snippet) return;
    int64_t rc = ttui_clipboard_set(g.snippet_code, g.snippet_len);
    if (rc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(rc));
        return;
    }
    ttos_desk_notify(TTOS_NOTIFY_INFO, "Code kopiert");
}

static void open_ai_settings(void) {
    memset(&g.handoff_out, 0, sizeof(g.handoff_out));
    strlcpy(g.handoff_out.app_id, "settings", sizeof(g.handoff_out.app_id));
    g.handoff_out.kind = TTOS_HANDOFF_SETTINGS_TAB;
    g.handoff_out.text_len = 2;
    memcpy(g.handoff_out.text, "KI", 2);
    ttos_desk_handoff(&g.handoff_out);
    memset(&g.handoff_out, 0, sizeof(g.handoff_out));
}

static void on_more_menu(ttui_window_t* win, int32_t item, void* user) {
    (void)win; (void)user;
    switch (item) {
        case 0: open_snippet_in_code(); break;
        case 1: copy_snippet_to_clipboard(); break;
        case 2:
            ttui_editor_set_text(g.win, g.chat_ed, "", 0);
            g.has_snippet = false;
            g.raw_answer_len = 0;
            g.raw_answer[0] = '\0';
            break;
        case 3: open_ai_settings(); break;
        default: break;
    }
}

static void on_more_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    const char* items[4];
    items[0] = g.has_snippet ? "Code in TT-Code oeffnen" : "!Code in TT-Code oeffnen";
    items[1] = g.has_snippet ? "Code kopieren" : "!Code kopieren";
    items[2] = "Chat leeren";
    items[3] = "KI-Einstellungen...";
    int32_t mx = ttui_width(g.win) - 210;
    int32_t my = ttui_height(g.win) - 150;
    if (mx < 8) mx = 8;
    if (my < 40) my = 40;
    ttui_popup_menu(g.win, mx, my, items, 4, on_more_menu, NULL);
}

static void on_timer(ttui_window_t* win, int64_t timer_id, void* user) {
    (void)win; (void)timer_id; (void)user;
    update_status_bar(false);
}

static bool on_close(ttui_window_t* win, void* user) {
    (void)win; (void)user;
    if (g.active_req_id > 0) {
        ttos_ai_cancel(g.active_req_id);
        g.active_req_id = 0;
    }
    return true;
}

static void drain_handoffs(void) {
    while (ttos_desk_take_handoff(&g.handoff_in) == 1) {
        if (g.active_req_id > 0) {
            g.pending_handoff = g.handoff_in;
            g.has_pending_handoff = true;
        } else {
            handle_handoff(&g.handoff_in);
        }
        memset(&g.handoff_in, 0, sizeof(g.handoff_in));
    }
    char unused_path[TTOS_PATH_MAX];
    (void)ttos_desk_take_path(unused_path, sizeof(unused_path));
}

int main(void) {
    memset(&g, 0, sizeof(g));

    g.win = ttui_window_create_ex("TT-AI", 600, 460, TTUI_WIN_RESIZABLE);
    if (!g.win) {
        char msg[80];
        snprintf(msg, sizeof(msg), "[tt_ai] FAIL window_create err=%lld", (long long)ttui_last_error());
        ttos_log(msg);
        return 1;
    }

    g.badge_lbl = ttui_add_label(g.win, "[Lokal]", 8, 12);
    g.status_lbl = ttui_add_label(g.win, "Engine: aus -", 76, 12);
    ttui_set_anchor(g.win, g.status_lbl, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT);

    g.chat_ed = ttui_add_editor(g.win, 8, 38, 584, 378,
                                TTUI_ED_READONLY | TTUI_ED_WRAP | TTUI_ED_NO_GUTTER,
                                NULL, NULL);
    if (g.chat_ed < 1) {
        char msg[80];
        snprintf(msg, sizeof(msg), "[tt_ai] FAIL editor_create err=%d", (int)g.chat_ed);
        ttos_log(msg);
        ttui_window_destroy(g.win);
        return 1;
    }
    ttui_set_anchor(g.win, g.chat_ed,
                    TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);
    ttui_editor_set_highlighter(g.win, g.chat_ed, chat_highlight, NULL);

    g.input = ttui_add_input(g.win, "Befehl oder Frage (z.B. 'hilfe')...",
                             8, 424, 396, on_send_or_submit, NULL);
    ttui_set_anchor(g.win, g.input, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);

    g.send_btn = ttui_add_button(g.win, "Senden", 412, 424, 88, on_send_or_submit, NULL);
    ttui_set_anchor(g.win, g.send_btn, TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);

    g.more_btn = ttui_add_button(g.win, "Mehr", 508, 424, 84, on_more_click, NULL);
    ttui_set_anchor(g.win, g.more_btn, TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);

    ttui_on_close(g.win, on_close, NULL);
    ttui_add_timer(g.win, 1000, on_timer, NULL);

    chat_add_para("TT-AI: ",
                  "Willkommen bei TT-AI! Systemregeln laufen lokal.\n"
                  "Tippe 'hilfe' fuer Befehle oder stelle eine Frage.");
    update_status_bar(true);
    ttui_focus(g.win, g.input);

    ttui_pump(0);
    ttos_log("[tt_ai] ready");

    drain_handoffs();

    while (ttui_is_open(g.win)) {
        int64_t r = ttui_pump(250);
        if (r < 0) {
            break;
        }
        drain_handoffs();
    }

    ttui_window_destroy(g.win);
    return 0;
}
