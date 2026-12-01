/* TTOS 1.0 - MicroPython module `ttos` (spec rev 6 §7.7, rev 7 §7.7: clipboard) */

#include <string.h>
#include "ttos.h"

#include "py/mphal.h"
#include "py/obj.h"
#include "py/objlist.h"
#include "py/objstr.h"
#include "py/runtime.h"

static void dict_set_qstr(mp_obj_t dict, qstr key, mp_obj_t val) {
    mp_obj_dict_store(dict, MP_OBJ_NEW_QSTR(key), val);
}

static mp_obj_t mod_ttos_getpid(void) {
    return mp_obj_new_int_from_uint(ttos_getpid());
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_ttos_getpid_obj, mod_ttos_getpid);

static mp_obj_t mod_ttos_uptime_ms(void) {
    return mp_obj_new_int_from_ull(ttos_uptime_ms());
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_ttos_uptime_ms_obj, mod_ttos_uptime_ms);

static mp_obj_t mod_ttos_log(mp_obj_t msg_obj) {
    const char *msg = mp_obj_str_get_str(msg_obj);
    ttos_log(msg);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_ttos_log_obj, mod_ttos_log);

static mp_obj_t mod_ttos_sysinfo(void) {
    ttos_sysinfo_t si;
    memset(&si, 0, sizeof(si));
    int64_t rc = ttos_sysinfo(&si);
    if (rc < 0) {
        mp_ttos_raise_oserror(rc);
    }

    mp_obj_t d = mp_obj_new_dict(13);
    dict_set_qstr(d, MP_QSTR_uptime_ms,         mp_obj_new_int_from_ull(si.uptime_ms));
    dict_set_qstr(d, MP_QSTR_mem_total,         mp_obj_new_int_from_ull(si.mem_total));
    dict_set_qstr(d, MP_QSTR_mem_used,          mp_obj_new_int_from_ull(si.mem_used));
    dict_set_qstr(d, MP_QSTR_heap_total,        mp_obj_new_int_from_ull(si.heap_total));
    dict_set_qstr(d, MP_QSTR_heap_used,         mp_obj_new_int_from_ull(si.heap_used));
    dict_set_qstr(d, MP_QSTR_proc_count,        mp_obj_new_int_from_uint(si.proc_count));
    dict_set_qstr(d, MP_QSTR_cpu_load_permille, mp_obj_new_int_from_uint(si.cpu_load_permille));
    dict_set_qstr(d, MP_QSTR_screen_w,          mp_obj_new_int_from_uint(si.screen_w));
    dict_set_qstr(d, MP_QSTR_screen_h,          mp_obj_new_int_from_uint(si.screen_h));
    dict_set_qstr(d, MP_QSTR_stealth,           mp_obj_new_bool(si.stealth != 0));
    dict_set_qstr(d, MP_QSTR_ttfs_unlocked,     mp_obj_new_bool(si.ttfs_unlocked != 0));
    dict_set_qstr(d, MP_QSTR_theme_dark,        mp_obj_new_bool(si.theme_dark != 0));
    size_t vlen = strnlen(si.version, sizeof(si.version));
    dict_set_qstr(d, MP_QSTR_version,           mp_obj_new_str(si.version, vlen));
    return d;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_ttos_sysinfo_obj, mod_ttos_sysinfo);

static mp_obj_t mod_ttos_procs(void) {
    ttos_proc_info_t infos[32];
    memset(infos, 0, sizeof(infos));
    int64_t cnt = ttos_proc_list(infos, 32);
    if (cnt < 0) {
        mp_ttos_raise_oserror(cnt);
    }

    mp_obj_t list = mp_obj_new_list(0, NULL);
    for (int64_t i = 0; i < cnt; ++i) {
        mp_obj_t d = mp_obj_new_dict(6);
        dict_set_qstr(d, MP_QSTR_pid,       mp_obj_new_int_from_uint(infos[i].pid));
        dict_set_qstr(d, MP_QSTR_parent,    mp_obj_new_int_from_uint(infos[i].parent_pid));
        dict_set_qstr(d, MP_QSTR_state,     mp_obj_new_int_from_uint(infos[i].state));
        size_t nlen = strnlen(infos[i].name, sizeof(infos[i].name));
        dict_set_qstr(d, MP_QSTR_name,      mp_obj_new_str(infos[i].name, nlen));
        dict_set_qstr(d, MP_QSTR_cpu_ticks, mp_obj_new_int_from_ull(infos[i].cpu_ticks));
        dict_set_qstr(d, MP_QSTR_mem_bytes, mp_obj_new_int_from_ull(infos[i].mem_bytes));
        mp_obj_list_append(list, d);
    }
    return list;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_ttos_procs_obj, mod_ttos_procs);

