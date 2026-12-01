#include "ttos.h"
#include "tt_ui.h"
#include <errno.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>

static int first_fail = 0;

static ttos_desk_handoff_t   g_st_handoff;
static ttos_app_entry_t      g_st_apps[16];
static ttos_ai_model_t       g_st_models[16];
static ttos_win_list_entry_t g_st_wins[16];
static ttos_proc_info_t      g_st_procs[32];
static int                   g_ed_hl_calls = 0;
static int                   g_watch_nval_calls = 0;

static const char LLM_REF_PROMPT[] = "Once upon a time";
static const char LLM_REF_TEXT[] =
    ", there was a little girl named Lily. She loved to play outside in the park. "
    "One day, she saw a big, red ball. She wanted to play with it, but it was too high.\nLily";
_Static_assert(sizeof(LLM_REF_PROMPT) - 1 == 16, "LLM_REF_PROMPT must be 16 bytes");
_Static_assert(sizeof(LLM_REF_TEXT) - 1 == 164, "LLM_REF_TEXT must be 164 bytes");

static const char* ai_route_str(uint8_t r) {
    if (r == TTOS_AI_ROUTE_LOCAL) return "local";
    if (r == TTOS_AI_ROUTE_HOST) return "host";
    return "unknown";
}

static const char* ai_src_str(uint8_t s) {
    if (s == TTOS_AI_SRC_DEFAULT) return "default";
    if (s == TTOS_AI_SRC_USER) return "user";
    if (s == TTOS_AI_SRC_DB) return "db";
    return "unknown";
}

static const char* ai_local_str(uint8_t st) {
    switch (st) {
        case TTOS_AI_LOCAL_NONE:     return "none";
        case TTOS_AI_LOCAL_IDLE:     return "idle";
        case TTOS_AI_LOCAL_STARTING: return "starting";
        case TTOS_AI_LOCAL_READY:    return "ready";
        case TTOS_AI_LOCAL_BUSY:     return "busy";
        default:                     return "unknown";
    }
}

static int stream_check_ref(const ttos_ai_params_t* p, int emit_stream_log) {
    int64_t id = ttos_ai_submit(p, LLM_REF_PROMPT, 16, 120000);
    if (id < 1) {
        return 0;
    }
    char* buf = (char*)malloc(4096);
    if (!buf) {
        ttos_ai_cancel(id);
        return 0;
    }
    size_t off = 0;
    size_t chunks = 0;
    int read_err = 0;
    for (;;) {
        if (off >= 4096) {
            read_err = 1;
            break;
        }
        int64_t n = ttos_ai_read(id, buf + off, 4096 - off, 60000);
        if (n > 0) {
            ++chunks;
            off += (size_t)n;
        } else if (n == 0) {
            break;
        } else {
            read_err = 1;
            break;
        }
    }
    int match = (!read_err && off == 164 && memcmp(buf, LLM_REF_TEXT, 164) == 0) ? 1 : 0;
    free(buf);
    if (emit_stream_log) {
        char log_buf[128];
        snprintf(log_buf, sizeof(log_buf), "[llm-stream] chunks=%zu bytes=%zu match=%d",
                 chunks, off, match);
        ttos_log(log_buf);
    }
    return (match == 1 && chunks >= 2) ? 1 : 0;
}

static int run_ai_local_stream_test(void) {
    ttos_ai_info_t info;
    memset(&info, 0, sizeof(info));
    if (ttos_ai_info(&info) != 0 || info.local_state == TTOS_AI_LOCAL_NONE) {
        return 0;
    }

    ttos_ai_params_t p;
    ttos_ai_params_init(&p);
    p.route = TTOS_AI_ROUTE_LOCAL;
    p.max_tokens = 60;
    p.temperature_milli = 0;
    p.top_p_milli = 0;
    p.seed = 1;
    strlcpy(p.model, "stories260K", sizeof(p.model));

    if (!stream_check_ref(&p, 1)) {
        return 0;
    }

    /* Cancel test: max_tokens 1024 */
    p.max_tokens = 1024;
    int64_t id2 = ttos_ai_submit(&p, LLM_REF_PROMPT, 16, 120000);
    if (id2 < 1) {
        return 0;
    }
    char cbuf[1024];
    if (ttos_ai_read(id2, cbuf, sizeof(cbuf), 60000) <= 0) {
        ttos_ai_cancel(id2);
        return 0;
    }
    if (ttos_ai_cancel(id2) != 0) {
        return 0;
    }
    if (ttos_ai_read(id2, cbuf, sizeof(cbuf), 0) != TTOS_ERR_NOENT) {
        return 0;
    }

    /* Follow-up test: max_tokens 4 */
    p.max_tokens = 4;
    int64_t id3 = ttos_ai_submit(&p, LLM_REF_PROMPT, 16, 30000);
    if (id3 < 1) {
        return 0;
    }
    size_t total3 = 0;
    for (;;) {
        int64_t n3 = ttos_ai_read(id3, cbuf, sizeof(cbuf), 30000);
        if (n3 > 0) {
            total3 += (size_t)n3;
        } else if (n3 == 0) {
            break;
        } else {
            return 0;
        }
    }
    return total3 > 0 ? 1 : 0;
}

static int run_ai_route_test(void) {
    ttos_ai_info_t info;
    memset(&info, 0, sizeof(info));
    if (ttos_ai_info(&info) != 0) {
        return 0;
    }

    char log_buf[192];
    snprintf(log_buf, sizeof(log_buf),
             "[ai-route] route=%s source=%s stealth=%u local=%s",
             ai_route_str(info.route),
             ai_src_str(info.route_source),
             (unsigned)info.stealth,
             ai_local_str(info.local_state));
    ttos_log(log_buf);

    if (info.stealth == 1) {
        /* Stealth: always local, never from sandbox.db. USER is allowed because selftest 52
         * (admintest allow, spec rev 10 §11.4) sets SET_AI_ROUTE(LOCAL) before this check;
         * the boot default is covered by the marker TTOS_AI_ROUTE route=local source=default. */
        if (info.route != TTOS_AI_ROUTE_LOCAL || info.route_source == TTOS_AI_SRC_DB) {
            return 0;
        }
    } else if (info.route_source == TTOS_AI_SRC_DB) {
        if (info.route != TTOS_AI_ROUTE_LOCAL) {
            return 0;
        }
    } else if (info.route_source == TTOS_AI_SRC_DEFAULT) {
        uint8_t expected = (info.host_state == 0) ? TTOS_AI_ROUTE_LOCAL : TTOS_AI_ROUTE_HOST;
        if (info.route != expected) {
            return 0;
        }
    }

    if (info.route == TTOS_AI_ROUTE_LOCAL) {
        ttos_ai_params_t p;
        ttos_ai_params_init(&p);
        p.max_tokens = 60;
        p.temperature_milli = 0;
        strlcpy(p.model, "stories260K", sizeof(p.model));
        if (!stream_check_ref(&p, 0)) {
            return 0;
        }
        ttos_log("[ai-route] default=ok");

        char* ask_out = (char*)malloc(16384);
        if (!ask_out) {
            return 0;
        }
        int64_t ask_n = ttos_ai_ask(LLM_REF_PROMPT, 16, ask_out, 16384, 120000);
        free(ask_out);
        if (ask_n <= 0) {
            return 0;
        }
        snprintf(log_buf, sizeof(log_buf), "[ai-route] ask=ok bytes=%lld", (long long)ask_n);
        ttos_log(log_buf);

        ttos_ai_params_t p_host;
        ttos_ai_params_init(&p_host);
        p_host.route = TTOS_AI_ROUTE_HOST;
        int64_t h_rc = ttos_ai_submit(&p_host, LLM_REF_PROMPT, 16, 5000);
        if (h_rc != TTOS_ERR_PERM) {
            if (h_rc >= 1) {
                ttos_ai_cancel(h_rc);
            }
            return 0;
        }
        return 1;
    }

    if (info.route == TTOS_AI_ROUTE_HOST) {
        ttos_log("[ai-route] host=ok");
        return 1;
    }

    return 0;
}

static uint32_t st_read_mxcsr(void) {
    uint32_t val = 0;
    __asm__ volatile("stmxcsr %0" : "=m"(val));
    return val;
}

static void st_write_mxcsr(uint32_t val) {
    __asm__ volatile("ldmxcsr %0" : : "m"(val));
}

static void report(int num, const char* name, const char* status) {
    char buf[192];
    snprintf(buf, sizeof(buf), "[selftest] %d %s %s", num, name, status);
    ttos_log(buf);
    if (strcmp(status, "FAIL") == 0 && first_fail == 0) {
        first_fail = num;
    }
}

static void report_bool(int num, const char* name, int ok) {
    report(num, name, ok ? "ok" : "FAIL");
}

static int spawn_wait_timeout(const char* path, const char* args, uint64_t timeout_ms, int64_t expected_status) {
    int64_t pid = ttos_spawn(path, args);
    if (pid <= 0) {
        return 0;
    }
    uint64_t start = ttos_uptime_ms();
    int done = 0;
    int64_t status = -1;
    for (;;) {
        int64_t wrc = ttos_wait((uint32_t)pid, &status, TTOS_WAIT_NOHANG);
        if (wrc == pid) {
            done = 1;
            break;
        }
        if (wrc != TTOS_ERR_AGAIN) {
            break;
        }
        if ((ttos_uptime_ms() - start) >= timeout_ms) {
            break;
        }
        ttos_sleep_ms(50);
    }
    if (!done) {
        ttos_kill((uint32_t)pid);
        ttos_wait((uint32_t)pid, &status, 0);
        return 0;
    }
    return status == expected_status;
}

