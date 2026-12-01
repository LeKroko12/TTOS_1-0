#include "syscall/syscall.hpp"
#include "drivers/framebuffer.hpp"
#include "drivers/rtc.hpp"
#include "drivers/serial.hpp"
#include "drivers/timer.hpp"
#include "fs/vfs.hpp"
#include "gui/wm.hpp"
#include "mm/address_space.hpp"
#include "mm/heap.hpp"
#include "mm/pmm.hpp"
#include "ttos/abi/caps.h"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/proc.h"

/*
 * TTOS 1.0 - Syscall dispatcher, sandbox/prompt flow, process & system syscalls
 * (spec §4.3 E7, §4.4, §4.5, §9.4). Network syscalls 29..44 live in sys_net.cpp,
 * CLIPBOARD (28) in sys_clip.cpp, MAP_FILE / AI_STREAM / AI_SERVE (45..47) in
 * sys_ai.cpp, NET_POLL and the ring-3 network tools (48..54) in sys_netraw.cpp,
 * administration, DESKTOP and FS_CTL (55..63) in sys_admin.cpp, SYS_CONFIG and
 * NET_ADMIN (64, 65) in sys_config.cpp. The vault flow
 * of all path syscalls (spec rev 9 §4.14) is require_path_cap() below.
 */

static_assert(TTOS_SYS_TIME == 27 && TTOS_SYS_CLIPBOARD == 28 && TTOS_SYS_NET_SOCKET == 29 &&
                  TTOS_SYS_MAP_FILE == 45 && TTOS_SYS_AI_STREAM == 46 && TTOS_SYS_AI_SERVE == 47,
              "syscall numbering (spec rev 8 4.4)");
static_assert(TTOS_SYS_NET_POLL == 48 && TTOS_SYS_NET_FW_LIST == 55 && TTOS_SYS_SB_DB_LIST == 58 &&
                  TTOS_SYS_POWER == 61 && TTOS_SYS_DESKTOP == 62 && TTOS_SYS_FS_CTL == 63,
              "syscall numbering (spec rev 9 4.4)");
static_assert(TTOS_SYS_SYS_CONFIG == 64 && TTOS_SYS_NET_ADMIN == 65,
              "syscall numbering (spec rev 10 4.4)");
static_assert(TTOS_SYS_COUNT == 66, "TTOS_SYS_COUNT (spec rev 10 4.4)");

