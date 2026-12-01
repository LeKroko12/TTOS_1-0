#include "ttos.h"
#include "tt_ui.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DIR_ENTRIES 256
#define MAX_DEL_DEPTH    16
#define SIDEBAR_COUNT     9

typedef struct {
    const char* label;
    const char* path;
} sidebar_item_t;

static const sidebar_item_t SIDEBAR_ITEMS[SIDEBAR_COUNT] = {
    { "Home /home",                 "/home" },
    { "Projects /home/projects",    "/home/projects" },
    { "Documents /home/documents",  "/home/documents" },
    { "Vault /home/vault",          "/home/vault" },
    { "Programme /bin",             "/bin" },
    { "Share /share",               "/share" },
    { "Modelle /models",            "/models" },
    { "Temp /tmp",                  "/tmp" },
    { "System /system (geschuetzt)", "/system" },
};

static struct {
    ttui_window_t* win;

    /* Top bar & toolbar */
    ttui_id_t up_btn;
    ttui_id_t path_input;
    ttui_id_t btn_open;
    ttui_id_t btn_mkdir;
    ttui_id_t btn_mkfile;
    ttui_id_t btn_rename;
    ttui_id_t btn_copy;
    ttui_id_t btn_paste;
    ttui_id_t btn_delete;
    ttui_id_t btn_copypath;

    /* Sidebar */
    ttui_id_t sidebar_list;

    /* Main area: notice/lock/vault controls + file list */
    ttui_id_t notice_lbl;
    ttui_id_t notice_btn;
    ttui_id_t vault_banner_lbl;
    ttui_id_t vault_lock_btn;
    ttui_id_t file_list;

    /* Status bar */
    ttui_id_t status_cnt_lbl;
    ttui_id_t status_clip_lbl;

    /* State in .bss (never on 64-KiB stack) */
    char          cwd[TTOS_PATH_MAX];
    char          clip_path[TTOS_PATH_MAX];
    char          pending_select[TTOS_NAME_MAX + 1];
    char          rename_orig[TTOS_PATH_MAX];
    char          delete_target[TTOS_PATH_MAX];
    ttos_dirent_t entries[MAX_DIR_ENTRIES];
    size_t        entry_count;
    bool          read_only;
    bool          system_blocked;
    bool          ttfs_locked;
    int64_t       last_err;
    int64_t       vault_state;
    uint8_t       was_ttfs_unlocked;
    uint8_t       copy_buf[TTOS_FILE_MAX];
} g;

