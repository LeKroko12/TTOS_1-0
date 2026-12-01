#pragma once

/*
 * TTOS 1.0 - Processes, scheduler & host consoles
 *
 * FROZEN INTERFACE (owner of the implementation: sched_abi, kernel/proc/ and kernel/syscall/).
 * Consumers: kernel_core (kmain), shell_ui (TT-Term, TT-Monitor), wm (open .elf),
 *            sched_abi itself (syscalls, isr_dispatch).
 *
 * Execution model (spec §4.3):
 *   - pid 0 is the boot context ("kernel"): kmain loop, desktop, built-in apps.
 *   - User programs are ring-3 tasks with their own address space & 16 KiB kernel stack.
 *   - Task switches happen only when an interrupt/syscall returns (frame swap in
 *     isr_common_stub). Ring-0 code is never preempted except at the safe point
 *     inside proc::idle(). Syscalls run with IF=0. Hence no kernel locks are needed.
 *   - While no user process exists the system behaves exactly like before
 *     (no context switch ever happens).
 */

#include <stddef.h>
#include <stdint.h>
#include "ttos/abi/proc.h"

namespace ttos::proc {

constexpr uint32_t KERNEL_PID    = 0;
constexpr uint32_t MAX_PROCS     = 32;     // including pid 0
constexpr uint64_t TIMESLICE_MS  = 10;
constexpr size_t   KSTACK_SIZE   = 16384;

// ---------------------------------------------------------------------------
// Console: byte pipe pair between a user process and its host (e.g. TT-Term).
// Processes started without a console write their stdout to the serial log
// prefixed "[pid N] " and read EOF from stdin.
// ---------------------------------------------------------------------------
struct Console;   // opaque; ring buffers of CONSOLE_RING bytes each direction

constexpr size_t CONSOLE_RING = 4096;

Console* console_create();                       // refcount 1 (host)
void     console_retain(Console* c);
void     console_release(Console* c);            // frees at refcount 0
size_t   console_write_out(Console* c, const char* data, size_t len); // process -> host
size_t   console_read_out(Console* c, char* out, size_t cap);         // host drains
size_t   console_write_in(Console* c, const char* data, size_t len);  // host -> process
size_t   console_read_in(Console* c, char* out, size_t cap);          // process side
void     console_close_in(Console* c);           // EOF for the process (Ctrl+D)
bool     console_in_closed(const Console* c);

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

// Registers the boot context as pid 0, installs the scheduler hooks.
// Logs "TTOS_SCHED_OK".
void init();

// Loads a static ELF64 (ET_EXEC, x86_64) from `abs_path` (initrd or TTFS) and
// starts it. The manifest is read from the same path with ".elf" replaced by
// ".manifest" (optional). `args` is a space separated argument string (may be
// nullptr); argv[0] is the program name. The child inherits `console`
// (retained; may be nullptr). Returns pid > 0 or TTOS_ERR_*.
// Logs "TTOS_PROC_SPAWN pid=<n> name=<name>".
// Boot-module executables whose manifest has "system=1" get declared & TTSB_SYSTEM_GRANT (logs "TTOS_PROC_SYSGRANT ...", spec rev 9 §9.11).
int64_t spawn(const char* abs_path, const char* args, Console* console, uint32_t parent_pid);

// Terminates a process (pid 0 -> TTOS_ERR_PERM, unknown -> TTOS_ERR_SRCH).
// Exit code of killed processes is -9. Logs "TTOS_PROC_EXIT pid=<n> code=<c>".
int64_t kill(uint32_t pid);

// Host-side reaping for processes spawned with parent_pid 0:
// returns true exactly once after the process exited and stores the exit code.
// Zombies with parent 0 that are never polled are reaped automatically after 60 s.
bool poll_exit(uint32_t pid, int64_t* exit_code);

bool     is_alive(uint32_t pid);
uint32_t current_pid();                          // 0 while in kernel/desktop context
size_t   list(ttos_proc_info_t* out, size_t max);  // pid 0 first
bool     name_of(uint32_t pid, char* out, size_t cap);

// CPU accounting (1 ms timer ticks). load = 1 - idle/total over a window.
uint64_t total_ticks();
uint64_t idle_ticks();

// Spawns /bin/selftest.elf (no console) with the argument string `args`
// (may be nullptr; built by kmain from the cmdline tokens nettest=<port>,
// aitest=1 and persist=<n>, spec rev 7 §3.4). With "persist=2" in args the
// selftest tree gets no pre-grant (spec rev 7 §9.4). On its exit logs
// "TTOS_USER_OK" (code 0) or "TTOS_USER_FAIL code=<c>".
void boot_selftest(const char* args);

// True exactly once, after the boot selftest process was reaped and
// TTOS_USER_OK / TTOS_USER_FAIL was logged; *exit_code receives its status.
// pid 0 main loop only (spec rev 7 §3.6).
bool selftest_finished(int64_t* exit_code);

// Shutdown (spec rev 7 §5.12, E14): ends every user process like EXIT (dirty
// file buffers are written back, logged exit code -9) in descending pid order
// and reaps them. pid 0 only. Afterwards spawn() returns TTOS_ERR_PERM.
void shutdown_all();

// Local AI engine service (spec rev 8 §7.18, E16): starts /bin/llm.elf --serve
// on demand (ttai_local_wanted), reaps it, enforces the 30 s start timeout and
// the 10 s back-off. pid-0 main loop only, right after ttai_poll().
void llm_service_poll(uint64_t now_ms);

// Safe point for the kmain loop: enables interrupts and halts until the next
// interrupt. Only here may the scheduler switch away from pid 0.
void idle();

} // namespace ttos::proc
