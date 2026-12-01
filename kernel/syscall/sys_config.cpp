#include "syscall/syscall.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/serial.hpp"
#include "fs/initrd.hpp"
#include "fs/vfs.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "power/power.hpp"
#include "ttos/abi/ai.h"
#include "ttos/abi/caps.h"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/sys.h"

/*
 * TTOS 1.0 - System configuration & network administration, syscalls 64..65
 * (spec rev 10 §4.15, §4.16).
 *
 *   64 SYS_CONFIG   read the configuration (SYSINFO), theme, keyboard layout,
 *                   IPv4, AI route, TTFS lock (SYS_ADMIN), TTFS / vault password
 *                   change through the kernel popup (declared SYS_ADMIN / VAULT)
 *   65 NET_ADMIN    kill switch, connection abort, revoke caps, read the caps of
 *                   another process (SYS_ADMIN)
 *
 * Order in every operation (§0.4.11, §9.5): unknown op -> INVAL, then the
 * arguments (INVAL / FAULT), then the cap (prompt). An invalid call never opens
 * a popup. Session actions (theme, TTFS lock) are only queued for pid 0 (E20);
 * passwords are typed into a kernel popup and checked by pid 0 (E21), this file
 * only opens it and waits for its result. Passwords are never logged.
 */

#ifndef TTOS_RELEASE
#define TTOS_RELEASE 0
#endif

static_assert(TTOS_SYS_SYS_CONFIG == 64 && TTOS_SYS_NET_ADMIN == 65, "syscall numbering (spec rev 10 4.4)");
static_assert(TTOS_SYS_COUNT == 66, "TTOS_SYS_COUNT (spec rev 10 4.4)");