static int ci_cmp(const char* a, const char* b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        ++a;
        ++b;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static bool is_system_path(const char* p) {
    return strcmp(p, "/system") == 0 || strncmp(p, "/system/", 8) == 0;
}

static bool is_vault_path(const char* p) {
    return strcmp(p, "/home/vault") == 0 || strncmp(p, "/home/vault/", 12) == 0;
}

static bool is_initrd_ro_path(const char* p) {
    return strcmp(p, "/bin") == 0 || strncmp(p, "/bin/", 5) == 0 ||
           strcmp(p, "/share") == 0 || strncmp(p, "/share/", 7) == 0 ||
           strcmp(p, "/models") == 0 || strncmp(p, "/models/", 8) == 0;
}

static const char* path_basename(const char* p) {
    const char* last = p;
    for (const char* s = p; *s; ++s) {
        if (*s == '/') last = s + 1;
    }
    return last;
}

static void path_dirname(const char* p, char* out, size_t cap) {
    if (!p || p[0] != '/') {
        strlcpy(out, "/", cap);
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

static void join_path(const char* dir, const char* name, char* out, size_t cap) {
    if (strcmp(dir, "/") == 0) {
        snprintf(out, cap, "/%s", name);
    } else {
        snprintf(out, cap, "%s/%s", dir, name);
    }
}

static void normalize_input_path(const char* raw, char* out, size_t cap) {
    if (!raw || !*raw) {
        strlcpy(out, "/", cap);
        return;
    }
    char tmp[TTOS_PATH_MAX];
    if (raw[0] == '/') {
        strlcpy(tmp, raw, sizeof(tmp));
    } else {
        join_path(g.cwd, raw, tmp, sizeof(tmp));
    }
    const char* segs[64];
    size_t nseg = 0;
    char* p = tmp;
    while (*p) {
        while (*p == '/') *p++ = '\0';
        if (!*p) break;
        char* start = p;
        while (*p && *p != '/') ++p;
        if (*p == '/') *p++ = '\0';
        if (strcmp(start, ".") == 0) {
            continue;
        } else if (strcmp(start, "..") == 0) {
            if (nseg > 0) --nseg;
        } else if (nseg < 64) {
            segs[nseg++] = start;
        }
    }
    if (nseg == 0) {
        strlcpy(out, "/", cap);
        return;
    }
    out[0] = '\0';
    size_t pos = 0;
    for (size_t i = 0; i < nseg; ++i) {
        if (pos + 1 < cap) out[pos++] = '/';
        size_t sl = strlen(segs[i]);
        size_t take = (sl < cap - 1 - pos) ? sl : (cap - 1 - pos);
        memcpy(out + pos, segs[i], take);
        pos += take;
    }
    out[pos] = '\0';
}

static const ttos_dirent_t* selected_entry(void) {
    if (g.system_blocked || g.ttfs_locked || g.last_err != TTOS_OK) {
        return NULL;
    }
    if (is_vault_path(g.cwd) && g.vault_state != TTOS_VAULT_UNLOCKED) {
        return NULL;
    }
    int64_t row = ttui_list_selected(g.win, g.file_list);
    if (row < 0) return NULL;
    int64_t idx = -1;
    if (ttui_list_get_data(g.win, g.file_list, (int32_t)row, &idx) != TTOS_OK) {
        return NULL;
    }
    if (idx < 0 || (size_t)idx >= g.entry_count) {
        return NULL;
    }
    return &g.entries[idx];
}

static void update_ui_state(void) {
    char title[64];
    snprintf(title, sizeof(title), "TT-Files - %s", g.cwd);
    ttui_set_title(g.win, title);
    ttui_set_text(g.win, g.path_input, g.cwd);

    bool in_vault = is_vault_path(g.cwd);
    bool vault_locked_view = in_vault && (g.vault_state != TTOS_VAULT_UNLOCKED);
    bool list_active = !g.system_blocked && !g.ttfs_locked && !vault_locked_view && (g.last_err == TTOS_OK);
    bool ro = g.read_only || !list_active || is_initrd_ro_path(g.cwd);

    const ttos_dirent_t* sel = list_active ? selected_entry() : NULL;
    bool has_sel = (sel != NULL);
    bool sel_is_file = has_sel && (sel->type != TTOS_FT_DIR);

    ttui_set_enabled(g.win, g.up_btn, strcmp(g.cwd, "/") != 0);
    ttui_set_enabled(g.win, g.btn_open, has_sel);
    ttui_set_enabled(g.win, g.btn_mkdir, !ro);
    ttui_set_enabled(g.win, g.btn_mkfile, !ro);
    ttui_set_enabled(g.win, g.btn_rename, has_sel && !ro);
    ttui_set_enabled(g.win, g.btn_copy, sel_is_file);
    ttui_set_enabled(g.win, g.btn_paste, !ro && g.clip_path[0] != '\0');
    ttui_set_enabled(g.win, g.btn_delete, has_sel && !ro);
    ttui_set_enabled(g.win, g.btn_copypath, has_sel || list_active);

    char st_cnt[64];
    snprintf(st_cnt, sizeof(st_cnt), "Eintraege: %zu", list_active ? g.entry_count : 0);
    ttui_set_text(g.win, g.status_cnt_lbl, st_cnt);

    char st_clip[128];
    if (g.clip_path[0] != '\0') {
        snprintf(st_clip, sizeof(st_clip), "Zwischenablage: %s", path_basename(g.clip_path));
    } else {
        strlcpy(st_clip, "Zwischenablage: (leer)", sizeof(st_clip));
    }
    ttui_set_text(g.win, g.status_clip_lbl, st_clip);
}

static void position_main_area(bool show_vault_banner, bool show_list, bool show_notice_btn) {
    int32_t w = ttui_width(g.win);
    int32_t h = ttui_height(g.win);
    int32_t list_x = 176;
    int32_t list_w = w - list_x - 8;
    if (list_w < 120) list_w = 120;

    ttui_set_visible(g.win, g.vault_banner_lbl, show_vault_banner);
    ttui_set_visible(g.win, g.vault_lock_btn, show_vault_banner);
    ttui_set_visible(g.win, g.file_list, show_list);
    ttui_set_visible(g.win, g.notice_lbl, !show_list);
    ttui_set_visible(g.win, g.notice_btn, !show_list && show_notice_btn);

    if (show_list) {
        int32_t top_y = show_vault_banner ? 114 : 78;
        int32_t list_h = h - top_y - 36;
        if (list_h < 80) list_h = 80;
        ttui_set_rect(g.win, g.file_list, list_x, top_y, list_w, list_h);
        ttui_set_anchor(g.win, g.file_list,
                        TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);
    }
}

static int compare_entries(const void* pa, const void* pb) {
    const ttos_dirent_t* a = (const ttos_dirent_t*)pa;
    const ttos_dirent_t* b = (const ttos_dirent_t*)pb;
    int da = (a->type == TTOS_FT_DIR) ? 0 : 1;
    int db = (b->type == TTOS_FT_DIR) ? 0 : 1;
    if (da != db) return da - db;
    return ci_cmp(a->name, b->name);
}

static void load_directory(const char* select_name) {
    if (select_name && select_name[0]) {
        strlcpy(g.pending_select, select_name, sizeof(g.pending_select));
    }

    ttos_sysinfo_t si;
    memset(&si, 0, sizeof(si));
    if (ttos_sysinfo(&si) == TTOS_OK) {
        g.was_ttfs_unlocked = si.ttfs_unlocked;
    }

    g.entry_count = 0;
    g.system_blocked = false;
    g.ttfs_locked = false;
    g.last_err = TTOS_OK;
    g.read_only = is_initrd_ro_path(g.cwd);
    g.vault_state = TTOS_VAULT_NONE;

    if (is_system_path(g.cwd)) {
        g.system_blocked = true;
        g.read_only = true;
        ttui_list_clear(g.win, g.file_list);
        ttui_set_text(g.win, g.notice_lbl, "Systembereich: nur ueber TT-Settings");
        position_main_area(false, false, false);
        update_ui_state();
        return;
    }

    if (is_vault_path(g.cwd)) {
        int64_t vst = ttos_fs_ctl(TTOS_FSCTL_VAULT_STATE, NULL, 0);
        if (vst == TTOS_ERR_LOCKED) {
            g.ttfs_locked = true;
            g.read_only = true;
            ttui_list_clear(g.win, g.file_list);
            ttui_set_text(g.win, g.notice_lbl, "TTFS Volume ist gesperrt.");
            ttui_set_text(g.win, g.notice_btn, "Entsperren");
            position_main_area(false, false, true);
            update_ui_state();
            return;
        }
        if (vst >= 0) {
            g.vault_state = vst;
            if (vst == TTOS_VAULT_NONE) {
                g.read_only = true;
                ttui_list_clear(g.win, g.file_list);
                ttui_set_text(g.win, g.notice_lbl, "Tresor ist nicht eingerichtet.");
                ttui_set_text(g.win, g.notice_btn, "Tresor einrichten...");
                position_main_area(false, false, true);
                update_ui_state();
                return;
            }
            if (vst == TTOS_VAULT_LOCKED) {
                g.read_only = true;
                ttui_list_clear(g.win, g.file_list);
                ttui_set_text(g.win, g.notice_lbl, "Tresor gesperrt");
                ttui_set_text(g.win, g.notice_btn, "Entsperren");
                position_main_area(false, false, true);
                update_ui_state();
                return;
            }
        }
    }

    ttos_stat_t dst;
    memset(&dst, 0, sizeof(dst));
    int64_t src = ttos_stat(g.cwd, &dst);
    if (src == TTOS_ERR_LOCKED) {
        g.ttfs_locked = true;
        g.read_only = true;
        ttui_list_clear(g.win, g.file_list);
        ttui_set_text(g.win, g.notice_lbl, "TTFS Volume ist gesperrt.");
        ttui_set_text(g.win, g.notice_btn, "Entsperren");
        position_main_area(false, false, true);
        update_ui_state();
        return;
    }
    if (src < 0) {
        g.last_err = src;
        g.read_only = true;
        ttui_list_clear(g.win, g.file_list);
        ttui_set_text(g.win, g.notice_lbl, ttos_strerror(src));
        position_main_area(false, false, false);
        update_ui_state();
        return;
    }
    if (dst.read_only) {
        g.read_only = true;
    }

    size_t start = 0;
    while (g.entry_count < MAX_DIR_ENTRIES) {
        size_t want = MAX_DIR_ENTRIES - g.entry_count;
        if (want > 64) want = 64;
        int64_t n = ttos_readdir(g.cwd, g.entries + g.entry_count, want, start);
        if (n == TTOS_ERR_LOCKED) {
            g.ttfs_locked = true;
            g.read_only = true;
            ttui_list_clear(g.win, g.file_list);
            ttui_set_text(g.win, g.notice_lbl, "TTFS Volume ist gesperrt.");
            ttui_set_text(g.win, g.notice_btn, "Entsperren");
            position_main_area(false, false, true);
            update_ui_state();
            return;
        }
        if (n < 0) {
            g.last_err = n;
            g.read_only = true;
            ttui_list_clear(g.win, g.file_list);
            ttui_set_text(g.win, g.notice_lbl, ttos_strerror(n));
            position_main_area(false, false, false);
            update_ui_state();
            return;
        }
        if (n == 0) break;
        g.entry_count += (size_t)n;
        start += (size_t)n;
        if ((size_t)n < want) break;
    }

    if (g.entry_count > 1) {
        qsort(g.entries, g.entry_count, sizeof(ttos_dirent_t), compare_entries);
    }

    bool show_vbanner = is_vault_path(g.cwd) && (g.vault_state == TTOS_VAULT_UNLOCKED);
    position_main_area(show_vbanner, true, false);

    ttui_list_clear(g.win, g.file_list);
    int32_t sel_row = -1;
    for (size_t i = 0; i < g.entry_count; ++i) {
        const ttos_dirent_t* ent = &g.entries[i];
        char sz_s[32];
        if (ent->type == TTOS_FT_DIR) {
            strlcpy(sz_s, "-", sizeof(sz_s));
        } else {
            snprintf(sz_s, sizeof(sz_s), "%llu B", (unsigned long long)ent->size);
        }
        const char* typ_s = "Datei";
        if (ent->type == TTOS_FT_DIR) typ_s = "Ordner";
        else if (ent->type == TTOS_FT_APP) typ_s = "App";
        else if (ent->type == TTOS_FT_LINK) typ_s = "Link";

        const char* cells[3] = { ent->name, sz_s, typ_s };
        int64_t row = ttui_list_add_row(g.win, g.file_list, cells, (int64_t)i);
        if (row >= 0 && g.pending_select[0] && strcmp(ent->name, g.pending_select) == 0) {
            sel_row = (int32_t)row;
        }
    }
    if (sel_row >= 0) {
        ttui_list_select(g.win, g.file_list, sel_row);
    } else if (g.entry_count > 0) {
        ttui_list_select(g.win, g.file_list, 0);
    }
    g.pending_select[0] = '\0';

    /* Sync sidebar highlight if cwd matches a sidebar entry */
    for (size_t i = 0; i < SIDEBAR_COUNT; ++i) {
        if (strcmp(g.cwd, SIDEBAR_ITEMS[i].path) == 0) {
            ttui_list_select(g.win, g.sidebar_list, (int32_t)i);
            break;
        }
    }

    update_ui_state();
}

static void navigate_to(const char* raw_path) {
    char norm[TTOS_PATH_MAX];
    normalize_input_path(raw_path, norm, sizeof(norm));

    if (is_system_path(norm)) {
        strlcpy(g.cwd, norm, sizeof(g.cwd));
        load_directory(NULL);
        return;
    }

    ttos_stat_t st;
    memset(&st, 0, sizeof(st));
    int64_t rc = ttos_stat(norm, &st);
    if (rc == TTOS_OK && st.type != TTOS_FT_DIR) {
        char parent[TTOS_PATH_MAX];
        path_dirname(norm, parent, sizeof(parent));
        strlcpy(g.cwd, parent, sizeof(g.cwd));
        load_directory(path_basename(norm));
        return;
    }

    strlcpy(g.cwd, norm, sizeof(g.cwd));
    load_directory(NULL);
}

static void check_open_path(void) {
    char path[TTOS_PATH_MAX];
    int64_t len = ttos_desk_take_path(path, sizeof(path));
    if (len > 0) {
        navigate_to(path);
    }
}

static void open_selected(void) {
    if (g.system_blocked) {
        ttos_desk_notify(TTOS_NOTIFY_WARN, "Systembereich: nur ueber TT-Settings");
        return;
    }
    const ttos_dirent_t* ent = selected_entry();
    if (!ent) return;

    char full[TTOS_PATH_MAX];
    join_path(g.cwd, ent->name, full, sizeof(full));
    if (ent->type == TTOS_FT_DIR) {
        navigate_to(full);
    } else {
        int64_t rc = ttos_desk_open_path(full);
        if (rc < 0) {
            ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(rc));
        }
    }
}

static int64_t unlink_recursive(const char* path, int depth) {
    if (depth > MAX_DEL_DEPTH) {
        return TTOS_ERR_LIMIT;
    }
    ttos_stat_t st;
    memset(&st, 0, sizeof(st));
    int64_t rc = ttos_stat(path, &st);
    if (rc < 0) {
        return rc;
    }
    if (st.type == TTOS_FT_DIR) {
        ttos_dirent_t* ents = (ttos_dirent_t*)malloc(sizeof(ttos_dirent_t) * 64);
        if (!ents) {
            return TTOS_ERR_NOMEM;
        }
        for (;;) {
            int64_t cnt = ttos_readdir(path, ents, 64, 0);
            if (cnt < 0) {
                free(ents);
                return cnt;
            }
            if (cnt == 0) {
                break;
            }
            for (int64_t i = 0; i < cnt; ++i) {
                char child[TTOS_PATH_MAX];
                join_path(path, ents[i].name, child, sizeof(child));
                rc = unlink_recursive(child, depth + 1);
                if (rc < 0) {
                    free(ents);
                    return rc;
                }
            }
            if (cnt < 64) {
                break;
            }
        }
        free(ents);
    }
    return ttos_unlink(path);
}

static void on_new_dir_done(ttui_window_t* win, const char* text, void* user) {
    (void)win; (void)user;
    if (!text) return;
    if (!text[0] || strchr(text, '/') != NULL) {
        ttos_desk_notify(TTOS_NOTIFY_WARN, "Ungueltiger Ordnername");
        return;
    }
    char full[TTOS_PATH_MAX];
    join_path(g.cwd, text, full, sizeof(full));
    int64_t rc = ttos_mkdir(full);
    if (rc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(rc));
        return;
    }
    load_directory(text);
}

static void on_new_file_done(ttui_window_t* win, const char* text, void* user) {
    (void)win; (void)user;
    if (!text) return;
    if (!text[0] || strchr(text, '/') != NULL) {
        ttos_desk_notify(TTOS_NOTIFY_WARN, "Ungueltiger Dateiname");
        return;
    }
    char full[TTOS_PATH_MAX];
    join_path(g.cwd, text, full, sizeof(full));
    int64_t fd = ttos_open(full, TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_TRUNC);
    if (fd < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(fd));
        return;
    }
    int64_t crc = ttos_close((int)fd);
    if (crc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(crc));
        return;
    }
    load_directory(text);
}

