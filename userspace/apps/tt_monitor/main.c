#include "ttos.h"
#include "tt_ui.h"
#include <stdio.h>
#include <string.h>

#define CPU_HIST_LEN 60
#define MAX_PROCS    32
#define MAX_WINS     16

static const char* const CAP_NAMES[13] = {
    "console",
    "gui",
    "fs_read",
    "fs_write",
    "fs_system",
    "proc",
    "sysinfo",
    "net",
    "vault",
    "clipboard",
    "ai",
    "net_raw",
    "sys_admin",
};

static struct {
    ttui_window_t* win;
    ttui_id_t      tabs;

    /* Tab 0: Uebersicht */
    ttui_id_t      cpu_lbl;
    ttui_id_t      cpu_canvas;
    ttui_id_t      ram_lbl;
    ttui_id_t      ram_prog;
    ttui_id_t      heap_lbl;
    ttui_id_t      heap_prog;
    ttui_id_t      net_lbl;
    ttui_id_t      desk_lbl;
    ttui_id_t      ai_lbl;

    /* Tab 1: Prozesse */
    ttui_id_t      kill_btn;
    ttui_id_t      proc_cnt_lbl;
    ttui_id_t      proc_list;

    /* Tab 2: Fenster */
    ttui_id_t      close_win_btn;
    ttui_id_t      win_cnt_lbl;
    ttui_id_t      win_list;

    /* Sampled data in .bss (never on 64-KiB stack) */
    uint8_t               cpu_hist[CPU_HIST_LEN];
    size_t                cpu_count;
    ttos_proc_info_t      procs[MAX_PROCS];
    size_t                proc_count;
    ttos_win_list_entry_t wins[MAX_WINS];
    size_t                win_count;
    ttos_sysinfo_t        sysinfo;
    ttos_net_info_t       netinfo;
    ttos_wm_perf_t        wmperf;
    ttos_ai_info_t        aiinfo;

    int32_t               ctx_proc_row;
    int32_t               ctx_win_row;
} g;

static void format_bytes(char* buf, size_t cap, uint64_t bytes) {
    if (bytes < 1024ULL) {
        snprintf(buf, cap, "%llu B", (unsigned long long)bytes);
    } else if (bytes < 1024ULL * 1024ULL) {
        snprintf(buf, cap, "%llu KiB", (unsigned long long)(bytes / 1024ULL));
    } else {
        snprintf(buf, cap, "%llu MiB", (unsigned long long)(bytes / (1024ULL * 1024ULL)));
    }
}

static void format_rate(char* buf, size_t cap, uint32_t rate_bps) {
    if (rate_bps < 1000U) {
        snprintf(buf, cap, "%u B", (unsigned)rate_bps);
    } else if (rate_bps < 10000U) {
        snprintf(buf, cap, "%u.%u KiB", (unsigned)(rate_bps / 1000U), (unsigned)((rate_bps % 1000U) / 100U));
    } else if (rate_bps < 1000000U) {
        snprintf(buf, cap, "%u KiB", (unsigned)(rate_bps / 1000U));
    } else {
        snprintf(buf, cap, "%u.%u MiB", (unsigned)(rate_bps / 1000000U), (unsigned)((rate_bps % 1000000U) / 100000U));
    }
}

static void format_caps(uint32_t pid, uint64_t mask, char* out, size_t cap) {
    if (!out || cap == 0) {
        return;
    }
    if (pid == 0) {
        strlcpy(out, "ring0", cap);
        return;
    }
    if (mask == 0) {
        strlcpy(out, "-", cap);
        return;
    }
    out[0] = '\0';
    size_t pos = 0;
    for (unsigned bit = 0; bit < 13U; ++bit) {
        if (!(mask & (1ULL << bit))) {
            continue;
        }
        const char* kw = CAP_NAMES[bit];
        size_t kwlen = strlen(kw);
        if (pos > 0 && pos + 1 < cap) {
            out[pos++] = ' ';
        }
        if (pos + kwlen < cap) {
            memcpy(out + pos, kw, kwlen);
            pos += kwlen;
        }
        out[pos] = '\0';
    }
    if (pos == 0) {
        strlcpy(out, "-", cap);
    }
}

static const char* proc_name_by_pid(uint32_t pid) {
    for (size_t i = 0; i < g.proc_count; ++i) {
        if (g.procs[i].pid == pid) {
            return g.procs[i].name;
        }
    }
    return NULL;
}

