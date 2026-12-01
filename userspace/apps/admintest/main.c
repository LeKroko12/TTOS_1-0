#include "ttos.h"
#include <stdio.h>
#include <string.h>

static int fail(const char* cmd, const char* step) {
    printf("[admintest] FAIL %s %s\n", cmd, step);
    fflush(stdout);
    return 1;
}

static int cmd_deny(void) {
    if (ttos_sys_config(TTOS_CFG_SET_THEME, 1, NULL, 0) != TTOS_ERR_PERM) {
        return fail("deny", "theme_perm");
    }
    if (ttos_net_admin(TTOS_NETADM_KILLSWITCH, 1, NULL, 0) != TTOS_ERR_PERM) {
        return fail("deny", "killswitch_perm");
    }
    printf("[admintest] deny ok\n");
    fflush(stdout);
    return 0;
}

static int cmd_allow(void) {
    ttos_sysconfig_t orig;
    memset(&orig, 0, sizeof(orig));
    if (ttos_cfg_get(&orig) != 0) {
        return fail("allow", "cfg_get_orig");
    }

    if (ttos_sys_config(TTOS_CFG_SET_THEME, 1, NULL, 0) != 0) {
        return fail("allow", "set_theme_1");
    }

    int dark_ok = 0;
    for (int i = 0; i < 20; ++i) {
        ttos_sysconfig_t cur;
        memset(&cur, 0, sizeof(cur));
        if (ttos_cfg_get(&cur) == 0 && cur.dark == 1) {
            dark_ok = 1;
            break;
        }
        ttos_sleep_ms(100);
    }
    if (!dark_ok) {
        return fail("allow", "dark_wait");
    }

    if (ttos_sys_config(TTOS_CFG_SET_THEME, orig.dark, NULL, 0) != 0) {
        return fail("allow", "set_theme_orig");
    }
    for (int i = 0; i < 20; ++i) {
        ttos_sysconfig_t cur;
        memset(&cur, 0, sizeof(cur));
        if (ttos_cfg_get(&cur) == 0 && cur.dark == orig.dark) {
            break;
        }
        ttos_sleep_ms(100);
    }

    if (ttos_sys_config(TTOS_CFG_SET_KBD_LAYOUT, TTOS_KBD_US, NULL, 0) != 0) {
        return fail("allow", "set_kbd_us");
    }
    ttos_sysconfig_t cur;
    memset(&cur, 0, sizeof(cur));
    if (ttos_cfg_get(&cur) != 0 || cur.kbd_layout != TTOS_KBD_US) {
        return fail("allow", "check_kbd_us");
    }
    if (ttos_sys_config(TTOS_CFG_SET_KBD_LAYOUT, TTOS_KBD_DE, NULL, 0) != 0) {
        return fail("allow", "set_kbd_de");
    }
    memset(&cur, 0, sizeof(cur));
    if (ttos_cfg_get(&cur) != 0 || cur.kbd_layout != TTOS_KBD_DE) {
        return fail("allow", "check_kbd_de");
    }

    if (ttos_sys_config(TTOS_CFG_SET_AI_ROUTE, orig.ai_route, NULL, 0) != 0) {
        return fail("allow", "set_ai_route");
    }
    if (ttos_sys_config(TTOS_CFG_SET_AI_ROUTE, 9, NULL, 0) != TTOS_ERR_INVAL) {
        return fail("allow", "set_ai_route_inval");
    }

    ttos_ipcfg_t bad_ip;
    memset(&bad_ip, 0, sizeof(bad_ip));
    bad_ip.mode = TTOS_IPCFG_STATIC;
    bad_ip.prefix_len = 0;
    bad_ip.ip[0] = 10; bad_ip.ip[1] = 0; bad_ip.ip[2] = 2; bad_ip.ip[3] = 15;
    if (ttos_sys_config(TTOS_CFG_SET_IPCFG, 0, &bad_ip, sizeof(bad_ip)) != TTOS_ERR_INVAL) {
        return fail("allow", "set_ipcfg_inval");
    }

    if (ttos_net_admin(TTOS_NETADM_KILLSWITCH, 1, NULL, 0) != 0) {
        return fail("allow", "killswitch_on");
    }
    ttos_net_info_t ni;
    memset(&ni, 0, sizeof(ni));
    if (ttos_net_info(&ni) != 0 || ni.killswitch != 1) {
        return fail("allow", "killswitch_check_1");
    }
    if (ttos_net_admin(TTOS_NETADM_KILLSWITCH, 0, NULL, 0) != 0) {
        return fail("allow", "killswitch_off");
    }
    memset(&ni, 0, sizeof(ni));
    if (ttos_net_info(&ni) != 0 || ni.killswitch != 0) {
        return fail("allow", "killswitch_check_0");
    }

    if (ttos_net_admin(TTOS_NETADM_CONN_ABORT, 0xFFFFFF, NULL, 0) != TTOS_ERR_NOENT) {
        return fail("allow", "conn_abort_noent");
    }

    uint32_t me = ttos_getpid();
    ttos_proc_caps_t pc;
    memset(&pc, 0, sizeof(pc));
    if (ttos_net_admin(TTOS_NETADM_PROC_CAPS, (int64_t)me, &pc, sizeof(pc)) != 0 ||
        (pc.declared & TTOS_CAP_SYS_ADMIN) == 0 ||
        (pc.granted & TTOS_CAP_SYS_ADMIN) == 0) {
        return fail("allow", "proc_caps_self");
    }
    if (ttos_net_admin(TTOS_NETADM_PROC_CAPS, 999, &pc, sizeof(pc)) != TTOS_ERR_SRCH) {
        return fail("allow", "proc_caps_srch");
    }
    if (ttos_net_admin(TTOS_NETADM_PROC_CAPS, 0, &pc, sizeof(pc)) != TTOS_ERR_PERM) {
        return fail("allow", "proc_caps_perm");
    }

    uint64_t rev_mask = TTOS_CAP_NET;
    if (ttos_net_admin(TTOS_NETADM_REVOKE, (int64_t)me, &rev_mask, sizeof(rev_mask)) != 0) {
        return fail("allow", "revoke_self");
    }
    int64_t s = ttos_net_socket(TTOS_NET_TCP);
    if (s != TTOS_ERR_PERM) {
        if (s >= 1) ttos_net_close(s);
        return fail("allow", "revoke_net_perm");
    }
    if (ttos_net_admin(TTOS_NETADM_REVOKE, 0, &rev_mask, sizeof(rev_mask)) != TTOS_ERR_PERM) {
        return fail("allow", "revoke_pid0_perm");
    }

    printf("[admintest] allow ok\n");
    fflush(stdout);
    return 0;
}