static mp_obj_t mod_ttos_listdir(size_t n_args, const mp_obj_t *args) {
    const char *path = (n_args >= 1 && args[0] != mp_const_none)
        ? mp_obj_str_get_str(args[0])
        : "/home";

    mp_obj_t list = mp_obj_new_list(0, NULL);
    ttos_dirent_t batch[32];
    size_t start = 0;
    for (;;) {
        memset(batch, 0, sizeof(batch));
        int64_t cnt = ttos_readdir(path, batch, 32, start);
        if (cnt < 0) {
            mp_ttos_raise_oserror(cnt);
        }
        if (cnt == 0) {
            break;
        }
        for (int64_t i = 0; i < cnt; ++i) {
            size_t nlen = strnlen(batch[i].name, sizeof(batch[i].name));
            mp_obj_list_append(list, mp_obj_new_str(batch[i].name, nlen));
        }
        start += (size_t)cnt;
    }
    return list;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mod_ttos_listdir_obj, 0, 1, mod_ttos_listdir);

static mp_obj_t mod_ttos_stat(mp_obj_t path_obj) {
    const char *path = mp_obj_str_get_str(path_obj);
    ttos_stat_t st;
    memset(&st, 0, sizeof(st));
    int64_t rc = ttos_stat(path, &st);
    if (rc < 0) {
        mp_ttos_raise_oserror(rc);
    }

    qstr tq = MP_QSTR_none;
    if (st.type == TTOS_FT_FILE) {
        tq = MP_QSTR_file;
    } else if (st.type == TTOS_FT_DIR) {
        tq = MP_QSTR_dir;
    } else if (st.type == TTOS_FT_LINK) {
        tq = MP_QSTR_link;
    } else if (st.type == TTOS_FT_APP) {
        tq = MP_QSTR_app;
    }

    mp_obj_t d = mp_obj_new_dict(3);
    dict_set_qstr(d, MP_QSTR_size,      mp_obj_new_int_from_ull(st.size));
    dict_set_qstr(d, MP_QSTR_type,      MP_OBJ_NEW_QSTR(tq));
    dict_set_qstr(d, MP_QSTR_read_only, mp_obj_new_bool(st.read_only != 0));
    return d;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_ttos_stat_obj, mod_ttos_stat);