static void on_rename_done(ttui_window_t* win, const char* text, void* user) {
    (void)win; (void)user;
    if (!text) return;
    if (!text[0] || strchr(text, '/') != NULL) {
        ttos_desk_notify(TTOS_NOTIFY_WARN, "Ungueltiger Name");
        return;
    }
    char dst[TTOS_PATH_MAX];
    join_path(g.cwd, text, dst, sizeof(dst));
    if (strcmp(g.rename_orig, dst) == 0) {
        return;
    }
    int64_t rc = ttos_rename(g.rename_orig, dst);
    if (rc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(rc));
        return;
    }
    load_directory(text);
}

static void on_delete_confirm(ttui_window_t* win, int32_t button, void* user) {
    (void)win; (void)user;
    if (button != 1) {
        return;
    }
    int64_t rc = unlink_recursive(g.delete_target, 0);
    if (rc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(rc));
        return;
    }
    load_directory(NULL);
}

static void start_new_dir(void) {
    if (g.read_only || g.system_blocked || g.ttfs_locked) return;
    ttui_input_dialog(g.win, "Neuer Ordner", "Ordnername:", "neuer_ordner", on_new_dir_done, NULL);
}

static void start_new_file(void) {
    if (g.read_only || g.system_blocked || g.ttfs_locked) return;
    ttui_input_dialog(g.win, "Neue Datei", "Dateiname:", "neu.txt", on_new_file_done, NULL);
}

