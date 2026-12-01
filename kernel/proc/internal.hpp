#pragma once

/*
 * TTOS 1.0 - Internal process/scheduler interface (sched_abi only).
 *
 * Included exclusively by kernel/proc/ and kernel/syscall/ sources and
 * kernel/arch/x86_64/idt.cpp (all owned by sched_abi, spec §12.2).
 */

#include <stddef.h>
#include <stdint.h>

#include "arch/x86_64/idt.hpp"
#include "mm/address_space.hpp"
#include "proc/proc.hpp"
#include "ttos/abi/syscall.h"
#include "ttos/abi/types.h"

namespace ttos::proc::detail {

enum class TaskState : uint8_t {
    READY   = 1,   // runnable (or running)
    BLOCKED = 2,   // restartable syscall waiting for retry_at / an event
    ZOMBIE  = 3,   // exited, waiting to be reaped
};

enum class ExitKind : uint8_t {
    EXIT  = 0,     // TTOS_SYS_EXIT: dirty file buffers are written back
    KILL  = 1,     // proc::kill: buffers discarded
    FAULT = 2,     // CPU exception in ring 3: buffers discarded
};

// One open file (fd >= 3). The whole file lives in a kernel heap buffer.
struct FdEntry {
    bool     used;
    bool     dirty;
    uint8_t  _pad[2];
    uint32_t flags;               // TTOS_O_*
    uint8_t* buf;                 // kmalloc'd, `cap` bytes
    size_t   cap;
    size_t   size;
    size_t   offset;
    char     path[TTOS_PATH_MAX]; // normalized absolute path
};

// Window surface mapping of one user window (slot index = array index).
struct SurfaceSlot {
    int64_t  handle;              // 0 = free
    uint64_t va;
    size_t   pages;
};

// Restart context of a blocked (restartable) syscall, spec §4.3 E7.
// Rev 6: `net_started` marks syscalls with a "first call" (NET_RESOLVE,
// NET_PING, AI_ASK) whose operation is already running; `ai_req_id` is the
// bridge request id of a running AI_ASK (cancelled on timeout and in E8),
// `ai_route` its route (spec rev 8 §4.6). Rev 9: `vault_mode` marks a pending
// vault popup (spec rev 9 §4.14, E18).
struct RestartCtx {
    bool     valid;
    bool     net_started;
    uint8_t  _pad[2];
    int32_t  prompt_id;           // > 0 while a permission prompt is open
    int32_t  ai_req_id;           // > 0 while AI_ASK owns a bridge request
    uint32_t ai_route;            // AI_ASK: route of ai_req_id (TTOS_AI_ROUTE_LOCAL/HOST)
    uint64_t nr;
    uint64_t rip;                 // address of the `int 0x80` instruction
    uint64_t start_ms;            // first entry
    uint64_t deadline_ms;         // 0 = none
    uint64_t prompt_cap;
    // Rev 9 §4.14: != 0 while prompt_id names a kernel vault popup
    // (sys::VAULT_MODE_ACCESS / _UNLOCK / _SETUP) instead of a sandbox prompt.
    uint32_t vault_mode;
    uint32_t _pad2;
};

constexpr size_t MAX_SURFACES  = 4;
constexpr size_t LINE_BUF_SIZE = 256;

struct Task {
    uint32_t pid;
    uint32_t parent_pid;
    TaskState state;
    bool     yield_requested;
    bool     is_selftest;                   // root of the selftest tree (boot_selftest)
    bool     selftest_tree;                 // member of the selftest tree (spec §9.4.4)
    char     name[32];

    mm::AddressSpace*      as;              // nullptr for pid 0 and after teardown
    uint64_t               kstack_phys;     // 0 for pid 0
    uint64_t               kstack_top;      // HHDM address (exclusive)
    arch::InterruptFrame*  frame;           // saved frame to resume
    Console*               console;
    uint64_t               fpu_phys;        // FPU page (PMM), 0 for pid 0 / after reap
    uint8_t*               fpu_area;        // HHDM view, first 512 bytes = FXSAVE area (E12)

    uint64_t cpu_ticks;
    uint64_t retry_at;                      // BLOCKED: wake-up time (ms)
    uint64_t slice_start;                   // ms when the current time slice began
    int64_t  exit_code;
    uint64_t exit_ms;
    uint64_t mmap_used;                     // bytes handed out by MMAP_ANON and MAP_FILE
    uint32_t map_file_count;                // MAP_FILE mappings (spec rev 8 §4.8, max 16)

