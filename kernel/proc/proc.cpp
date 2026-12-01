#include "proc/internal.hpp"
#include "arch/x86_64/gdt.hpp"
#include "drivers/serial.hpp"
#include "drivers/timer.hpp"
#include "fs/vfs.hpp"
#include "gui/wm.hpp"
#include "mm/address_space.hpp"
#include "mm/heap.hpp"
#include "mm/pmm.hpp"
#include "syscall/syscall.hpp"
#include "ttos/abi/caps.h"
#include "ttos/abi/kernel_rust.h"

/*
 * TTOS 1.0 - Process table, spawn, kill, teardown (E8), boot selftest,
 * program identity (spec rev 7 §8.9, §9.4) and shutdown (spec rev 7 §5.12, E14).
 */

namespace ttos::proc {

namespace {

using ttos::drivers::Serial;
using ttos::drivers::Timer;
using ttos::fs::Vfs;

constexpr uint64_t AUTO_REAP_MS = 60000ULL;
constexpr size_t   MAX_MANIFEST = 1024;
constexpr size_t   MAX_ARGS     = 16;   // argv[0] + up to 15 arguments

detail::Task  g_kernel_task{};
detail::Task* g_tasks[MAX_PROCS]{};
detail::Task* g_current = nullptr;
uint32_t      g_next_pid = 1;
bool          g_ready = false;

// Shutdown (spec rev 7 E14.3): after shutdown_all() spawn() returns TTOS_ERR_PERM.
bool          g_shutdown = false;

// Boot selftest bookkeeping (spec rev 7 §3.6, §9.4).
bool          g_selftest_no_pregrant = false;   // "persist=2": no pre-grant in the tree
uint32_t      g_selftest_pid = 0;
bool          g_selftest_exited = false;        // TTOS_USER_OK / TTOS_USER_FAIL logged
bool          g_selftest_reported = false;      // selftest_finished() returned true
int64_t       g_selftest_code = 0;

// SHA-256 cache for initrd programs (spec rev 7 §9.4): the initrd is immutable,
// so the digest is computed once per initrd entry (keyed by its data pointer).
struct ElfHashEntry {
    const uint8_t* data;
    uint64_t       size;
    uint8_t        digest[32];
};
constexpr size_t ELF_HASH_CACHE_MAX = 256;   // initrd entry limit (spec §2.4)
ElfHashEntry  g_elf_hash_cache[ELF_HASH_CACHE_MAX]{};
size_t        g_elf_hash_count = 0;

bool ends_with(const char* s, const char* suffix) {
    const size_t slen = detail::str_len(s, TTOS_PATH_MAX);
    const size_t suflen = detail::str_len(suffix, 32);
    if (suflen > slen) {
        return false;
    }
    for (size_t i = 0; i < suflen; ++i) {
        if (s[slen - suflen + i] != suffix[i]) {
            return false;
        }
    }
    return true;
}

void derive_prog_name(const char* norm_path, char out[32]) {
    const size_t len = detail::str_len(norm_path, TTOS_PATH_MAX);
    size_t start = 0;
    for (size_t i = 0; i < len; ++i) {
        if (norm_path[i] == '/') {
            start = i + 1;
        }
    }
    size_t end = len;
    if (end - start > 4 && ends_with(norm_path + start, ".elf")) {
        end -= 4;
    }
    size_t n = end - start;
    if (n == 0) {
        detail::str_copy(out, 32, "app");
        return;
    }
    if (n > 31) {
        n = 31;
    }
    for (size_t i = 0; i < n; ++i) {
        out[i] = norm_path[start + i];
    }
    out[n] = '\0';
}

void reap_stale_kernel_zombies() {
    if (!g_ready) {
        return;
    }
    const uint64_t now = Timer::uptime_ms();
    for (size_t i = 1; i < MAX_PROCS; ++i) {
        detail::Task* t = g_tasks[i];
        if (!t || t == g_current) {
            continue;
        }
        if (t->state == detail::TaskState::ZOMBIE &&
            t->parent_pid == KERNEL_PID &&
            now >= t->exit_ms &&
            (now - t->exit_ms) >= AUTO_REAP_MS) {
            detail::reap(t);
        }
    }
}

// Caps that are never pre-granted in the selftest tree (spec rev 9 §9.4):
// FS_SYSTEM, and the always-asking VAULT, NET_RAW and SYS_ADMIN.
constexpr uint64_t PREGRANT_EXCLUDED =
    TTOS_CAP_FS_SYSTEM | TTOS_CAP_VAULT | TTOS_CAP_NET_RAW | TTOS_CAP_SYS_ADMIN;

// Grants every declared capability of `pid` bit by bit (spec §9.4.4).
// Rev 6 §9.4: NET is included (nettest, python, qjs in the selftest tree).
// Rev 9 §9.4: FS_SYSTEM, VAULT, NET_RAW and SYS_ADMIN are excluded. The policy
// itself stays in rust_modules/sandbox.
// Returns the mask of declared capabilities that were granted.
uint64_t pregrant_declared(uint32_t pid) {
    const uint64_t grantable = ttsb_declared(pid) & ~PREGRANT_EXCLUDED;
    for (uint32_t bit = 0; bit < 64; ++bit) {
        const uint64_t cap = 1ULL << bit;
        if ((grantable & cap) != 0) {
            ttsb_resolve(pid, cap, true);
        }
    }
    return grantable;
}

// SHA-256 over the whole ELF file (spec rev 7 §8.9). Initrd files are cached
// per entry, TTFS files (<= TTOS_FILE_MAX) are hashed on every spawn.
void elf_sha256(const uint8_t* data, uint64_t size, bool from_initrd, uint8_t out[32]) {
    if (from_initrd) {
        for (size_t i = 0; i < g_elf_hash_count; ++i) {
            if (g_elf_hash_cache[i].data == data && g_elf_hash_cache[i].size == size) {
                detail::mem_copy(out, g_elf_hash_cache[i].digest, 32);
                return;
            }
        }
    }
    ttcrypto_sha256(data, static_cast<size_t>(size), out);
    if (from_initrd && g_elf_hash_count < ELF_HASH_CACHE_MAX) {
        ElfHashEntry& e = g_elf_hash_cache[g_elf_hash_count++];
        e.data = data;
        e.size = size;
        detail::mem_copy(e.digest, out, 32);
    }
}

// True if the space separated argument string contains exactly the token `tok`.
bool args_have_token(const char* args, const char* tok) {
    if (!args || !tok) {
        return false;
    }
    const size_t tlen = detail::str_len(tok, 64);
    size_t pos = 0;
    while (args[pos] != '\0') {
        while (args[pos] == ' ' || args[pos] == '\t') {
            ++pos;
        }
        const size_t start = pos;
        while (args[pos] != '\0' && args[pos] != ' ' && args[pos] != '\t') {
            ++pos;
        }
        if (pos > start && pos - start == tlen) {
            bool same = true;
            for (size_t i = 0; i < tlen; ++i) {
                if (args[start + i] != tok[i]) {
                    same = false;
                    break;
                }
            }
            if (same) {
                return true;
            }
        }
    }
    return false;
}

size_t count_open_windows(const detail::Task* t) {
    size_t n = 0;
    for (size_t i = 0; i < detail::MAX_SURFACES; ++i) {
        if (t->surfaces[i].handle > 0) {
            ++n;
        }
    }
    return n;
}

} // namespace

namespace detail {

bool ready() {
    return g_ready;
}

Task* current() {
    return g_current;
}

void set_current(Task* t) {
    g_current = t;
}

Task* kernel_task() {
    return &g_kernel_task;
}

Task* task_by_pid(uint32_t pid) {
    if (!g_ready) {
        return nullptr;
    }
    for (size_t i = 0; i < MAX_PROCS; ++i) {
        if (g_tasks[i] && g_tasks[i]->pid == pid) {
            return g_tasks[i];
        }
    }
    return nullptr;
}

Task* task_at(size_t slot) {
    if (!g_ready || slot >= MAX_PROCS) {
        return nullptr;
    }
    return g_tasks[slot];
}

size_t live_count() {
    if (!g_ready) {
        return 0;
    }
    size_t n = 0;
    for (size_t i = 0; i < MAX_PROCS; ++i) {
        if (g_tasks[i] && g_tasks[i]->state != TaskState::ZOMBIE) {
            ++n;
        }
    }
    return n;
}

bool shutting_down() {
    return g_shutdown;
}

void reap_stale() {
    reap_stale_kernel_zombies();
}

void wake_task(Task* t) {
    if (!t || t->state != TaskState::BLOCKED) {
        return;
    }
    t->retry_at = 0;
    t->state = TaskState::READY;
}

void wake_console_waiters(const Console* c) {
    if (!g_ready || !c) {
        return;
    }
    for (size_t i = 1; i < MAX_PROCS; ++i) {
        Task* t = g_tasks[i];
        if (t && t->state == TaskState::BLOCKED && t->console == c) {
            wake_task(t);
        }
    }
}

// E8 teardown order (spec §4.3).
void terminate(Task* t, int64_t code, ExitKind kind) {
    if (!t || t->pid == KERNEL_PID || t->state == TaskState::ZOMBIE) {
        return;
    }

    // Remember a running AI_ASK before the restart context is dropped (step 8).
    const bool ai_running = t->restart.valid && t->restart.nr == TTOS_SYS_AI_ASK &&
                            t->restart.ai_req_id > 0;
    const int32_t ai_req_id = t->restart.ai_req_id;

    // 1. Mark ZOMBIE and remove from run queue.
    t->state = TaskState::ZOMBIE;
    t->exit_code = code;
    t->exit_ms = Timer::uptime_ms();
    t->restart.valid = false;
    t->restart.prompt_id = 0;
    t->restart.vault_mode = 0;
    t->restart.net_started = false;
    t->restart.ai_req_id = 0;

    // 2. If active, switch CR3 away from the dying address space.
    if (t == g_current) {
        mm::as_activate(nullptr);
    }

    // 3. FPU owner: forget without saving (E12). The page is freed by reap().
    fpu_forget(t);

    // 4. Flush serial line & close all FDs (writeback on EXIT only).
    sys::flush_serial_line(t);
    sys::close_all_fds(t, kind == ExitKind::EXIT);

    // 5. Drop surface mappings & destroy user address space.
    sys::drop_surface_slots(t);
    if (t->as) {
        mm::as_destroy(t->as);
        t->as = nullptr;
    }

    // 6. Release windows, surfaces, and deny pending permission prompts.
    gui::Wm::proc_exited(t->pid);

    // 7. Network: hard-close all sockets, drop pending ping/DNS (spec rev 6 E8).
    ttnet_proc_exited(t->pid);
    // 7b. AI: cancel the requests of this process, detach the local engine
    //     (spec rev 8 §7.18, R18).
    ttai_proc_exited(t->pid);
    t->ai_stream_id = 0;
    t->ai_stream_off = 0;

    // 8. Cancel a running AI_ASK of this process on the shared bridge.
    if (ai_running) {
        ttai_cancel(ai_req_id);
    }

    // 9. Unregister from sandbox policy engine.
    ttsb_proc_unregister(t->pid);

    // 10. Release console reference.
    if (t->console) {
        console_detach_proc(t->console);
        t->console = nullptr;
    }

    // 11. Reparent children to pid 0.
    for (size_t i = 1; i < MAX_PROCS; ++i) {
        Task* child = g_tasks[i];
        if (child && child->parent_pid == t->pid) {
            child->parent_pid = KERNEL_PID;
        }
    }

    // 12. Log exit marker.
    Serial::info("TTOS_PROC_EXIT pid=%u code=%ld", t->pid, code);

    if (t->is_selftest) {
        if (code == 0) {
            Serial::ok("TTOS_USER_OK");
        } else {
            Serial::error("TTOS_USER_FAIL code=%ld", code);
        }
        g_selftest_exited = true;
        g_selftest_code = code;
    }

    // Wake parent if it is waiting in TTOS_SYS_WAIT.
    if (t->parent_pid != KERNEL_PID) {
        Task* parent = task_by_pid(t->parent_pid);
        if (parent) {
            wake_task(parent);
        }
    }
}

void reap(Task* t) {
    if (!t || t->pid == KERNEL_PID || t == g_current) {
        return;
    }
    size_t slot = MAX_PROCS;
    for (size_t i = 1; i < MAX_PROCS; ++i) {
        if (g_tasks[i] == t) {
            slot = i;
            break;
        }
    }
    if (slot == MAX_PROCS) {
        return;
    }
    g_tasks[slot] = nullptr;

    if (t->kstack_phys != 0) {
        // Pmm::free_pages zeroes every page before release (spec §9.5).
        mm::Pmm::free_pages(t->kstack_phys, KSTACK_SIZE / mm::Pmm::PAGE_SIZE);
        t->kstack_phys = 0;
        t->kstack_top = 0;
    }
    // FPU page: zeroed and released together with the kernel stack (E8).
    fpu_free(t);
    kfree(t);
}

} // namespace detail

void init() {
    // E12.3: the FPU template is created first and logged before TTOS_SCHED_OK.
    detail::fpu_init();

    detail::mem_zero(&g_kernel_task, sizeof(g_kernel_task));
    for (size_t i = 0; i < MAX_PROCS; ++i) {
        g_tasks[i] = nullptr;
    }

    g_kernel_task.pid = KERNEL_PID;
    g_kernel_task.parent_pid = KERNEL_PID;
    g_kernel_task.state = detail::TaskState::READY;
    detail::str_copy(g_kernel_task.name, sizeof(g_kernel_task.name), "kernel");

    g_tasks[0] = &g_kernel_task;
    g_current = &g_kernel_task;
    g_next_pid = 1;
    g_ready = true;

    Serial::ok("TTOS_SCHED_OK");
}

int64_t spawn(const char* abs_path, const char* args, Console* console, uint32_t parent_pid) {
    if (g_shutdown) {
        return TTOS_ERR_PERM;   // spec rev 7 E14.3
    }
    if (!g_ready || !abs_path || abs_path[0] == '\0') {
        return TTOS_ERR_INVAL;
    }

    reap_stale_kernel_zombies();

    char norm[TTOS_PATH_MAX];
    int nrc = Vfs::normalize("/home", abs_path, norm, sizeof(norm));
    if (nrc != TTOS_OK) {
        return nrc;
    }

    size_t free_slot = MAX_PROCS;
    for (size_t i = 1; i < MAX_PROCS; ++i) {
        if (!g_tasks[i]) {
            free_slot = i;
            break;
        }
    }
    if (free_slot == MAX_PROCS) {
        return TTOS_ERR_LIMIT;
    }

    // Load ELF image (zero-copy from initrd, fallback to heap buffer from TTFS).
    const uint8_t* elf_data = nullptr;
    uint64_t elf_size = 0;
    uint8_t* heap_elf = nullptr;

    const bool from_initrd = Vfs::initrd_file(norm, &elf_data, &elf_size);
    if (!from_initrd) {
        fs::VfsStat st{};
        int src = Vfs::stat(norm, &st);
        if (src != TTOS_OK) {
            return src;
        }
        if (st.file_type == fs::VFS_TYPE_DIR) {
            return TTOS_ERR_ISDIR;
        }
        if (st.size_bytes == 0 || st.size_bytes > TTOS_FILE_MAX) {
            return TTOS_ERR_NOEXEC;
        }
        heap_elf = static_cast<uint8_t*>(kmalloc(static_cast<size_t>(st.size_bytes)));
        if (!heap_elf) {
            return TTOS_ERR_NOMEM;
        }
        int64_t rd = Vfs::read_all(norm, reinterpret_cast<char*>(heap_elf), static_cast<size_t>(st.size_bytes));
        if (rd < 0) {
            kfree(heap_elf);
            return rd;
        }
        elf_data = heap_elf;
        elf_size = static_cast<uint64_t>(rd);
    }

    // Program identity: SHA-256 over the whole ELF file (spec rev 7 §8.9, §9.4).
    uint8_t elf_digest[32];
    elf_sha256(elf_data, elf_size, from_initrd, elf_digest);

    char prog_name[32];
    derive_prog_name(norm, prog_name);

    // Split optional space-separated arguments (max 15 extra args, no quotes).
    char arg_buf[256];
    const char* argv_ptrs[MAX_ARGS]{};
    size_t argc = 0;
    argv_ptrs[argc++] = prog_name;

    if (args && args[0] != '\0') {
        detail::str_copy(arg_buf, sizeof(arg_buf), args);
        size_t pos = 0;
        while (arg_buf[pos] != '\0' && argc < MAX_ARGS) {
            while (arg_buf[pos] == ' ' || arg_buf[pos] == '\t') {
                ++pos;
            }
            if (arg_buf[pos] == '\0') {
                break;
            }
            argv_ptrs[argc++] = &arg_buf[pos];
            while (arg_buf[pos] != '\0' && arg_buf[pos] != ' ' && arg_buf[pos] != '\t') {
                ++pos;
            }
            if (arg_buf[pos] != '\0') {
                arg_buf[pos++] = '\0';
            }
        }
    }

    detail::LoadedImage img{};
    int64_t lrc = detail::load_elf(elf_data, elf_size, argv_ptrs, argc, &img);
    if (heap_elf) {
        kfree(heap_elf);
        heap_elf = nullptr;
    }
    if (lrc != TTOS_OK) {
        return lrc;
    }

    // Allocate 16 KiB kernel stack (4 contiguous PMM pages).
    const size_t kstack_pages = KSTACK_SIZE / mm::Pmm::PAGE_SIZE;
    const uint64_t kstack_phys = mm::Pmm::alloc_pages(kstack_pages);
    if (kstack_phys == 0) {
        mm::as_destroy(img.as);
        return TTOS_ERR_NOMEM;
    }
    const uint64_t kstack_top =
        reinterpret_cast<uint64_t>(mm::Pmm::phys_to_virt(kstack_phys)) + KSTACK_SIZE;

    auto* task = static_cast<detail::Task*>(kzalloc(sizeof(detail::Task)));
    if (!task) {
        mm::Pmm::free_pages(kstack_phys, kstack_pages);
        mm::as_destroy(img.as);
        return TTOS_ERR_NOMEM;
    }

    // Per-task FPU page initialised from the template (E12.2).
    if (detail::fpu_alloc(task) != TTOS_OK) {
        kfree(task);
        mm::Pmm::free_pages(kstack_phys, kstack_pages);
        mm::as_destroy(img.as);
        return TTOS_ERR_NOMEM;
    }

    const uint32_t pid = g_next_pid++;
    task->pid = pid;
    task->parent_pid = parent_pid;
    task->state = detail::TaskState::READY;
    detail::str_copy(task->name, sizeof(task->name), prog_name);
    task->as = img.as;
    task->kstack_phys = kstack_phys;
    task->kstack_top = kstack_top;
    task->console = console;

    // Initial iretq frame at top of kernel stack (spec §10.1).
    auto* frame = reinterpret_cast<arch::InterruptFrame*>(kstack_top - sizeof(arch::InterruptFrame));
    detail::mem_zero(frame, sizeof(arch::InterruptFrame));
    frame->rdi = img.argc;
    frame->rsi = img.argv;
    frame->rip = img.entry;
    frame->cs = static_cast<uint64_t>(arch::Gdt::SEL_USER_CODE | 3U);
    frame->rflags = 0x202ULL; // IF=1, bit 1 reserved=1
    frame->rsp = img.user_rsp;
    frame->ss = static_cast<uint64_t>(arch::Gdt::SEL_USER_DATA | 3U);
    task->frame = frame;

    // Optional manifest: replace ".elf" with ".manifest" (spec §9.2).
    // TTFS manifests are read into a heap buffer (kernel stack budget, spec rev 9
    // §0.4.11); initrd manifests are used in place.
    const uint8_t* man_ptr = nullptr;
    size_t man_len = 0;
    char* man_buf = nullptr;
    if (ends_with(norm, ".elf")) {
        char man_path[TTOS_PATH_MAX];
        const size_t base_len = detail::str_len(norm, TTOS_PATH_MAX) - 4;
        if (base_len + 9 < TTOS_PATH_MAX) {
            detail::mem_copy(man_path, norm, base_len);
            detail::mem_copy(man_path + base_len, ".manifest", 10);
            uint64_t msize = 0;
            if (Vfs::initrd_file(man_path, &man_ptr, &msize)) {
                man_len = (msize > MAX_MANIFEST) ? MAX_MANIFEST : static_cast<size_t>(msize);
            } else {
                man_buf = static_cast<char*>(kmalloc(MAX_MANIFEST));
                const int64_t rd = man_buf ? Vfs::read_all(man_path, man_buf, MAX_MANIFEST) : 0;
                if (rd > 0) {
                    man_ptr = reinterpret_cast<const uint8_t*>(man_buf);
                    man_len = static_cast<size_t>(rd);
                }
            }
        }
    }

    (void)ttsb_proc_register(pid,
                             reinterpret_cast<const uint8_t*>(task->name),
                             detail::str_len(task->name, sizeof(task->name)),
                             man_ptr, man_len);
    if (man_buf) {
        kfree(man_buf);
        man_buf = nullptr;
        man_ptr = nullptr;
    }

    // Identity right after the registration and before any pre-grant
    // (spec rev 7 §8.9, §9.4): applies permanent DB decisions for path + hash.
    ttsb_proc_identity(pid, reinterpret_cast<const uint8_t*>(norm),
                       detail::str_len(norm, TTOS_PATH_MAX), elf_digest);
    detail::mem_zero(elf_digest, sizeof(elf_digest));

    // System apps (spec rev 9 §9.11): only executables of a read-only boot
    // module (initrd) whose manifest says "system=1" get their uncritical
    // declared caps (TTSB_SYSTEM_GRANT) without a prompt. Never for TTFS files.
    {
        const uint8_t* mod_data = nullptr;
        uint64_t mod_size = 0;
        if (Vfs::module_file(norm, &mod_data, &mod_size)) {
            const uint64_t g = ttsb_proc_system_grant(pid);
            if (g != 0) {
                Serial::info("TTOS_PROC_SYSGRANT pid=%u app=%s caps=0x%lx", pid, task->name, g);
            }
        }
    }

    // Selftest tree (spec §9.4.4): children of a tree member inherit the flag
    // and get their own declared capabilities pre-granted. The tree root is
    // only ever created by boot_selftest(), i.e. with "selftest=1". With
    // "persist=2" the whole tree gets no pre-grant (spec rev 7 §9.4).
    if (parent_pid != KERNEL_PID) {
        const detail::Task* parent = detail::task_by_pid(parent_pid);
        if (parent && parent->selftest_tree) {
            task->selftest_tree = true;
            if (!g_selftest_no_pregrant) {
                const uint64_t granted = pregrant_declared(pid);
                Serial::info("TTOS_PROC_PREGRANT pid=%u caps=0x%lx", pid, granted);
            }
        }
    }

    if (console) {
        detail::console_attach_proc(console);
    }

    g_tasks[free_slot] = task;
    Serial::info("TTOS_PROC_SPAWN pid=%u name=%s", pid, task->name);
    return static_cast<int64_t>(pid);
}

int64_t kill(uint32_t pid) {
    if (!g_ready) {
        return TTOS_ERR_SRCH;
    }
    if (pid == KERNEL_PID) {
        return TTOS_ERR_PERM;
    }
    detail::Task* t = detail::task_by_pid(pid);
    if (!t || t->state == detail::TaskState::ZOMBIE) {
        return TTOS_ERR_SRCH;
    }
    detail::terminate(t, -9, detail::ExitKind::KILL);
    return TTOS_OK;
}

bool poll_exit(uint32_t pid, int64_t* exit_code) {
    if (!g_ready || pid == KERNEL_PID) {
        return false;
    }
    detail::Task* t = detail::task_by_pid(pid);
    if (!t || t->parent_pid != KERNEL_PID || t->state != detail::TaskState::ZOMBIE ||
        t == g_current) {
        return false;
    }
    if (exit_code) {
        *exit_code = t->exit_code;
    }
    detail::reap(t);
    return true;
}

bool is_alive(uint32_t pid) {
    detail::Task* t = detail::task_by_pid(pid);
    return t && t->state != detail::TaskState::ZOMBIE;
}

uint32_t current_pid() {
    return (g_ready && g_current) ? g_current->pid : KERNEL_PID;
}

size_t list(ttos_proc_info_t* out, size_t max) {
    if (!g_ready || !out || max == 0) {
        return 0;
    }
    reap_stale_kernel_zombies();

    size_t count = 0;
    for (size_t i = 0; i < MAX_PROCS && count < max; ++i) {
        detail::Task* t = g_tasks[i];
        if (!t) {
            continue;
        }
        ttos_proc_info_t info{};
        info.pid = t->pid;
        info.parent_pid = t->parent_pid;
        if (t->state == detail::TaskState::READY) {
            info.state = TTOS_PS_RUNNABLE;
        } else if (t->state == detail::TaskState::BLOCKED) {
            info.state = TTOS_PS_SLEEPING;
        } else {
            info.state = TTOS_PS_ZOMBIE;
        }
        info.is_kernel = (t->pid == KERNEL_PID) ? 1 : 0;
        info.window_count = static_cast<uint32_t>(count_open_windows(t));
        info.cpu_ticks = t->cpu_ticks;
        info.mem_bytes = (t->as) ? mm::as_owned_bytes(t->as) : 0;
        info.caps_granted = (t->pid == KERNEL_PID) ? TTOS_CAP_ALL_DEFINED : ttsb_granted(t->pid);
        detail::str_copy(info.name, sizeof(info.name), t->name);
        out[count++] = info;
    }
    return count;
}

bool name_of(uint32_t pid, char* out, size_t cap) {
    if (!out || cap == 0) {
        return false;
    }
    detail::Task* t = detail::task_by_pid(pid);
    if (!t) {
        return false;
    }
    detail::str_copy(out, cap, t->name);
    return true;
}

void boot_selftest(const char* args) {
    if (!g_ready || g_selftest_pid != 0 || g_selftest_exited) {
        return;   // at most one boot selftest per boot
    }
    // args: "nettest=<port> aitest=1 persist=<n>" (subset) or nullptr,
    // spec rev 7 §3.4 step 12. "persist=2": no pre-grant in the whole selftest
    // tree, the permanent decisions from /system/sandbox.db are tested (§9.4).
    g_selftest_no_pregrant = args_have_token(args, "persist=2");

    int64_t pid = spawn("/bin/selftest.elf", args, nullptr, KERNEL_PID);
    if (pid < 0) {
        Serial::error("TTOS_USER_FAIL code=%ld", pid);
        g_selftest_exited = true;
        g_selftest_code = pid;
        return;
    }
    g_selftest_pid = static_cast<uint32_t>(pid);
    detail::Task* t = detail::task_by_pid(g_selftest_pid);
    if (t) {
        t->is_selftest = true;
        t->selftest_tree = true;   // root of the selftest tree (spec §9.4.4)
    }

    // Pre-grant declared capabilities (kernel decision, no GUI popup; spec §9.4.4).
    // Permanently denied caps stay denied (ttsb_resolve has no effect, §8.9).
    if (!g_selftest_no_pregrant) {
        (void)pregrant_declared(g_selftest_pid);
    }
}

bool selftest_finished(int64_t* exit_code) {
    if (!g_ready || !g_selftest_exited || g_selftest_reported) {
        return false;
    }
    // Reap the selftest zombie (parent pid 0) unless it was already reaped
    // (poll_exit, 60 s auto-reap) or never existed (spawn failure).
    if (g_selftest_pid != 0) {
        detail::Task* t = detail::task_by_pid(g_selftest_pid);
        if (t && t->is_selftest) {
            if (t->state != detail::TaskState::ZOMBIE || t == g_current) {
                return false;
            }
            detail::reap(t);
        }
    }
    g_selftest_reported = true;
    if (exit_code) {
        *exit_code = g_selftest_code;
    }
    return true;
}

void shutdown_all() {
    g_shutdown = true;   // from now on spawn() returns TTOS_ERR_PERM
    if (!g_ready) {
        return;
    }
    // End every user process like EXIT (dirty file buffers are written back)
    // with exit code -9, highest pid first (spec rev 7 §5.12 step 3, E14).
    for (;;) {
        detail::Task* victim = nullptr;
        for (size_t i = 1; i < MAX_PROCS; ++i) {
            detail::Task* t = g_tasks[i];
            if (!t || t == g_current || t->pid == KERNEL_PID ||
                t->state == detail::TaskState::ZOMBIE) {
                continue;
            }
            if (!victim || t->pid > victim->pid) {
                victim = t;
            }
        }
        if (!victim) {
            break;
        }
        detail::terminate(victim, -9, detail::ExitKind::EXIT);
    }
    // Reap all zombies (kernel stacks and FPU pages are zeroed on release).
    for (size_t i = 1; i < MAX_PROCS; ++i) {
        detail::Task* t = g_tasks[i];
        if (t && t != g_current && t->state == detail::TaskState::ZOMBIE) {
            detail::reap(t);
        }
    }
}

} // namespace ttos::proc