static void start_rename(void) {
    if (g.read_only || g.system_blocked || g.ttfs_locked) return;
    const ttos_dirent_t* sel = selected_entry();
    if (!sel) return;
    join_path(g.cwd, sel->name, g.rename_orig, sizeof(g.rename_orig));
    ttui_input_dialog(g.win, "Umbenennen", "Neuer Name:", sel->name, on_rename_done, NULL);
}

static void start_delete(void) {
    if (g.read_only || g.system_blocked || g.ttfs_locked) return;
    const ttos_dirent_t* sel = selected_entry();
    if (!sel) return;
    join_path(g.cwd, sel->name, g.delete_target, sizeof(g.delete_target));
    char msg[128];
    snprintf(msg, sizeof(msg), "Wirklich loeschen: %s?", sel->name);
    const char* const btns[2] = { "Abbrechen", "Loeschen" };
    ttui_confirm(g.win, "Loeschen", msg, btns, 2, on_delete_confirm, NULL);
}

static void action_copy_file(void) {
    const ttos_dirent_t* sel = selected_entry();
    if (!sel || sel->type == TTOS_FT_DIR) return;
    join_path(g.cwd, sel->name, g.clip_path, sizeof(g.clip_path));
    ttos_desk_notify(TTOS_NOTIFY_INFO, "Datei kopiert");
    update_ui_state();
}