static void draw_cpu_sparkline(void) {
    int32_t cw = ttui_width(g.win) - 32;
    int32_t ch = 120;
    if (cw < 100) cw = 100;

    uint32_t panel = ttui_color(g.win, TTUI_COLOR_PANEL);
    uint32_t accent = ttui_color(g.win, TTUI_COLOR_ACCENT);
    uint32_t muted = ttui_color(g.win, TTUI_COLOR_MUTED);

    ttui_canvas_clear(g.win, g.cpu_canvas, panel);
    ttui_canvas_rect(g.win, g.cpu_canvas, 0, 0, cw, 1, muted);
    ttui_canvas_rect(g.win, g.cpu_canvas, 0, ch - 1, cw, 1, muted);
    ttui_canvas_line(g.win, g.cpu_canvas, 0, ch / 2, cw - 1, ch / 2, muted);

    if (g.cpu_count == 0) {
        return;
    }

    int32_t inner_w = cw - 8;
    int32_t inner_h = ch - 12;
    if (inner_w < 10 || inner_h < 10) {
        return;
    }

    int32_t prev_x = -1;
    int32_t prev_y = -1;
    for (size_t i = 0; i < g.cpu_count; ++i) {
        int32_t x = 4 + (int32_t)((i * (size_t)(inner_w - 1)) / (CPU_HIST_LEN > 1 ? (CPU_HIST_LEN - 1) : 1));
        int32_t pct = (int32_t)g.cpu_hist[i];
        if (pct > 100) pct = 100;
        int32_t y = (ch - 6) - (pct * inner_h) / 100;
        if (prev_x >= 0) {
            ttui_canvas_line(g.win, g.cpu_canvas, prev_x, prev_y, x, y, accent);
            ttui_canvas_line(g.win, g.cpu_canvas, prev_x, prev_y + 1, x, y + 1, accent);
        } else {
            ttui_canvas_pixel(g.win, g.cpu_canvas, x, y, accent);
        }
        prev_x = x;
        prev_y = y;
    }
}

static void update_proc_buttons(void) {
    int64_t row = ttui_list_selected(g.win, g.proc_list);
    int64_t pid = 0;
    if (row >= 0 && ttui_list_get_data(g.win, g.proc_list, (int32_t)row, &pid) == TTOS_OK && pid > 0) {
        ttui_set_enabled(g.win, g.kill_btn, true);
    } else {
        ttui_set_enabled(g.win, g.kill_btn, false);
    }
}

static void update_win_buttons(void) {
    int64_t row = ttui_list_selected(g.win, g.win_list);
    ttui_set_enabled(g.win, g.close_win_btn, row >= 0);
}