static int run_sys_m7b_test(void) {
    /* a) first unassigned syscall -> NOSYS (64 in Rev 9; 64/65 are SYS_CONFIG/NET_ADMIN
     *    since Rev 10, so the limit is TTOS_SYS_COUNT = 66, as in check 49) */
    if (ttos_syscall0(TTOS_SYS_COUNT) != TTOS_ERR_NOSYS) {
        return 0;
    }

    /* b) net_poll invalid counts */
    ttos_poll_item_t items[2];
    memset(items, 0, sizeof(items));
    if (ttos_net_poll(items, 0, 0) != TTOS_ERR_INVAL) {
        return 0;
    }
    if (ttos_net_poll(items, 33, 0) != TTOS_ERR_INVAL) {
        return 0;
    }

    /* c) own window + invalid socket in NET_POLL */
    ttos_win_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.width = 200;
    desc.height = 120;
    strlcpy(desc.title, "st_m7b", sizeof(desc.title));
    ttos_win_info_t winfo;
    memset(&winfo, 0, sizeof(winfo));
    int64_t wh = ttos_win_create(&desc, &winfo);
    if (wh < 1) {
        return 0;
    }

    items[0].handle = wh;
    items[0].kind = TTOS_POLL_WINDOW;
    items[0].events = TTOS_POLL_IN;
    items[0].revents = 0;
    items[0]._pad = 0;

    items[1].handle = 999;
    items[1].kind = TTOS_POLL_SOCKET;
    items[1].events = TTOS_POLL_IN;
    items[1].revents = 0;
    items[1]._pad = 0;

    int ok = 1;
    int64_t prc = ttos_net_poll(items, 2, 0);
    if (prc < 1 || items[1].revents != TTOS_POLL_NVAL) {
        ok = 0;
    }

    /* d) permissions without net_raw / sys_admin + kill(31) -> SRCH */
    if (ttos_net_cap_start(NULL) != TTOS_ERR_PERM) {
        ok = 0;
    }
    ttos_scan_req_t sreq;
    memset(&sreq, 0, sizeof(sreq));
    sreq.first_addr[0] = 10; sreq.first_addr[1] = 0; sreq.first_addr[2] = 2; sreq.first_addr[3] = 2;
    sreq.host_count = 1;
    sreq.mode = TTOS_SCAN_PING;
    sreq.parallel = 1;
    sreq.timeout_ms = 100;
    if (ttos_net_scan_start(&sreq) != TTOS_ERR_PERM) {
        ok = 0;
    }

    ttos_fw_rule_t* fw_buf = (ttos_fw_rule_t*)malloc(sizeof(ttos_fw_rule_t) * 32u);
    if (!fw_buf || ttos_net_fw_list(TTOS_FW_LIST_RULES, fw_buf, 32u) < 0) {
        ok = 0;
    }
    free(fw_buf);

    ttos_fw_rule_t rule;
    memset(&rule, 0, sizeof(rule));
    rule.dir = TTOS_DIR_OUT;
    rule.action = TTOS_FW_BLOCK;
    if (ttos_net_fw_add(&rule) != TTOS_ERR_PERM) {
        ok = 0;
    }

    ttos_sb_entry_t* sb_buf = (ttos_sb_entry_t*)malloc(sizeof(ttos_sb_entry_t) * 32u);
    if (!sb_buf || ttos_sb_db_list(sb_buf, 32u) != TTOS_ERR_PERM) {
        ok = 0;
    }
    free(sb_buf);

    if (ttos_power(TTOS_POWER_OFF) != TTOS_ERR_PERM) {
        ok = 0;
    }
    if (ttos_kill(31) != TTOS_ERR_SRCH) {
        ok = 0;
    }

    /* e) desktop syscalls */
    ttos_wm_perf_t perf;
    memset(&perf, 0, sizeof(perf));
    if (ttos_desk_perf(&perf) != 0 || perf.frames == 0) {
        ok = 0;
    }

    ttos_win_list_entry_t* wins = (ttos_win_list_entry_t*)malloc(sizeof(ttos_win_list_entry_t) * 16u);
    int64_t wcnt = wins ? ttos_desk_list_windows(wins, 16u) : -1;
    if (wcnt < 1) {
        ok = 0;
    } else {
        uint32_t me = ttos_getpid();
        int found_mine = 0;
        for (int64_t i = 0; i < wcnt; ++i) {
            if (wins[i].owner_pid == me) {
                found_mine = 1;
                break;
            }
        }
        if (!found_mine || ttos_desk_close_window(wins[0].id) != TTOS_ERR_PERM) {
            ok = 0;
        }
    }
    free(wins);

    char pbuf[TTOS_PATH_MAX];
    if (ttos_desk_take_path(pbuf, sizeof(pbuf)) != 0) {
        ok = 0;
    }
    if (ttos_desk_notify(TTOS_NOTIFY_INFO, "selftest") != 0) {
        ok = 0;
    }

    /* f) fs_ctl stats + vault */
    ttos_fs_stats_t fst;
    memset(&fst, 0, sizeof(fst));
    if (ttos_fs_ctl(TTOS_FSCTL_STATS, &fst, 64u) != 0 || fst.unlocked != 1) {
        ok = 0;
    }
    if (ttos_fs_ctl(TTOS_FSCTL_VAULT_STATE, NULL, 0) != TTOS_VAULT_NONE) {
        ok = 0;
    }
    if (ttos_fs_ctl(TTOS_FSCTL_VAULT_LOCK, NULL, 0) != TTOS_ERR_NOENT) {
        ok = 0;
    }

    /* g) destroy window */
    if (ttos_win_destroy(wh) != TTOS_OK) {
        ok = 0;
    }
    return ok;
}

static int run_tt_ui_ext_test(void) {
    ttui_window_t* w = ttui_window_create_ex("st_ext", 480, 320, TTUI_WIN_RESIZABLE);
    if (!w) {
        return 0;
    }

    int ok = 1;
    ttos_poll_item_t pi[8];
    memset(pi, 0, sizeof(pi));
    if (ttui_poll_items(pi, 8) < 1 || pi[0].kind != TTOS_POLL_WINDOW) {
        ok = 0;
    }

    ttui_id_t list = ttui_add_list(w, 10, 10, 300, 160, NULL, NULL, NULL);
    const char* const cols[3] = { "A", "B", "C" };
    const int32_t widths[3] = { 80, 80, 80 };
    if (list < 1 || ttui_list_set_columns(w, list, cols, widths, 3) < 0) {
        ok = 0;
    } else {
        for (int i = 0; i < 100; ++i) {
            char c0[16], c1[16];
            snprintf(c0, sizeof(c0), "row%d", i);
            snprintf(c1, sizeof(c1), "%d", 99 - i);
            const char* cells[3] = { c0, c1, "x" };
            if (ttui_list_add_row(w, list, cells, (int64_t)i) < 0) {
                ok = 0;
                break;
            }
        }
        if (ttui_list_sort(w, list, 1, true) < 0) {
            ok = 0;
        }
        int64_t d0 = -1;
        if (ttui_list_get_data(w, list, 0, &d0) != TTOS_OK || d0 != 99) {
            ok = 0;
        }
        if (ttui_list_select(w, list, 5) < 0 || ttui_list_selected(w, list) != 5) {
            ok = 0;
        }
    }

    const char* const tlabels[3] = { "T0", "T1", "T2" };
    ttui_id_t tabs = ttui_add_tabs(w, 10, 180, 200, 80, tlabels, 3, NULL, NULL);
    ttui_id_t lbl = ttui_add_label(w, "p2", 10, 10);
    if (tabs < 1 || lbl < 1 ||
        ttui_set_parent(w, lbl, tabs, 2) < 0 ||
        ttui_set_value(w, tabs, 2) < 0 ||
        ttui_get_value(w, tabs) != 2) {
        ok = 0;
    }

    ttui_id_t scr = ttui_add_scroll(w, 220, 180, 120, 80);
    if (scr < 1 ||
        ttui_scroll_set_content(w, scr, 1000) < 0 ||
        ttui_scroll_to(w, scr, 300) < 0 ||
        ttui_get_value(w, scr) != 300) {
        ok = 0;
    }

    ttui_id_t inp = ttui_add_input(w, "", 10, 270, 150, NULL, NULL);
    size_t s0 = 0, s1 = 0;
    if (inp < 1 ||
        ttui_set_text(w, inp, "h\xc3\xa4llo") < 0 ||
        ttui_set_selection(w, inp, 1, 3) < 0 ||
        ttui_get_selection(w, inp, &s0, &s1) < 0 ||
        s0 != 1 || s1 != 3) {
        ok = 0;
    }

    const char* const mitems[2] = { "One", "Two" };
    ttui_id_t mbtn = ttui_add_menu_button(w, "M", 170, 270, 60, mitems, 2, NULL, NULL);
    if (mbtn < 1) {
        ok = 0;
    }
    if (ttui_set_anchor(w, list, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT) != 0) {
        ok = 0;
    }

    ttui_close(w);
    ttui_window_destroy(w);
    return ok;
}