static void action_copy_path(void) {
    const ttos_dirent_t* sel = selected_entry();
    char full[TTOS_PATH_MAX];
    if (sel) {
        join_path(g.cwd, sel->name, full, sizeof(full));
    } else {
        strlcpy(full, g.cwd, sizeof(full));
    }
    int64_t rc = ttos_clipboard_set(full, strlen(full));
    if (rc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(rc));
    } else {
        ttos_desk_notify(TTOS_NOTIFY_OK, "Pfad kopiert");
    }
}

static void action_paste_file(void) {
    if (g.read_only || g.system_blocked || g.ttfs_locked || !g.clip_path[0]) {
        return;
    }

    ttos_stat_t st;
    memset(&st, 0, sizeof(st));
    int64_t src_rc = ttos_stat(g.clip_path, &st);
    if (src_rc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(src_rc));
        return;
    }
    if (st.type == TTOS_FT_DIR) {
        ttos_desk_notify(TTOS_NOTIFY_WARN, "Ordner kopieren nicht unterstuetzt");
        return;
    }
    if (st.size > TTOS_FILE_MAX) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, "Datei zu gross");
        return;
    }

    int64_t rfd = ttos_open(g.clip_path, TTOS_O_READ);
    if (rfd < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(rfd));
        return;
    }
    size_t total = 0;
    for (;;) {
        if (total >= TTOS_FILE_MAX) {
            uint8_t extra = 0;
            int64_t chk = ttos_read((int)rfd, &extra, 1);
            ttos_close((int)rfd);
            if (chk > 0) {
                ttos_desk_notify(TTOS_NOTIFY_ERROR, "Datei zu gross");
                return;
            }
            break;
        }
        int64_t n = ttos_read((int)rfd, g.copy_buf + total, TTOS_FILE_MAX - total);
        if (n < 0) {
            ttos_close((int)rfd);
            ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(n));
            return;
        }
        if (n == 0) {
            ttos_close((int)rfd);
            break;
        }
        total += (size_t)n;
    }

    /* Choose unique destination filename */
    const char* base = path_basename(g.clip_path);
    char dst[TTOS_PATH_MAX];
    join_path(g.cwd, base, dst, sizeof(dst));
    ttos_stat_t dst_st;
    if (ttos_stat(dst, &dst_st) == TTOS_OK) {
        const char* dot = strrchr(base, '.');
        char stem[TTOS_NAME_MAX + 1];
        if (dot && dot != base) {
            size_t sl = (size_t)(dot - base);
            if (sl >= sizeof(stem)) sl = sizeof(stem) - 1;
            memcpy(stem, base, sl);
            stem[sl] = '\0';
        } else {
            strlcpy(stem, base, sizeof(stem));
            dot = "";
        }
        for (int n = 1; n <= 32; ++n) {
            char cand[TTOS_NAME_MAX + 1];
            if (n == 1) {
                snprintf(cand, sizeof(cand), "%s_kopie%s", stem, dot);
            } else {
                snprintf(cand, sizeof(cand), "%s_kopie%d%s", stem, n, dot);
            }
            join_path(g.cwd, cand, dst, sizeof(dst));
            if (ttos_stat(dst, &dst_st) != TTOS_OK) {
                break;
            }
        }
    }

    int64_t wfd = ttos_open(dst, TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_TRUNC);
    if (wfd < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(wfd));
        return;
    }
    size_t woff = 0;
    while (woff < total) {
        int64_t wn = ttos_write((int)wfd, g.copy_buf + woff, total - woff);
        if (wn <= 0) {
            ttos_close((int)wfd);
            ttos_desk_notify(TTOS_NOTIFY_ERROR, wn < 0 ? ttos_strerror(wn) : "Schreibfehler");
            return;
        }
        woff += (size_t)wn;
    }
    int64_t crc = ttos_close((int)wfd);
    if (crc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(crc));
        return;
    }

    ttos_desk_notify(TTOS_NOTIFY_OK, "Eingefuegt");
    load_directory(path_basename(dst));
}