static void refresh_data(bool add_cpu_sample) {
    memset(&g.sysinfo, 0, sizeof(g.sysinfo));
    ttos_sysinfo(&g.sysinfo);

    if (add_cpu_sample) {
        uint32_t pct_u = g.sysinfo.cpu_load_permille / 10U;
        if (pct_u > 100U) pct_u = 100U;
        uint8_t pct = (uint8_t)pct_u;
        if (g.cpu_count < CPU_HIST_LEN) {
            g.cpu_hist[g.cpu_count++] = pct;
        } else {
            memmove(g.cpu_hist, g.cpu_hist + 1, CPU_HIST_LEN - 1);
            g.cpu_hist[CPU_HIST_LEN - 1] = pct;
        }
    }

    memset(&g.netinfo, 0, sizeof(g.netinfo));
    ttos_net_info(&g.netinfo);

    memset(&g.wmperf, 0, sizeof(g.wmperf));
    ttos_desk_perf(&g.wmperf);

    memset(&g.aiinfo, 0, sizeof(g.aiinfo));
    ttos_ai_info(&g.aiinfo);

    /* Overview labels */
    uint8_t cur_pct = (g.cpu_count > 0) ? g.cpu_hist[g.cpu_count - 1] : 0;
    char line[192];
    snprintf(line, sizeof(line), "CPU-Last: %u%% (60 s)", (unsigned)cur_pct);
    ttui_set_text(g.win, g.cpu_lbl, line);
    draw_cpu_sparkline();

    uint64_t ram_used_mib = g.sysinfo.mem_used / (1024ULL * 1024ULL);
    uint64_t ram_tot_mib = g.sysinfo.mem_total / (1024ULL * 1024ULL);
    snprintf(line, sizeof(line), "RAM: %llu/%llu MiB",
             (unsigned long long)ram_used_mib, (unsigned long long)ram_tot_mib);
    ttui_set_text(g.win, g.ram_lbl, line);
    int32_t ram_pct = (g.sysinfo.mem_total > 0)
        ? (int32_t)((g.sysinfo.mem_used * 100ULL) / g.sysinfo.mem_total) : 0;
    ttui_set_value(g.win, g.ram_prog, ram_pct);

    char hb1[24], hb2[24];
    format_bytes(hb1, sizeof(hb1), g.sysinfo.heap_used);
    format_bytes(hb2, sizeof(hb2), g.sysinfo.heap_total);
    snprintf(line, sizeof(line), "Heap: %s / %s", hb1, hb2);
    ttui_set_text(g.win, g.heap_lbl, line);
    int32_t heap_pct = (g.sysinfo.heap_total > 0)
        ? (int32_t)((g.sysinfo.heap_used * 100ULL) / g.sysinfo.heap_total) : 0;
    ttui_set_value(g.win, g.heap_prog, heap_pct);

    char ip_s[24], rx_s[24], tx_s[24];
    if (g.netinfo.present && g.netinfo.link_up && !g.netinfo.killswitch && g.netinfo.configured) {
        ttos_net_format_ipv4(g.netinfo.ip, ip_s, sizeof(ip_s));
    } else {
        strlcpy(ip_s, "offline", sizeof(ip_s));
    }
    format_rate(rx_s, sizeof(rx_s), g.netinfo.rx_rate);
    format_rate(tx_s, sizeof(tx_s), g.netinfo.tx_rate);
    snprintf(line, sizeof(line), "Netz (%s): %s rx %s/s tx %s/s, Verbindungen %u",
             g.netinfo.nic[0] ? g.netinfo.nic : "keine",
             ip_s, rx_s, tx_s, (unsigned)g.netinfo.active_conns);
    ttui_set_text(g.win, g.net_lbl, line);

    snprintf(line, sizeof(line), "Desktop: %u FPS, Frame %u/%u us",
             (unsigned)g.wmperf.fps,
             (unsigned)g.wmperf.frame_us_avg,
             (unsigned)g.wmperf.frame_us_max);
    ttui_set_text(g.win, g.desk_lbl, line);

    const char* route_s = (g.aiinfo.route == TTOS_AI_ROUTE_HOST) ? "Host" : "lokal";
    const char* eng_s = "nicht verfuegbar";
    if (g.aiinfo.local_state == TTOS_AI_LOCAL_IDLE || g.aiinfo.local_state == TTOS_AI_LOCAL_READY) {
        eng_s = "bereit";
    } else if (g.aiinfo.local_state == TTOS_AI_LOCAL_STARTING) {
        eng_s = "startet...";
    } else if (g.aiinfo.local_state == TTOS_AI_LOCAL_BUSY) {
        eng_s = "rechnet...";
    }
    const char* model_s = g.aiinfo.local_model[0] ? g.aiinfo.local_model : "-";
    snprintf(line, sizeof(line), "KI: %s \xc2\xb7 Engine %s %s \xc2\xb7 %u.%u tok/s",
             route_s, eng_s, model_s,
             (unsigned)(g.aiinfo.local_tok_s_x10 / 10U),
             (unsigned)(g.aiinfo.local_tok_s_x10 % 10U));
    ttui_set_text(g.win, g.ai_lbl, line);

    /* Preserve selected PID in process list */
    int64_t prev_pid = -1;
    int64_t p_sel = ttui_list_selected(g.win, g.proc_list);
    if (p_sel >= 0) {
        ttui_list_get_data(g.win, g.proc_list, (int32_t)p_sel, &prev_pid);
    }

    memset(g.procs, 0, sizeof(g.procs));
    int64_t pn = ttos_proc_list(g.procs, MAX_PROCS);
    g.proc_count = (pn > 0) ? (size_t)pn : 0;

    snprintf(line, sizeof(line), "Prozesse: %zu", g.proc_count);
    ttui_set_text(g.win, g.proc_cnt_lbl, line);

    ttui_list_clear(g.win, g.proc_list);
    int32_t new_proc_sel = -1;
    for (size_t i = 0; i < g.proc_count; ++i) {
        const ttos_proc_info_t* pi = &g.procs[i];
        char pid_s[16], ticks_s[24], mem_s[24], caps_s[128];
        snprintf(pid_s, sizeof(pid_s), "%u", (unsigned)pi->pid);
        const char* st_s = (pi->state == TTOS_PS_RUNNABLE) ? "RUN"
                         : (pi->state == TTOS_PS_SLEEPING ? "SLEEP" : "ZOMB");
        snprintf(ticks_s, sizeof(ticks_s), "%llu", (unsigned long long)pi->cpu_ticks);
        format_bytes(mem_s, sizeof(mem_s), pi->mem_bytes);
        format_caps(pi->pid, pi->caps_granted, caps_s, sizeof(caps_s));

        const char* cells[6] = { pid_s, pi->name, st_s, ticks_s, mem_s, caps_s };
        int64_t row = ttui_list_add_row(g.win, g.proc_list, cells, (int64_t)pi->pid);
        if (row >= 0 && (int64_t)pi->pid == prev_pid) {
            new_proc_sel = (int32_t)row;
        }
    }
    if (new_proc_sel >= 0) {
        ttui_list_select(g.win, g.proc_list, new_proc_sel);
    } else if (g.proc_count > 0 && prev_pid < 0) {
        ttui_list_select(g.win, g.proc_list, 0);
    }
    update_proc_buttons();

    /* Preserve selected window ID in window list */
    int64_t prev_wid = -1;
    int64_t w_sel = ttui_list_selected(g.win, g.win_list);
    if (w_sel >= 0) {
        ttui_list_get_data(g.win, g.win_list, (int32_t)w_sel, &prev_wid);
    }

    memset(g.wins, 0, sizeof(g.wins));
    int64_t wn = ttos_desk_list_windows(g.wins, MAX_WINS);
    g.win_count = (wn > 0) ? (size_t)wn : 0;

    snprintf(line, sizeof(line), "Fenster: %zu", g.win_count);
    ttui_set_text(g.win, g.win_cnt_lbl, line);

    ttui_list_clear(g.win, g.win_list);
    int32_t new_win_sel = -1;
    for (size_t i = 0; i < g.win_count; ++i) {
        const ttos_win_list_entry_t* we = &g.wins[i];
        char owner_s[48];
        if (we->owner_pid == 0) {
            strlcpy(owner_s, "Kernel (0)", sizeof(owner_s));
        } else {
            const char* pname = proc_name_by_pid(we->owner_pid);
            if (pname && pname[0]) {
                snprintf(owner_s, sizeof(owner_s), "%s (%u)", pname, (unsigned)we->owner_pid);
            } else {
                snprintf(owner_s, sizeof(owner_s), "PID %u", (unsigned)we->owner_pid);
            }
        }
        const char* wst_s = we->focused ? "Fokus" : (we->minimized ? "Minimiert" : "Offen");
        const char* cells[4] = { we->title, we->app_id, owner_s, wst_s };
        int64_t row = ttui_list_add_row(g.win, g.win_list, cells, (int64_t)we->id);
        if (row >= 0 && (int64_t)we->id == prev_wid) {
            new_win_sel = (int32_t)row;
        }
    }
    if (new_win_sel >= 0) {
        ttui_list_select(g.win, g.win_list, new_win_sel);
    }
    update_win_buttons();
}

