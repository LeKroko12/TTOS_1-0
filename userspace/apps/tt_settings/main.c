/*
 * TTOS 1.0 - TT-Settings (Ring-3 C11 + TT-UI, spec rev 10 §7.21, §7.30)
 */
#include "ttos.h"
#include "tt_ui.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAB_COUNT        8
#define MAX_SB_ENTRIES  32
#define MAX_AI_MODELS   16

enum {
    TAB_DARSTELLUNG = 0,
    TAB_TASTATUR    = 1,
    TAB_TTFS        = 2,
    TAB_SICHERHEIT  = 3,
    TAB_NETZWERK    = 4,
    TAB_KI          = 5,
    TAB_SYSTEM      = 6,
    TAB_UEBER       = 7,
};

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

static const char* const TAB_LABELS[TAB_COUNT] = {
    "Darstellung",
    "Tastatur",
    "TTFS & Tresor",
    "Sicherheit",
    "Netzwerk",
    "KI",
    "System",
    "Ueber",
};

/* All large structs live in .bss (never on the 64-KiB user stack). */
static struct {
    ttui_window_t* win;
    ttui_id_t      tabs;

    /* Tab 0: Darstellung (4 widgets) */
    ttui_id_t app_mode_lbl;
    ttui_id_t app_light_btn;
    ttui_id_t app_dark_btn;
    ttui_id_t app_hint_lbl;

    /* Tab 1: Tastatur (5 widgets) */
    ttui_id_t kbd_cur_lbl;
    ttui_id_t kbd_de_btn;
    ttui_id_t kbd_us_btn;
    ttui_id_t kbd_hint1_lbl;
    ttui_id_t kbd_hint2_lbl;

    /* Tab 2: TTFS & Tresor (9 widgets) */
    ttui_id_t ttfs_mode_lbl;
    ttui_id_t ttfs_blocks_lbl;
    ttui_id_t ttfs_aead_lbl;
    ttui_id_t ttfs_lock_btn;
    ttui_id_t ttfs_pw_btn;
    ttui_id_t ttfs_stealth_lbl;
    ttui_id_t vault_state_lbl;
    ttui_id_t vault_action_btn;
    ttui_id_t vault_pw_btn;

    /* Tab 3: Sicherheit (6 widgets) */
    ttui_id_t sec_refresh_btn;
    ttui_id_t sec_remove_btn;
    ttui_id_t sec_clear_btn;
    ttui_id_t sec_status_lbl;
    ttui_id_t sec_list;
    ttui_id_t sec_hint_lbl;

    /* Tab 4: Netzwerk (16 widgets) */
    ttui_id_t net_nic_lbl;
    ttui_id_t net_ip_lbl;
    ttui_id_t net_gw_lbl;
    ttui_id_t net_ks_lbl;
    ttui_id_t net_ks_btn;
    ttui_id_t net_cfg_hdr_lbl;
    ttui_id_t net_dhcp_btn;
    ttui_id_t net_static_btn;
    ttui_id_t net_f_ip_lbl;
    ttui_id_t net_f_ip_in;
    ttui_id_t net_f_gw_lbl;
    ttui_id_t net_f_gw_in;
    ttui_id_t net_f_dns_lbl;
    ttui_id_t net_f_dns_in;
    ttui_id_t net_persist_chk;
    ttui_id_t net_apply_btn;

    /* Tab 5: KI (9 widgets) */
    ttui_id_t ai_route_lbl;
    ttui_id_t ai_local_btn;
    ttui_id_t ai_host_btn;
    ttui_id_t ai_persist_chk;
    ttui_id_t ai_apply_btn;
    ttui_id_t ai_engine_lbl;
    ttui_id_t ai_host_lbl;
    ttui_id_t ai_models_hdr_lbl;
    ttui_id_t ai_models_list;

    /* Tab 6: System (7 widgets) */
    ttui_id_t sys_ver_lbl;
    ttui_id_t sys_uptime_lbl;
    ttui_id_t sys_ram_lbl;
    ttui_id_t sys_fps_lbl;
    ttui_id_t sys_acpi_lbl;
    ttui_id_t sys_reboot_btn;
    ttui_id_t sys_poweroff_btn;

    /* Tab 7: Ueber (6 widgets) */
    ttui_id_t about_1_lbl;
    ttui_id_t about_2_lbl;
    ttui_id_t about_3_lbl;
    ttui_id_t about_4_lbl;
    ttui_id_t about_5_lbl;
    ttui_id_t about_6_lbl;

    /* Runtime state & large syscall buffers in .bss */
    int32_t             active_tab;
    ttos_desk_handoff_t handoff;
    char                handoff_name[32];

    ttos_sysconfig_t    cfg;
    ttos_fs_stats_t     fs_stats;
    int64_t             vault_state;

    ttos_sb_entry_t     sb_entries[MAX_SB_ENTRIES];
    size_t              sb_count;
    bool                sec_loaded;

    ttos_net_info_t     net_info;
    uint8_t             net_form_mode;
    bool                net_form_loaded;

    ttos_ai_info_t      ai_info;
    ttos_ai_model_t     ai_models[MAX_AI_MODELS];
    size_t              ai_model_count;
    ttos_ai_model_t     ai_models_tmp[MAX_AI_MODELS];
    bool                ai_models_loaded;
    uint32_t            ai_form_route;
    bool                ai_form_loaded;

    ttos_sysinfo_t      sys_info;
    ttos_wm_perf_t      wm_perf;
} g;

/* ---- Helpers ------------------------------------------------------------- */

static void notify_err(int64_t rc) {
    if (rc == TTOS_ERR_PERM) {
        ttos_desk_notify(TTOS_NOTIFY_WARN, "Abgelehnt");
    } else if (rc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(rc));
    }
}

static void format_caps_keywords(uint64_t mask, char* out, size_t cap) {
    if (!out || cap == 0) {
        return;
    }
    if (mask == 0) {
        strlcpy(out, "-", cap);
        return;
    }
    out[0] = '\0';
    size_t pos = 0;
    for (unsigned bit = 0; bit < 13u; ++bit) {
        if (!(mask & (1ULL << bit))) {
            continue;
        }
        const char* kw = CAP_NAMES[bit];
        size_t kwlen = strlen(kw);
        if (pos > 0) {
            if (pos + 1 >= cap) break;
            out[pos++] = ',';
        }
        if (pos + kwlen >= cap) {
            break;
        }
        memcpy(out + pos, kw, kwlen);
        pos += kwlen;
        out[pos] = '\0';
    }
    if (pos == 0) {
        strlcpy(out, "-", cap);
    }
}

static void format_unix_date(uint64_t unix_sec, char* out, size_t cap) {
    if (!out || cap == 0) {
        return;
    }
    if (unix_sec == 0) {
        strlcpy(out, "-", cap);
        return;
    }
    uint64_t z = (unix_sec / 86400ULL) + 719468ULL;
    uint64_t era = z / 146097ULL;
    uint64_t doe = z - era * 146097ULL;
    uint64_t yoe = (doe - doe / 1460ULL + doe / 36524ULL - doe / 146096ULL) / 365ULL;
    uint64_t y = yoe + era * 400ULL;
    uint64_t doy = doe - (365ULL * yoe + yoe / 4ULL - yoe / 100ULL);
    uint64_t mp = (5ULL * doy + 2ULL) / 153ULL;
    uint64_t d = doy - (153ULL * mp + 2ULL) / 5ULL + 1ULL;
    uint64_t m = (mp < 10ULL) ? (mp + 3ULL) : (mp - 9ULL);
    if (m <= 2ULL) {
        ++y;
    }
    snprintf(out, cap, "%04llu-%02llu-%02llu",
             (unsigned long long)y, (unsigned long long)m, (unsigned long long)d);
}

static void format_uptime(uint64_t ms, char* out, size_t cap) {
    uint64_t sec = ms / 1000ULL;
    uint64_t days = sec / 86400ULL;
    uint64_t hrs = (sec % 86400ULL) / 3600ULL;
    uint64_t mins = (sec % 3600ULL) / 60ULL;
    uint64_t rem_s = sec % 60ULL;
    if (days > 0) {
        snprintf(out, cap, "%llud %lluh %llum %llus",
                 (unsigned long long)days, (unsigned long long)hrs,
                 (unsigned long long)mins, (unsigned long long)rem_s);
    } else if (hrs > 0) {
        snprintf(out, cap, "%lluh %llum %llus",
                 (unsigned long long)hrs, (unsigned long long)mins,
                 (unsigned long long)rem_s);
    } else {
        snprintf(out, cap, "%llum %llus",
                 (unsigned long long)mins, (unsigned long long)rem_s);
    }
}

