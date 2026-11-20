/* TTOS 1.0 - MicroPython module `ttos` (spec rev 4 §7.7) */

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
};
static MP_DEFINE_CONST_DICT(mp_module_ttos_globals, mp_module_ttos_globals_table);

const mp_obj_module_t mp_module_ttos = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&mp_module_ttos_globals,
};

MP_REGISTER_MODULE(MP_QSTR_ttos, mp_module_ttos);