    // Open AI_STREAM of this process (spec rev 8 §4.9); id 0 = none.
    int32_t  ai_stream_id;
    uint32_t ai_stream_route;               // TTOS_AI_ROUTE_LOCAL / _HOST
    uint64_t ai_stream_off;                 // answer bytes already returned by READ

    // DESKTOP NOTIFY rate limit (spec rev 9 §4.13: max 4 toasts per second).
    uint64_t notify_window_ms;              // start of the current 1 s window
    uint32_t notify_count;                  // toasts shown in that window
    uint32_t _pad_notify;

    RestartCtx  restart;
    FdEntry     fds[TTOS_FD_MAX];           // 0..2 unused (console / serial)
    SurfaceSlot surfaces[MAX_SURFACES];

    size_t line_len;                        // pending serial stdout line
    char   line_buf[LINE_BUF_SIZE];
};

// ---- process table (proc.cpp) ---------------------------------------------
bool  ready();
Task* current();
Task* kernel_task();
Task* task_by_pid(uint32_t pid);
Task* task_at(size_t slot);                 // slot 0 = pid 0, may return nullptr
size_t live_count();                        // non-zombie processes incl. pid 0
bool  shutting_down();                      // proc::shutdown_all() has run (E14.3)

// E8 teardown. Safe for the current task (syscall / fault path) and for any
// other task (called from pid 0).
void terminate(Task* t, int64_t code, ExitKind kind);
// Frees the kernel stack and the task slot. Never for the current task.
void reap(Task* t);
// Marks waiters of a console / of a parent as due for an immediate retry.
void wake_console_waiters(const Console* c);
void wake_task(Task* t);

// ---- scheduler (sched.cpp) ------------------------------------------------
// Hook after every IRQ (irq = 0..15) and after every syscall / ring-3 fault
// (irq = -1). Returns the frame to resume (spec §4.2, §4.3 E6).
arch::InterruptFrame* schedule(arch::InterruptFrame* frame, int irq);
void     block_current(uint64_t retry_at);
uint32_t cpu_load_permille();
void     sched_reset_task_slice(Task* t);

// ---- FPU/SSE context (fpu.cpp, spec §4.3 E12) -------------------------------
// The only places in the kernel that execute FPU instructions (fninit, ldmxcsr,
// fxsave64, fxrstor64). Everything else in ring 0 stays FPU-free.
constexpr size_t FXSAVE_AREA_SIZE = 512;
// Builds the FXSAVE template once and logs "TTOS_FPU_OK mode=fxsave".
void fpu_init();
// Allocates the per-task FPU page and copies the template into it.
// Returns TTOS_OK or TTOS_ERR_NOMEM.
int64_t fpu_alloc(Task* t);
// Zeroes and frees the FPU page (reap). Never for the FPU owner.
void fpu_free(Task* t);
// E12.4: makes `t` the FPU owner before it runs (save old owner, restore t).
void fpu_switch_to(Task* t);
// E8 step 3: forget `t` as owner without saving its state.
void fpu_forget(Task* t);

// ---- ELF loader (elf.cpp) ---------------------------------------------------
struct LoadedImage {
    mm::AddressSpace* as;
    uint64_t entry;
    uint64_t user_rsp;
    uint64_t argc;
    uint64_t argv;
};
// Validates the ELF image (spec §9.5), creates the address space, maps the
// segments and builds the start stack (spec §10.1).
int64_t load_elf(const uint8_t* data, uint64_t size, const char* const* argv, size_t argc,
                 LoadedImage* out);

// ---- consoles (console.cpp) -----------------------------------------------
void   console_attach_proc(Console* c);      // refcount + process reference
void   console_detach_proc(Console* c);
bool   console_has_host(const Console* c);   // somebody besides processes holds it
size_t console_out_free(const Console* c);
size_t console_in_count(const Console* c);

// ---- small freestanding helpers --------------------------------------------
inline void mem_copy(void* dst, const void* src, size_t n) {
    auto* d = static_cast<volatile uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
    }
}

inline void mem_zero(void* dst, size_t n) {
    auto* d = static_cast<volatile uint8_t*>(dst);
    for (size_t i = 0; i < n; ++i) {
        d[i] = 0;
    }
}

inline size_t str_len(const char* s, size_t max) {
    size_t n = 0;
    if (!s) {
        return 0;
    }
    while (n < max && s[n] != '\0') {
        ++n;
    }
    return n;
}

inline bool str_eq(const char* a, const char* b) {
    if (!a || !b) {
        return false;
    }
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

// Copies at most cap-1 bytes and always NUL-terminates (cap > 0).
inline void str_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) {
        return;
    }
    size_t i = 0;
    if (src) {
        while (i + 1 < cap && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

} // namespace ttos::proc::detail