/* ---- Callbacks ----------------------------------------------------------- */

static void on_up_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    if (strcmp(g.cwd, "/") != 0) {
        char parent[TTOS_PATH_MAX];
        path_dirname(g.cwd, parent, sizeof(parent));
        navigate_to(parent);
    }
}

static void on_path_submit(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    char buf[TTOS_PATH_MAX];
    ttui_get_text(g.win, g.path_input, buf, sizeof(buf));
    if (buf[0]) {
        navigate_to(buf);
    }
}

static void on_sidebar_select(ttui_window_t* win, ttui_id_t id, int32_t row, void* user) {
    (void)win; (void)id; (void)user;
    if (row >= 0 && row < SIDEBAR_COUNT) {
        navigate_to(SIDEBAR_ITEMS[row].path);
    }
}

static void on_file_select(ttui_window_t* win, ttui_id_t id, int32_t row, void* user) {
    (void)win; (void)id; (void)row; (void)user;
    update_ui_state();
}

static void on_file_activate(ttui_window_t* win, ttui_id_t id, int32_t row, void* user) {
    (void)win; (void)id; (void)row; (void)user;
    open_selected();
}

static void on_context_pick(ttui_window_t* win, int32_t item, void* user) {
    (void)win; (void)user;
    switch (item) {
        case 0: open_selected(); break;
        case 1: start_new_dir(); break;
        case 2: start_new_file(); break;
        case 3: start_rename(); break;
        case 4: action_copy_file(); break;
        case 5: action_paste_file(); break;
        case 6: start_delete(); break;
        case 7: action_copy_path(); break;
        default: break;
    }
}

static void on_file_context(ttui_window_t* win, ttui_id_t id, int32_t row, void* user) {
    (void)win; (void)id; (void)user;
    if (row >= 0) {
        ttui_list_select(g.win, g.file_list, row);
        update_ui_state();
    }
    const ttos_dirent_t* sel = selected_entry();
    bool has_sel = (sel != NULL);
    bool sel_file = has_sel && (sel->type != TTOS_FT_DIR);
    bool ro = g.read_only || g.system_blocked || g.ttfs_locked || is_initrd_ro_path(g.cwd) ||
              (is_vault_path(g.cwd) && g.vault_state != TTOS_VAULT_UNLOCKED);

    const char* items[8];
    items[0] = has_sel ? "Oeffnen" : "!Oeffnen";
    items[1] = (!ro) ? "Neuer Ordner..." : "!Neuer Ordner...";
    items[2] = (!ro) ? "Neue Datei..." : "!Neue Datei...";
    items[3] = (has_sel && !ro) ? "Umbenennen..." : "!Umbenennen...";
    items[4] = sel_file ? "Kopieren" : "!Kopieren";
    items[5] = (!ro && g.clip_path[0]) ? "Einfuegen" : "!Einfuegen";
    items[6] = (has_sel && !ro) ? "Loeschen" : "!Loeschen";
    items[7] = "Pfad kopieren";

    int32_t y = 102 + (row >= 0 ? row * 22 : 0);
    int32_t max_y = ttui_height(g.win) - 190;
    if (y > max_y) y = max_y;
    if (y < 78) y = 78;
    ttui_popup_menu(g.win, 260, y, items, 8, on_context_pick, NULL);
}