static void kill_selected_proc(void) {
    int64_t row = ttui_list_selected(g.win, g.proc_list);
    int64_t pid = 0;
    if (row < 0 || ttui_list_get_data(g.win, g.proc_list, (int32_t)row, &pid) != TTOS_OK) {
        return;
    }
    if (pid <= 0) {
        ttos_desk_notify(TTOS_NOTIFY_WARN, "Beenden abgelehnt");
        return;
    }
    int64_t rc = ttos_kill((uint32_t)pid);
    if (rc == TTOS_ERR_PERM) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, "Beenden abgelehnt");
    } else if (rc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(rc));
    } else {
        ttos_desk_notify(TTOS_NOTIFY_INFO, "Prozess beendet");
        refresh_data(false);
    }
}

static void close_selected_win(void) {
    int64_t row = ttui_list_selected(g.win, g.win_list);
    int64_t wid = 0;
    if (row < 0 || ttui_list_get_data(g.win, g.win_list, (int32_t)row, &wid) != TTOS_OK || wid <= 0) {
        return;
    }
    int64_t rc = ttos_desk_close_window((uint32_t)wid);
    if (rc == TTOS_ERR_PERM) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, "Schliessen abgelehnt");
    } else if (rc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(rc));
    } else {
        ttos_desk_notify(TTOS_NOTIFY_INFO, "Fenster geschlossen");
        refresh_data(false);
    }
}