static int cmd_ttfs(void) {
    ttos_sysconfig_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    if (ttos_cfg_get(&cfg) != 0) {
        return fail("ttfs", "cfg_get");
    }
    if (cfg.stealth == 1) {
        if (ttos_sys_config(TTOS_CFG_TTFS_PASSWORD, 0, NULL, 0) != TTOS_ERR_PERM) {
            return fail("ttfs", "stealth_perm");
        }
        printf("[admintest] ttfs ok stealth\n");
        fflush(stdout);
        return 0;
    }

    if (ttos_sys_config(TTOS_CFG_TTFS_PASSWORD, 0, NULL, 0) != 0) {
        return fail("ttfs", "pw_change_1");
    }
    if (ttos_sys_config(TTOS_CFG_TTFS_PASSWORD, 0, NULL, 0) != 0) {
        return fail("ttfs", "pw_change_2");
    }
    printf("[admintest] ttfs ok changed=2\n");
    fflush(stdout);
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2 || !argv[1]) {
        return fail("usage", "missing_arg");
    }
    if (strcmp(argv[1], "deny") == 0) {
        return cmd_deny();
    }
    if (strcmp(argv[1], "allow") == 0) {
        return cmd_allow();
    }
    if (strcmp(argv[1], "ttfs") == 0) {
        return cmd_ttfs();
    }
    return fail("usage", "unknown_cmd");
}