static void format_bytes(uint64_t bytes, char* out, size_t cap) {
    if (bytes < 1024ULL) {
        snprintf(out, cap, "%llu B", (unsigned long long)bytes);
    } else if (bytes < 1024ULL * 1024ULL) {
        snprintf(out, cap, "%llu KiB", (unsigned long long)(bytes / 1024ULL));
    } else {
        snprintf(out, cap, "%llu MiB", (unsigned long long)(bytes / (1024ULL * 1024ULL)));
    }
}

static void trim_spaces(char* s) {
    if (!s) return;
    size_t start = 0;
    while (s[start] == ' ' || s[start] == '\t') {
        ++start;
    }
    size_t len = strlen(s + start);
    while (len > 0 && (s[start + len - 1] == ' ' || s[start + len - 1] == '\t')) {
        --len;
    }
    if (start > 0) {
        memmove(s, s + start, len);
    }
    s[len] = '\0';
}

static bool parse_ip_prefix(const char* raw, uint8_t ip_out[4], uint8_t* prefix_out) {
    if (!raw || !ip_out || !prefix_out) {
        return false;
    }
    char buf[64];
    strlcpy(buf, raw, sizeof(buf));
    trim_spaces(buf);

    char* slash = strchr(buf, '/');
    if (!slash || strchr(slash + 1, '/') != NULL) {
        return false;
    }
    *slash = '\0';
    const char* pstr = slash + 1;
    if (pstr[0] == '\0') {
        return false;
    }

    if (ttos_net_parse_ipv4(buf, ip_out) != TTOS_OK) {
        return false;
    }
    if (ip_out[0] == 0 && ip_out[1] == 0 && ip_out[2] == 0 && ip_out[3] == 0) {
        return false;
    }

    uint32_t val = 0;
    for (size_t i = 0; pstr[i] != '\0'; ++i) {
        if (!isdigit((unsigned char)pstr[i])) {
            return false;
        }
        val = val * 10u + (uint32_t)(pstr[i] - '0');
        if (val > 30u) {
            return false;
        }
    }
    if (val < 1u || val > 30u) {
        return false;
    }
    *prefix_out = (uint8_t)val;
    return true;
}

static int32_t handoff_tab_index(const char* name) {
    if (!name) return -1;
    if (strcmp(name, "Darstellung") == 0) return TAB_DARSTELLUNG;
    if (strcmp(name, "Tastatur") == 0)    return TAB_TASTATUR;
    if (strcmp(name, "TTFS") == 0 || strcmp(name, "TTFS & Tresor") == 0) return TAB_TTFS;
    if (strcmp(name, "Sicherheit") == 0)  return TAB_SICHERHEIT;
    if (strcmp(name, "Netzwerk") == 0)    return TAB_NETZWERK;
    if (strcmp(name, "KI") == 0)          return TAB_KI;
    if (strcmp(name, "System") == 0)      return TAB_SYSTEM;
    if (strcmp(name, "Ueber") == 0)       return TAB_UEBER;
    return -1;
}

/* ---- Forward declarations ------------------------------------------------ */

static void refresh_active_tab(void);
static void refresh_security(bool show_toast);

/* ---- Tab 0: Darstellung (§7.30 Nr. 2) ------------------------------------ */

static void refresh_appearance(void) {
    memset(&g.cfg, 0, sizeof(g.cfg));
    if (ttos_cfg_get(&g.cfg) == TTOS_OK) {
        ttui_set_text(g.win, g.app_mode_lbl,
                      g.cfg.dark ? "Aktueller Modus: Dunkel (Dark)" : "Aktueller Modus: Hell (Light)");
    }
}

static void on_theme_light(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    int64_t rc = ttos_sys_config(TTOS_CFG_SET_THEME, 0, NULL, 0);
    if (rc < 0) {
        notify_err(rc);
        return;
    }
    ttui_set_text(g.win, g.app_mode_lbl, "Aktueller Modus: Hell (Light)");
    ttos_desk_notify(TTOS_NOTIFY_OK, "Design: Hell");
}

static void on_theme_dark(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    int64_t rc = ttos_sys_config(TTOS_CFG_SET_THEME, 1, NULL, 0);
    if (rc < 0) {
        notify_err(rc);
        return;
    }
    ttui_set_text(g.win, g.app_mode_lbl, "Aktueller Modus: Dunkel (Dark)");
    ttos_desk_notify(TTOS_NOTIFY_OK, "Design: Dunkel");
}

/* ---- Tab 1: Tastatur (§7.30 Nr. 3) --------------------------------------- */

static void refresh_keyboard(void) {
    memset(&g.cfg, 0, sizeof(g.cfg));
    if (ttos_cfg_get(&g.cfg) == TTOS_OK) {
        ttui_set_text(g.win, g.kbd_cur_lbl,
                      (g.cfg.kbd_layout == TTOS_KBD_US)
                          ? "Aktuell: US (QWERTY)"
                          : "Aktuell: Deutsch (QWERTZ)");
    }
}

static void on_kbd_de(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    int64_t rc = ttos_sys_config(TTOS_CFG_SET_KBD_LAYOUT, TTOS_KBD_DE, NULL, 0);
    if (rc < 0) {
        notify_err(rc);
        return;
    }
    refresh_keyboard();
    ttos_desk_notify(TTOS_NOTIFY_OK, "Tastatur: Deutsch (QWERTZ)");
}

static void on_kbd_us(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    int64_t rc = ttos_sys_config(TTOS_CFG_SET_KBD_LAYOUT, TTOS_KBD_US, NULL, 0);
    if (rc < 0) {
        notify_err(rc);
        return;
    }
    refresh_keyboard();
    ttos_desk_notify(TTOS_NOTIFY_OK, "Tastatur: US (QWERTY)");
}

/* ---- Tab 2: TTFS & Tresor (§7.30 Nr. 4) ---------------------------------- */