static void on_btn_open(ttui_window_t* w, ttui_id_t id, void* u) { (void)w; (void)id; (void)u; open_selected(); }
static void on_btn_mkdir(ttui_window_t* w, ttui_id_t id, void* u) { (void)w; (void)id; (void)u; start_new_dir(); }
static void on_btn_mkfile(ttui_window_t* w, ttui_id_t id, void* u) { (void)w; (void)id; (void)u; start_new_file(); }
static void on_btn_rename(ttui_window_t* w, ttui_id_t id, void* u) { (void)w; (void)id; (void)u; start_rename(); }
static void on_btn_copy(ttui_window_t* w, ttui_id_t id, void* u) { (void)w; (void)id; (void)u; action_copy_file(); }
static void on_btn_paste(ttui_window_t* w, ttui_id_t id, void* u) { (void)w; (void)id; (void)u; action_paste_file(); }
static void on_btn_delete(ttui_window_t* w, ttui_id_t id, void* u) { (void)w; (void)id; (void)u; start_delete(); }
static void on_btn_copypath(ttui_window_t* w, ttui_id_t id, void* u) { (void)w; (void)id; (void)u; action_copy_path(); }

static void on_notice_btn(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    if (g.ttfs_locked) {
        ttos_desk_unlock_dialog();
        return;
    }
    if (is_vault_path(g.cwd)) {
        if (g.vault_state == TTOS_VAULT_NONE) {
            int64_t rc = ttos_fs_ctl(TTOS_FSCTL_VAULT_SETUP, NULL, 0);
            if (rc == TTOS_OK) {
                ttos_desk_notify(TTOS_NOTIFY_OK, "Tresor eingerichtet");
                load_directory(NULL);
            } else if (rc != TTOS_ERR_PERM) {
                ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(rc));
            }
        } else if (g.vault_state == TTOS_VAULT_LOCKED) {
            int64_t rc = ttos_fs_ctl(TTOS_FSCTL_VAULT_UNLOCK, NULL, 0);
            if (rc == TTOS_OK) {
                ttos_desk_notify(TTOS_NOTIFY_OK, "Tresor entsperrt");
                load_directory(NULL);
            } else if (rc != TTOS_ERR_PERM) {
                ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(rc));
            }
        }
    }
}

static void on_vault_lock_btn(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win; (void)id; (void)user;
    int64_t rc = ttos_fs_ctl(TTOS_FSCTL_VAULT_LOCK, NULL, 0);
    if (rc < 0) {
        ttos_desk_notify(TTOS_NOTIFY_ERROR, ttos_strerror(rc));
    } else {
        ttos_desk_notify(TTOS_NOTIFY_INFO, "Tresor gesperrt");
        load_directory(NULL);
    }
}

static void on_key(ttui_window_t* win, const ttos_event_t* ev, void* user) {
    (void)win; (void)user;
    if (!ev) return;

    if (ev->key == TTOS_KEY_BACKSPACE && !(ev->mods & (TTOS_MOD_CTRL | TTOS_MOD_ALT))) {
        if (strcmp(g.cwd, "/") != 0) {
            char parent[TTOS_PATH_MAX];
            path_dirname(g.cwd, parent, sizeof(parent));
            navigate_to(parent);
        }
        return;
    }
    if (ev->key == TTOS_KEY_DELETE) {
        start_delete();
        return;
    }
    if (ev->key == TTOS_KEY_F2) {
        start_rename();
        return;
    }
    if ((ev->mods & TTOS_MOD_CTRL) && !(ev->mods & TTOS_MOD_ALT)) {
        if (ev->ch == 'c' || ev->ch == 'C') {
            action_copy_file();
        } else if (ev->ch == 'v' || ev->ch == 'V') {
            action_paste_file();
        }
    }
}

static void on_timer(ttui_window_t* win, int64_t timer_id, void* user) {
    (void)win; (void)timer_id; (void)user;
    ttos_sysinfo_t si;
    memset(&si, 0, sizeof(si));
    if (ttos_sysinfo(&si) == TTOS_OK) {
        if (si.ttfs_unlocked != g.was_ttfs_unlocked) {
            load_directory(NULL);
            return;
        }
    }
    if (is_vault_path(g.cwd) && !g.ttfs_locked) {
        int64_t vst = ttos_fs_ctl(TTOS_FSCTL_VAULT_STATE, NULL, 0);
        if (vst >= 0 && vst != g.vault_state) {
            load_directory(NULL);
        }
    }
}

static bool on_close(ttui_window_t* win, void* user) {
    (void)win; (void)user;
    return true;
}