static void on_proc_select(ttui_window_t* win, ttui_id_t id, int32_t row, void* user) {
    (void)win; (void)id; (void)row; (void)user;
    update_proc_buttons();
}

static void on_proc_menu(ttui_window_t* win, int32_t item, void* user) {
    (void)win; (void)user;
    if (item == 0 && g.ctx_proc_row >= 0) {
        ttui_list_select(g.win, g.proc_list, g.ctx_proc_row);
        kill_selected_proc();
    }
}

static void on_proc_context(ttui_window_t* win, ttui_id_t id, int32_t row, void* user) {
    (void)win; (void)id; (void)user;
    if (row < 0) return;
    g.ctx_proc_row = row;
    int64_t pid = 0;
    ttui_list_get_data(g.win, g.proc_list, row, &pid);
    const char* items[1] = { (pid > 0) ? "Beenden" : "!Beenden" };
    int32_t y = 104 + row * 22;
    int32_t max_y = ttui_height(g.win) - 44;
    if (y > max_y) y = max_y;
    if (y < 40) y = 40;
    ttui_popup_menu(g.win, 180, y, items, 1, on_proc_menu, NULL);
}

static void on_kill_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    kill_selected_proc();
}

static void on_win_select(ttui_window_t* win, ttui_id_t id, int32_t row, void* user) {
    (void)win; (void)id; (void)row; (void)user;
    update_win_buttons();
}

static void on_win_menu(ttui_window_t* win, int32_t item, void* user) {
    (void)win; (void)user;
    if (item == 0 && g.ctx_win_row >= 0) {
        ttui_list_select(g.win, g.win_list, g.ctx_win_row);
        close_selected_win();
    }
}

static void on_win_context(ttui_window_t* win, ttui_id_t id, int32_t row, void* user) {
    (void)win; (void)id; (void)user;
    if (row < 0) return;
    g.ctx_win_row = row;
    const char* items[1] = { "Schliessen" };
    int32_t y = 104 + row * 22;
    int32_t max_y = ttui_height(g.win) - 44;
    if (y > max_y) y = max_y;
    if (y < 40) y = 40;
    ttui_popup_menu(g.win, 180, y, items, 1, on_win_menu, NULL);
}

static void on_close_win_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    close_selected_win();
}

static void on_tab_change(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    if (ttui_get_value(g.win, g.tabs) == 0) {
        draw_cpu_sparkline();
    }
}

static void on_resize(ttui_window_t* win, int32_t w, int32_t h, void* user) {
    (void)win; (void)w; (void)h; (void)user;
    draw_cpu_sparkline();
}

static void on_timer(ttui_window_t* win, int64_t timer_id, void* user) {
    (void)win; (void)timer_id; (void)user;
    refresh_data(true);
}

static bool on_close(ttui_window_t* win, void* user) {
    (void)win; (void)user;
    return true;
}