static void refresh_ttfs(void) {
    memset(&g.fs_stats, 0, sizeof(g.fs_stats));
    int64_t rc = ttos_fs_ctl(TTOS_FSCTL_STATS, &g.fs_stats, sizeof(g.fs_stats));

    char line[192];
    if (rc == TTOS_OK) {
        const char* mode_s = g.fs_stats.stealth_mode ? "stealth" : "normal";
        const char* state_s = g.fs_stats.unlocked ? "entsperrt" : "gesperrt";
        snprintf(line, sizeof(line), "TTFS Modus: %s (%s)", mode_s, state_s);
        ttui_set_text(g.win, g.ttfs_mode_lbl, line);

        snprintf(line, sizeof(line), "Bloecke: %llu/%llu belegt  |  Inodes: %llu/%llu",
                 (unsigned long long)g.fs_stats.used_blocks,
                 (unsigned long long)g.fs_stats.total_blocks,
                 (unsigned long long)g.fs_stats.used_inodes,
                 (unsigned long long)g.fs_stats.inode_count);
        ttui_set_text(g.win, g.ttfs_blocks_lbl, line);

        snprintf(line, sizeof(line),
                 "Verifizierte Lesezugriffe: %llu  |  Verschluesselte Schreibzugriffe: %llu",
                 (unsigned long long)g.fs_stats.verified_reads,
                 (unsigned long long)g.fs_stats.encrypted_writes);
        ttui_set_text(g.win, g.ttfs_aead_lbl, line);
    } else {
        snprintf(line, sizeof(line), "TTFS Status: %s", ttos_strerror(rc));
        ttui_set_text(g.win, g.ttfs_mode_lbl, line);
        ttui_set_text(g.win, g.ttfs_blocks_lbl, "Bloecke: -  |  Inodes: -");
        ttui_set_text(g.win, g.ttfs_aead_lbl,
                      "Verifizierte Lesezugriffe: -  |  Verschluesselte Schreibzugriffe: -");
    }

    bool stealth = (rc == TTOS_OK && g.fs_stats.stealth_mode != 0);
    bool unlocked = (rc == TTOS_OK && g.fs_stats.unlocked != 0);

    ttui_set_visible(g.win, g.ttfs_stealth_lbl, stealth);
    ttui_set_enabled(g.win, g.ttfs_lock_btn, !stealth && unlocked);
    ttui_set_enabled(g.win, g.ttfs_pw_btn, !stealth && unlocked);

    int64_t vst = ttos_fs_ctl(TTOS_FSCTL_VAULT_STATE, NULL, 0);
    g.vault_state = vst;

    if (vst == TTOS_ERR_LOCKED || !unlocked) {
        ttui_set_text(g.win, g.vault_state_lbl, "Tresor: TTFS gesperrt");
        ttui_set_text(g.win, g.vault_action_btn, "Entsperren");
        ttui_set_enabled(g.win, g.vault_action_btn, false);
        ttui_set_visible(g.win, g.vault_pw_btn, false);
        ttui_set_enabled(g.win, g.vault_pw_btn, false);
    } else if (vst == TTOS_VAULT_NONE) {
        ttui_set_text(g.win, g.vault_state_lbl, "Tresor: nicht eingerichtet");
        ttui_set_text(g.win, g.vault_action_btn, "Tresor einrichten...");
        ttui_set_enabled(g.win, g.vault_action_btn, true);
        ttui_set_visible(g.win, g.vault_pw_btn, false);
        ttui_set_enabled(g.win, g.vault_pw_btn, false);
    } else if (vst == TTOS_VAULT_LOCKED) {
        ttui_set_text(g.win, g.vault_state_lbl, "Tresor: gesperrt");
        ttui_set_text(g.win, g.vault_action_btn, "Entsperren");
        ttui_set_enabled(g.win, g.vault_action_btn, true);
        ttui_set_visible(g.win, g.vault_pw_btn, true);
        ttui_set_enabled(g.win, g.vault_pw_btn, true);
    } else if (vst == TTOS_VAULT_UNLOCKED) {
        ttui_set_text(g.win, g.vault_state_lbl, "Tresor: entsperrt");
        ttui_set_text(g.win, g.vault_action_btn, "Sperren");
        ttui_set_enabled(g.win, g.vault_action_btn, true);
        ttui_set_visible(g.win, g.vault_pw_btn, true);
        ttui_set_enabled(g.win, g.vault_pw_btn, true);
    } else {
        snprintf(line, sizeof(line), "Tresor: %s", ttos_strerror(vst));
        ttui_set_text(g.win, g.vault_state_lbl, line);
        ttui_set_enabled(g.win, g.vault_action_btn, false);
        ttui_set_visible(g.win, g.vault_pw_btn, false);
        ttui_set_enabled(g.win, g.vault_pw_btn, false);
    }
}

static void on_ttfs_lock_confirm(ttui_window_t* win, int32_t button, void* user) {
    (void)win; (void)user;
    if (button != 1) {
        return;
    }
    int64_t rc = ttos_sys_config(TTOS_CFG_TTFS_LOCK, 0, NULL, 0);
    if (rc < 0) {
        notify_err(rc);
        return;
    }
    refresh_ttfs();
}

static void on_ttfs_lock_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    const char* const btns[2] = { "Abbrechen", "Sperren" };
    ttui_confirm(g.win, "TTFS sperren", "TTFS-Volume jetzt sperren?",
                 btns, 2, on_ttfs_lock_confirm, NULL);
}

static void on_ttfs_pw_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    int64_t rc = ttos_sys_config(TTOS_CFG_TTFS_PASSWORD, 0, NULL, 0);
    if (rc < 0) {
        notify_err(rc);
    }
    refresh_ttfs();
}

static void on_vault_action_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    int64_t rc = TTOS_OK;
    if (g.vault_state == TTOS_VAULT_NONE) {
        rc = ttos_fs_ctl(TTOS_FSCTL_VAULT_SETUP, NULL, 0);
        if (rc == TTOS_OK) {
            ttos_desk_notify(TTOS_NOTIFY_OK, "Tresor eingerichtet");
        } else {
            notify_err(rc);
        }
    } else if (g.vault_state == TTOS_VAULT_LOCKED) {
        rc = ttos_fs_ctl(TTOS_FSCTL_VAULT_UNLOCK, NULL, 0);
        if (rc == TTOS_OK) {
            ttos_desk_notify(TTOS_NOTIFY_OK, "Tresor entsperrt");
        } else {
            notify_err(rc);
        }
    } else if (g.vault_state == TTOS_VAULT_UNLOCKED) {
        rc = ttos_fs_ctl(TTOS_FSCTL_VAULT_LOCK, NULL, 0);
        if (rc == TTOS_OK) {
            ttos_desk_notify(TTOS_NOTIFY_INFO, "Tresor gesperrt");
        } else {
            notify_err(rc);
        }
    }
    refresh_ttfs();
}

static void on_vault_pw_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    int64_t rc = ttos_sys_config(TTOS_CFG_VAULT_PASSWORD, 0, NULL, 0);
    if (rc < 0) {
        notify_err(rc);
    }
    refresh_ttfs();
}

/* ---- Tab 3: Sicherheit (§7.30 Nr. 5) ------------------------------------- */

static void update_sec_buttons(void) {
    int64_t sel = ttui_list_selected(g.win, g.sec_list);
    bool has_sel = (sel >= 0 && (size_t)sel < g.sb_count);
    ttui_set_enabled(g.win, g.sec_remove_btn, has_sel);
    ttui_set_enabled(g.win, g.sec_clear_btn, g.sb_count > 0);
}

static void refresh_security(bool show_toast) {
    g.sec_loaded = true;
    memset(g.sb_entries, 0, sizeof(g.sb_entries));
    int64_t n = ttos_sb_db_list(g.sb_entries, MAX_SB_ENTRIES);

    ttui_list_clear(g.win, g.sec_list);
    if (n == TTOS_ERR_LOCKED) {
        g.sb_count = 0;
        ttui_set_text(g.win, g.sec_status_lbl, "TTFS gesperrt");
        if (show_toast) {
            ttos_desk_notify(TTOS_NOTIFY_WARN, "TTFS gesperrt");
        }
        update_sec_buttons();
        return;
    }
    if (n < 0) {
        g.sb_count = 0;
        ttui_set_text(g.win, g.sec_status_lbl,
                      (n == TTOS_ERR_PERM) ? "Abgelehnt" : ttos_strerror(n));
        if (show_toast) {
            notify_err(n);
        }
        update_sec_buttons();
        return;
    }

    g.sb_count = (size_t)n;
    if (g.sb_count > MAX_SB_ENTRIES) {
        g.sb_count = MAX_SB_ENTRIES;
    }

    char st[64];
    snprintf(st, sizeof(st), "Eintraege: %zu", g.sb_count);
    ttui_set_text(g.win, g.sec_status_lbl, st);

    for (size_t i = 0; i < g.sb_count; ++i) {
        const ttos_sb_entry_t* e = &g.sb_entries[i];
        char allow_s[128], deny_s[128], date_s[24];
        format_caps_keywords(e->allow, allow_s, sizeof(allow_s));
        format_caps_keywords(e->deny, deny_s, sizeof(deny_s));
        format_unix_date(e->updated, date_s, sizeof(date_s));
        const char* app_s = e->app[0] ? e->app : "-";
        const char* cells[5] = { app_s, e->path, allow_s, deny_s, date_s };
        ttui_list_add_row(g.win, g.sec_list, cells, (int64_t)i);
    }
    if (g.sb_count > 0) {
        ttui_list_select(g.win, g.sec_list, 0);
    }
    update_sec_buttons();
}

static void refresh_security_tick(void) {
    /* Only poll TTFS lock status via sysinfo; never spam SB_DB_LIST on the 1s timer. */
    memset(&g.cfg, 0, sizeof(g.cfg));
    if (ttos_cfg_get(&g.cfg) == TTOS_OK && !g.cfg.ttfs_unlocked) {
        g.sb_count = 0;
        ttui_list_clear(g.win, g.sec_list);
        ttui_set_text(g.win, g.sec_status_lbl, "TTFS gesperrt");
        update_sec_buttons();
    }
}