static size_t encode_utf8_cp(uint32_t cp, char* out, size_t cap) {
    if (cp < 0x80u) {
        if (cap < 1) return 0;
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800u) {
        if (cap < 2) return 0;
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp <= 0xFFFFu) {
        if (cap < 3) return 0;
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    return 0;
}

static int run_utf8_input_test(void) {
    ttos_win_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.width = 320;
    desc.height = 120;
    strlcpy(desc.title, "kbd_test", sizeof(desc.title));
    ttos_win_info_t winfo;
    memset(&winfo, 0, sizeof(winfo));
    int64_t wh = ttos_win_create(&desc, &winfo);
    if (wh < 1) {
        ttos_log("[kbd] FAIL win_create");
        return 0;
    }
    ttos_win_present(wh, NULL);

    uint64_t t0 = ttos_uptime_ms();
    int focused = 0;
    ttos_event_t ev;
    while ((ttos_uptime_ms() - t0) < 5000ULL) {
        memset(&ev, 0, sizeof(ev));
        int64_t rc = ttos_win_poll(wh, &ev, 200);
        if (rc == 1 && ev.type == TTOS_EV_FOCUS_IN) {
            focused = 1;
            break;
        }
    }
    if (!focused) {
        ttos_win_destroy(wh);
        ttos_log("[kbd] FAIL focus_timeout");
        return 0;
    }

    ttos_log("[kbd] ready");

    uint32_t cps[32];
    size_t ncps = 0;
    int got_enter = 0;
    uint64_t k0 = ttos_uptime_ms();
    while ((ttos_uptime_ms() - k0) < 30000ULL) {
        memset(&ev, 0, sizeof(ev));
        int64_t rc = ttos_win_poll(wh, &ev, 200);
        if (rc != 1) {
            continue;
        }
        if (ev.type != TTOS_EV_KEY_DOWN) {
            continue;
        }
        if (ev.ch == 0 && ev.key == TTOS_KEY_NONE) {
            continue;
        }
        if (ev.key == TTOS_KEY_ENTER) {
            got_enter = 1;
            break;
        }
        if (ev.ch != 0 && ncps < 32) {
            cps[ncps++] = ev.ch;
        }
    }

    ttos_win_destroy(wh);

    if (!got_enter) {
        ttos_log("[kbd] FAIL enter_timeout");
        return 0;
    }

    char hex_list[256];
    hex_list[0] = '\0';
    size_t hp = 0;
    char utf8_buf[128];
    size_t up = 0;

    for (size_t i = 0; i < ncps; ++i) {
        if (i > 0 && hp + 1 < sizeof(hex_list)) {
            hex_list[hp++] = ',';
        }
        int wn = snprintf(hex_list + hp, sizeof(hex_list) - hp, "%x", (unsigned)cps[i]);
        if (wn > 0) hp += (size_t)wn;
        up += encode_utf8_cp(cps[i], utf8_buf + up, sizeof(utf8_buf) - up);
    }
    utf8_buf[up] = '\0';

    char log_line[300];
    snprintf(log_line, sizeof(log_line), "[kbd] cps=%s", hex_list);
    ttos_log(log_line);

    static const char expected_utf8[] =
        "\xc3\xa4\xc3\xb6\xc3\xbc\xc3\x9f\xc3\x84\xc3\x96\xc3\x9c\xe2\x82\xac\xc2\xa7\xc2\xb0" "a1";
    if (strcmp(hex_list, "e4,f6,fc,df,c4,d6,dc,20ac,a7,b0,61,31") != 0 ||
        up != sizeof(expected_utf8) - 1 ||
        memcmp(utf8_buf, expected_utf8, up) != 0) {
        ttos_log("[kbd] FAIL mismatch");
        return 0;
    }

    ttos_log("[kbd] utf8=ok");
    return 1;
}

static int run_ring3_apps_test(uint32_t* out_mon_pid, uint32_t* out_files_pid) {
    if (ttos_desk_launch("monitor", NULL) != 0) {
        return 0;
    }
    if (ttos_desk_launch("files", "/share") != 0) {
        return 0;
    }

    ttos_win_list_entry_t* wins = (ttos_win_list_entry_t*)malloc(sizeof(ttos_win_list_entry_t) * 16u);
    ttos_proc_info_t* procs = (ttos_proc_info_t*)malloc(sizeof(ttos_proc_info_t) * 32u);
    if (!wins || !procs) {
        free(wins);
        free(procs);
        return 0;
    }

    int both_wins = 0;
    uint64_t t0 = ttos_uptime_ms();
    while ((ttos_uptime_ms() - t0) < 20000ULL) {
        int64_t wn = ttos_desk_list_windows(wins, 16u);
        int has_mon = 0;
        int has_files = 0;
        for (int64_t i = 0; i < wn; ++i) {
            if (strcmp(wins[i].app_id, "monitor") == 0) has_mon = 1;
            if (strcmp(wins[i].app_id, "files") == 0) has_files = 1;
        }
        if (has_mon && has_files) {
            both_wins = 1;
            break;
        }
        ttos_sleep_ms(100);
    }

    int ok = both_wins;
    uint32_t mon_pid = 0, files_pid = 0;
    if (ok) {
        int64_t pn = ttos_proc_list(procs, 32u);
        for (int64_t i = 0; i < pn; ++i) {
            if (strcmp(procs[i].name, "tt_monitor") == 0) mon_pid = procs[i].pid;
            if (strcmp(procs[i].name, "tt_files") == 0) files_pid = procs[i].pid;
        }
        if (mon_pid == 0 || files_pid == 0) {
            ok = 0;
        }
    }

    if (ok) {
        if (ttos_desk_launch("monitor", NULL) != 0) {
            ok = 0;
        } else {
            ttos_sleep_ms(1000);
            int64_t pn = ttos_proc_list(procs, 32u);
            int mon_cnt = 0;
            for (int64_t i = 0; i < pn; ++i) {
                if (strcmp(procs[i].name, "tt_monitor") == 0) {
                    ++mon_cnt;
                }
            }
            if (mon_cnt != 1) {
                ok = 0;
            }
        }
    }

    free(wins);
    free(procs);
    if (out_mon_pid) *out_mon_pid = mon_pid;
    if (out_files_pid) *out_files_pid = files_pid;
    return ok;
}

static int run_vault_popup_test(void) {
    /* a) VAULT_STATE == LOCKED */
    if (ttos_fs_ctl(TTOS_FSCTL_VAULT_STATE, NULL, 0) != TTOS_VAULT_LOCKED) {
        return 0;
    }

    /* b) open /home/vault/m7.txt -> kernel vault popup (access), harness types password */
    int64_t fd = ttos_open("/home/vault/m7.txt", TTOS_O_READ);
    if (fd < 3) {
        return 0;
    }
    char vbuf[64];
    memset(vbuf, 0, sizeof(vbuf));
    int64_t rd = ttos_read((int)fd, vbuf, sizeof(vbuf) - 1);
    ttos_close((int)fd);
    if (rd != 14 || memcmp(vbuf, "TTOS-VAULT-M7\n", 14) != 0) {
        return 0;
    }

    /* c) VAULT_STATE == UNLOCKED */
    if (ttos_fs_ctl(TTOS_FSCTL_VAULT_STATE, NULL, 0) != TTOS_VAULT_UNLOCKED) {
        return 0;
    }

    /* d) VAULT_LOCK == 0 -> LOCKED */
    if (ttos_fs_ctl(TTOS_FSCTL_VAULT_LOCK, NULL, 0) != 0 ||
        ttos_fs_ctl(TTOS_FSCTL_VAULT_STATE, NULL, 0) != TTOS_VAULT_LOCKED) {
        return 0;
    }

    /* e) open again -> vault popup (unlock), harness presses Esc -> PERM */
    int64_t fd2 = ttos_open("/home/vault/m7.txt", TTOS_O_READ);
    if (fd2 >= 0) {
        ttos_close((int)fd2);
        return 0;
    }
    if (fd2 != TTOS_ERR_PERM) {
        return 0;
    }
    if (ttos_fs_ctl(TTOS_FSCTL_VAULT_STATE, NULL, 0) != TTOS_VAULT_LOCKED) {
        return 0;
    }
    return 1;
}

static void st_editor_hl_cb(const char* line, size_t len, uint8_t* classes, void* user) {
    (void)line; (void)len; (void)classes; (void)user;
    ++g_ed_hl_calls;
}

static void st_watch_nval_cb(int32_t watch_id, uint32_t revents, void* user) {
    (void)watch_id; (void)user;
    if (revents & TTOS_POLL_NVAL) {
        ++g_watch_nval_calls;
    }
}

static int run_sys_m7c_test(void) {
    /* a) syscall 66 -> NOSYS */
    if (ttos_syscall0(66) != TTOS_ERR_NOSYS) {
        return 0;
    }

    /* b) cfg_get */
    ttos_sysconfig_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    if (ttos_cfg_get(&cfg) != 0 ||
        cfg.spec_rev != 10u ||
        cfg.kbd_layout != TTOS_KBD_DE ||
        cfg.ttfs_unlocked != 1 ||
        cfg.release != 0 ||
        strcmp(cfg.version, "1.0.0") != 0) {
        return 0;
    }

    /* c) sys_config permissions & validation */
    if (ttos_sys_config(TTOS_CFG_SET_THEME, 1, NULL, 0) != TTOS_ERR_PERM ||
        ttos_sys_config(TTOS_CFG_TTFS_PASSWORD, 0, NULL, 0) != TTOS_ERR_PERM ||
        ttos_sys_config(99u, 0, NULL, 0) != TTOS_ERR_INVAL ||
        ttos_sys_config(TTOS_CFG_SET_THEME, 7, NULL, 0) != TTOS_ERR_INVAL) {
        return 0;
    }

    /* d) net_admin permissions & validation */
    if (ttos_net_admin(TTOS_NETADM_KILLSWITCH, 0, NULL, 0) != TTOS_ERR_PERM ||
        ttos_net_admin(99u, 0, NULL, 0) != TTOS_ERR_INVAL) {
        return 0;
    }

    /* e) list_apps */
    memset(g_st_apps, 0, sizeof(g_st_apps));
    int64_t acnt = ttos_desk_list_apps(g_st_apps, 16u);
    static const char* const expected_ids[7] = {
        "term", "code", "files", "sec", "ai", "monitor", "settings"
    };
    static const uint32_t expected_prog[7] = { 0u, 1u, 1u, 0u, 1u, 1u, 1u };
    if (acnt != 7) {
        return 0;
    }
    for (int i = 0; i < 7; ++i) {
        if (strcmp(g_st_apps[i].id, expected_ids[i]) != 0) {
            return 0;
        }
        uint32_t is_prog = (g_st_apps[i].flags & TTOS_APP_F_PROGRAM) ? 1u : 0u;
        if (is_prog != expected_prog[i]) {
            return 0;
        }
    }

    /* f) take_handoff == 0 and handoff validation */
    memset(&g_st_handoff, 0, sizeof(g_st_handoff));
    if (ttos_desk_take_handoff(&g_st_handoff) != 0) {
        return 0;
    }

    memset(&g_st_handoff, 0, sizeof(g_st_handoff));
    strlcpy(g_st_handoff.app_id, "nope", sizeof(g_st_handoff.app_id));
    g_st_handoff.kind = TTOS_HANDOFF_TERM_LINE;
    g_st_handoff.text[0] = 'x';
    g_st_handoff.text_len = 1;
    if (ttos_desk_handoff(&g_st_handoff) != TTOS_ERR_NOENT) {
        return 0;
    }

    memset(&g_st_handoff, 0, sizeof(g_st_handoff));
    strlcpy(g_st_handoff.app_id, "ai", sizeof(g_st_handoff.app_id));
    g_st_handoff.kind = 99u;
    g_st_handoff.text[0] = 'x';
    g_st_handoff.text_len = 1;
    if (ttos_desk_handoff(&g_st_handoff) != TTOS_ERR_INVAL) {
        return 0;
    }

    memset(&g_st_handoff, 0, sizeof(g_st_handoff));
    strlcpy(g_st_handoff.app_id, "term", sizeof(g_st_handoff.app_id));
    g_st_handoff.kind = TTOS_HANDOFF_AI_QUERY;
    g_st_handoff.text[0] = 'x';
    g_st_handoff.text_len = 1;
    if (ttos_desk_handoff(&g_st_handoff) != TTOS_ERR_INVAL) {
        return 0;
    }

    memset(&g_st_handoff, 0, sizeof(g_st_handoff));
    strlcpy(g_st_handoff.app_id, "settings", sizeof(g_st_handoff.app_id));
    g_st_handoff.kind = TTOS_HANDOFF_SETTINGS_TAB;
    memcpy(g_st_handoff.text, "Foo", 3);
    g_st_handoff.text_len = 3;
    if (ttos_desk_handoff(&g_st_handoff) != TTOS_ERR_INVAL) {
        return 0;
    }

    /* g) AI_MODELS */
    memset(g_st_models, 0, sizeof(g_st_models));
    int64_t mcnt = ttos_sys_config(TTOS_CFG_AI_MODELS, 0, g_st_models, 16u * 32u);
    if (mcnt < 1) {
        return 0;
    }
    int found_def = 0;
    for (int64_t i = 0; i < mcnt; ++i) {
        if (strcmp(g_st_models[i].name, "stories260K") == 0 &&
            (g_st_models[i].flags & TTOS_AI_MODEL_F_DEFAULT) != 0) {
            found_def = 1;
            break;
        }
    }
    return found_def;
}

static int run_tt_ui_editor_test(void) {
    ttui_window_t* w = ttui_window_create_ex("st_ed", 480, 320, 0);
    if (!w) {
        return 0;
    }

    int ok = 1;
    ttui_id_t ed = ttui_add_editor(w, 8, 8, 464, 304, 0, NULL, NULL);
    if (ed < 1) {
        ttui_window_destroy(w);
        return 0;
    }

    const char* sample = "def f():\n    return '\xc3\xa4'\n# x";
    size_t slen = strlen(sample);
    char tbuf[128];
    if (ttui_editor_set_text(w, ed, sample, slen) != 0 ||
        ttui_editor_line_count(w, ed) != 3 ||
        ttui_editor_get_text(w, ed, tbuf, sizeof(tbuf)) != (int64_t)slen ||
        strcmp(tbuf, sample) != 0) {
        ok = 0;
    }

    int32_t cl = -1, cc = -1;
    if (ttui_editor_set_cursor(w, ed, 1, 4) != 0 ||
        ttui_editor_get_cursor(w, ed, &cl, &cc) != 0 ||
        cl != 1 || cc != 4) {
        ok = 0;
    }

    if (ttui_editor_insert(w, ed, "x", 1) != 0 ||
        ttui_editor_get_text(w, ed, NULL, 0) != (int64_t)(slen + 1) ||
        ttui_editor_modified(w, ed) != 1) {
        ok = 0;
    }

    if (ttui_set_selection(w, ed, 0, 3) != 0 ||
        ttui_editor_insert(w, ed, "fn", 2) != 0 ||
        ttui_editor_get_text(w, ed, tbuf, sizeof(tbuf)) < 4 ||
        strncmp(tbuf, "fn f", 4) != 0) {
        ok = 0;
    }

    uint8_t cls[32];
    memset(cls, 0, sizeof(cls));
    if (ttui_highlight_line(TTUI_LANG_PY, "def f(): # c", 12, cls) != 0 ||
        cls[0] != TTUI_HL_KEYWORD || cls[1] != TTUI_HL_KEYWORD || cls[2] != TTUI_HL_KEYWORD ||
        cls[4] != TTUI_HL_TEXT ||
        cls[9] != TTUI_HL_COMMENT || cls[10] != TTUI_HL_COMMENT || cls[11] != TTUI_HL_COMMENT) {
        ok = 0;
    }

    memset(cls, 0, sizeof(cls));
    if (ttui_highlight_line(TTUI_LANG_JS, "let s = \"a\";", 12, cls) != 0 ||
        cls[0] != TTUI_HL_KEYWORD || cls[1] != TTUI_HL_KEYWORD || cls[2] != TTUI_HL_KEYWORD ||
        cls[8] != TTUI_HL_STRING || cls[9] != TTUI_HL_STRING || cls[10] != TTUI_HL_STRING) {
        ok = 0;
    }

    g_ed_hl_calls = 0;
    if (ttui_editor_set_highlighter(w, ed, st_editor_hl_cb, NULL) != 0 ||
        ttui_pump(0) < 0 ||
        g_ed_hl_calls < 1) {
        ok = 0;
    }

    int64_t before_big = ttui_editor_get_text(w, ed, NULL, 0);
    char* big = (char*)malloc(49153u);
    if (!big) {
        ok = 0;
    } else {
        memset(big, 'a', 49153u);
        if (ttui_editor_insert(w, ed, big, 49153u) != TTOS_ERR_TOOBIG ||
            ttui_editor_get_text(w, ed, NULL, 0) != before_big) {
            ok = 0;
        }
        free(big);
    }

    if (ttui_editor_set_flags(w, ed, TTUI_ED_WRAP) != TTOS_ERR_INVAL) {
        ok = 0;
    }

    g_watch_nval_calls = 0;
    int32_t wid = ttui_watch(TTOS_POLL_SOCKET, 999, TTOS_POLL_IN, st_watch_nval_cb, NULL);
    if (wid < 1 ||
        ttui_pump(0) < 0 ||
        g_watch_nval_calls != 1 ||
        ttui_unwatch(wid) != TTOS_ERR_NOENT) {
        ok = 0;
    }

    if (ttui_watch(7u, 1, TTOS_POLL_IN, st_watch_nval_cb, NULL) != TTOS_ERR_INVAL) {
        ok = 0;
    }

    ttui_close(w);
    ttui_window_destroy(w);
    return ok;
}

static int run_tt_ai_stream_test(uint32_t* out_ai_pid) {
    ttos_ai_info_t info;
    memset(&info, 0, sizeof(info));
    if (ttos_ai_info(&info) != 0 || info.local_state == TTOS_AI_LOCAL_NONE) {
        return 0;
    }
    uint32_t r0 = info.local_requests;

    memset(&g_st_handoff, 0, sizeof(g_st_handoff));
    strlcpy(g_st_handoff.app_id, "ai", sizeof(g_st_handoff.app_id));
    g_st_handoff.kind = TTOS_HANDOFF_AI_QUERY;
    g_st_handoff.flags = TTOS_HANDOFF_F_PARAMS | TTOS_HANDOFF_F_LOG;
    g_st_handoff.text_len = 16u;
    memcpy(g_st_handoff.text, LLM_REF_PROMPT, 16u);
    g_st_handoff.params.route = TTOS_AI_ROUTE_LOCAL;
    g_st_handoff.params.max_tokens = 60u;
    g_st_handoff.params.temperature_milli = 0u;
    g_st_handoff.params.top_p_milli = 0u;
    g_st_handoff.params.seed = 1ULL;
    strlcpy(g_st_handoff.params.model, "stories260K", sizeof(g_st_handoff.params.model));
    if (ttos_desk_handoff(&g_st_handoff) != 0) {
        return 0;
    }

    uint32_t ai_pid = 0;
    uint64_t t0 = ttos_uptime_ms();
    while ((ttos_uptime_ms() - t0) < 20000ULL) {
        int64_t wn = ttos_desk_list_windows(g_st_wins, 16u);
        for (int64_t i = 0; i < wn; ++i) {
            if (strcmp(g_st_wins[i].app_id, "ai") == 0) {
                ai_pid = g_st_wins[i].owner_pid;
                break;
            }
        }
        if (ai_pid != 0) break;
        ttos_sleep_ms(100);
    }
    if (ai_pid == 0) {
        return 0;
    }

    int done = 0;
    uint64_t t1 = ttos_uptime_ms();
    while ((ttos_uptime_ms() - t1) < 180000ULL) {
        memset(&info, 0, sizeof(info));
        if (ttos_ai_info(&info) == 0 &&
            info.local_requests > r0 &&
            info.local_state != TTOS_AI_LOCAL_STARTING &&
            info.local_state != TTOS_AI_LOCAL_BUSY) {
            done = 1;
            break;
        }
        ttos_sleep_ms(200);
    }
    if (!done) {
        return 0;
    }

    ttos_sleep_ms(1000);
    if (out_ai_pid) *out_ai_pid = ai_pid;
    return 1;
}

static int run_tt_settings_test(uint32_t* out_settings_pid) {
    if (ttos_desk_launch("settings", NULL) != 0) {
        return 0;
    }

    uint32_t settings_pid = 0;
    uint64_t t0 = ttos_uptime_ms();
    while ((ttos_uptime_ms() - t0) < 20000ULL) {
        int64_t wn = ttos_desk_list_windows(g_st_wins, 16u);
        for (int64_t i = 0; i < wn; ++i) {
            if (strcmp(g_st_wins[i].app_id, "settings") == 0) {
                settings_pid = g_st_wins[i].owner_pid;
                break;
            }
        }
        if (settings_pid != 0) break;
        ttos_sleep_ms(100);
    }
    if (settings_pid == 0) {
        return 0;
    }

    memset(&g_st_handoff, 0, sizeof(g_st_handoff));
    strlcpy(g_st_handoff.app_id, "settings", sizeof(g_st_handoff.app_id));
    g_st_handoff.kind = TTOS_HANDOFF_SETTINGS_TAB;
    g_st_handoff.text_len = 2u;
    memcpy(g_st_handoff.text, "KI", 2u);
    if (ttos_desk_handoff(&g_st_handoff) != 0) {
        return 0;
    }

    ttos_sleep_ms(2000);
    if (out_settings_pid) *out_settings_pid = settings_pid;
    return 1;
}

static int run_tt_code_test(uint32_t* out_code_pid, const char** out_fail_step) {
    /* The script sleeps 1.5 s after the log line so that step d (proc_list every 200 ms,
     * spec §11.4 no. 54) sees the python process before it exits; without it a fast run
     * fell between two polls and the check failed with run_wait. */
    static const char init_src[] =
        "import ttos, time\nttos.log(\"[m7c] run ok\")\ntime.sleep_ms(1500)\n";
    static const char expected_src[] =
        "import ttos, time\nttos.log(\"[m7c] run ok\")\ntime.sleep_ms(1500)\n\n# \xc3\xa4\xc3\xb6";
    const size_t init_len = sizeof(init_src) - 1;
    const size_t exp_len = sizeof(expected_src) - 1;

    ttos_unlink("/tmp/m7c_run.py");
    int64_t fd = ttos_open("/tmp/m7c_run.py", TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_TRUNC);
    if (fd < 3) {
        if (out_fail_step) *out_fail_step = "write_open";
        return 0;
    }
    if (ttos_write((int)fd, init_src, init_len) != (int64_t)init_len ||
        ttos_close((int)fd) != 0) {
        if (out_fail_step) *out_fail_step = "write_data";
        return 0;
    }

    if (ttos_desk_launch("code", "/tmp/m7c_run.py") != 0) {
        if (out_fail_step) *out_fail_step = "launch";
        return 0;
    }

    int saved_ok = 0;
    uint64_t t0 = ttos_uptime_ms();
    while ((ttos_uptime_ms() - t0) < 60000ULL) {
        int64_t rfd = ttos_open("/tmp/m7c_run.py", TTOS_O_READ);
        if (rfd >= 3) {
            char rbuf[128];
            memset(rbuf, 0, sizeof(rbuf));
            int64_t rd = ttos_read((int)rfd, rbuf, sizeof(rbuf) - 1);
            ttos_close((int)rfd);
            if (rd == (int64_t)exp_len && memcmp(rbuf, expected_src, exp_len) == 0) {
                saved_ok = 1;
                break;
            }
        }
        ttos_sleep_ms(500);
    }
    if (!saved_ok) {
        if (out_fail_step) *out_fail_step = "save_wait";
        return 0;
    }

    int saw_py = 0;
    int gone_py = 0;
    uint32_t code_pid = 0;
    uint64_t t1 = ttos_uptime_ms();
    while ((ttos_uptime_ms() - t1) < 60000ULL) {
        int64_t pn = ttos_proc_list(g_st_procs, 32u);
        int py_now = 0;
        for (int64_t i = 0; i < pn; ++i) {
            if (strcmp(g_st_procs[i].name, "tt_code") == 0) {
                code_pid = g_st_procs[i].pid;
            }
            if (strcmp(g_st_procs[i].name, "python") == 0) {
                py_now = 1;
            }
        }
        if (py_now) {
            saw_py = 1;
        } else if (saw_py) {
            gone_py = 1;
            break;
        }
        ttos_sleep_ms(200);
    }
    if (!saw_py || !gone_py || code_pid == 0) {
        if (out_fail_step) *out_fail_step = "run_wait";
        return 0;
    }

    if (out_code_pid) *out_code_pid = code_pid;
    return 1;
}

static int run_vault_passwd_test(void) {
    if (ttos_fs_ctl(TTOS_FSCTL_VAULT_STATE, NULL, 0) != TTOS_VAULT_LOCKED) {
        return 0;
    }
    if (ttos_sys_config(TTOS_CFG_VAULT_PASSWORD, 0, NULL, 0) != 0) {
        return 0;
    }
    if (ttos_fs_ctl(TTOS_FSCTL_VAULT_LOCK, NULL, 0) != 0) {
        return 0;
    }
    int64_t fd = ttos_open("/home/vault/m7.txt", TTOS_O_READ);
    if (fd < 3) {
        return 0;
    }
    char vbuf[64];
    memset(vbuf, 0, sizeof(vbuf));
    int64_t rd = ttos_read((int)fd, vbuf, sizeof(vbuf) - 1);
    ttos_close((int)fd);
    if (rd != 14 || memcmp(vbuf, "TTOS-VAULT-M7\n", 14) != 0) {
        return 0;
    }
    if (ttos_fs_ctl(TTOS_FSCTL_VAULT_LOCK, NULL, 0) != 0) {
        return 0;
    }
    return 1;
}

int main(int argc, char** argv) {
    long echo_port = 0;
    int has_aitest = 0;
    int persist_phase = 0;
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) {
            continue;
        }
        if (strncmp(argv[i], "nettest=", 8) == 0) {
            char* end = NULL;
            long v = strtol(argv[i] + 8, &end, 10);
            if (end != argv[i] + 8 && *end == '\0' && v >= 1 && v <= 65535) {
                echo_port = v;
            }
        } else if (strcmp(argv[i], "aitest=1") == 0) {
            has_aitest = 1;
        } else if (strcmp(argv[i], "persist=1") == 0) {
            persist_phase = 1;
        } else if (strcmp(argv[i], "persist=2") == 0) {
            persist_phase = 2;
        }
    }

    if (persist_phase == 2) {
        static const char* const skip_names[35] = {
            "getpid", "uptime", "sleep_ms", "write_stdout", "mmap_malloc",
            "initrd_elf", "deny_fs_system", "deny_vault", "deny_cap_net", "ttfs_roundtrip",
            "spawn_hello", "preempt_kill_spin", "fault_crash", "user_window", "sysinfo",
            "fpu_basic", "fpu_isolation", "time", "tt_ui", "libm",
            "python", "stdio_file", "js", "ts", "ts_strip",
            "net_up", "net_ping", "net_tcp", "net_udp", "fw_inbound",
            "py_socket", "js_socket", "ai_bridge", "killswitch", "clipboard",
        };
        for (int i = 0; i < 35; ++i) {
            report(i + 1, skip_names[i], "skip");
        }

        if (echo_port > 0) {
            char static_arg[32];
            snprintf(static_arg, sizeof(static_arg), "static %ld", echo_port);
            report_bool(36, "net_static", spawn_wait_timeout("/bin/nettest.elf", static_arg, 30000ULL, 0));
        } else {
            report(36, "net_static", "FAIL");
        }

        int sb_ok = 1;
        uint64_t t_a = ttos_uptime_ms();
        if (ttos_cap_request(TTOS_CAP_PROC) != 1 || (ttos_uptime_ms() - t_a) >= 2000ULL) {
            sb_ok = 0;
        }
        uint64_t t_b = ttos_uptime_ms();
        int64_t fd_deny = ttos_open("/tmp/sbdb_deny.txt", TTOS_O_WRITE | TTOS_O_CREATE);
        if (fd_deny >= 0) {
            ttos_close((int)fd_deny);
        }
        if (fd_deny != TTOS_ERR_PERM || (ttos_uptime_ms() - t_b) >= 2000ULL) {
            sb_ok = 0;
        }
        uint64_t t_c = ttos_uptime_ms();
        if (ttos_cap_request(TTOS_CAP_FS_WRITE) != TTOS_ERR_PERM || (ttos_uptime_ms() - t_c) >= 2000ULL) {
            sb_ok = 0;
        }
        if (!spawn_wait_timeout("/bin/nettest.elf", "persist", 30000ULL, 0)) {
            sb_ok = 0;
        }
        report_bool(37, "sbdb_persist", sb_ok);
        report(38, "llm_cli", "skip");
        report(39, "ai_local_stream", "skip");
        report_bool(40, "ai_route", run_ai_route_test());
        report(41, "sys_m7b", "skip");
        report(42, "tt_ui_ext", "skip");
        report(43, "net_poll", "skip");
        report(44, "net_raw", "skip");
        report(45, "js_async", "skip");
        report(46, "utf8_input", "skip");
        report(47, "ring3_apps", "skip");
        report_bool(48, "vault_popup", run_vault_popup_test());
        report(49, "sys_m7c", "skip");
        report(50, "tt_ui_editor", "skip");
        report(51, "ui_ext", "skip");
        report(52, "admin", "skip");
        report(53, "tt_ai_stream", "skip");
        report(54, "tt_code", "skip");
        report(55, "tt_settings", "skip");
        report_bool(56, "vault_passwd", run_vault_passwd_test());
        return first_fail;
    }

    /* 1. getpid > 0 */
    uint32_t my_pid = ttos_getpid();
    report_bool(1, "getpid", my_pid > 0);

    /* 2. uptime increases */
    uint64_t t0 = ttos_uptime_ms();
    ttos_sleep_ms(5);
    uint64_t t1 = ttos_uptime_ms();
    report_bool(2, "uptime", t1 > t0);

    /* 3. sleep_ms(50) >= 50 ms */
    uint64_t s0 = ttos_uptime_ms();
    ttos_sleep_ms(50);
    uint64_t s1 = ttos_uptime_ms();
    report_bool(3, "sleep_ms", (s1 >= s0) && ((s1 - s0) >= 50));

    /* 4. write(1, ...) succeeds */
    const char* hello_msg = "[selftest] stdout write ok\n";
    size_t hello_len = strlen(hello_msg);
    int64_t wr = ttos_write(TTOS_FD_STDOUT, hello_msg, hello_len);
    report_bool(4, "write_stdout", wr == (int64_t)hello_len);

    /* 5. mmap_anon(64 KiB) + malloc/free/realloc */
    int mem_ok = 1;
    uint8_t* mmap_buf = (uint8_t*)ttos_mmap_anon(64u * 1024u);
    if (!mmap_buf) {
        mem_ok = 0;
    } else {
        mmap_buf[0] = 0x5Au;
        mmap_buf[4096] = 0xA5u;
        mmap_buf[65535] = 0x3Cu;
        if (mmap_buf[0] != 0x5Au || mmap_buf[4096] != 0xA5u || mmap_buf[65535] != 0x3Cu) {
            mem_ok = 0;
        }
    }
    char* heap_p = (char*)malloc(128);
    if (!heap_p) {
        mem_ok = 0;
    } else {
        for (size_t i = 0; i < 128; ++i) {
            heap_p[i] = (char)('A' + (i % 26));
        }
        char* heap_p2 = (char*)realloc(heap_p, 512);
        if (!heap_p2) {
            free(heap_p);
            mem_ok = 0;
        } else {
            for (size_t i = 0; i < 128; ++i) {
                if (heap_p2[i] != (char)('A' + (i % 26))) {
                    mem_ok = 0;
                    break;
                }
            }
            heap_p2[511] = 'Z';
            if (heap_p2[511] != 'Z') {
                mem_ok = 0;
            }
            free(heap_p2);
        }
    }
    report_bool(5, "mmap_malloc", mem_ok);

    /* 6. stat + open + read ELF magic on /bin/hello.elf */
    int elf_ok = 0;
    ttos_stat_t st;
    memset(&st, 0, sizeof(st));
    if (ttos_stat("/bin/hello.elf", &st) == TTOS_OK && st.read_only == 1 && st.type == TTOS_FT_FILE && st.size > 4) {
        int64_t fd = ttos_open("/bin/hello.elf", TTOS_O_READ);
        if (fd >= 3) {
            uint8_t magic[4] = {0, 0, 0, 0};
            int64_t rd = ttos_read((int)fd, magic, sizeof(magic));
            if (rd == 4 && magic[0] == 0x7Fu && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F') {
                elf_ok = 1;
            }
            if (ttos_close((int)fd) != TTOS_OK) {
                elf_ok = 0;
            }
        }
    }
    report_bool(6, "initrd_elf", elf_ok);

    /* 7. open("/bin/x", O_WRITE|O_CREATE) -> PERM */
    report_bool(7, "deny_fs_system", ttos_open("/bin/x", TTOS_O_WRITE | TTOS_O_CREATE) == TTOS_ERR_PERM);

    /* 8. open("/home/vault/x", O_READ) -> PERM */
    report_bool(8, "deny_vault", ttos_open("/home/vault/x", TTOS_O_READ) == TTOS_ERR_PERM);

    /* 9. cap_request(TTOS_CAP_NET) -> PERM */
    report_bool(9, "deny_cap_net", ttos_cap_request(TTOS_CAP_NET) == TTOS_ERR_PERM);

    /* 10. TTFS roundtrip in /tmp/selftest */
    ttos_stat_t tmp_st;
    memset(&tmp_st, 0, sizeof(tmp_st));
    int64_t tmp_rc = ttos_stat("/tmp", &tmp_st);
    if (tmp_rc == TTOS_ERR_LOCKED) {
        report(10, "ttfs_roundtrip", "skip");
    } else if (tmp_rc != TTOS_OK) {
        report(10, "ttfs_roundtrip", "FAIL");
    } else {
        /* Clean any stale artifacts from a previous persistent run */
        ttos_unlink("/tmp/selftest/a.txt");
        ttos_unlink("/tmp/selftest/b.txt");
        ttos_unlink("/tmp/selftest");

        int fs_ok = 1;
        if (ttos_mkdir("/tmp/selftest") != TTOS_OK) {
            fs_ok = 0;
        }
        const char* payload = "ttos_selftest_payload";
        size_t plen = strlen(payload);
        if (fs_ok) {
            int64_t wfd = ttos_open("/tmp/selftest/a.txt", TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_TRUNC);
            if (wfd < 3) {
                fs_ok = 0;
            } else {
                if (ttos_write((int)wfd, payload, plen) != (int64_t)plen) {
                    fs_ok = 0;
                }
                if (ttos_close((int)wfd) != TTOS_OK) {
                    fs_ok = 0;
                }
            }
        }
        if (fs_ok) {
            int64_t rfd = ttos_open("/tmp/selftest/a.txt", TTOS_O_READ);
            if (rfd < 3) {
                fs_ok = 0;
            } else {
                char rbuf[64];
                memset(rbuf, 0, sizeof(rbuf));
                int64_t rd = ttos_read((int)rfd, rbuf, sizeof(rbuf) - 1);
                if (rd != (int64_t)plen || memcmp(rbuf, payload, plen) != 0) {
                    fs_ok = 0;
                }
                if (ttos_close((int)rfd) != TTOS_OK) {
                    fs_ok = 0;
                }
            }
        }
        if (fs_ok && ttos_rename("/tmp/selftest/a.txt", "/tmp/selftest/b.txt") != TTOS_OK) {
            fs_ok = 0;
        }
        if (fs_ok) {
            ttos_dirent_t ents[8];
            memset(ents, 0, sizeof(ents));
            int64_t cnt = ttos_readdir("/tmp/selftest", ents, 8, 0);
            if (cnt != 1 || strcmp(ents[0].name, "b.txt") != 0) {
                fs_ok = 0;
            }
        }
        if (fs_ok && ttos_unlink("/tmp/selftest/b.txt") != TTOS_OK) {
            fs_ok = 0;
        }
        if (fs_ok && ttos_unlink("/tmp/selftest") != TTOS_OK) {
            fs_ok = 0;
        }
        report_bool(10, "ttfs_roundtrip", fs_ok);
    }

    /* 11. spawn("/bin/hello.elf", "a b") + wait -> status 0 */
    int hello_ok = 0;
    int64_t hpid = ttos_spawn("/bin/hello.elf", "a b");
    if (hpid > 0) {
        int64_t status = -1;
        if (ttos_wait((uint32_t)hpid, &status, 0) == hpid && status == 0) {
            hello_ok = 1;
        }
    }
    report_bool(11, "spawn_hello", hello_ok);

    /* 12. spawn("/bin/spin.elf") + sleep_ms(100) + proc_list(cpu_ticks > 0) + kill -> 0 + wait -> -9 */
    int spin_ok = 0;
    int64_t spid = ttos_spawn("/bin/spin.elf", NULL);
    if (spid > 0) {
        ttos_sleep_ms(100);
        ttos_proc_info_t procs[32];
        memset(procs, 0, sizeof(procs));
        int64_t pcnt = ttos_proc_list(procs, 32);
        int found_ticks = 0;
        for (int64_t i = 0; i < pcnt; ++i) {
            if (procs[i].pid == (uint32_t)spid && procs[i].cpu_ticks > 0) {
                found_ticks = 1;
                break;
            }
        }
        int64_t krc = ttos_kill((uint32_t)spid);
        int64_t status = 0;
        int64_t wrc = ttos_wait((uint32_t)spid, &status, 0);
        if (found_ticks && krc == TTOS_OK && wrc == spid && status == -9) {
            spin_ok = 1;
        }
    }
    report_bool(12, "preempt_kill_spin", spin_ok);

    /* 13. spawn("/bin/crash.elf") + wait -> -11 */
    int crash_ok = 0;
    int64_t cpid = ttos_spawn("/bin/crash.elf", NULL);
    if (cpid > 0) {
        int64_t status = 0;
        if (ttos_wait((uint32_t)cpid, &status, 0) == cpid && status == -11) {
            crash_ok = 1;
        }
    }
    report_bool(13, "fault_crash", crash_ok);

    /* 14. win_create(200x120) + surface + present + poll + set_title + destroy + BADF */
    int win_ok = 0;
    ttos_win_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.width = 200;
    desc.height = 120;
    strlcpy(desc.title, "selftest_win", sizeof(desc.title));

    ttos_win_info_t winfo;
    memset(&winfo, 0, sizeof(winfo));
    int64_t wh = ttos_win_create(&desc, &winfo);
    if (wh >= 1 && winfo.surface != 0 && winfo.width == 200 && winfo.height == 120 && winfo.stride_px >= 200) {
        uint32_t* px = (uint32_t*)(uintptr_t)winfo.surface;
        for (int y = 0; y < winfo.height; ++y) {
            for (int x = 0; x < winfo.width; ++x) {
                px[y * winfo.stride_px + x] = 0xFF007AFFu;
            }
        }
        ttos_event_t ev;
        memset(&ev, 0, sizeof(ev));
        int64_t pr_rc = ttos_win_present(wh, NULL);
        int64_t pl_rc = ttos_win_poll(wh, &ev, TTOS_POLL_NONBLOCK);
        int64_t st_rc = ttos_win_set_title(wh, "selftest_v2");
        int64_t ds_rc = ttos_win_destroy(wh);
        int64_t bad_rc = ttos_win_destroy(wh);
        if (pr_rc == TTOS_OK && (pl_rc == 0 || pl_rc == 1) &&
            st_rc == TTOS_OK && ds_rc == TTOS_OK && bad_rc == TTOS_ERR_BADF) {
            win_ok = 1;
        }
    }
    report_bool(14, "user_window", win_ok);

    /* 15. sysinfo */
    ttos_sysinfo_t si;
    memset(&si, 0, sizeof(si));
    int sys_ok = (ttos_sysinfo(&si) == TTOS_OK &&
                  si.proc_count >= 2 &&
                  si.mem_total > 0 &&
                  strcmp(si.version, TTOS_VERSION_STRING) == 0);
    report_bool(15, "sysinfo", sys_ok);

    /* 16. fpu_basic: double math, float printf, strtod, sqrt, setjmp/longjmp */
    int fpu_ok = 1;
    volatile double fa = 1.5;
    volatile double fb = 2.25;
    volatile double fc = fa * fb;
    if (fc != 3.375) {
        fpu_ok = 0;
    }
    char fbuf[64];
    snprintf(fbuf, sizeof(fbuf), "%.3f", 3.14159);
    if (strcmp(fbuf, "3.142") != 0) {
        fpu_ok = 0;
    }
    snprintf(fbuf, sizeof(fbuf), "%g", 0.0001);
    if (strcmp(fbuf, "0.0001") != 0) {
        fpu_ok = 0;
    }
    snprintf(fbuf, sizeof(fbuf), "%e", 12345.678);
    if (strcmp(fbuf, "1.234568e+04") != 0) {
        fpu_ok = 0;
    }
    const char* snum = "2.5e3";
    char* send = NULL;
    double dval = strtod(snum, &send);
    if (dval != 2500.0 || send != snum + 5) {
        fpu_ok = 0;
    }
    double r2 = sqrt(2.0);
    if (fabs(r2 * r2 - 2.0) > 4.5e-16) {
        fpu_ok = 0;
    }
    volatile int jmp_val = 0;
    jmp_buf jb;
    int jrc = setjmp(jb);
    if (jrc == 0) {
        longjmp(jb, 7);
    } else {
        jmp_val = jrc;
    }
    if (jmp_val != 7) {
        fpu_ok = 0;
    }
    report_bool(16, "fpu_basic", fpu_ok);

    /* 17. fpu_isolation: MXCSR RC=3 preserved across concurrent fpustress */
    uint32_t orig_mxcsr = st_read_mxcsr();
    st_write_mxcsr((orig_mxcsr & ~0x6000u) | (3u << 13));
    int64_t fp1 = ttos_spawn("/bin/fpustress.elf", "1");
    int64_t fp2 = ttos_spawn("/bin/fpustress.elf", "2");
    int iso_ok = (fp1 > 0 && fp2 > 0);
    if (fp1 > 0) {
        int64_t fst1 = -1;
        if (ttos_wait((uint32_t)fp1, &fst1, 0) != fp1 || fst1 != 0) {
            iso_ok = 0;
        }
    }
    if (fp2 > 0) {
        int64_t fst2 = -1;
        if (ttos_wait((uint32_t)fp2, &fst2, 0) != fp2 || fst2 != 0) {
            iso_ok = 0;
        }
    }
    uint32_t cur_mxcsr = st_read_mxcsr();
    if (((cur_mxcsr >> 13) & 3u) != 3u) {
        iso_ok = 0;
    }
    st_write_mxcsr(0x1F80u);
    report_bool(17, "fpu_isolation", iso_ok);

    /* 18. time: RTC unix timestamp >= 2024-01-01 and advances after sleep_ms(1100) */
    int64_t t_a = ttos_time();
    if (t_a == TTOS_ERR_IO) {
        report(18, "time", "skip");
    } else if (t_a < 1704067200LL) {
        report(18, "time", "FAIL");
    } else {
        ttos_sleep_ms(1100);
        int64_t t_b = ttos_time();
        report_bool(18, "time", (t_b == t_a + 1) || (t_b == t_a + 2));
    }

    /* 19. tt_ui: window, widgets, text roundtrip, progress clamp, pump, close -> BADF */
    int ui_ok = 0;
    ttui_window_t* uwin = ttui_window_create("st", 200, 120);
    if (uwin != NULL) {
        ui_ok = 1;
        ttui_id_t lbl = ttui_add_label(uwin, "init", 10, 10);
        ttui_id_t btn = ttui_add_button(uwin, "ok", 10, 34, 0, NULL, NULL);
        ttui_id_t inp = ttui_add_input(uwin, "ph", 10, 68, 120, NULL, NULL);
        ttui_id_t prg = ttui_add_progress(uwin, 10, 102, 120);
        if (lbl < 1 || btn < 1 || inp < 1 || prg < 1 ||
            lbl == btn || lbl == inp || lbl == prg ||
            btn == inp || btn == prg || inp == prg) {
            ui_ok = 0;
        }
        char utxt[64];
        if (ttui_set_text(uwin, lbl, "hello_lbl") < 0 ||
            ttui_get_text(uwin, lbl, utxt, sizeof(utxt)) != 9 ||
            strcmp(utxt, "hello_lbl") != 0) {
            ui_ok = 0;
        }
        if (ttui_set_text(uwin, inp, "abc_123") < 0 ||
            ttui_get_text(uwin, inp, utxt, sizeof(utxt)) != 7 ||
            strcmp(utxt, "abc_123") != 0) {
            ui_ok = 0;
        }
        if (ttui_set_value(uwin, prg, 150) < 0 ||
            ttui_get_value(uwin, prg) != 100) {
            ui_ok = 0;
        }
        if (ttui_pump(0) < 0) {
            ui_ok = 0;
        }
        ttui_close(uwin);
        if (ttui_get_text(uwin, lbl, utxt, sizeof(utxt)) != TTOS_ERR_BADF) {
            ui_ok = 0;
        }
        ttui_window_destroy(uwin);
    }
    report_bool(19, "tt_ui", ui_ok);

    /* 20. libm: spawn /bin/mathtest.elf -> status 0 */
    int libm_ok = 0;
    int64_t mpid = ttos_spawn("/bin/mathtest.elf", NULL);
    if (mpid > 0) {
        int64_t mstatus = -1;
        if (ttos_wait((uint32_t)mpid, &mstatus, 0) == mpid && mstatus == 0) {
            libm_ok = 1;
        }
    }
    report_bool(20, "libm", libm_ok);

    /* 21. python: spawn /bin/python.elf /share/python/selftest.py with 40s timeout */
    int py_ok = 0;
    int64_t pypid = ttos_spawn("/bin/python.elf", "/share/python/selftest.py");
    if (pypid > 0) {
        uint64_t py_start = ttos_uptime_ms();
        int py_done = 0;
        int64_t pystatus = -1;
        for (;;) {
            int64_t wrc = ttos_wait((uint32_t)pypid, &pystatus, TTOS_WAIT_NOHANG);
            if (wrc == pypid) {
                py_done = 1;
                break;
            }
            if (wrc != TTOS_ERR_AGAIN) {
                break;
            }
            if ((ttos_uptime_ms() - py_start) >= 40000ULL) {
                break;
            }
            ttos_sleep_ms(50);
        }
        if (!py_done) {
            ttos_kill((uint32_t)pypid);
            ttos_wait((uint32_t)pypid, &pystatus, 0);
        } else if (pystatus == 0) {
            py_ok = 1;
        }
    }
    report_bool(21, "python", py_ok);

    /* 22. stdio_file: fopen/fgets/fseek/ftell/rewind/fread/fgetc/feof/fclose + ENOENT + TTFS rw */
    int stdio_ok = 1;
    ttos_stat_t readme_st;
    memset(&readme_st, 0, sizeof(readme_st));
    if (ttos_stat("/share/README.txt", &readme_st) != TTOS_OK || readme_st.size == 0) {
        stdio_ok = 0;
    }
    FILE* rf = fopen("/share/README.txt", "r");
    if (!rf) {
        stdio_ok = 0;
    } else {
        char line[256];
        if (!fgets(line, (int)sizeof(line), rf) || line[0] == '\0') {
            stdio_ok = 0;
        }
        if (fseek(rf, 0, SEEK_END) != 0) {
            stdio_ok = 0;
        }
        long fsz = ftell(rf);
        if (fsz < 0 || (uint64_t)fsz != readme_st.size) {
            stdio_ok = 0;
        }
        rewind(rf);
        if (stdio_ok && fsz > 0) {
            char* fbuf = (char*)malloc((size_t)fsz);
            if (!fbuf) {
                stdio_ok = 0;
            } else {
                size_t nread = fread(fbuf, 1, (size_t)fsz, rf);
                if (nread != (size_t)fsz) {
                    stdio_ok = 0;
                }
                free(fbuf);
            }
            if (fgetc(rf) != EOF || feof(rf) == 0) {
                stdio_ok = 0;
            }
        }
        if (fclose(rf) != 0) {
            stdio_ok = 0;
        }
    }
    errno = 0;
    FILE* missing_f = fopen("/share/gibtsnicht", "r");
    if (missing_f != NULL) {
        fclose(missing_f);
        stdio_ok = 0;
    } else if (errno != ENOENT) {
        stdio_ok = 0;
    }
    if (stdio_ok && si.ttfs_unlocked) {
        remove("/tmp/st_stdio.txt");
        FILE* wf = fopen("/tmp/st_stdio.txt", "w");
        if (!wf) {
            stdio_ok = 0;
        } else {
            if (fprintf(wf, "%d %s\n", 42, "ok") <= 0) {
                stdio_ok = 0;
            }
            if (fclose(wf) != 0) {
                stdio_ok = 0;
            }
        }
        if (stdio_ok) {
            FILE* chk_f = fopen("/tmp/st_stdio.txt", "r");
            if (!chk_f) {
                stdio_ok = 0;
            } else {
                char chk[32];
                memset(chk, 0, sizeof(chk));
                if (!fgets(chk, (int)sizeof(chk), chk_f) || strcmp(chk, "42 ok\n") != 0) {
                    stdio_ok = 0;
                }
                if (fclose(chk_f) != 0) {
                    stdio_ok = 0;
                }
            }
        }
        if (remove("/tmp/st_stdio.txt") != 0) {
            stdio_ok = 0;
        }
    }
    report_bool(22, "stdio_file", stdio_ok);

    /* 23. js: spawn /bin/qjs.elf /share/js/selftest.js with 60s timeout */
    report_bool(23, "js", spawn_wait_timeout("/bin/qjs.elf", "/share/js/selftest.js", 60000ULL, 0));

    /* 24. ts: spawn /bin/qjs.elf /share/js/selftest_ts.ts with 60s timeout */
    report_bool(24, "ts", spawn_wait_timeout("/bin/qjs.elf", "/share/js/selftest_ts.ts", 60000ULL, 0));

    /* 25. ts_strip: strip-check -> 0 and ts_enum.ts -> 4, max 30s each */
    int ts_strip_ok =
        spawn_wait_timeout("/bin/qjs.elf",
                           "--strip-check /share/js/tests/strip_basic.ts /share/js/tests/strip_basic.expect.js",
                           30000ULL, 0) &&
        spawn_wait_timeout("/bin/qjs.elf", "/share/js/tests/ts_enum.ts", 30000ULL, 4);
    report_bool(25, "ts_strip", ts_strip_ok);

    /* 26-34. M6 network & AI bridge tests */
    if (echo_port > 0) {
        char port_arg[32];
        char py_arg[96];
        char js_arg[96];

        report_bool(26, "net_up", spawn_wait_timeout("/bin/nettest.elf", "up", 20000ULL, 0));
        report_bool(27, "net_ping", spawn_wait_timeout("/bin/nettest.elf", "ping", 15000ULL, 0));

        snprintf(port_arg, sizeof(port_arg), "tcp %ld", echo_port);
        report_bool(28, "net_tcp", spawn_wait_timeout("/bin/nettest.elf", port_arg, 20000ULL, 0));

        snprintf(port_arg, sizeof(port_arg), "udp %ld", echo_port);
        report_bool(29, "net_udp", spawn_wait_timeout("/bin/nettest.elf", port_arg, 15000ULL, 0));

        report_bool(30, "fw_inbound", spawn_wait_timeout("/bin/nettest.elf", "inbound", 20000ULL, 0));

        snprintf(py_arg, sizeof(py_arg), "/share/python/net_selftest.py %ld", echo_port);
        report_bool(31, "py_socket", spawn_wait_timeout("/bin/python.elf", py_arg, 60000ULL, 0));

        snprintf(js_arg, sizeof(js_arg), "/share/js/net_selftest.js %ld", echo_port);
        report_bool(32, "js_socket", spawn_wait_timeout("/bin/qjs.elf", js_arg, 60000ULL, 0));
    } else {
        report(26, "net_up", "skip");
        report(27, "net_ping", "skip");
        report(28, "net_tcp", "skip");
        report(29, "net_udp", "skip");
        report(30, "fw_inbound", "skip");
        report(31, "py_socket", "skip");
        report(32, "js_socket", "skip");
    }

    if (has_aitest) {
        report_bool(33, "ai_bridge", spawn_wait_timeout("/bin/nettest.elf", "ai", 20000ULL, 0));
    } else {
        report(33, "ai_bridge", "skip");
    }

    /* 41-45: M7b platform & network tests (before 34 killswitch!) */
    report_bool(41, "sys_m7b", run_sys_m7b_test());
    report_bool(42, "tt_ui_ext", run_tt_ui_ext_test());
    if (echo_port > 0) {
        char arg_buf[96];
        snprintf(arg_buf, sizeof(arg_buf), "poll %ld", echo_port);
        report_bool(43, "net_poll", spawn_wait_timeout("/bin/nettest.elf", arg_buf, 30000ULL, 0));

        int raw_ok = spawn_wait_timeout("/bin/nettest.elf", "raw deny", 60000ULL, 0);
        if (raw_ok) {
            snprintf(arg_buf, sizeof(arg_buf), "raw allow %ld", echo_port);
            raw_ok = spawn_wait_timeout("/bin/nettest.elf", arg_buf, 90000ULL, 0);
        }
        report_bool(44, "net_raw", raw_ok);

        snprintf(arg_buf, sizeof(arg_buf), "/share/js/net_async.js %ld", echo_port);
        report_bool(45, "js_async", spawn_wait_timeout("/bin/qjs.elf", arg_buf, 60000ULL, 0));
    } else {
        report(43, "net_poll", "skip");
        report(44, "net_raw", "skip");
        report(45, "js_async", "skip");
    }

    /* 49-52: M7c system, editor, python/js ui_ext, admintest (before 34 killswitch!) */
    report_bool(49, "sys_m7c", run_sys_m7c_test());
    report_bool(50, "tt_ui_editor", run_tt_ui_editor_test());
    if (echo_port > 0) {
        char arg_buf[96];
        int ui_ext_ok = spawn_wait_timeout("/bin/python.elf", "/share/python/ui_ext_test.py", 60000ULL, 0);
        if (ui_ext_ok) {
            snprintf(arg_buf, sizeof(arg_buf), "/share/js/ui_ext_test.js %ld", echo_port);
            ui_ext_ok = spawn_wait_timeout("/bin/qjs.elf", arg_buf, 60000ULL, 0);
        }
        report_bool(51, "ui_ext", ui_ext_ok);
    } else {
        report(51, "ui_ext", "skip");
    }
    {
        int adm_ok = spawn_wait_timeout("/bin/admintest.elf", "deny", 60000ULL, 0);
        if (adm_ok) adm_ok = spawn_wait_timeout("/bin/admintest.elf", "allow", 90000ULL, 0);
        if (adm_ok) adm_ok = spawn_wait_timeout("/bin/admintest.elf", "ttfs", 120000ULL, 0);
        report_bool(52, "admin", adm_ok);
    }

    if (echo_port > 0) {
        report_bool(34, "killswitch",
                    spawn_wait_timeout("/bin/nettest.elf", has_aitest ? "kill ai" : "kill", 15000ULL, 0));
    } else {
        report(34, "killswitch", "skip");
    }

    /* 35. clipboard (spec rev 7 sec 11.4, no network) */
    int clip_ok = 1;
    const char* clip_sample = "TTOS-CLIP-42 \xc3\xa4";
    if (ttos_clipboard_set(clip_sample, 15) != TTOS_OK) {
        clip_ok = 0;
    }
    char cbuf[64];
    memset(cbuf, 0, sizeof(cbuf));
    if (ttos_clipboard_get(cbuf, sizeof(cbuf)) != 15 || memcmp(cbuf, clip_sample, 15) != 0) {
        clip_ok = 0;
    }
    char sbuf[5];
    memset(sbuf, 0, sizeof(sbuf));
    if (ttos_clipboard_get(sbuf, 4) != 15 || memcmp(sbuf, "TTOS", 4) != 0) {
        clip_ok = 0;
    }
    char* big = (char*)malloc(16385);
    if (!big) {
        clip_ok = 0;
    } else {
        memset(big, 'a', 16385);
        if (ttos_clipboard_set(big, 16385) != TTOS_ERR_TOOBIG) {
            clip_ok = 0;
        }
        free(big);
    }
    if (ttos_clipboard_set("\xff", 1) != TTOS_ERR_INVAL) {
        clip_ok = 0;
    }
    memset(cbuf, 0, sizeof(cbuf));
    if (ttos_clipboard_get(cbuf, sizeof(cbuf)) != 15 || memcmp(cbuf, clip_sample, 15) != 0) {
        clip_ok = 0;
    }

    ttui_window_t* cw = ttui_window_create("clip", 240, 120);
    if (!cw) {
        clip_ok = 0;
    } else {
        ttui_id_t ca = ttui_add_input(cw, "", 10, 10, 200, NULL, NULL);
        ttui_id_t cb = ttui_add_input(cw, "", 10, 50, 200, NULL, NULL);
        if (ca < 1 || cb < 1) {
            clip_ok = 0;
        } else {
            if (ttui_set_text(cw, ca, "kopiert") < 0 || ttui_copy(cw, ca) != TTOS_OK) {
                clip_ok = 0;
            }
            memset(cbuf, 0, sizeof(cbuf));
            if (ttos_clipboard_get(cbuf, sizeof(cbuf)) != 7 || memcmp(cbuf, "kopiert", 7) != 0) {
                clip_ok = 0;
            }
            if (ttui_clipboard_set("eingefuegt", 10) != TTOS_OK) {
                clip_ok = 0;
            }
            if (ttui_paste(cw, cb) != 10) {
                clip_ok = 0;
            }
            memset(cbuf, 0, sizeof(cbuf));
            if (ttui_get_text(cw, cb, cbuf, sizeof(cbuf)) != 10 || strcmp(cbuf, "eingefuegt") != 0) {
                clip_ok = 0;
            }
            if (ttui_cut(cw, ca) != TTOS_OK) {
                clip_ok = 0;
            }
            memset(cbuf, 0, sizeof(cbuf));
            if (ttui_get_text(cw, ca, cbuf, sizeof(cbuf)) != 0 || strcmp(cbuf, "") != 0) {
                clip_ok = 0;
            }
            memset(cbuf, 0, sizeof(cbuf));
            if (ttos_clipboard_get(cbuf, sizeof(cbuf)) != 7 || memcmp(cbuf, "kopiert", 7) != 0) {
                clip_ok = 0;
            }
        }
        ttui_window_destroy(cw);
    }

    if (ttos_clipboard_clear() != TTOS_OK || ttos_clipboard_get(cbuf, sizeof(cbuf)) != 0) {
        clip_ok = 0;
    }
    report_bool(35, "clipboard", clip_ok);

    /* 36-37 only run with persist=2 */
    (void)persist_phase;
    report(36, "net_static", "skip");
    report(37, "sbdb_persist", "skip");

    /* 38-40: M6b local LLM and AI routing */
    report_bool(38, "llm_cli", spawn_wait_timeout("/bin/llm.elf", "--selftest", 90000ULL, 0));
    report_bool(39, "ai_local_stream", run_ai_local_stream_test());
    report_bool(40, "ai_route", run_ai_route_test());

    /* 46-48: M7b UTF-8 keyboard input, ring-3 desktop apps, vault popup (skip) */
    report_bool(46, "utf8_input", run_utf8_input_test());

    uint32_t mon_pid = 0, files_pid = 0;
    if (run_ring3_apps_test(&mon_pid, &files_pid)) {
        char r3buf[128];
        snprintf(r3buf, sizeof(r3buf), "[selftest] 47 ring3_apps ok monitor=%u files=%u",
                 (unsigned)mon_pid, (unsigned)files_pid);
        ttos_log(r3buf);
    } else {
        report(47, "ring3_apps", "FAIL");
    }

    /* 53, 55, 54: M7c ring-3 desktop apps (54 last so TT-Code holds focus) */
    {
        uint32_t ai_pid = 0;
        if (run_tt_ai_stream_test(&ai_pid)) {
            char lbuf[96];
            snprintf(lbuf, sizeof(lbuf), "[selftest] 53 tt_ai_stream ok ai=%u", (unsigned)ai_pid);
            ttos_log(lbuf);
        } else {
            report(53, "tt_ai_stream", "FAIL");
        }
    }
    {
        uint32_t settings_pid = 0;
        if (run_tt_settings_test(&settings_pid)) {
            char lbuf[96];
            snprintf(lbuf, sizeof(lbuf), "[selftest] 55 tt_settings ok settings=%u", (unsigned)settings_pid);
            ttos_log(lbuf);
        } else {
            report(55, "tt_settings", "FAIL");
        }
    }
    {
        uint32_t code_pid = 0;
        const char* fail_step = "unknown";
        if (run_tt_code_test(&code_pid, &fail_step)) {
            char lbuf[96];
            snprintf(lbuf, sizeof(lbuf), "[selftest] 54 tt_code ok code=%u", (unsigned)code_pid);
            ttos_log(lbuf);
        } else {
            char lbuf[96];
            snprintf(lbuf, sizeof(lbuf), "[selftest] 54 tt_code FAIL %s", fail_step);
            ttos_log(lbuf);
            if (first_fail == 0) first_fail = 54;
        }
    }

    report(48, "vault_popup", "skip");
    report(56, "vault_passwd", "skip");

    return first_fail;
}