int main(void) {
    memset(&g, 0, sizeof(g));
    strlcpy(g.cwd, "/home", sizeof(g.cwd));

    char start_path[TTOS_PATH_MAX];
    if (ttos_desk_take_path(start_path, sizeof(start_path)) > 0) {
        normalize_input_path(start_path, g.cwd, sizeof(g.cwd));
    }

    char init_title[64];
    snprintf(init_title, sizeof(init_title), "TT-Files - %s", g.cwd);
    g.win = ttui_window_create_ex(init_title, 760, 480, TTUI_WIN_RESIZABLE);
    if (!g.win) {
        /* No console cap (spec rev 9 §9.11: caps=0x66e) -> status lines go through LOG. */
        char msg[80];
        snprintf(msg, sizeof(msg), "[tt_files] FAIL window_create err=%lld", (long long)ttui_last_error());
        ttos_log(msg);
        return 1;
    }

    /* Top path bar */
    g.up_btn = ttui_add_button(g.win, "..", 8, 8, 40, on_up_click, NULL);
    g.path_input = ttui_add_input(g.win, "/home", 54, 8, 698, on_path_submit, NULL);
    ttui_set_anchor(g.win, g.path_input, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT);

    /* Toolbar */
    g.btn_open     = ttui_add_button(g.win, "Oeffnen",     8,   42, 74, on_btn_open, NULL);
    g.btn_mkdir    = ttui_add_button(g.win, "Neu Ordner",  86,  42, 90, on_btn_mkdir, NULL);
    g.btn_mkfile   = ttui_add_button(g.win, "Neu Datei",   180, 42, 84, on_btn_mkfile, NULL);
    g.btn_rename   = ttui_add_button(g.win, "Umbenennen",  268, 42, 90, on_btn_rename, NULL);
    g.btn_copy     = ttui_add_button(g.win, "Kopieren",    362, 42, 78, on_btn_copy, NULL);
    g.btn_paste    = ttui_add_button(g.win, "Einfuegen",   444, 42, 84, on_btn_paste, NULL);
    g.btn_delete   = ttui_add_button(g.win, "Loeschen",    532, 42, 78, on_btn_delete, NULL);
    g.btn_copypath = ttui_add_button(g.win, "Pfad kop.",   614, 42, 84, on_btn_copypath, NULL);

    /* Sidebar */
    g.sidebar_list = ttui_add_list(g.win, 8, 78, 160, 366, on_sidebar_select, NULL, NULL);
    ttui_set_anchor(g.win, g.sidebar_list, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_BOTTOM);
    for (size_t i = 0; i < SIDEBAR_COUNT; ++i) {
        const char* cell[1] = { SIDEBAR_ITEMS[i].label };
        ttui_list_add_row(g.win, g.sidebar_list, cell, (int64_t)i);
    }

    /* Notice / Lock / Vault controls in main area */
    g.notice_lbl = ttui_add_label(g.win, "", 190, 96);
    ttui_set_anchor(g.win, g.notice_lbl, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT);

    g.notice_btn = ttui_add_button(g.win, "Entsperren", 190, 128, 180, on_notice_btn, NULL);

    g.vault_banner_lbl = ttui_add_label(g.win, "Tresor offen - sperrt nach 10 min ohne Zugriff", 180, 82);
    ttui_set_anchor(g.win, g.vault_banner_lbl, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT);
    g.vault_lock_btn = ttui_add_button(g.win, "Sperren", 648, 78, 100, on_vault_lock_btn, NULL);
    ttui_set_anchor(g.win, g.vault_lock_btn, TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT);

    /* Main file table */
    g.file_list = ttui_add_list(g.win, 176, 78, 576, 366, on_file_select, on_file_activate, NULL);
    ttui_set_anchor(g.win, g.file_list,
                    TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);
    const char* const fcols[3] = { "Name", "Groesse", "Typ" };
    const int32_t fwidths[3] = { 320, 115, 115 };
    ttui_list_set_columns(g.win, g.file_list, fcols, fwidths, 3);
    ttui_list_on_context(g.win, g.file_list, on_file_context, NULL);

    /* Status bar */
    g.status_cnt_lbl = ttui_add_label(g.win, "Eintraege: 0", 8, 452);
    ttui_set_anchor(g.win, g.status_cnt_lbl, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_BOTTOM);

    g.status_clip_lbl = ttui_add_label(g.win, "Zwischenablage: (leer)", 340, 452);
    ttui_set_anchor(g.win, g.status_clip_lbl, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);

    ttui_on_key(g.win, on_key, NULL);
    ttui_on_close(g.win, on_close, NULL);
    ttui_add_timer(g.win, 1000, on_timer, NULL);

    navigate_to(g.cwd);

    /* First WIN_PRESENT happens inside ttui_pump(0) */
    ttui_pump(0);
    {
        char msg[TTOS_PATH_MAX + 32];
        snprintf(msg, sizeof(msg), "[tt_files] ready path=%s", g.cwd);
        ttos_log(msg);
    }

    while (ttui_is_open(g.win)) {
        int64_t r = ttui_pump(250);
        if (r < 0) {
            break;
        }
        check_open_path();
    }

    ttui_window_destroy(g.win);
    return 0;
}