static void on_sec_select(ttui_window_t* win, ttui_id_t id, int32_t row, void* user) {
    (void)win; (void)id; (void)row; (void)user;
    update_sec_buttons();
}

static void on_sec_refresh_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    refresh_security(true);
}

static void on_sec_remove_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    int64_t row = ttui_list_selected(g.win, g.sec_list);
    int64_t idx = -1;
    if (row < 0 || ttui_list_get_data(g.win, g.sec_list, (int32_t)row, &idx) != TTOS_OK) {
        return;
    }
    if (idx < 0 || (size_t)idx >= g.sb_count) {
        return;
    }
    int64_t rc = ttos_sb_db_remove(g.sb_entries[idx].path);
    if (rc < 0) {
        notify_err(rc);
        return;
    }
    ttos_desk_notify(TTOS_NOTIFY_INFO, "Eintrag entfernt");
    refresh_security(false);
}

static void on_sec_clear_confirm(ttui_window_t* win, int32_t button, void* user) {
    (void)win; (void)user;
    if (button != 1) {
        return;
    }
    int64_t rc = ttos_sb_db_remove(NULL);
    if (rc < 0) {
        notify_err(rc);
        return;
    }
    ttos_desk_notify(TTOS_NOTIFY_INFO, "Alle dauerhaften Rechte zurueckgesetzt");
    refresh_security(false);
}

static void on_sec_clear_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    const char* const btns[2] = { "Abbrechen", "Zuruecksetzen" };
    ttui_confirm(g.win, "Alle zuruecksetzen",
                 "Alle dauerhaften Berechtigungen entfernen?",
                 btns, 2, on_sec_clear_confirm, NULL);
}

/* ---- Tab 4: Netzwerk (§7.30 Nr. 6) --------------------------------------- */

static void update_net_form_mode_ui(void) {
    bool is_static = (g.net_form_mode == TTOS_IPCFG_STATIC);
    ttui_set_text(g.win, g.net_cfg_hdr_lbl,
                  is_static
                      ? "IPv4-Konfiguration (Auswahl: Statisch)"
                      : "IPv4-Konfiguration (Auswahl: DHCP)");
    ttui_set_enabled(g.win, g.net_f_ip_in, is_static);
    ttui_set_enabled(g.win, g.net_f_gw_in, is_static);
    ttui_set_enabled(g.win, g.net_f_dns_in, is_static);
}

static void load_net_form_from_cfg(void) {
    memset(&g.cfg, 0, sizeof(g.cfg));
    if (ttos_cfg_get(&g.cfg) != TTOS_OK) {
        return;
    }
    const ttos_ipcfg_t* c = &g.cfg.ipcfg;
    g.net_form_mode = (c->mode == TTOS_IPCFG_STATIC) ? TTOS_IPCFG_STATIC : TTOS_IPCFG_DHCP;
    ttui_set_value(g.win, g.net_persist_chk, c->persist ? 1 : 0);

    char ip_s[32], gw_s[24], dns_s[24];
    if (c->ip[0] || c->ip[1] || c->ip[2] || c->ip[3]) {
        char base[20];
        ttos_net_format_ipv4(c->ip, base, sizeof(base));
        snprintf(ip_s, sizeof(ip_s), "%s/%u", base, (unsigned)(c->prefix_len ? c->prefix_len : 24u));
    } else {
        strlcpy(ip_s, "10.0.2.16/24", sizeof(ip_s));
    }
    ttos_net_format_ipv4(c->gateway, gw_s, sizeof(gw_s));
    ttos_net_format_ipv4(c->dns, dns_s, sizeof(dns_s));

    ttui_set_text(g.win, g.net_f_ip_in, ip_s);
    ttui_set_text(g.win, g.net_f_gw_in, gw_s);
    ttui_set_text(g.win, g.net_f_dns_in, dns_s);
    g.net_form_loaded = true;
    update_net_form_mode_ui();
}

static void refresh_network(void) {
    if (!g.net_form_loaded) {
        load_net_form_from_cfg();
    }

    memset(&g.net_info, 0, sizeof(g.net_info));
    int64_t rc = ttos_net_info(&g.net_info);
    char line[192];

    if (rc == TTOS_OK) {
        const char* nic_s = g.net_info.nic[0] ? g.net_info.nic : "keine";
        const char* link_s = !g.net_info.present ? "keine Karte"
                           : (g.net_info.link_up ? "aktiv" : "getrennt");
        snprintf(line, sizeof(line), "NIC: %s  |  Link: %s  |  Verbindungen: %u",
                 nic_s, link_s, (unsigned)g.net_info.active_conns);
        ttui_set_text(g.win, g.net_nic_lbl, line);

        char ip_s[24], gw_s[24], dns_s[24];
        ttos_net_format_ipv4(g.net_info.ip, ip_s, sizeof(ip_s));
        ttos_net_format_ipv4(g.net_info.gateway, gw_s, sizeof(gw_s));
        ttos_net_format_ipv4(g.net_info.dns, dns_s, sizeof(dns_s));

        const char* dhcp_s = "Aus";
        if (g.net_info.dhcp_state == TTOS_NET_DHCP_RUNNING) dhcp_s = "Laeuft";
        else if (g.net_info.dhcp_state == TTOS_NET_DHCP_BOUND) dhcp_s = "DHCP";
        else if (g.net_info.dhcp_state == TTOS_NET_DHCP_STATIC) dhcp_s = "Statisch";

        if (g.net_info.configured) {
            snprintf(line, sizeof(line), "IP/Praefix: %s/%u  |  Modus: %s",
                     ip_s, (unsigned)g.net_info.prefix_len, dhcp_s);
        } else {
            snprintf(line, sizeof(line), "IP/Praefix: nicht konfiguriert  |  Modus: %s", dhcp_s);
        }
        ttui_set_text(g.win, g.net_ip_lbl, line);

        snprintf(line, sizeof(line), "Gateway: %s  |  DNS: %s", gw_s, dns_s);
        ttui_set_text(g.win, g.net_gw_lbl, line);

        bool ks = (g.net_info.killswitch != 0);
        ttui_set_text(g.win, g.net_ks_lbl,
                      ks ? "Kill-Switch: AN (Netzwerk gekappt)" : "Kill-Switch: AUS");
        ttui_set_text(g.win, g.net_ks_btn,
                      ks ? "Kill-Switch aus" : "Kill-Switch an");
    } else {
        snprintf(line, sizeof(line), "Netzwerk: %s", ttos_strerror(rc));
        ttui_set_text(g.win, g.net_nic_lbl, line);
    }
}

static void on_net_ks_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    int64_t next_on = (g.net_info.killswitch != 0) ? 0 : 1;
    int64_t rc = ttos_net_admin(TTOS_NETADM_KILLSWITCH, next_on, NULL, 0);
    if (rc < 0) {
        notify_err(rc);
        return;
    }
    ttos_desk_notify(next_on ? TTOS_NOTIFY_WARN : TTOS_NOTIFY_OK,
                     next_on ? "Kill-Switch eingeschaltet" : "Kill-Switch ausgeschaltet");
    refresh_network();
}

static void on_net_dhcp_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    g.net_form_mode = TTOS_IPCFG_DHCP;
    update_net_form_mode_ui();
}

static void on_net_static_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    g.net_form_mode = TTOS_IPCFG_STATIC;
    update_net_form_mode_ui();
}

static void on_net_apply_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    ttos_ipcfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.mode = g.net_form_mode;
    cfg.persist = (ttui_get_value(g.win, g.net_persist_chk) > 0) ? 1u : 0u;

    if (cfg.mode == TTOS_IPCFG_STATIC) {
        char ip_buf[64], gw_buf[64], dns_buf[64];
        ttui_get_text(g.win, g.net_f_ip_in, ip_buf, sizeof(ip_buf));
        ttui_get_text(g.win, g.net_f_gw_in, gw_buf, sizeof(gw_buf));
        ttui_get_text(g.win, g.net_f_dns_in, dns_buf, sizeof(dns_buf));
        trim_spaces(gw_buf);
        trim_spaces(dns_buf);

        if (!parse_ip_prefix(ip_buf, cfg.ip, &cfg.prefix_len)) {
            ttos_desk_notify(TTOS_NOTIFY_WARN, "Ungueltige Eingabe");
            return;
        }
        if (gw_buf[0] != '\0' && ttos_net_parse_ipv4(gw_buf, cfg.gateway) != TTOS_OK) {
            ttos_desk_notify(TTOS_NOTIFY_WARN, "Ungueltige Eingabe");
            return;
        }
        if (dns_buf[0] != '\0' && ttos_net_parse_ipv4(dns_buf, cfg.dns) != TTOS_OK) {
            ttos_desk_notify(TTOS_NOTIFY_WARN, "Ungueltige Eingabe");
            return;
        }
    }

    int64_t rc = ttos_sys_config(TTOS_CFG_SET_IPCFG, 0, &cfg, sizeof(cfg));
    if (rc < 0) {
        notify_err(rc);
        return;
    }
    ttos_desk_notify(TTOS_NOTIFY_OK, "IPv4-Konfiguration uebernommen");
    load_net_form_from_cfg();
    refresh_network();
}