namespace ttos::sys {

namespace {

using ttos::drivers::Framebuffer;
using ttos::drivers::Serial;
using ttos::drivers::Timer;
using ttos::fs::Vfs;
using ttos::gui::Wm;
using ttos::proc::detail::ExitKind;
using ttos::proc::detail::Task;
using ttos::proc::detail::TaskState;

constexpr uint64_t MAX_SLEEP_MS    = 3600000ULL;
constexpr uint64_t RETRY_STEP_MS   = 10ULL;
constexpr size_t   MAX_ARGS_LEN    = 255;
constexpr size_t   MAX_LOG_LEN     = 256;

int64_t sys_exit(Task* t, uint64_t code) {
    proc::detail::terminate(t, static_cast<int64_t>(code), ExitKind::EXIT);
    return SYS_NORETURN;
}

int64_t sys_yield(Task* t) {
    t->yield_requested = true;
    return TTOS_OK;
}

int64_t sys_sleep_ms(Task* t, uint64_t ms) {
    if (ms > MAX_SLEEP_MS) {
        return TTOS_ERR_INVAL;
    }
    if (ms == 0) {
        t->yield_requested = true;
        return TTOS_OK;
    }
    const uint64_t now = Timer::uptime_ms();
    if (!t->restart.valid) {
        t->restart.valid = true;
        t->restart.start_ms = now;
        t->restart.deadline_ms = now + ms;
    }
    if (now >= t->restart.deadline_ms) {
        return TTOS_OK;
    }
    return detail::block_until(t, t->restart.deadline_ms);
}

int64_t sys_mmap_anon(Task* t, uint64_t len) {
    if (len == 0) {
        return TTOS_ERR_INVAL;
    }
    if (len > mm::USER_MMAP_LIMIT) {
        return TTOS_ERR_NOMEM;
    }
    const uint64_t aligned = (len + mm::Pmm::PAGE_SIZE - 1ULL) & ~(mm::Pmm::PAGE_SIZE - 1ULL);
    if (aligned == 0 || aligned > mm::USER_MMAP_LIMIT - t->mmap_used) {
        return TTOS_ERR_NOMEM;
    }
    const uint64_t va = mm::USER_MMAP_BASE + t->mmap_used;
    const size_t pages = static_cast<size_t>(aligned / mm::Pmm::PAGE_SIZE);
    if (!mm::as_map_anon(t->as, va, pages, mm::AS_WRITE)) {
        return TTOS_ERR_NOMEM;
    }
    t->mmap_used += aligned;
    return static_cast<int64_t>(va);
}

int64_t sys_spawn(Task* t, uint64_t path_u, uint64_t plen, uint64_t args_u, uint64_t alen) {
    char norm[TTOS_PATH_MAX];
    int64_t prc = detail::user_path(path_u, plen, norm);
    if (prc != TTOS_OK) {
        return prc;
    }

    char abuf[MAX_ARGS_LEN + 1];
    abuf[0] = '\0';
    if (alen > 0) {
        if (alen > MAX_ARGS_LEN) {
            return TTOS_ERR_INVAL;
        }
        int64_t arc = detail::copy_from_user(abuf, args_u, static_cast<size_t>(alen));
        if (arc != TTOS_OK) {
            return arc;
        }
        for (size_t i = 0; i < static_cast<size_t>(alen); ++i) {
            if (abuf[i] == '\0') {
                return TTOS_ERR_INVAL;
            }
        }
        abuf[alen] = '\0';
    }

    int64_t cap_rc = detail::require_cap(t, TTOS_CAP_PROC);
    if (cap_rc != TTOS_OK) {
        return cap_rc;
    }

    return proc::spawn(norm, (alen > 0) ? abuf : nullptr, t->console, t->pid);
}

int64_t sys_wait(Task* t, uint64_t pid_u, uint64_t status_u, uint64_t flags) {
    if ((flags & ~static_cast<uint64_t>(TTOS_WAIT_NOHANG)) != 0) {
        return TTOS_ERR_INVAL;
    }
    if (status_u != 0 && !detail::user_range_ok(status_u, sizeof(int64_t), true)) {
        return TTOS_ERR_FAULT;
    }

    const uint32_t target_pid = static_cast<uint32_t>(pid_u);
    Task* child = proc::detail::task_by_pid(target_pid);
    if (!child || child->parent_pid != t->pid) {
        return TTOS_ERR_SRCH;
    }

    if (child->state == TaskState::ZOMBIE) {
        const int64_t code = child->exit_code;
        const uint32_t cpid = child->pid;
        if (status_u != 0) {
            int64_t crc = detail::copy_to_user(status_u, &code, sizeof(code));
            if (crc != TTOS_OK) {
                return crc;
            }
        }
        proc::detail::reap(child);
        return static_cast<int64_t>(cpid);
    }

    if (flags & TTOS_WAIT_NOHANG) {
        return TTOS_ERR_AGAIN;
    }
    return detail::block_until(t, 0);
}

int64_t sys_kill(Task* t, uint64_t pid_u) {
    // Spec rev 9 §4.12 with the coordination decision of cr_shell_ui.md no. 1
    // (documented in cr_sched_abi.md): own child -> cap PROC as before, foreign
    // process -> cap SYS_ADMIN only (prompt), PROC is not required in addition.
    const uint32_t target_pid = static_cast<uint32_t>(pid_u);
    if (target_pid == proc::KERNEL_PID) {
        return TTOS_ERR_PERM;
    }
    Task* target = proc::detail::task_by_pid(target_pid);
    if (!target) {
        return TTOS_ERR_SRCH;
    }
    if (target->parent_pid == t->pid) {
        const int64_t cap_rc = detail::require_cap(t, TTOS_CAP_PROC);
        if (cap_rc != TTOS_OK) {
            return cap_rc;
        }
        return proc::kill(target_pid);   // own child: unchanged (rev 6 §4.4)
    }
    // Foreign process: SYS_ADMIN through the prompt flow. Without a declared
    // sys_admin the result stays PERM.
    const int64_t cap_rc = detail::require_cap(t, TTOS_CAP_SYS_ADMIN);
    if (cap_rc != TTOS_OK) {
        return cap_rc;
    }
    Serial::info("TTOS_PROC_KILL pid=%u by=%u", target_pid, t->pid);
    return proc::kill(target_pid);
}

int64_t sys_proc_list(Task* t, uint64_t out_u, uint64_t max_u) {
    int64_t cap_rc = detail::require_cap(t, TTOS_CAP_SYSINFO);
    if (cap_rc != TTOS_OK) {
        return cap_rc;
    }
    if (max_u == 0) {
        return 0;
    }
    size_t cap = (max_u > proc::MAX_PROCS) ? proc::MAX_PROCS : static_cast<size_t>(max_u);
    const size_t bytes = cap * sizeof(ttos_proc_info_t);
    if (!detail::user_range_ok(out_u, bytes, true)) {
        return TTOS_ERR_FAULT;
    }

    auto* buf = static_cast<ttos_proc_info_t*>(kzalloc(bytes));
    if (!buf) {
        return TTOS_ERR_NOMEM;
    }
    const size_t n = proc::list(buf, cap);
    int64_t rc = TTOS_OK;
    if (n > 0) {
        rc = detail::copy_to_user(out_u, buf, n * sizeof(ttos_proc_info_t));
    }
    kfree(buf);
    return (rc == TTOS_OK) ? static_cast<int64_t>(n) : rc;
}

int64_t sys_sysinfo(Task* t, uint64_t out_u) {
    int64_t cap_rc = detail::require_cap(t, TTOS_CAP_SYSINFO);
    if (cap_rc != TTOS_OK) {
        return cap_rc;
    }
    if (!detail::user_range_ok(out_u, sizeof(ttos_sysinfo_t), true)) {
        return TTOS_ERR_FAULT;
    }

    ttos_sysinfo_t si{};
    proc::detail::mem_zero(&si, sizeof(si));
    si.uptime_ms = Timer::uptime_ms();
    si.mem_total = mm::Pmm::total_bytes();
    si.mem_used = mm::Pmm::used_bytes();
    si.heap_total = mm::Heap::total_bytes();
    si.heap_used = mm::Heap::used_bytes();
    si.proc_count = static_cast<uint32_t>(proc::detail::live_count());
    si.cpu_load_permille = proc::detail::cpu_load_permille();
    si.screen_w = static_cast<uint32_t>(Framebuffer::width());
    si.screen_h = static_cast<uint32_t>(Framebuffer::height());
    const fs::TtfsStats fs_st = Vfs::stats();
    si.stealth = fs_st.stealth_mode ? 1 : 0;
    si.ttfs_unlocked = fs_st.unlocked ? 1 : 0;
    si.theme_dark = Wm::is_dark() ? 1 : 0;
    proc::detail::str_copy(si.version, sizeof(si.version), TTOS_VERSION_STRING);

    return detail::copy_to_user(out_u, &si, sizeof(si));
}

int64_t sys_cap_request(Task* t, uint64_t cap) {
    if (cap == 0 || (cap & (cap - 1ULL)) != 0 || (cap & ~TTOS_CAP_ALL_DEFINED) != 0) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = detail::require_cap(t, cap);
    if (rc == TTOS_OK) {
        return 1;
    }
    return rc;
}

int64_t sys_log(Task* t, uint64_t msg_u, uint64_t len) {
    if (len > 0 && !detail::user_range_ok(msg_u, static_cast<size_t>(len), false)) {
        return TTOS_ERR_FAULT;
    }
    const size_t n = (len > MAX_LOG_LEN) ? MAX_LOG_LEN : static_cast<size_t>(len);
    char buf[MAX_LOG_LEN + 1];
    if (n > 0) {
        int64_t rc = detail::copy_from_user(buf, msg_u, n);
        if (rc != TTOS_OK) {
            return rc;
        }
    }
    Serial::printf("[TTOS][USER] [pid %u] ", t->pid);
    for (size_t i = 0; i < n; ++i) {
        const uint8_t c = static_cast<uint8_t>(buf[i]);
        Serial::putc((c >= 0x20 && c <= 0x7E) ? static_cast<char>(c) : '?');
    }
    Serial::putc('\n');
    return TTOS_OK;
}

// Days since 1970-01-01 of the proleptic Gregorian date y-m-d
// (H. Hinnant's days_from_civil, exact for every representable year).
int64_t days_from_civil(int64_t y, uint32_t m, uint32_t d) {
    y -= (m <= 2) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const uint32_t yoe = static_cast<uint32_t>(y - era * 400);                     // [0, 399]
    const uint32_t mp = (m > 2) ? (m - 3) : (m + 9);                               // [0, 11]
    const uint32_t doy = (153U * mp + 2U) / 5U + d - 1U;                           // [0, 365]
    const uint32_t doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;                 // [0, 146096]
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

bool is_leap_year(uint32_t y) {
    return (y % 4U == 0U && y % 100U != 0U) || (y % 400U == 0U);
}

uint32_t days_in_month(uint32_t y, uint32_t m) {
    static constexpr uint8_t DAYS[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && is_leap_year(y)) {
        return 29;
    }
    return DAYS[m - 1];
}

// TTOS_SYS_TIME (27): local wall clock from the CMOS RTC as seconds since
// 1970-01-01 00:00:00 (no time zone, Gregorian leap years, spec §4.4).
int64_t sys_time() {
    drivers::DateTime dt{};
    if (!drivers::Rtc::now(&dt)) {
        return TTOS_ERR_IO;
    }
    if (dt.year < 1970 || dt.month < 1 || dt.month > 12 || dt.day < 1 ||
        dt.day > days_in_month(dt.year, dt.month) || dt.hour > 23 || dt.minute > 59 ||
        dt.second > 59) {
        return TTOS_ERR_IO;
    }
    const int64_t days = days_from_civil(dt.year, dt.month, dt.day);
    return days * 86400 + static_cast<int64_t>(dt.hour) * 3600 +
           static_cast<int64_t>(dt.minute) * 60 + static_cast<int64_t>(dt.second);
}

} // namespace

namespace detail {

int64_t block_until(Task* t, uint64_t deadline_ms) {
    (void)t;
    const uint64_t now = Timer::uptime_ms();
    uint64_t wait_ms = RETRY_STEP_MS;
    if (deadline_ms > 0) {
        if (now >= deadline_ms) {
            wait_ms = 1;
        } else {
            const uint64_t rem = deadline_ms - now;
            wait_ms = (rem < RETRY_STEP_MS) ? rem : RETRY_STEP_MS;
        }
    }
    proc::detail::block_current(now + wait_ms);
    return SYS_BLOCK;
}

int64_t require_cap(Task* t, uint64_t cap) {
    // Resume pending permission prompt if one is open for this capability (spec §9.4.3).
    if (t->restart.valid && t->restart.prompt_id > 0 && t->restart.vault_mode == 0 &&
        t->restart.prompt_cap == cap) {
        const int32_t state = Wm::prompt_state(t->restart.prompt_id);
        if (state == 0) {
            return block_until(t, 0);
        }
        t->restart.prompt_id = 0;
        t->restart.prompt_cap = 0;
        if (state == 1) {
            ttsb_resolve(t->pid, cap, true);
        } else if (state == 3) {
            // "Immer erlauben" (spec rev 7 §6.6, §9.4): grant for this process and
            // store the decision permanently. A failing ttsb_persist (e.g. no
            // identity, DB full) is ignored: the grant stays "once".
            ttsb_resolve(t->pid, cap, true);
            (void)ttsb_persist(t->pid, cap, true);
        } else {
            ttsb_resolve(t->pid, cap, false);
            return TTOS_ERR_PERM;
        }
    }

    const int32_t decision = ttsb_check(t->pid, cap);
    if (decision == TTSB_ALLOW) {
        return TTOS_OK;
    }
    if (decision == TTSB_DENY) {
        return TTOS_ERR_PERM;
    }

    // TTSB_ASK: queue a kernel modal prompt and block until resolved (spec §9.4.2).
    const int32_t pid_prompt = Wm::prompt_open(t->pid, t->name, cap);
    if (pid_prompt < 0) {
        return TTOS_ERR_PERM;
    }
    if (!t->restart.valid) {
        t->restart.valid = true;
        t->restart.start_ms = Timer::uptime_ms();
        t->restart.deadline_ms = 0;
    }
    t->restart.prompt_id = pid_prompt;
    t->restart.prompt_cap = cap;
    t->restart.vault_mode = 0;
    return block_until(t, 0);
}

void restart_reset(Task* t) {
    t->restart.valid = false;
    t->restart.prompt_id = 0;
    t->restart.prompt_cap = 0;
    t->restart.vault_mode = 0;
    t->restart.deadline_ms = 0;
    t->restart.net_started = false;
    t->restart.ai_req_id = 0;
}

int64_t vault_popup(Task* t, uint32_t mode) {
    // Resume the popup of this syscall (restart context: popup id + mode, E18).
    if (t->restart.valid && t->restart.prompt_id > 0 && t->restart.vault_mode != 0) {
        const int32_t state = Wm::prompt_state(t->restart.prompt_id);
        if (state == 0) {
            return block_until(t, 0);
        }
        const uint32_t open_mode = t->restart.vault_mode;
        t->restart.prompt_id = 0;
        t->restart.prompt_cap = 0;
        t->restart.vault_mode = 0;
        if (state == 1) {
            // Password ok / vault set up. ACCESS and SETUP grant the cap for the
            // lifetime of the process (never stored permanently, §9.11).
            // The password-change modes (rev 10 §6.15) leave the caps alone.
            if (open_mode == VAULT_MODE_ACCESS || open_mode == VAULT_MODE_SETUP) {
                ttsb_resolve(t->pid, TTOS_CAP_VAULT, true);
            }
            return TTOS_OK;
        }
        // Denied, timeout, too many wrong passwords or dead process. A denied
        // ACCESS popup counts like any denied prompt for the process (§4.14 no. 8).
        if (open_mode == VAULT_MODE_ACCESS) {
            ttsb_resolve(t->pid, TTOS_CAP_VAULT, false);
        }
        return TTOS_ERR_PERM;
    }

    const int32_t id = Wm::vault_prompt_open(t->pid, t->name, mode);
    if (!t->restart.valid) {
        t->restart.valid = true;
        t->restart.start_ms = Timer::uptime_ms();
        t->restart.deadline_ms = 0;
    }
    if (id <= 0) {
        // LIMIT (popup queue full): wait and retry like a normal prompt (E7).
        return block_until(t, 0);
    }
    t->restart.prompt_id = id;
    t->restart.prompt_cap = (mode == VAULT_MODE_TTFS_CHANGE) ? TTOS_CAP_SYS_ADMIN : TTOS_CAP_VAULT;
    t->restart.vault_mode = mode;
    return block_until(t, 0);
}

int64_t require_path_cap(Task* t, const char* norm_path, bool write) {
    const size_t nlen = proc::detail::str_len(norm_path, TTOS_PATH_MAX);
    const uint64_t cap = ttsb_cap_for_path(reinterpret_cast<const uint8_t*>(norm_path), nlen, write);
    if (cap != TTOS_CAP_VAULT) {
        return require_cap(t, cap);   // unchanged (rev 7 §9.4)
    }

    // Vault flow (spec rev 9 §4.14). A popup opened by this syscall decides first.
    if (t->restart.valid && t->restart.prompt_id > 0 && t->restart.vault_mode != 0) {
        const int64_t rc = vault_popup(t, t->restart.vault_mode);
        if (rc != TTOS_OK) {
            return rc;   // SYS_BLOCK or PERM
        }
        // Result 1: VAULT granted (ACCESS) and the vault is open; checked below.
    }
    if (!Vfs::is_unlocked()) {
        return TTOS_ERR_LOCKED;                                     // 2.
    }
    const int32_t d = ttsb_check(t->pid, TTOS_CAP_VAULT);           // 3.
    if (d == TTSB_DENY) {
        return TTOS_ERR_PERM;
    }
    const int st = Vfs::vault_state();                              // 4.
    if (st == Vfs::VAULT_NONE) {
        return require_cap(t, TTOS_CAP_VAULT);                      // plain prompt, no password
    }
    if (d == TTSB_ALLOW && st == Vfs::VAULT_UNLOCKED) {             // 5.
        return TTOS_OK;
    }
    // 6.-8.: kernel vault popup with password field.
    return vault_popup(t, (d == TTSB_ALLOW) ? VAULT_MODE_UNLOCK : VAULT_MODE_ACCESS);
}

} // namespace detail

void dispatch(arch::InterruptFrame* frame) {
    Task* t = proc::detail::current();
    if (!t || t->pid == proc::KERNEL_PID) {
        frame->rax = static_cast<uint64_t>(static_cast<int64_t>(TTOS_ERR_NOSYS));
        return;
    }

    const uint64_t nr = frame->rax;
    const uint64_t call_rip = (frame->rip >= 2ULL) ? (frame->rip - 2ULL) : 0;

    // Discard stale restart context if nr or rip no longer matches (spec §4.3 E7).
    if (t->restart.valid && (t->restart.nr != nr || t->restart.rip != call_rip)) {
        if (t->restart.ai_req_id > 0) {
            ttai_cancel(t->restart.ai_req_id);   // abandoned AI_ASK keeps no bridge slot
        }
        detail::restart_reset(t);
    }

    const uint64_t a1 = frame->rdi;
    const uint64_t a2 = frame->rsi;
    const uint64_t a3 = frame->rdx;
    const uint64_t a4 = frame->r10;
    const uint64_t a5 = frame->r8;

    int64_t res = TTOS_ERR_NOSYS;
    switch (nr) {
        case TTOS_SYS_EXIT:          res = sys_exit(t, a1); break;
        case TTOS_SYS_YIELD:         res = sys_yield(t); break;
        case TTOS_SYS_SLEEP_MS:      res = sys_sleep_ms(t, a1); break;
        case TTOS_SYS_GETPID:        res = static_cast<int64_t>(t->pid); break;
        case TTOS_SYS_UPTIME_MS:     res = static_cast<int64_t>(Timer::uptime_ms()); break;
        case TTOS_SYS_WRITE:         res = detail::sys_write(t, a1, a2, a3); break;
        case TTOS_SYS_READ:          res = detail::sys_read(t, a1, a2, a3); break;
        case TTOS_SYS_OPEN:          res = detail::sys_open(t, a1, a2, a3); break;
        case TTOS_SYS_CLOSE:         res = detail::sys_close(t, a1); break;
        case TTOS_SYS_STAT:          res = detail::sys_stat(t, a1, a2, a3); break;
        case TTOS_SYS_READDIR:       res = detail::sys_readdir(t, a1, a2, a3, a4, a5); break;
        case TTOS_SYS_MKDIR:         res = detail::sys_mkdir(t, a1, a2); break;
        case TTOS_SYS_UNLINK:        res = detail::sys_unlink(t, a1, a2); break;
        case TTOS_SYS_RENAME:        res = detail::sys_rename(t, a1, a2, a3, a4); break;
        case TTOS_SYS_MMAP_ANON:     res = sys_mmap_anon(t, a1); break;
        case TTOS_SYS_SPAWN:         res = sys_spawn(t, a1, a2, a3, a4); break;
        case TTOS_SYS_WAIT:          res = sys_wait(t, a1, a2, a3); break;
        case TTOS_SYS_KILL:          res = sys_kill(t, a1); break;
        case TTOS_SYS_PROC_LIST:     res = sys_proc_list(t, a1, a2); break;
        case TTOS_SYS_SYSINFO:       res = sys_sysinfo(t, a1); break;
        case TTOS_SYS_WIN_CREATE:    res = detail::sys_win_create(t, a1, a2); break;
        case TTOS_SYS_WIN_PRESENT:   res = detail::sys_win_present(t, a1, a2); break;
        case TTOS_SYS_WIN_POLL:      res = detail::sys_win_poll(t, a1, a2, a3); break;
        case TTOS_SYS_WIN_DESTROY:   res = detail::sys_win_destroy(t, a1); break;
        case TTOS_SYS_WIN_SET_TITLE: res = detail::sys_win_set_title(t, a1, a2, a3); break;
        case TTOS_SYS_CAP_REQUEST:   res = sys_cap_request(t, a1); break;
        case TTOS_SYS_LOG:           res = sys_log(t, a1, a2); break;
        case TTOS_SYS_TIME:          res = sys_time(); break;
        case TTOS_SYS_CLIPBOARD:     res = detail::sys_clipboard(t, a1, a2, a3); break;
        case TTOS_SYS_NET_SOCKET:    res = detail::sys_net_socket(t, a1); break;
        case TTOS_SYS_NET_BIND:      res = detail::sys_net_bind(t, a1, a2); break;
        case TTOS_SYS_NET_LISTEN:    res = detail::sys_net_listen(t, a1); break;
        case TTOS_SYS_NET_ACCEPT:    res = detail::sys_net_accept(t, a1, a2, a3); break;
        case TTOS_SYS_NET_CONNECT:   res = detail::sys_net_connect(t, a1, a2, a3); break;
        case TTOS_SYS_NET_SEND:      res = detail::sys_net_send(t, a1, a2, a3, a4); break;
        case TTOS_SYS_NET_RECV:      res = detail::sys_net_recv(t, a1, a2, a3, a4); break;
        case TTOS_SYS_NET_SENDTO:    res = detail::sys_net_sendto(t, a1, a2, a3, a4); break;
        case TTOS_SYS_NET_RECVFROM:  res = detail::sys_net_recvfrom(t, a1, a2, a3, a4, a5); break;
        case TTOS_SYS_NET_CLOSE:     res = detail::sys_net_close(t, a1); break;
        case TTOS_SYS_NET_INFO:      res = detail::sys_net_info(t, a1); break;
        case TTOS_SYS_NET_CONNS:     res = detail::sys_net_conns(t, a1, a2); break;
        case TTOS_SYS_NET_RESOLVE:   res = detail::sys_net_resolve(t, a1, a2, a3, a4); break;
        case TTOS_SYS_NET_PING:      res = detail::sys_net_ping(t, a1, a2); break;
        case TTOS_SYS_NET_KILLSWITCH: res = detail::sys_net_killswitch(t, a1); break;
        case TTOS_SYS_AI_ASK:        res = detail::sys_ai_ask(t, a1, a2, a3, a4, a5); break;
        case TTOS_SYS_MAP_FILE:      res = detail::sys_map_file(t, a1, a2, a3); break;
        case TTOS_SYS_AI_STREAM:     res = detail::sys_ai_stream(t, a1, a2, a3, a4, a5); break;
        case TTOS_SYS_AI_SERVE:      res = detail::sys_ai_serve(t, a1, a2, a3, a4, a5); break;
        case TTOS_SYS_NET_POLL:      res = detail::sys_net_poll(t, a1, a2, a3); break;
        case TTOS_SYS_NET_CAP_START: res = detail::sys_net_cap_start(t, a1); break;
        case TTOS_SYS_NET_CAP_READ:  res = detail::sys_net_cap_read(t, a1, a2, a3); break;
        case TTOS_SYS_NET_CAP_STOP:  res = detail::sys_net_cap_stop(t, a1); break;
        case TTOS_SYS_NET_SCAN_START: res = detail::sys_net_scan_start(t, a1); break;
        case TTOS_SYS_NET_SCAN_STATUS: res = detail::sys_net_scan_status(t, a1, a2); break;
        case TTOS_SYS_NET_SCAN_RESULTS: res = detail::sys_net_scan_results(t, a1, a2, a3); break;
        case TTOS_SYS_NET_FW_LIST:   res = detail::sys_net_fw_list(t, a1, a2, a3); break;
        case TTOS_SYS_NET_FW_ADD:    res = detail::sys_net_fw_add(t, a1); break;
        case TTOS_SYS_NET_FW_REMOVE: res = detail::sys_net_fw_remove(t, a1); break;
        case TTOS_SYS_SB_DB_LIST:    res = detail::sys_sb_db_list(t, a1, a2); break;
        case TTOS_SYS_SB_DB_SET:     res = detail::sys_sb_db_set(t, a1); break;
        case TTOS_SYS_SB_DB_REMOVE:  res = detail::sys_sb_db_remove(t, a1, a2); break;
        case TTOS_SYS_POWER:         res = detail::sys_power(t, a1); break;
        case TTOS_SYS_DESKTOP:       res = detail::sys_desktop(t, a1, a2, a3, a4); break;
        case TTOS_SYS_FS_CTL:        res = detail::sys_fs_ctl(t, a1, a2, a3); break;
        case TTOS_SYS_SYS_CONFIG:    res = detail::sys_sys_config(t, a1, a2, a3, a4); break;
        case TTOS_SYS_NET_ADMIN:     res = detail::sys_net_admin(t, a1, a2, a3, a4); break;
        default:                     res = TTOS_ERR_NOSYS; break;   // nr >= TTOS_SYS_COUNT
    }

    if (res == SYS_NORETURN) {
        return;
    }
    if (res == SYS_BLOCK) {
        t->restart.valid = true;
        t->restart.nr = nr;
        t->restart.rip = call_rip;
        frame->rip = call_rip; // rewind by 2 bytes (`int 0x80` = CD 80)
        return;
    }

    detail::restart_reset(t);
    frame->rax = static_cast<uint64_t>(res);
}

} // namespace ttos::sys