int main(void) {
    memset(&g, 0, sizeof(g));
    g.ctx_proc_row = -1;
    g.ctx_win_row = -1;

    /* Drain any queued launch path per platform contract */
    char unused_path[TTOS_PATH_MAX];
    ttos_desk_take_path(unused_path, sizeof(unused_path));

    g.win = ttui_window_create_ex("TT-Monitor", 760, 480, TTUI_WIN_RESIZABLE);
    if (!g.win) {
        /* No console cap (spec rev 9 §9.11: caps=0x442) -> status lines go through LOG. */
        char msg[80];
        snprintf(msg, sizeof(msg), "[tt_monitor] FAIL window_create err=%lld", (long long)ttui_last_error());
        ttos_log(msg);
        return 1;
    }

    const char* const tab_labels[3] = { "Uebersicht", "Prozesse", "Fenster" };
    g.tabs = ttui_add_tabs(g.win, 8, 8, 744, 464, tab_labels, 3, on_tab_change, NULL);
    ttui_set_anchor(g.win, g.tabs, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);

    /* Tab 0: Uebersicht */
    g.cpu_lbl = ttui_add_label(g.win, "CPU-Last: 0% (60 s)", 8, 8);
    ttui_set_parent(g.win, g.cpu_lbl, g.tabs, 0);

    g.cpu_canvas = ttui_add_canvas(g.win, 8, 30, 728, 120, NULL, NULL);
    ttui_set_parent(g.win, g.cpu_canvas, g.tabs, 0);
    ttui_set_anchor(g.win, g.cpu_canvas, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT);

    g.ram_lbl = ttui_add_label(g.win, "RAM: -", 8, 164);
    ttui_set_parent(g.win, g.ram_lbl, g.tabs, 0);

    g.ram_prog = ttui_add_progress(g.win, 8, 186, 350);
    ttui_set_parent(g.win, g.ram_prog, g.tabs, 0);

    g.heap_lbl = ttui_add_label(g.win, "Heap: -", 378, 164);
    ttui_set_parent(g.win, g.heap_lbl, g.tabs, 0);

    g.heap_prog = ttui_add_progress(g.win, 378, 186, 350);
    ttui_set_parent(g.win, g.heap_prog, g.tabs, 0);

    g.net_lbl = ttui_add_label(g.win, "Netz: -", 8, 224);
    ttui_set_parent(g.win, g.net_lbl, g.tabs, 0);
    ttui_set_anchor(g.win, g.net_lbl, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT);

    g.desk_lbl = ttui_add_label(g.win, "Desktop: -", 8, 254);
    ttui_set_parent(g.win, g.desk_lbl, g.tabs, 0);
    ttui_set_anchor(g.win, g.desk_lbl, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT);

    g.ai_lbl = ttui_add_label(g.win, "KI: -", 8, 284);
    ttui_set_parent(g.win, g.ai_lbl, g.tabs, 0);
    ttui_set_anchor(g.win, g.ai_lbl, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT);

    /* Tab 1: Prozesse */
    g.kill_btn = ttui_add_button(g.win, "Beenden", 8, 6, 100, on_kill_click, NULL);
    ttui_set_parent(g.win, g.kill_btn, g.tabs, 1);

    g.proc_cnt_lbl = ttui_add_label(g.win, "Prozesse: 0", 122, 12);
    ttui_set_parent(g.win, g.proc_cnt_lbl, g.tabs, 1);

    g.proc_list = ttui_add_list(g.win, 8, 42, 728, 386, on_proc_select, NULL, NULL);
    ttui_set_parent(g.win, g.proc_list, g.tabs, 1);
    ttui_set_anchor(g.win, g.proc_list, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);
    const char* const pcols[6] = { "PID", "Name", "Zustand", "CPU-Ticks", "Speicher", "Caps" };
    const int32_t pwidths[6] = { 55, 130, 70, 95, 95, 260 };
    ttui_list_set_columns(g.win, g.proc_list, pcols, pwidths, 6);
    ttui_list_on_context(g.win, g.proc_list, on_proc_context, NULL);

    /* Tab 2: Fenster */
    g.close_win_btn = ttui_add_button(g.win, "Schliessen", 8, 6, 110, on_close_win_click, NULL);
    ttui_set_parent(g.win, g.close_win_btn, g.tabs, 2);

    g.win_cnt_lbl = ttui_add_label(g.win, "Fenster: 0", 132, 12);
    ttui_set_parent(g.win, g.win_cnt_lbl, g.tabs, 2);

    g.win_list = ttui_add_list(g.win, 8, 42, 728, 386, on_win_select, NULL, NULL);
    ttui_set_parent(g.win, g.win_list, g.tabs, 2);
    ttui_set_anchor(g.win, g.win_list, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);
    const char* const wcols[4] = { "Titel", "App", "Besitzer", "Status" };
    const int32_t wwidths[4] = { 280, 110, 150, 160 };
    ttui_list_set_columns(g.win, g.win_list, wcols, wwidths, 4);
    ttui_list_on_context(g.win, g.win_list, on_win_context, NULL);

    ttui_on_resize(g.win, on_resize, NULL);
    ttui_on_close(g.win, on_close, NULL);
    ttui_add_timer(g.win, 1000, on_timer, NULL);

    refresh_data(true);

    /* First WIN_PRESENT happens inside ttui_pump(0) */
    ttui_pump(0);
    ttos_log("[tt_monitor] ready");

    while (ttui_is_open(g.win)) {
        int64_t r = ttui_pump(500);
        if (r < 0) {
            break;
        }
        ttos_desk_take_path(unused_path, sizeof(unused_path));
    }

    ttui_window_destroy(g.win);
    return 0;
}