static mp_obj_t mod_ttos_mkdir(mp_obj_t path_obj) {
    int64_t rc = ttos_mkdir(mp_obj_str_get_str(path_obj));
    if (rc < 0) {
        mp_ttos_raise_oserror(rc);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_ttos_mkdir_obj, mod_ttos_mkdir);

static mp_obj_t mod_ttos_remove(mp_obj_t path_obj) {
    int64_t rc = ttos_unlink(mp_obj_str_get_str(path_obj));
    if (rc < 0) {
        mp_ttos_raise_oserror(rc);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_ttos_remove_obj, mod_ttos_remove);

static mp_obj_t mod_ttos_rename(mp_obj_t from_obj, mp_obj_t to_obj) {
    int64_t rc = ttos_rename(mp_obj_str_get_str(from_obj), mp_obj_str_get_str(to_obj));
    if (rc < 0) {
        mp_ttos_raise_oserror(rc);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(mod_ttos_rename_obj, mod_ttos_rename);

static mp_obj_t mod_ttos_cap_request(mp_obj_t kw_obj) {
    const char *kw = mp_obj_str_get_str(kw_obj);
    uint64_t cap = 0;
    if (strcmp(kw, "console") == 0) {
        cap = TTOS_CAP_CONSOLE;
    } else if (strcmp(kw, "gui") == 0) {
        cap = TTOS_CAP_GUI;
    } else if (strcmp(kw, "fs_read") == 0) {
        cap = TTOS_CAP_FS_READ;
    } else if (strcmp(kw, "fs_write") == 0) {
        cap = TTOS_CAP_FS_WRITE;
    } else if (strcmp(kw, "fs_system") == 0) {
        cap = TTOS_CAP_FS_SYSTEM;
    } else if (strcmp(kw, "proc") == 0) {
        cap = TTOS_CAP_PROC;
    } else if (strcmp(kw, "sysinfo") == 0) {
        cap = TTOS_CAP_SYSINFO;
    } else if (strcmp(kw, "net") == 0) {
        cap = TTOS_CAP_NET;
    } else if (strcmp(kw, "vault") == 0) {
        cap = TTOS_CAP_VAULT;
    } else if (strcmp(kw, "clipboard") == 0) {
        cap = TTOS_CAP_CLIPBOARD;
    } else if (strcmp(kw, "ai") == 0) {
        cap = TTOS_CAP_AI;
    } else if (strcmp(kw, "net_raw") == 0) {          /* spec rev 9 §7.7 */
        cap = TTOS_CAP_NET_RAW;
    } else if (strcmp(kw, "sys_admin") == 0) {
        cap = TTOS_CAP_SYS_ADMIN;
    } else {
        mp_raise_ValueError(MP_ERROR_TEXT("unknown capability"));
    }

    int64_t rc = ttos_cap_request(cap);
    if (rc == 1) {
        return mp_const_true;
    }
    if (rc == TTOS_ERR_PERM) {
        return mp_const_false;
    }
    if (rc < 0) {
        mp_ttos_raise_oserror(rc);
    }
    return mp_const_false;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_ttos_cap_request_obj, mod_ttos_cap_request);

/* ---- network & AI bridge (spec rev 6 §7.7) ----------------------------------
 * Errors stay OSError(code, ttos_strerror(code)) with a NEGATIVE TTOS_ERR_*
 * (unlike module `socket`, which uses positive POSIX errno values). */

#define TTOS_PY_PING_DEFAULT_MS  2000
#define TTOS_PY_AI_DEFAULT_MS    60000

static mp_obj_t mac_str(const uint8_t mac[6]) {
    static const char hex[] = "0123456789abcdef";
    char buf[17];
    for (size_t i = 0; i < 6; ++i) {
        buf[i * 3]     = hex[(mac[i] >> 4) & 0x0Fu];
        buf[i * 3 + 1] = hex[mac[i] & 0x0Fu];
        if (i < 5) {
            buf[i * 3 + 2] = ':';
        }
    }
    return mp_obj_new_str(buf, sizeof(buf));
}

static mp_obj_t mod_ttos_net_info(void) {
    ttos_net_info_t ni;
    memset(&ni, 0, sizeof(ni));
    int64_t rc = ttos_net_info(&ni);
    if (rc < 0) {
        mp_ttos_raise_oserror(rc);
    }

    mp_obj_t d = mp_obj_new_dict(21);
    dict_set_qstr(d, MP_QSTR_present,       mp_obj_new_bool(ni.present != 0));
    dict_set_qstr(d, MP_QSTR_link_up,       mp_obj_new_bool(ni.link_up != 0));
    dict_set_qstr(d, MP_QSTR_configured,    mp_obj_new_bool(ni.configured != 0));
    dict_set_qstr(d, MP_QSTR_killswitch,    mp_obj_new_bool(ni.killswitch != 0));
    dict_set_qstr(d, MP_QSTR_mac,           mac_str(ni.mac));
    dict_set_qstr(d, MP_QSTR_ip,            mp_ttos_ipv4_str(ni.ip));
    dict_set_qstr(d, MP_QSTR_gateway,       mp_ttos_ipv4_str(ni.gateway));
    dict_set_qstr(d, MP_QSTR_dns,           mp_ttos_ipv4_str(ni.dns));
    dict_set_qstr(d, MP_QSTR_prefix_len,    mp_obj_new_int_from_uint(ni.prefix_len));
    dict_set_qstr(d, MP_QSTR_dhcp_state,    mp_obj_new_int_from_uint(ni.dhcp_state));
    dict_set_qstr(d, MP_QSTR_active_conns,  mp_obj_new_int_from_uint(ni.active_conns));
    dict_set_qstr(d, MP_QSTR_rx_packets,    mp_obj_new_int_from_ull(ni.rx_packets));
    dict_set_qstr(d, MP_QSTR_tx_packets,    mp_obj_new_int_from_ull(ni.tx_packets));
    dict_set_qstr(d, MP_QSTR_rx_bytes,      mp_obj_new_int_from_ull(ni.rx_bytes));
    dict_set_qstr(d, MP_QSTR_tx_bytes,      mp_obj_new_int_from_ull(ni.tx_bytes));
    dict_set_qstr(d, MP_QSTR_in_blocked,    mp_obj_new_int_from_ull(ni.in_blocked));
    dict_set_qstr(d, MP_QSTR_out_blocked,   mp_obj_new_int_from_ull(ni.out_blocked));
    dict_set_qstr(d, MP_QSTR_rx_rate,       mp_obj_new_int_from_uint(ni.rx_rate));
    dict_set_qstr(d, MP_QSTR_tx_rate,       mp_obj_new_int_from_uint(ni.tx_rate));
    dict_set_qstr(d, MP_QSTR_last_block_ms, mp_obj_new_int_from_ull(ni.last_block_ms));
    size_t nlen = strnlen(ni.nic, sizeof(ni.nic));
    dict_set_qstr(d, MP_QSTR_nic,           mp_obj_new_str(ni.nic, nlen));
    return d;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_ttos_net_info_obj, mod_ttos_net_info);

static mp_obj_t mod_ttos_connections(void) {
    ttos_net_conn_t *conns = m_new(ttos_net_conn_t, TTOS_NET_CONN_MAX);
    memset(conns, 0, sizeof(ttos_net_conn_t) * TTOS_NET_CONN_MAX);
    int64_t cnt = ttos_net_conns(conns, TTOS_NET_CONN_MAX);
    if (cnt < 0) {
        m_del(ttos_net_conn_t, conns, TTOS_NET_CONN_MAX);
        mp_ttos_raise_oserror(cnt);
    }
    if (cnt > (int64_t)TTOS_NET_CONN_MAX) {
        cnt = (int64_t)TTOS_NET_CONN_MAX;
    }

    mp_obj_t list = mp_obj_new_list(0, NULL);
    for (int64_t i = 0; i < cnt; ++i) {
        const ttos_net_conn_t *c = &conns[i];
        mp_obj_t d = mp_obj_new_dict(10);
        dict_set_qstr(d, MP_QSTR_id,          mp_obj_new_int_from_uint(c->id));
        dict_set_qstr(d, MP_QSTR_pid,         mp_obj_new_int_from_uint(c->pid));
        size_t alen = strnlen(c->app, sizeof(c->app));
        dict_set_qstr(d, MP_QSTR_app,         mp_obj_new_str(c->app, alen));
        dict_set_qstr(d, MP_QSTR_proto,
                      MP_OBJ_NEW_QSTR(c->proto == TTOS_NET_TCP ? MP_QSTR_tcp : MP_QSTR_udp));
        dict_set_qstr(d, MP_QSTR_state,       mp_obj_new_int_from_uint(c->state));
        dict_set_qstr(d, MP_QSTR_local_port,  mp_obj_new_int_from_uint(c->local_port));
        dict_set_qstr(d, MP_QSTR_remote,      mp_ttos_ipv4_str(c->remote_addr));
        dict_set_qstr(d, MP_QSTR_remote_port, mp_obj_new_int_from_uint(c->remote_port));
        dict_set_qstr(d, MP_QSTR_rx_bytes,    mp_obj_new_int_from_ull(c->rx_bytes));
        dict_set_qstr(d, MP_QSTR_tx_bytes,    mp_obj_new_int_from_ull(c->tx_bytes));
        mp_obj_list_append(list, d);
    }
    m_del(ttos_net_conn_t, conns, TTOS_NET_CONN_MAX);
    return list;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_ttos_connections_obj, mod_ttos_connections);

/* ping(host, timeout_ms=2000) -> rtt in ms. Names are resolved with 5000 ms. */
static mp_obj_t mod_ttos_ping(size_t n_args, const mp_obj_t *args) {
    const char *host = mp_obj_str_get_str(args[0]);
    mp_int_t tmo = (n_args >= 2) ? mp_obj_get_int(args[1]) : TTOS_PY_PING_DEFAULT_MS;
    ttos_sockaddr_t to;
    memset(&to, 0, sizeof(to));
    int64_t rc = mp_ttos_resolve_host(host, to.addr);
    if (rc < 0) {
        mp_ttos_raise_oserror(rc);
    }
    rc = ttos_net_ping(&to, (int64_t)tmo);
    if (rc < 0) {
        mp_ttos_raise_oserror(rc);
    }
    return mp_obj_new_int_from_ll(rc);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mod_ttos_ping_obj, 1, 2, mod_ttos_ping);

/* killswitch() -> None. Ring 3 can only switch the kill switch on (spec §9.8). */
static mp_obj_t mod_ttos_killswitch(void) {
    int64_t rc = ttos_net_killswitch(TTOS_NET_KILL_ON);
    if (rc < 0) {
        mp_ttos_raise_oserror(rc);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_ttos_killswitch_obj, mod_ttos_killswitch);

/* ai_ask(prompt, timeout_ms=60000) -> str (UTF-8, invalid sequences replaced). */
static mp_obj_t mod_ttos_ai_ask(size_t n_args, const mp_obj_t *args) {
    size_t plen = 0;
    const char *prompt = mp_obj_str_get_data(args[0], &plen);
    mp_int_t tmo = (n_args >= 2) ? mp_obj_get_int(args[1]) : TTOS_PY_AI_DEFAULT_MS;
    char *out = m_new(char, TTOS_AI_ANSWER_MAX);
    int64_t rc = ttos_ai_ask(prompt, plen, out, TTOS_AI_ANSWER_MAX, (int64_t)tmo);
    if (rc < 0) {
        m_del(char, out, TTOS_AI_ANSWER_MAX);
        mp_ttos_raise_oserror(rc);
    }
    size_t n = (rc > (int64_t)TTOS_AI_ANSWER_MAX) ? TTOS_AI_ANSWER_MAX : (size_t)rc;
    mp_obj_t s = mp_ttos_new_str_lossy((const uint8_t *)out, n);
    m_del(char, out, TTOS_AI_ANSWER_MAX);
    return s;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mod_ttos_ai_ask_obj, 1, 2, mod_ttos_ai_ask);

/* ---- clipboard (spec rev 7 §4.7, §7.7) --------------------------------------
 * Errors -> OSError(code, ttos_strerror(code)) with a NEGATIVE TTOS_ERR_*.
 * Temporary buffers are zeroed before they are released (content may be a
 * password copied by the user). */

/* clipboard_get() -> str (UTF-8, invalid sequences replaced). One syscall with
 * a TTOS_CLIP_MAX buffer, so the content cannot change between size and copy. */
static mp_obj_t mod_ttos_clipboard_get(void) {
    char *buf = m_new(char, TTOS_CLIP_MAX);
    int64_t rc = ttos_clipboard_get(buf, TTOS_CLIP_MAX);
    if (rc < 0) {
        memset(buf, 0, TTOS_CLIP_MAX);
        m_del(char, buf, TTOS_CLIP_MAX);
        mp_ttos_raise_oserror(rc);
    }
    size_t n = (rc > (int64_t)TTOS_CLIP_MAX) ? (size_t)TTOS_CLIP_MAX : (size_t)rc;
    mp_obj_t s = mp_ttos_new_str_lossy((const uint8_t *)buf, n);
    memset(buf, 0, TTOS_CLIP_MAX);
    m_del(char, buf, TTOS_CLIP_MAX);
    return s;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_ttos_clipboard_get_obj, mod_ttos_clipboard_get);

/* clipboard_set(s): s is a str or a buffer (bytes, bytearray, ...), else TypeError. */
static mp_obj_t mod_ttos_clipboard_set(mp_obj_t data_obj) {
    const char *data;
    size_t len;
    if (mp_obj_is_str(data_obj)) {
        data = mp_obj_str_get_data(data_obj, &len);
    } else {
        mp_buffer_info_t bufinfo;
        if (!mp_get_buffer(data_obj, &bufinfo, MP_BUFFER_READ)) {
            mp_raise_TypeError(MP_ERROR_TEXT("clipboard_set expects str or buffer"));
        }
        data = (const char *)bufinfo.buf;
        len = bufinfo.len;
    }
    int64_t rc = ttos_clipboard_set(data, len);
    if (rc < 0) {
        mp_ttos_raise_oserror(rc);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_ttos_clipboard_set_obj, mod_ttos_clipboard_set);

static mp_obj_t mod_ttos_clipboard_clear(void) {
    int64_t rc = ttos_clipboard_clear();
    if (rc < 0) {
        mp_ttos_raise_oserror(rc);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_ttos_clipboard_clear_obj, mod_ttos_clipboard_clear);

static const mp_rom_map_elem_t mp_module_ttos_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__),    MP_ROM_QSTR(MP_QSTR_ttos) },
    { MP_ROM_QSTR(MP_QSTR_getpid),      MP_ROM_PTR(&mod_ttos_getpid_obj) },
    { MP_ROM_QSTR(MP_QSTR_uptime_ms),   MP_ROM_PTR(&mod_ttos_uptime_ms_obj) },
    { MP_ROM_QSTR(MP_QSTR_log),         MP_ROM_PTR(&mod_ttos_log_obj) },
    { MP_ROM_QSTR(MP_QSTR_sysinfo),     MP_ROM_PTR(&mod_ttos_sysinfo_obj) },
    { MP_ROM_QSTR(MP_QSTR_procs),       MP_ROM_PTR(&mod_ttos_procs_obj) },
    { MP_ROM_QSTR(MP_QSTR_listdir),     MP_ROM_PTR(&mod_ttos_listdir_obj) },
    { MP_ROM_QSTR(MP_QSTR_stat),        MP_ROM_PTR(&mod_ttos_stat_obj) },
    { MP_ROM_QSTR(MP_QSTR_mkdir),       MP_ROM_PTR(&mod_ttos_mkdir_obj) },
    { MP_ROM_QSTR(MP_QSTR_remove),      MP_ROM_PTR(&mod_ttos_remove_obj) },
    { MP_ROM_QSTR(MP_QSTR_rename),      MP_ROM_PTR(&mod_ttos_rename_obj) },
    { MP_ROM_QSTR(MP_QSTR_cap_request), MP_ROM_PTR(&mod_ttos_cap_request_obj) },
    { MP_ROM_QSTR(MP_QSTR_net_info),    MP_ROM_PTR(&mod_ttos_net_info_obj) },
    { MP_ROM_QSTR(MP_QSTR_connections), MP_ROM_PTR(&mod_ttos_connections_obj) },
    { MP_ROM_QSTR(MP_QSTR_ping),        MP_ROM_PTR(&mod_ttos_ping_obj) },
    { MP_ROM_QSTR(MP_QSTR_killswitch),  MP_ROM_PTR(&mod_ttos_killswitch_obj) },
    { MP_ROM_QSTR(MP_QSTR_ai_ask),      MP_ROM_PTR(&mod_ttos_ai_ask_obj) },
    { MP_ROM_QSTR(MP_QSTR_clipboard_get),   MP_ROM_PTR(&mod_ttos_clipboard_get_obj) },
    { MP_ROM_QSTR(MP_QSTR_clipboard_set),   MP_ROM_PTR(&mod_ttos_clipboard_set_obj) },
    { MP_ROM_QSTR(MP_QSTR_clipboard_clear), MP_ROM_PTR(&mod_ttos_clipboard_clear_obj) },
};
static MP_DEFINE_CONST_DICT(mp_module_ttos_globals, mp_module_ttos_globals_table);

const mp_obj_module_t mp_module_ttos = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&mp_module_ttos_globals,
};

MP_REGISTER_MODULE(MP_QSTR_ttos, mp_module_ttos);