/* ---- Tab 5: KI (§7.30 Nr. 7) --------------------------------------------- */

static void update_ai_route_label(void) {
    const char* cur_route = (g.ai_info.route == TTOS_AI_ROUTE_HOST) ? "Host-Bridge" : "Lokal";
    const char* src_s = "Standard";
    if (g.ai_info.route_source == TTOS_AI_SRC_USER) {
        src_s = "Benutzer";
    } else if (g.ai_info.route_source == TTOS_AI_SRC_DB) {
        src_s = "gespeichert";
    }
    const char* sel_s = (g.ai_form_route == TTOS_AI_ROUTE_HOST) ? "Host-Bridge" : "Lokal";
    char line[192];
    snprintf(line, sizeof(line), "Route: %s (Quelle: %s)  |  Auswahl: %s",
             cur_route, src_s, sel_s);
    ttui_set_text(g.win, g.ai_route_lbl, line);
}

static void load_ai_form_from_info(void) {
    memset(&g.ai_info, 0, sizeof(g.ai_info));
    if (ttos_ai_info(&g.ai_info) == TTOS_OK) {
        g.ai_form_route = (g.ai_info.route == TTOS_AI_ROUTE_HOST)
                              ? TTOS_AI_ROUTE_HOST
                              : TTOS_AI_ROUTE_LOCAL;
        ttui_set_value(g.win, g.ai_persist_chk, g.ai_info.route_saved ? 1 : 0);
        g.ai_form_loaded = true;
    }
}

static void refresh_ai(void) {
    if (!g.ai_form_loaded) {
        load_ai_form_from_info();
    }

    memset(&g.ai_info, 0, sizeof(g.ai_info));
    int64_t rc = ttos_ai_info(&g.ai_info);
    char line[192];

    if (rc == TTOS_OK) {
        update_ai_route_label();

        const char* eng_s = "aus";
        if (g.ai_info.local_state == TTOS_AI_LOCAL_IDLE) eng_s = "bereit (bei Bedarf)";
        else if (g.ai_info.local_state == TTOS_AI_LOCAL_STARTING) eng_s = "startet...";
        else if (g.ai_info.local_state == TTOS_AI_LOCAL_READY) eng_s = "bereit";
        else if (g.ai_info.local_state == TTOS_AI_LOCAL_BUSY) eng_s = "laeuft";

        const char* mod_s = g.ai_info.local_model[0] ? g.ai_info.local_model : "-";
        snprintf(line, sizeof(line), "Engine: %s  |  Modell: %s  |  %u.%u tok/s",
                 eng_s, mod_s,
                 (unsigned)(g.ai_info.local_tok_s_x10 / 10u),
                 (unsigned)(g.ai_info.local_tok_s_x10 % 10u));
        ttui_set_text(g.win, g.ai_engine_lbl, line);

        if (g.ai_info.host_state == 2u) {
            snprintf(line, sizeof(line), "Host-Bridge: verbunden (%s)",
                     g.ai_info.host_model[0] ? g.ai_info.host_model : "-");
        } else if (g.ai_info.host_state == 1u) {
            strlcpy(line, "Host-Bridge: wartet", sizeof(line));
        } else if (g.ai_info.host_state == 3u) {
            strlcpy(line, "Host-Bridge: gesperrt (Kill-Switch)", sizeof(line));
        } else {
            strlcpy(line, "Host-Bridge: nicht verbunden", sizeof(line));
        }
        ttui_set_text(g.win, g.ai_host_lbl, line);
    }

    memset(g.ai_models_tmp, 0, sizeof(g.ai_models_tmp));
    int64_t mcnt = ttos_sys_config(TTOS_CFG_AI_MODELS, 0,
                                   g.ai_models_tmp, sizeof(g.ai_models_tmp));
    size_t new_cnt = (mcnt > 0) ? (size_t)mcnt : 0u;
    if (new_cnt > MAX_AI_MODELS) {
        new_cnt = MAX_AI_MODELS;
    }

    bool changed = !g.ai_models_loaded || (new_cnt != g.ai_model_count);
    if (!changed && new_cnt > 0) {
        if (memcmp(g.ai_models, g.ai_models_tmp, new_cnt * sizeof(ttos_ai_model_t)) != 0) {
            changed = true;
        }
    }

    if (changed) {
        g.ai_models_loaded = true;
        g.ai_model_count = new_cnt;
        if (new_cnt > 0) {
            memcpy(g.ai_models, g.ai_models_tmp, new_cnt * sizeof(ttos_ai_model_t));
        }
        ttui_list_clear(g.win, g.ai_models_list);
        for (size_t i = 0; i < g.ai_model_count; ++i) {
            const ttos_ai_model_t* m = &g.ai_models[i];
            char sz_s[32];
            snprintf(sz_s, sizeof(sz_s), "%u KiB", (unsigned)m->size_kib);

            bool is_def = (m->flags & TTOS_AI_MODEL_F_DEFAULT) != 0;
            bool is_ld = (m->flags & TTOS_AI_MODEL_F_LOADED) != 0;
            const char* st_s = "-";
            if (is_def && is_ld) st_s = "Standard, geladen";
            else if (is_def) st_s = "Standard";
            else if (is_ld) st_s = "geladen";

            const char* cells[3] = { m->name, sz_s, st_s };
            ttui_list_add_row(g.win, g.ai_models_list, cells, (int64_t)i);
        }
    }
}

static void on_ai_local_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    g.ai_form_route = TTOS_AI_ROUTE_LOCAL;
    update_ai_route_label();
}

static void on_ai_host_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    g.ai_form_route = TTOS_AI_ROUTE_HOST;
    update_ai_route_label();
}

static void on_ai_apply_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    int64_t arg = (int64_t)g.ai_form_route;
    if (ttui_get_value(g.win, g.ai_persist_chk) > 0) {
        arg |= TTOS_CFG_PERSIST;
    }
    int64_t rc = ttos_sys_config(TTOS_CFG_SET_AI_ROUTE, arg, NULL, 0);
    if (rc < 0) {
        notify_err(rc);
        return;
    }
    ttos_desk_notify(TTOS_NOTIFY_OK,
                     (g.ai_form_route == TTOS_AI_ROUTE_HOST)
                         ? "KI-Route: Host-Bridge"
                         : "KI-Route: Lokal");
    load_ai_form_from_info();
    refresh_ai();
}

/* ---- Tab 6: System (§7.30 Nr. 8) ----------------------------------------- */