// ---- layout identity ttos_ipcfg_t <-> ttnet_ipcfg_t (spec rev 10 §10.12) --------
#define TTOS_CFG_SAME_FIELD(a, b, f)                                                \
    static_assert(offsetof(a, f) == offsetof(b, f) && sizeof(a::f) == sizeof(b::f), \
                  #a "." #f " == " #b "." #f)

static_assert(sizeof(ttos_ipcfg_t) == sizeof(ttnet_ipcfg_t), "ipcfg size");
TTOS_CFG_SAME_FIELD(ttos_ipcfg_t, ttnet_ipcfg_t, mode);
TTOS_CFG_SAME_FIELD(ttos_ipcfg_t, ttnet_ipcfg_t, prefix_len);
TTOS_CFG_SAME_FIELD(ttos_ipcfg_t, ttnet_ipcfg_t, persist);
TTOS_CFG_SAME_FIELD(ttos_ipcfg_t, ttnet_ipcfg_t, source);
TTOS_CFG_SAME_FIELD(ttos_ipcfg_t, ttnet_ipcfg_t, ip);
TTOS_CFG_SAME_FIELD(ttos_ipcfg_t, ttnet_ipcfg_t, gateway);
TTOS_CFG_SAME_FIELD(ttos_ipcfg_t, ttnet_ipcfg_t, dns);
static_assert(TTOS_IPCFG_DHCP == TTNET_IPCFG_DHCP && TTOS_IPCFG_STATIC == TTNET_IPCFG_STATIC,
              "ipcfg modes (spec rev 10 10.12)");

static_assert(sizeof(ttos_sysconfig_t) == 48 && sizeof(ttos_ai_model_t) == 32 &&
                  sizeof(ttos_proc_caps_t) == 32,
              "SYS_CONFIG / NET_ADMIN structures (spec rev 10 10.12)");
static_assert(TTOS_CFG_PERSIST == 0x100 && (TTOS_AI_ROUTE_LOCAL & ~0xFFu) == 0 &&
                  (TTOS_AI_ROUTE_HOST & ~0xFFu) == 0,
              "SET_AI_ROUTE encoding (spec rev 10 4.15)");
static_assert(TTOS_CAP_ALL_DEFINED < (1ULL << 63), "cap mask fits");

namespace ttos::sys::detail {

namespace {

using ttos::drivers::KeyLayout;
using ttos::drivers::Keyboard;
using ttos::drivers::Serial;
using ttos::fs::ModelStore;
using ttos::fs::Vfs;
using ttos::gui::Wm;
using ttos::proc::detail::Task;

constexpr uint32_t SPEC_REV        = 10;
constexpr char     VERSION[]       = "1.0.0";
constexpr size_t   MODELS_MAX      = 16;                       // AI_MODELS (§4.15)
constexpr size_t   MODEL_NAME_MAX  = TTOS_AI_MODEL_NAME_MAX;   // incl. NUL
constexpr char     MODEL_FILE[]    = "/model.bin";
constexpr size_t   DEFAULT_BUF     = 64;

static_assert(sizeof(VERSION) <= sizeof(ttos_sysconfig_t::version), "version fits");

void secure_free(void* p, size_t len) {
    if (!p) {
        return;
    }
    proc::detail::mem_zero(p, len);
    kfree(p);
}

// The target of a pid argument (NET_ADMIN REVOKE / PROC_CAPS): pid 0 -> PERM,
// unknown or already exited -> SRCH, else TTOS_OK.
int64_t check_target_pid(uint64_t arg, uint32_t* pid_out) {
    if (arg == proc::KERNEL_PID) {
        return TTOS_ERR_PERM;
    }
    if (arg > UINT32_MAX) {
        return TTOS_ERR_SRCH;
    }
    const uint32_t pid = static_cast<uint32_t>(arg);
    const Task* target = proc::detail::task_by_pid(pid);
    if (!target || target->state == proc::detail::TaskState::ZOMBIE) {
        return TTOS_ERR_SRCH;
    }
    *pid_out = pid;
    return TTOS_OK;
}

uint8_t kbd_layout_abi() {
    return (Keyboard::layout() == KeyLayout::US_QWERTY) ? static_cast<uint8_t>(TTOS_KBD_US)
                                                        : static_cast<uint8_t>(TTOS_KBD_DE);
}

// ---- AI_MODELS helpers (ModelStore, spec rev 8 §5.13, §7.18) ---------------------

char lower_ascii(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

// Alphabetical without case, ties by byte order (cr_sched_abi.md M6b no. 7).
int name_cmp(const char* a, const char* b) {
    size_t i = 0;
    for (;; ++i) {
        const char ca = lower_ascii(a[i]);
        const char cb = lower_ascii(b[i]);
        if (ca != cb) {
            return (static_cast<uint8_t>(ca) < static_cast<uint8_t>(cb)) ? -1 : 1;
        }
        if (ca == '\0') {
            break;
        }
    }
    for (i = 0;; ++i) {
        if (a[i] != b[i]) {
            return (static_cast<uint8_t>(a[i]) < static_cast<uint8_t>(b[i])) ? -1 : 1;
        }
        if (a[i] == '\0') {
            return 0;
        }
    }
}

// "<name>/model.bin" with a non-empty name that fits ttos_ai_model_t.name.
// Writes the name (NUL-terminated) and returns true.
bool model_name_of(const fs::InitrdEntry* e, char* name) {
    if (!e || e->is_dir || !e->path) {
        return false;
    }
    const size_t suffix = sizeof(MODEL_FILE) - 1;
    const size_t len = proc::detail::str_len(e->path, 256);
    if (len <= suffix || len - suffix >= MODEL_NAME_MAX) {
        return false;
    }
    const size_t nlen = len - suffix;
    for (size_t i = 0; i < suffix; ++i) {
        if (e->path[nlen + i] != MODEL_FILE[i]) {
            return false;
        }
    }
    for (size_t i = 0; i < nlen; ++i) {
        if (e->path[i] == '/') {
            return false;   // only directories directly below /models
        }
    }
    proc::detail::mem_copy(name, e->path, nlen);
    name[nlen] = '\0';
    return true;
}

// First line of /models/default without surrounding white space, "" if absent.
void default_model_name(char* out, size_t cap) {
    out[0] = '\0';
    const fs::InitrdEntry* e = ModelStore::find("default");
    if (!e || e->is_dir || !e->data || e->size == 0) {
        return;
    }
    size_t s = 0;
    size_t end = (e->size < DEFAULT_BUF) ? static_cast<size_t>(e->size) : DEFAULT_BUF;
    for (size_t i = 0; i < end; ++i) {
        if (e->data[i] == '\n' || e->data[i] == '\r') {
            end = i;
            break;
        }
    }
    auto is_space = [](uint8_t c) { return c == ' ' || c == '\t'; };
    while (s < end && is_space(e->data[s])) {
        ++s;
    }
    while (end > s && is_space(e->data[end - 1])) {
        --end;
    }
    if (end - s == 0 || end - s >= cap) {
        return;
    }
    proc::detail::mem_copy(out, e->data + s, end - s);
    out[end - s] = '\0';
}

// Collects up to `max` models alphabetically into out[] (names, sizes, flags).
size_t collect_models(ttos_ai_model_t* out, size_t max) {
    if (!ModelStore::ready()) {
        return 0;
    }
    auto* all = static_cast<ttos_ai_model_t*>(kzalloc(MODELS_MAX * sizeof(ttos_ai_model_t)));
    if (!all) {
        return 0;
    }
    size_t n = 0;
    char name[MODEL_NAME_MAX];
    const size_t count = ModelStore::count();
    for (size_t i = 0; i < count; ++i) {
        const fs::InitrdEntry* e = ModelStore::at(i);
        if (!model_name_of(e, name)) {
            continue;
        }
        // Insert sorted; beyond MODELS_MAX only names that sort earlier displace the last.
        size_t pos = n;
        while (pos > 0 && name_cmp(name, all[pos - 1].name) < 0) {
            --pos;
        }
        if (pos >= MODELS_MAX) {
            continue;
        }
        const size_t last = (n < MODELS_MAX) ? n : (MODELS_MAX - 1);
        for (size_t k = last; k > pos; --k) {
            all[k] = all[k - 1];
        }
        proc::detail::mem_zero(&all[pos], sizeof(all[pos]));
        proc::detail::str_copy(all[pos].name, sizeof(all[pos].name), name);
        all[pos].size_kib = static_cast<uint32_t>((e->size + 1023u) / 1024u);
        if (n < MODELS_MAX) {
            ++n;
        }
    }

    // DEFAULT: /models/default if it names an existing model, else the first one
    // (spec rev 8 §7.18, cr_sched_abi.md M6b no. 7).
    char def[DEFAULT_BUF];
    default_model_name(def, sizeof(def));
    size_t def_idx = 0;
    if (def[0] != '\0') {
        for (size_t i = 0; i < n; ++i) {
            if (proc::detail::str_eq(all[i].name, def)) {
                def_idx = i;
                break;
            }
        }
    }
    if (n > 0) {
        all[def_idx].flags |= TTOS_AI_MODEL_F_DEFAULT;
    }

    // LOADED: the model the local engine currently holds.
    auto* info = static_cast<ttos_ai_info_t*>(kzalloc(sizeof(ttos_ai_info_t)));
    if (info) {
        ttai_get_info(info);
        info->local_model[sizeof(info->local_model) - 1] = '\0';
        if (info->local_model[0] != '\0') {
            for (size_t i = 0; i < n; ++i) {
                if (proc::detail::str_eq(all[i].name, info->local_model)) {
                    all[i].flags |= TTOS_AI_MODEL_F_LOADED;
                }
            }
        }
        secure_free(info, sizeof(ttos_ai_info_t));
    }

    if (n > max) {
        n = max;
    }
    proc::detail::mem_copy(out, all, n * sizeof(ttos_ai_model_t));
    secure_free(all, MODELS_MAX * sizeof(ttos_ai_model_t));
    return n;
}

// ---- SYS_CONFIG operations (§4.15) -------------------------------------------------

int64_t cfg_get(Task* t, uint64_t buf_u, uint64_t len) {
    if (len != sizeof(ttos_sysconfig_t)) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = require_cap(t, TTOS_CAP_SYSINFO);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (buf_u == 0 || !user_range_ok(buf_u, sizeof(ttos_sysconfig_t), true)) {
        return TTOS_ERR_FAULT;
    }
    ttos_sysconfig_t c;
    proc::detail::mem_zero(&c, sizeof(c));
    c.dark = Wm::is_dark() ? 1 : 0;
    c.kbd_layout = kbd_layout_abi();
    c.release = TTOS_RELEASE ? 1 : 0;
    c.stealth = Vfs::stats().stealth_mode ? 1 : 0;
    c.ttfs_unlocked = Vfs::is_unlocked() ? 1 : 0;
    c.acpi = power::acpi_available() ? 1 : 0;
    c.killswitch = ttnet_killswitch() ? 1 : 0;
    c.ai_route = static_cast<uint8_t>(ttai_route());
    c.spec_rev = SPEC_REV;
    ttnet_ipcfg_t ip;
    proc::detail::mem_zero(&ip, sizeof(ip));
    ttnet_get_ipcfg(&ip);
    proc::detail::mem_copy(&c.ipcfg, &ip, sizeof(c.ipcfg));   // layout identical (static_assert)
    proc::detail::str_copy(c.version, sizeof(c.version), VERSION);
    return copy_to_user(buf_u, &c, sizeof(c));
}

int64_t cfg_set_theme(Task* t, uint64_t arg) {
    if (arg > 1) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = require_cap(t, TTOS_CAP_SYS_ADMIN);
    if (rc != TTOS_OK) {
        return rc;
    }
    rc = Wm::queue_session(Wm::SESSION_THEME, static_cast<int64_t>(arg));   // E20
    if (rc != TTOS_OK) {
        return rc;   // LIMIT
    }
    Serial::info("TTOS_CONFIG theme=%s by=%u", (arg == 1) ? "dark" : "light", t->pid);
    return TTOS_OK;
}

int64_t cfg_set_kbd_layout(Task* t, uint64_t arg) {
    if (arg != TTOS_KBD_DE && arg != TTOS_KBD_US) {
        return TTOS_ERR_INVAL;
    }
    const int64_t rc = require_cap(t, TTOS_CAP_SYS_ADMIN);
    if (rc != TTOS_OK) {
        return rc;
    }
    const bool us = (arg == TTOS_KBD_US);
    Keyboard::set_layout(us ? KeyLayout::US_QWERTY : KeyLayout::DE_QWERTZ);   // allowed by E20
    Serial::info("TTOS_CONFIG kbd=%s by=%u", us ? "us" : "de", t->pid);
    return TTOS_OK;
}

int64_t cfg_set_ipcfg(Task* t, uint64_t buf_u, uint64_t len) {
    if (len != sizeof(ttos_ipcfg_t)) {
        return TTOS_ERR_INVAL;
    }
    ttnet_ipcfg_t cfg;
    int64_t rc = copy_from_user(&cfg, buf_u, sizeof(cfg));
    if (rc != TTOS_OK) {
        return rc;   // FAULT
    }
    if (cfg.mode != TTOS_IPCFG_DHCP && cfg.mode != TTOS_IPCFG_STATIC) {
        return TTOS_ERR_INVAL;
    }
    if (cfg.persist > 1) {
        return TTOS_ERR_INVAL;
    }
    if (cfg.mode == TTOS_IPCFG_STATIC) {
        if (cfg.prefix_len < 1 || cfg.prefix_len > 30) {
            return TTOS_ERR_INVAL;
        }
        if (cfg.ip[0] == 0 && cfg.ip[1] == 0 && cfg.ip[2] == 0 && cfg.ip[3] == 0) {
            return TTOS_ERR_INVAL;
        }
    }
    rc = require_cap(t, TTOS_CAP_SYS_ADMIN);
    if (rc != TTOS_OK) {
        return rc;
    }
    cfg.source = TTNET_IPCFG_SRC_USER;
    rc = ttnet_set_ipcfg(&cfg);
    if (rc != TTOS_OK) {
        return rc;   // NETDOWN (no NIC), INVAL
    }
    Serial::info("TTOS_CONFIG ipcfg mode=%s persist=%u by=%u",
                 (cfg.mode == TTOS_IPCFG_STATIC) ? "static" : "dhcp",
                 static_cast<unsigned>(cfg.persist), t->pid);
    return TTOS_OK;
}

int64_t cfg_set_ai_route(Task* t, uint64_t arg) {
    const uint64_t route = arg & 0xFFu;
    if ((route != TTOS_AI_ROUTE_LOCAL && route != TTOS_AI_ROUTE_HOST) ||
        (arg & ~static_cast<uint64_t>(0x1FFu)) != 0) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = require_cap(t, TTOS_CAP_SYS_ADMIN);
    if (rc != TTOS_OK) {
        return rc;
    }
    const bool persist = (arg & TTOS_CFG_PERSIST) != 0;
    rc = ttai_set_route(static_cast<uint32_t>(route), persist);
    if (rc != TTOS_OK) {
        return rc;
    }
    Serial::info("TTOS_CONFIG ai_route=%s persist=%u by=%u",
                 (route == TTOS_AI_ROUTE_HOST) ? "host" : "local", persist ? 1u : 0u, t->pid);
    return TTOS_OK;
}

int64_t cfg_ai_models(Task* t, uint64_t buf_u, uint64_t len) {
    const size_t esz = sizeof(ttos_ai_model_t);
    if (len < esz || (len % esz) != 0) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = require_cap(t, TTOS_CAP_SYSINFO);
    if (rc != TTOS_OK) {
        return rc;
    }
    size_t max = static_cast<size_t>(len / esz);
    if (max > MODELS_MAX) {
        max = MODELS_MAX;
    }
    if (buf_u == 0 || !user_range_ok(buf_u, max * esz, true)) {
        return TTOS_ERR_FAULT;
    }
    auto* out = static_cast<ttos_ai_model_t*>(kzalloc(MODELS_MAX * esz));
    if (!out) {
        return TTOS_ERR_NOMEM;
    }
    const size_t n = collect_models(out, max);
    rc = TTOS_OK;
    if (n > 0) {
        rc = copy_to_user(buf_u, out, n * esz);
    }
    secure_free(out, MODELS_MAX * esz);
    return (rc == TTOS_OK) ? static_cast<int64_t>(n) : rc;
}

int64_t cfg_ttfs_lock(Task* t) {
    const int64_t rc = require_cap(t, TTOS_CAP_SYS_ADMIN);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (Vfs::stats().stealth_mode) {
        return TTOS_ERR_PERM;
    }
    if (!Vfs::is_unlocked()) {
        return TTOS_OK;   // already locked
    }
    const int64_t qrc = Wm::queue_session(Wm::SESSION_TTFS_LOCK, 0);   // E20
    if (qrc != TTOS_OK) {
        return qrc;   // LIMIT
    }
    Serial::info("TTOS_TTFS_LOCK by=%u", t->pid);
    return TTOS_OK;
}

// A password popup opened by this syscall (restart context, E7/E21).
bool password_popup_pending(const Task* t, uint32_t mode) {
    return t->restart.valid && t->restart.prompt_id > 0 && t->restart.vault_mode == mode;
}

int64_t cfg_ttfs_password(Task* t) {
    int64_t rc;
    if (password_popup_pending(t, VAULT_MODE_TTFS_CHANGE)) {
        rc = vault_popup(t, VAULT_MODE_TTFS_CHANGE);   // result 1 -> OK, 2 -> PERM
    } else {
        // Declared sys_admin is enough: the popup asks for the old password (§0.2).
        if (ttsb_check(t->pid, TTOS_CAP_SYS_ADMIN) == TTSB_DENY) {
            return TTOS_ERR_PERM;
        }
        if (Vfs::stats().stealth_mode) {
            return TTOS_ERR_PERM;
        }
        if (!Vfs::is_unlocked()) {
            return TTOS_ERR_LOCKED;
        }
        rc = vault_popup(t, VAULT_MODE_TTFS_CHANGE);   // opens, LIMIT -> waits (E7)
    }
    if (rc == TTOS_OK) {
        Serial::info("TTOS_CONFIG ttfs_password by=%u", t->pid);
    }
    return rc;
}

int64_t cfg_vault_password(Task* t) {
    int64_t rc;
    if (password_popup_pending(t, VAULT_MODE_VAULT_CHANGE)) {
        rc = vault_popup(t, VAULT_MODE_VAULT_CHANGE);
    } else {
        if (ttsb_check(t->pid, TTOS_CAP_VAULT) == TTSB_DENY) {
            return TTOS_ERR_PERM;
        }
        if (!Vfs::is_unlocked()) {
            return TTOS_ERR_LOCKED;
        }
        if (Vfs::vault_state() == Vfs::VAULT_NONE) {
            return TTOS_ERR_NOENT;
        }
        rc = vault_popup(t, VAULT_MODE_VAULT_CHANGE);
    }
    if (rc == TTOS_OK) {
        Serial::info("TTOS_CONFIG vault_password by=%u", t->pid);
    }
    return rc;
}

// ---- NET_ADMIN operations (§4.16), all SYS_ADMIN through the prompt flow ------------

int64_t netadm_killswitch(Task* t, uint64_t arg) {
    if (arg > 1) {
        return TTOS_ERR_INVAL;
    }
    const int64_t rc = require_cap(t, TTOS_CAP_SYS_ADMIN);
    if (rc != TTOS_OK) {
        return rc;
    }
    ttnet_set_killswitch(arg == 1, t->pid);   // net_sec logs TTOS_NET_KILLSWITCH (R23)
    return TTOS_OK;
}

int64_t netadm_conn_abort(Task* t, uint64_t arg) {
    if (arg < 1 || arg > UINT32_MAX) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = require_cap(t, TTOS_CAP_SYS_ADMIN);
    if (rc != TTOS_OK) {
        return rc;
    }
    const uint32_t id = static_cast<uint32_t>(arg);
    rc = ttnet_conn_abort(id);
    if (rc != TTOS_OK) {
        return rc;   // NOENT
    }
    Serial::info("TTOS_NET_ABORT conn=%u by=%u", id, t->pid);
    return TTOS_OK;
}

int64_t netadm_revoke(Task* t, uint64_t arg, uint64_t buf_u, uint64_t len) {
    if (len != sizeof(uint64_t)) {
        return TTOS_ERR_INVAL;
    }
    uint64_t mask = 0;
    int64_t rc = copy_from_user(&mask, buf_u, sizeof(mask));
    if (rc != TTOS_OK) {
        return rc;   // FAULT
    }
    if (mask == 0 || (mask & ~static_cast<uint64_t>(TTOS_CAP_ALL_DEFINED)) != 0) {
        return TTOS_ERR_INVAL;
    }
    uint32_t pid = 0;
    rc = check_target_pid(arg, &pid);   // pid 0 -> PERM, unknown -> SRCH (no popup)
    if (rc != TTOS_OK) {
        return rc;
    }
    rc = require_cap(t, TTOS_CAP_SYS_ADMIN);
    if (rc != TTOS_OK) {
        return rc;
    }
    rc = check_target_pid(arg, &pid);   // the target may have exited during the prompt
    if (rc != TTOS_OK) {
        return rc;
    }
    const uint64_t r = mask & ttsb_granted(pid);
    for (uint32_t b = 0; b < 64; ++b) {
        const uint64_t bit = 1ULL << b;
        if (r & bit) {
            ttsb_resolve(pid, bit, false);   // denied for the lifetime of the process
        }
    }
    Serial::info("TTOS_SB_REVOKE pid=%u caps=0x%lx by=%u", pid, r, t->pid);
    return TTOS_OK;
}

int64_t netadm_proc_caps(Task* t, uint64_t arg, uint64_t buf_u, uint64_t len) {
    if (len != sizeof(ttos_proc_caps_t)) {
        return TTOS_ERR_INVAL;
    }
    uint32_t pid = 0;
    int64_t rc = check_target_pid(arg, &pid);
    if (rc != TTOS_OK) {
        return rc;
    }
    rc = require_cap(t, TTOS_CAP_SYS_ADMIN);
    if (rc != TTOS_OK) {
        return rc;
    }
    rc = check_target_pid(arg, &pid);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (buf_u == 0 || !user_range_ok(buf_u, sizeof(ttos_proc_caps_t), true)) {
        return TTOS_ERR_FAULT;
    }
    ttos_proc_caps_t out;
    proc::detail::mem_zero(&out, sizeof(out));
    out.pid = pid;
    out.declared = ttsb_declared(pid);
    out.granted = ttsb_granted(pid);
    for (uint32_t b = 0; b < 64; ++b) {
        const uint64_t bit = 1ULL << b;
        if ((out.declared & bit) && ttsb_check(pid, bit) == TTSB_DENY) {
            out.denied |= bit;
        }
    }
    return copy_to_user(buf_u, &out, sizeof(out));
}

} // namespace

// 64: SYS_CONFIG(op, arg, buf, len) -- spec rev 10 §4.15.
int64_t sys_sys_config(Task* t, uint64_t op, uint64_t arg, uint64_t buf_u, uint64_t len) {
    switch (op) {
        case TTOS_CFG_GET:            return cfg_get(t, buf_u, len);
        case TTOS_CFG_SET_THEME:      return cfg_set_theme(t, arg);
        case TTOS_CFG_SET_KBD_LAYOUT: return cfg_set_kbd_layout(t, arg);
        case TTOS_CFG_SET_IPCFG:      return cfg_set_ipcfg(t, buf_u, len);
        case TTOS_CFG_SET_AI_ROUTE:   return cfg_set_ai_route(t, arg);
        case TTOS_CFG_AI_MODELS:      return cfg_ai_models(t, buf_u, len);
        case TTOS_CFG_TTFS_LOCK:      return cfg_ttfs_lock(t);
        case TTOS_CFG_TTFS_PASSWORD:  return cfg_ttfs_password(t);
        case TTOS_CFG_VAULT_PASSWORD: return cfg_vault_password(t);
        default:                      return TTOS_ERR_INVAL;
    }
}

// 65: NET_ADMIN(op, arg, buf, len) -- spec rev 10 §4.16.
int64_t sys_net_admin(Task* t, uint64_t op, uint64_t arg, uint64_t buf_u, uint64_t len) {
    switch (op) {
        case TTOS_NETADM_KILLSWITCH: return netadm_killswitch(t, arg);
        case TTOS_NETADM_CONN_ABORT: return netadm_conn_abort(t, arg);
        case TTOS_NETADM_REVOKE:     return netadm_revoke(t, arg, buf_u, len);
        case TTOS_NETADM_PROC_CAPS:  return netadm_proc_caps(t, arg, buf_u, len);
        default:                     return TTOS_ERR_INVAL;
    }
}

} // namespace ttos::sys::detail