static void refresh_system(void) {
    memset(&g.cfg, 0, sizeof(g.cfg));
    memset(&g.sys_info, 0, sizeof(g.sys_info));
    memset(&g.wm_perf, 0, sizeof(g.wm_perf));

    int64_t crc = ttos_cfg_get(&g.cfg);
    int64_t src = ttos_sysinfo(&g.sys_info);
    int64_t prc = ttos_desk_perf(&g.wm_perf);

    char line[192];
    if (crc == TTOS_OK) {
        snprintf(line, sizeof(line), "TTOS %s (%s), Spec Rev %u",
                 g.cfg.version[0] ? g.cfg.version : "1.0.0",
                 g.cfg.release ? "release" : "dev",
                 (unsigned)g.cfg.spec_rev);
        ttui_set_text(g.win, g.sys_ver_lbl, line);

        ttui_set_text(g.win, g.sys_acpi_lbl,
                      g.cfg.acpi ? "ACPI: verfuegbar" : "ACPI: nicht verfuegbar");
    }

    if (src == TTOS_OK) {
        char up_s[48];
        format_uptime(g.sys_info.uptime_ms, up_s, sizeof(up_s));
        snprintf(line, sizeof(line), "Laufzeit: %s", up_s);
        ttui_set_text(g.win, g.sys_uptime_lbl, line);

        char ru[24], rt[24], hu[24], ht[24];
        format_bytes(g.sys_info.mem_used, ru, sizeof(ru));
        format_bytes(g.sys_info.mem_total, rt, sizeof(rt));
        format_bytes(g.sys_info.heap_used, hu, sizeof(hu));
        format_bytes(g.sys_info.heap_total, ht, sizeof(ht));
        snprintf(line, sizeof(line), "RAM: %s / %s  |  Heap: %s / %s", ru, rt, hu, ht);
        ttui_set_text(g.win, g.sys_ram_lbl, line);
    }

    if (prc == TTOS_OK) {
        uint32_t avg_t = (g.wm_perf.frame_us_avg + 50u) / 100u;
        uint32_t max_t = (g.wm_perf.frame_us_max + 50u) / 100u;
        snprintf(line, sizeof(line), "Desktop: %u FPS, Frame %u.%u ms (max %u.%u ms)",
                 (unsigned)g.wm_perf.fps,
                 (unsigned)(avg_t / 10u), (unsigned)(avg_t % 10u),
                 (unsigned)(max_t / 10u), (unsigned)(max_t % 10u));
        ttui_set_text(g.win, g.sys_fps_lbl, line);
    }
}

static void on_reboot_confirm(ttui_window_t* win, int32_t button, void* user) {
    (void)win; (void)user;
    if (button != 1) {
        return;
    }
    int64_t rc = ttos_power(TTOS_POWER_REBOOT);
    if (rc < 0) {
        notify_err(rc);
    }
}

static void on_poweroff_confirm(ttui_window_t* win, int32_t button, void* user) {
    (void)win; (void)user;
    if (button != 1) {
        return;
    }
    int64_t rc = ttos_power(TTOS_POWER_OFF);
    if (rc < 0) {
        notify_err(rc);
    }
}

static void on_sys_reboot_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    const char* const btns[2] = { "Abbrechen", "Neu starten" };
    ttui_confirm(g.win, "Neu starten", "System jetzt neu starten?",
                 btns, 2, on_reboot_confirm, NULL);
}

static void on_sys_poweroff_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    const char* const btns[2] = { "Abbrechen", "Ausschalten" };
    ttui_confirm(g.win, "Ausschalten", "System jetzt ausschalten?",
                 btns, 2, on_poweroff_confirm, NULL);
}

/* ---- Tab Dispatch, Timer & Handoff --------------------------------------- */

static void refresh_active_tab(void) {
    switch (g.active_tab) {
        case TAB_DARSTELLUNG: refresh_appearance(); break;
        case TAB_TASTATUR:    refresh_keyboard();   break;
        case TAB_TTFS:        refresh_ttfs();       break;
        case TAB_SICHERHEIT:  refresh_security_tick(); break;
        case TAB_NETZWERK:    refresh_network();    break;
        case TAB_KI:          refresh_ai();         break;
        case TAB_SYSTEM:      refresh_system();     break;
        case TAB_UEBER:       break;
        default:              break;
    }
}

static void on_tab_activated(int32_t idx) {
    if (idx < 0 || idx >= TAB_COUNT) {
        return;
    }
    g.active_tab = idx;
    if (idx == TAB_SICHERHEIT) {
        if (!g.sec_loaded) {
            refresh_security(false);
        } else {
            refresh_security_tick();
        }
    } else {
        refresh_active_tab();
    }
}

static void on_tab_change(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    int64_t val = ttui_get_value(g.win, g.tabs);
    if (val >= 0 && val < TAB_COUNT) {
        on_tab_activated((int32_t)val);
    }
}

static void on_timer(ttui_window_t* win, int64_t timer_id, void* user) {
    (void)win; (void)timer_id; (void)user;
    refresh_active_tab();
}

static bool on_close(ttui_window_t* win, void* user) {
    (void)win; (void)user;
    return true;
}

static void check_handoff(void) {
    memset(&g.handoff, 0, sizeof(g.handoff));
    int64_t rc = ttos_desk_take_handoff(&g.handoff);
    if (rc != 1) {
        return;
    }
    if (g.handoff.kind != TTOS_HANDOFF_SETTINGS_TAB) {
        return;
    }
    size_t n = g.handoff.text_len;
    if (n >= sizeof(g.handoff_name)) {
        n = sizeof(g.handoff_name) - 1;
    }
    memcpy(g.handoff_name, g.handoff.text, n);
    g.handoff_name[n] = '\0';

    int32_t idx = handoff_tab_index(g.handoff_name);
    if (idx >= 0) {
        ttui_set_value(g.win, g.tabs, idx);
        on_tab_activated(idx);
        char msg[80];
        snprintf(msg, sizeof(msg), "[tt_settings] tab=%s", g.handoff_name);
        ttos_log(msg);
    }
}

/* ---- Widget Builders (63 widgets total <= TTUI_MAX_WIDGETS 64) ----------- */

static bool build_ui(void) {
    g.tabs = ttui_add_tabs(g.win, 8, 8, 744, 504, TAB_LABELS, TAB_COUNT, on_tab_change, NULL);
    if (g.tabs < 0) return false;
    ttui_set_anchor(g.win, g.tabs,
                    TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);

    /* Tab 0: Darstellung */
    g.app_mode_lbl  = ttui_add_label(g.win, "Aktueller Modus: -", 16, 16);
    g.app_light_btn = ttui_add_button(g.win, "Hell", 16, 50, 120, on_theme_light, NULL);
    g.app_dark_btn  = ttui_add_button(g.win, "Dunkel", 148, 50, 120, on_theme_dark, NULL);
    g.app_hint_lbl  = ttui_add_label(g.win, "Tastenkuerzel: F2 wechselt jederzeit zwischen Hell und Dunkel.", 16, 98);
    if (g.app_mode_lbl < 0 || g.app_light_btn < 0 || g.app_dark_btn < 0 || g.app_hint_lbl < 0) return false;
    ttui_set_parent(g.win, g.app_mode_lbl,  g.tabs, TAB_DARSTELLUNG);
    ttui_set_parent(g.win, g.app_light_btn, g.tabs, TAB_DARSTELLUNG);
    ttui_set_parent(g.win, g.app_dark_btn,  g.tabs, TAB_DARSTELLUNG);
    ttui_set_parent(g.win, g.app_hint_lbl,  g.tabs, TAB_DARSTELLUNG);

    /* Tab 1: Tastatur */
    g.kbd_cur_lbl   = ttui_add_label(g.win, "Aktuell: Deutsch (QWERTZ)", 16, 16);
    g.kbd_de_btn    = ttui_add_button(g.win, "Deutsch", 16, 50, 130, on_kbd_de, NULL);
    g.kbd_us_btn    = ttui_add_button(g.win, "US", 158, 50, 130, on_kbd_us, NULL);
    g.kbd_hint1_lbl = ttui_add_label(g.win, "Umlaute direkt, Euro mit AltGr+E", 16, 98);
    g.kbd_hint2_lbl = ttui_add_label(g.win, "AltGr+Q=@  AltGr+7={  AltGr+8=[  AltGr+9=]  AltGr+0=}  AltGr+sz=\\  AltGr+<=|", 16, 126);
    if (g.kbd_cur_lbl < 0 || g.kbd_de_btn < 0 || g.kbd_us_btn < 0 ||
        g.kbd_hint1_lbl < 0 || g.kbd_hint2_lbl < 0) return false;
    ttui_set_parent(g.win, g.kbd_cur_lbl,   g.tabs, TAB_TASTATUR);
    ttui_set_parent(g.win, g.kbd_de_btn,    g.tabs, TAB_TASTATUR);
    ttui_set_parent(g.win, g.kbd_us_btn,    g.tabs, TAB_TASTATUR);
    ttui_set_parent(g.win, g.kbd_hint1_lbl, g.tabs, TAB_TASTATUR);
    ttui_set_parent(g.win, g.kbd_hint2_lbl, g.tabs, TAB_TASTATUR);

    /* Tab 2: TTFS & Tresor */
    g.ttfs_mode_lbl    = ttui_add_label(g.win, "TTFS Modus: -", 16, 16);
    g.ttfs_blocks_lbl  = ttui_add_label(g.win, "Bloecke: -  |  Inodes: -", 16, 44);
    g.ttfs_aead_lbl    = ttui_add_label(g.win, "Verifizierte Lesezugriffe: -  |  Verschluesselte Schreibzugriffe: -", 16, 70);
    g.ttfs_lock_btn    = ttui_add_button(g.win, "TTFS sperren", 16, 104, 150, on_ttfs_lock_click, NULL);
    g.ttfs_pw_btn      = ttui_add_button(g.win, "TTFS-Passwort aendern...", 178, 104, 230, on_ttfs_pw_click, NULL);
    g.ttfs_stealth_lbl = ttui_add_label(g.win, "Stealth: kein Passwort", 16, 142);
    g.vault_state_lbl  = ttui_add_label(g.win, "Tresor: -", 16, 184);
    g.vault_action_btn = ttui_add_button(g.win, "Tresor einrichten...", 16, 218, 210, on_vault_action_click, NULL);
    g.vault_pw_btn     = ttui_add_button(g.win, "Tresor-Passwort aendern...", 238, 218, 240, on_vault_pw_click, NULL);
    if (g.ttfs_mode_lbl < 0 || g.ttfs_blocks_lbl < 0 || g.ttfs_aead_lbl < 0 ||
        g.ttfs_lock_btn < 0 || g.ttfs_pw_btn < 0 || g.ttfs_stealth_lbl < 0 ||
        g.vault_state_lbl < 0 || g.vault_action_btn < 0 || g.vault_pw_btn < 0) return false;
    ttui_set_parent(g.win, g.ttfs_mode_lbl,    g.tabs, TAB_TTFS);
    ttui_set_parent(g.win, g.ttfs_blocks_lbl,  g.tabs, TAB_TTFS);
    ttui_set_parent(g.win, g.ttfs_aead_lbl,    g.tabs, TAB_TTFS);
    ttui_set_parent(g.win, g.ttfs_lock_btn,    g.tabs, TAB_TTFS);
    ttui_set_parent(g.win, g.ttfs_pw_btn,      g.tabs, TAB_TTFS);
    ttui_set_parent(g.win, g.ttfs_stealth_lbl, g.tabs, TAB_TTFS);
    ttui_set_parent(g.win, g.vault_state_lbl,  g.tabs, TAB_TTFS);
    ttui_set_parent(g.win, g.vault_action_btn, g.tabs, TAB_TTFS);
    ttui_set_parent(g.win, g.vault_pw_btn,     g.tabs, TAB_TTFS);
    ttui_set_visible(g.win, g.ttfs_stealth_lbl, false);

    /* Tab 3: Sicherheit */
    g.sec_refresh_btn = ttui_add_button(g.win, "Aktualisieren", 16, 12, 130, on_sec_refresh_click, NULL);
    g.sec_remove_btn  = ttui_add_button(g.win, "Entfernen", 156, 12, 110, on_sec_remove_click, NULL);
    g.sec_clear_btn   = ttui_add_button(g.win, "Alle zuruecksetzen", 276, 12, 170, on_sec_clear_click, NULL);
    g.sec_status_lbl  = ttui_add_label(g.win, "Eintraege: 0", 458, 18);
    g.sec_list        = ttui_add_list(g.win, 16, 50, 710, 380, on_sec_select, NULL, NULL);
    g.sec_hint_lbl    = ttui_add_label(g.win, "Aenderungen gelten fuer neu gestartete Programme.", 16, 442);
    if (g.sec_refresh_btn < 0 || g.sec_remove_btn < 0 || g.sec_clear_btn < 0 ||
        g.sec_status_lbl < 0 || g.sec_list < 0 || g.sec_hint_lbl < 0) return false;
    ttui_set_parent(g.win, g.sec_refresh_btn, g.tabs, TAB_SICHERHEIT);
    ttui_set_parent(g.win, g.sec_remove_btn,  g.tabs, TAB_SICHERHEIT);
    ttui_set_parent(g.win, g.sec_clear_btn,   g.tabs, TAB_SICHERHEIT);
    ttui_set_parent(g.win, g.sec_status_lbl,  g.tabs, TAB_SICHERHEIT);
    ttui_set_parent(g.win, g.sec_list,        g.tabs, TAB_SICHERHEIT);
    ttui_set_parent(g.win, g.sec_hint_lbl,    g.tabs, TAB_SICHERHEIT);
    ttui_set_anchor(g.win, g.sec_list,
                    TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);
    ttui_set_anchor(g.win, g.sec_hint_lbl, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_BOTTOM);
    const char* const sec_cols[5] = { "App", "Pfad", "Erlaubt", "Verweigert", "Geaendert" };
    const int32_t sec_widths[5] = { 100, 190, 150, 140, 110 };
    ttui_list_set_columns(g.win, g.sec_list, sec_cols, sec_widths, 5);
    ttui_set_enabled(g.win, g.sec_remove_btn, false);
    ttui_set_enabled(g.win, g.sec_clear_btn, false);

    /* Tab 4: Netzwerk */
    g.net_nic_lbl     = ttui_add_label(g.win, "NIC: -", 16, 14);
    g.net_ip_lbl      = ttui_add_label(g.win, "IP/Praefix: -", 16, 40);
    g.net_gw_lbl      = ttui_add_label(g.win, "Gateway: -  |  DNS: -", 16, 66);
    g.net_ks_lbl      = ttui_add_label(g.win, "Kill-Switch: AUS", 16, 104);
    g.net_ks_btn      = ttui_add_button(g.win, "Kill-Switch an", 320, 98, 170, on_net_ks_click, NULL);
    g.net_cfg_hdr_lbl = ttui_add_label(g.win, "IPv4-Konfiguration (Auswahl: DHCP)", 16, 144);
    g.net_dhcp_btn    = ttui_add_button(g.win, "DHCP", 16, 174, 110, on_net_dhcp_click, NULL);
    g.net_static_btn  = ttui_add_button(g.win, "Statisch", 136, 174, 110, on_net_static_click, NULL);
    g.net_f_ip_lbl    = ttui_add_label(g.win, "IP/Praefix:", 16, 220);
    g.net_f_ip_in     = ttui_add_input(g.win, "10.0.2.16/24", 136, 214, 260, NULL, NULL);
    g.net_f_gw_lbl    = ttui_add_label(g.win, "Gateway:", 16, 256);
    g.net_f_gw_in     = ttui_add_input(g.win, "10.0.2.2", 136, 250, 260, NULL, NULL);
    g.net_f_dns_lbl   = ttui_add_label(g.win, "DNS:", 16, 292);
    g.net_f_dns_in    = ttui_add_input(g.win, "10.0.2.3", 136, 286, 260, NULL, NULL);
    g.net_persist_chk = ttui_add_checkbox(g.win, "dauerhaft speichern", 136, 326, NULL, NULL);
    g.net_apply_btn   = ttui_add_button(g.win, "Uebernehmen", 136, 364, 150, on_net_apply_click, NULL);
    if (g.net_nic_lbl < 0 || g.net_ip_lbl < 0 || g.net_gw_lbl < 0 || g.net_ks_lbl < 0 ||
        g.net_ks_btn < 0 || g.net_cfg_hdr_lbl < 0 || g.net_dhcp_btn < 0 || g.net_static_btn < 0 ||
        g.net_f_ip_lbl < 0 || g.net_f_ip_in < 0 || g.net_f_gw_lbl < 0 || g.net_f_gw_in < 0 ||
        g.net_f_dns_lbl < 0 || g.net_f_dns_in < 0 || g.net_persist_chk < 0 || g.net_apply_btn < 0) {
        return false;
    }
    ttui_set_parent(g.win, g.net_nic_lbl,     g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_ip_lbl,      g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_gw_lbl,      g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_ks_lbl,      g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_ks_btn,      g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_cfg_hdr_lbl, g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_dhcp_btn,    g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_static_btn,  g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_f_ip_lbl,    g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_f_ip_in,     g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_f_gw_lbl,    g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_f_gw_in,     g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_f_dns_lbl,   g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_f_dns_in,    g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_persist_chk, g.tabs, TAB_NETZWERK);
    ttui_set_parent(g.win, g.net_apply_btn,   g.tabs, TAB_NETZWERK);

    /* Tab 5: KI */
    g.ai_route_lbl      = ttui_add_label(g.win, "Route: Lokal (Quelle: Standard)", 16, 14);
    g.ai_local_btn      = ttui_add_button(g.win, "Lokal", 16, 44, 120, on_ai_local_click, NULL);
    g.ai_host_btn       = ttui_add_button(g.win, "Host-Bridge", 146, 44, 140, on_ai_host_click, NULL);
    g.ai_persist_chk    = ttui_add_checkbox(g.win, "dauerhaft speichern", 300, 44, NULL, NULL);
    g.ai_apply_btn      = ttui_add_button(g.win, "Uebernehmen", 540, 44, 140, on_ai_apply_click, NULL);
    g.ai_engine_lbl     = ttui_add_label(g.win, "Engine: -", 16, 88);
    g.ai_host_lbl       = ttui_add_label(g.win, "Host-Bridge: -", 16, 114);
    g.ai_models_hdr_lbl = ttui_add_label(g.win, "Lokale Modelle (/models):", 16, 148);
    g.ai_models_list    = ttui_add_list(g.win, 16, 174, 710, 282, NULL, NULL, NULL);
    if (g.ai_route_lbl < 0 || g.ai_local_btn < 0 || g.ai_host_btn < 0 ||
        g.ai_persist_chk < 0 || g.ai_apply_btn < 0 || g.ai_engine_lbl < 0 ||
        g.ai_host_lbl < 0 || g.ai_models_hdr_lbl < 0 || g.ai_models_list < 0) return false;
    ttui_set_parent(g.win, g.ai_route_lbl,      g.tabs, TAB_KI);
    ttui_set_parent(g.win, g.ai_local_btn,      g.tabs, TAB_KI);
    ttui_set_parent(g.win, g.ai_host_btn,       g.tabs, TAB_KI);
    ttui_set_parent(g.win, g.ai_persist_chk,    g.tabs, TAB_KI);
    ttui_set_parent(g.win, g.ai_apply_btn,      g.tabs, TAB_KI);
    ttui_set_parent(g.win, g.ai_engine_lbl,     g.tabs, TAB_KI);
    ttui_set_parent(g.win, g.ai_host_lbl,       g.tabs, TAB_KI);
    ttui_set_parent(g.win, g.ai_models_hdr_lbl, g.tabs, TAB_KI);
    ttui_set_parent(g.win, g.ai_models_list,    g.tabs, TAB_KI);
    ttui_set_anchor(g.win, g.ai_models_list,
                    TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);
    const char* const ai_cols[3] = { "Name", "Groesse", "Status" };
    const int32_t ai_widths[3] = { 260, 140, 280 };
    ttui_list_set_columns(g.win, g.ai_models_list, ai_cols, ai_widths, 3);

    /* Tab 6: System */
    g.sys_ver_lbl      = ttui_add_label(g.win, "TTOS 1.0.0", 16, 16);
    g.sys_uptime_lbl   = ttui_add_label(g.win, "Laufzeit: -", 16, 46);
    g.sys_ram_lbl      = ttui_add_label(g.win, "RAM: -", 16, 76);
    g.sys_fps_lbl      = ttui_add_label(g.win, "Desktop: -", 16, 106);
    g.sys_acpi_lbl     = ttui_add_label(g.win, "ACPI: -", 16, 136);
    g.sys_reboot_btn   = ttui_add_button(g.win, "Neu starten", 16, 184, 150, on_sys_reboot_click, NULL);
    g.sys_poweroff_btn = ttui_add_button(g.win, "Ausschalten", 180, 184, 150, on_sys_poweroff_click, NULL);
    if (g.sys_ver_lbl < 0 || g.sys_uptime_lbl < 0 || g.sys_ram_lbl < 0 ||
        g.sys_fps_lbl < 0 || g.sys_acpi_lbl < 0 || g.sys_reboot_btn < 0 ||
        g.sys_poweroff_btn < 0) return false;
    ttui_set_parent(g.win, g.sys_ver_lbl,      g.tabs, TAB_SYSTEM);
    ttui_set_parent(g.win, g.sys_uptime_lbl,   g.tabs, TAB_SYSTEM);
    ttui_set_parent(g.win, g.sys_ram_lbl,      g.tabs, TAB_SYSTEM);
    ttui_set_parent(g.win, g.sys_fps_lbl,      g.tabs, TAB_SYSTEM);
    ttui_set_parent(g.win, g.sys_acpi_lbl,     g.tabs, TAB_SYSTEM);
    ttui_set_parent(g.win, g.sys_reboot_btn,   g.tabs, TAB_SYSTEM);
    ttui_set_parent(g.win, g.sys_poweroff_btn, g.tabs, TAB_SYSTEM);

    /* Tab 7: Ueber */
    g.about_1_lbl = ttui_add_label(g.win, "TTOS 1.0", 16, 16);
    g.about_2_lbl = ttui_add_label(g.win, "MicroPython 1.24.1", 16, 46);
    g.about_3_lbl = ttui_add_label(g.win, "QuickJS 2025-04-26", 16, 74);
    g.about_4_lbl = ttui_add_label(g.win, "llama2.c 350e04f", 16, 102);
    g.about_5_lbl = ttui_add_label(g.win, "Font: UTF-8 (Latin-1)", 16, 130);
    g.about_6_lbl = ttui_add_label(g.win, "Zwischenablage: UTF-8, 16 KiB", 16, 158);
    if (g.about_1_lbl < 0 || g.about_2_lbl < 0 || g.about_3_lbl < 0 ||
        g.about_4_lbl < 0 || g.about_5_lbl < 0 || g.about_6_lbl < 0) return false;
    ttui_set_parent(g.win, g.about_1_lbl, g.tabs, TAB_UEBER);
    ttui_set_parent(g.win, g.about_2_lbl, g.tabs, TAB_UEBER);
    ttui_set_parent(g.win, g.about_3_lbl, g.tabs, TAB_UEBER);
    ttui_set_parent(g.win, g.about_4_lbl, g.tabs, TAB_UEBER);
    ttui_set_parent(g.win, g.about_5_lbl, g.tabs, TAB_UEBER);
    ttui_set_parent(g.win, g.about_6_lbl, g.tabs, TAB_UEBER);

    return true;
}

int main(void) {
    memset(&g, 0, sizeof(g));
    g.active_tab = TAB_DARSTELLUNG;
    g.net_form_mode = TTOS_IPCFG_DHCP;
    g.ai_form_route = TTOS_AI_ROUTE_LOCAL;

    /* Drain any queued launch path per platform contract */
    char unused_path[TTOS_PATH_MAX];
    ttos_desk_take_path(unused_path, sizeof(unused_path));

    g.win = ttui_window_create_ex("TT-Settings", 760, 520, TTUI_WIN_RESIZABLE);
    if (!g.win) {
        char msg[80];
        snprintf(msg, sizeof(msg), "[tt_settings] FAIL window_create err=%lld",
                 (long long)ttui_last_error());
        ttos_log(msg);
        return 1;
    }

    if (!build_ui()) {
        ttos_log("[tt_settings] FAIL widget_create");
        ttui_window_destroy(g.win);
        return 1;
    }

    ttui_on_close(g.win, on_close, NULL);
    if (ttui_add_timer(g.win, 1000, on_timer, NULL) < 0) {
        ttos_log("[tt_settings] FAIL timer_create");
        ttui_window_destroy(g.win);
        return 1;
    }

    refresh_appearance();

    /* First WIN_PRESENT happens inside ttui_pump(0) */
    ttui_pump(0);
    ttos_log("[tt_settings] ready tab=Darstellung");

    /* Process any startup handoff */
    check_handoff();

    while (ttui_is_open(g.win)) {
        int64_t r = ttui_pump(250);
        if (r < 0) {
            break;
        }
        ttos_desk_take_path(unused_path, sizeof(unused_path));
        check_handoff();
    }

    ttui_window_destroy(g.win);
    return 0;
}
