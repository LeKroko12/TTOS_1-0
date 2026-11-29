#include "proc/internal.hpp"
#include "arch/x86_64/gdt.hpp"
#include "drivers/timer.hpp"
#include "mm/address_space.hpp"

/*
 * TTOS 1.0 - Cooperative-kernel / preemptive-user scheduler (spec §4.3 E4-E9, E12).
 *
 * - pid 0 is only preempted while parked in proc::idle() (`g_idle_safe`).
 * - User tasks run with 10 ms time slices in round-robin, yielding to pid 0
 *   on every device IRQ except the timer (keyboard, mouse, NIC, COM2; spec rev 6
 *   §4.3 E6.2) or every >= 16 ms so the desktop stays at 60 FPS.
 */

namespace ttos::proc {

namespace detail {
void set_current(Task* t);
void reap_stale();
} // namespace detail

namespace {

using ttos::drivers::Timer;

constexpr uint64_t KERNEL_RETURN_MS = 16ULL;

volatile bool g_idle_safe = false;
volatile bool g_input_pending = false;
uint64_t g_last_kernel_ms = 0;
uint64_t g_total_ticks = 0;
uint64_t g_idle_ticks = 0;

// 1-second rolling window for cpu_load_permille().
uint64_t g_win_total = 0;
uint64_t g_win_idle = 0;
uint32_t g_last_load_permille = 0;

size_t g_rr_cursor = 0;

void wake_due_tasks(uint64_t now) {
    for (size_t i = 1; i < MAX_PROCS; ++i) {
        detail::Task* t = detail::task_at(i);
        if (t && t->state == detail::TaskState::BLOCKED && now >= t->retry_at) {
            t->state = detail::TaskState::READY;
        }
    }
}

detail::Task* pick_next_ready_user(size_t* out_slot) {
    for (size_t offset = 1; offset < MAX_PROCS; ++offset) {
        size_t slot = ((g_rr_cursor + offset - 1) % (MAX_PROCS - 1)) + 1;
        detail::Task* t = detail::task_at(slot);
        if (t && t->state == detail::TaskState::READY) {
            if (out_slot) {
                *out_slot = slot;
            }
            return t;
        }
    }
    return nullptr;
}

bool any_ready_user() {
    return pick_next_ready_user(nullptr) != nullptr;
}

arch::InterruptFrame* switch_to_kernel(uint64_t now) {
    detail::Task* kt = detail::kernel_task();
    detail::set_current(kt);
    mm::as_activate(nullptr);
    g_idle_safe = false;
    g_input_pending = false;
    g_last_kernel_ms = now;
    return kt->frame;
}

arch::InterruptFrame* switch_to_user(detail::Task* next, size_t slot, uint64_t now) {
    g_rr_cursor = slot;
    if (detail::current() != next) {
        detail::set_current(next);
        mm::as_activate(next->as);
        arch::Gdt::set_kernel_stack(next->kstack_top);
    }
    // E9/E12.4: load the task's own FPU/SSE state if another task owns the FPU.
    // Switching to pid 0 never touches the FPU (switch_to_kernel).
    detail::fpu_switch_to(next);
    next->slice_start = now;
    next->yield_requested = false;
    return next->frame;
}

void account_timer_tick(detail::Task* cur, bool kernel_idle) {
    ++g_total_ticks;
    ++g_win_total;
    if (cur) {
        ++cur->cpu_ticks;
    }
    if (kernel_idle) {
        ++g_idle_ticks;
        ++g_win_idle;
    }
    if (g_win_total >= 1000ULL) {
        const uint64_t busy = (g_win_total >= g_win_idle) ? (g_win_total - g_win_idle) : 0;
        g_last_load_permille = static_cast<uint32_t>((busy * 1000ULL) / g_win_total);
        g_win_total = 0;
        g_win_idle = 0;
    }
}

} // namespace

namespace detail {

arch::InterruptFrame* schedule(arch::InterruptFrame* frame, int irq) {
    if (!ready()) {
        return frame;
    }

    const uint64_t now = Timer::uptime_ms();
    Task* cur = current();
    Task* kt = kernel_task();

    // E6.2 (rev 6): any IRQ except IRQ 0 (timer) wakes pid 0 - input devices,
    // the NIC (packets for ttnet_poll) and COM2 (AI bridge bytes for ttai_poll).
    if (irq > 0) {
        g_input_pending = true;
    }

    // Wake tasks whose retry_at expired before deciding who runs next (E6.4).
    wake_due_tasks(now);

    if (irq == 0) {
        const bool is_idle = (cur == kt) && g_idle_safe && !any_ready_user();
        account_timer_tick(cur, is_idle);
    }

    // Save the interrupted task's frame (E6.1).
    if (cur && cur->state != TaskState::ZOMBIE) {
        cur->frame = frame;
    }

    // Never preempt pid 0 outside the proc::idle() safe point (E4).
    if (cur == kt) {
        if (!g_idle_safe) {
            return frame;
        }
        // Inside proc::idle(): give pid 0 immediate control on device IRQs,
        // or if no user task is ready.
        if (g_input_pending) {
            return switch_to_kernel(now);
        }
        size_t slot = 0;
        Task* next = pick_next_ready_user(&slot);
        if (!next) {
            return switch_to_kernel(now);
        }
        // Keep g_idle_safe = true while pid 0 stays parked at hlt.
        return switch_to_user(next, slot, now);
    }

    // A user task was interrupted (IRQ, syscall, or fault).
    // E6.2: return to pid 0 on a device IRQ, >= 16 ms budget, or no ready user task.
    const bool kernel_due = g_input_pending ||
                            (now >= g_last_kernel_ms && (now - g_last_kernel_ms) >= KERNEL_RETURN_MS);
    if (g_idle_safe && (kernel_due || !any_ready_user())) {
        return switch_to_kernel(now);
    }

    // E6.3: keep running current user task if still READY and within timeslice.
    if (cur && cur->state == TaskState::READY && !cur->yield_requested &&
        now >= cur->slice_start && (now - cur->slice_start) < TIMESLICE_MS) {
        return frame;
    }

    if (cur) {
        cur->yield_requested = false;
    }

    // E6.4: pick next READY user task round-robin.
    size_t slot = 0;
    Task* next = pick_next_ready_user(&slot);
    if (next) {
        return switch_to_user(next, slot, now);
    }

    // E6.5: fallback to pid 0.
    return switch_to_kernel(now);
}

void block_current(uint64_t retry_at) {
    Task* cur = current();
    if (!cur || cur->pid == KERNEL_PID) {
        return;
    }
    cur->state = TaskState::BLOCKED;
    cur->retry_at = retry_at;
}

uint32_t cpu_load_permille() {
    if (g_win_total >= 50ULL) {
        const uint64_t busy = (g_win_total >= g_win_idle) ? (g_win_total - g_win_idle) : 0;
        return static_cast<uint32_t>((busy * 1000ULL) / g_win_total);
    }
    return g_last_load_permille;
}

void sched_reset_task_slice(Task* t) {
    if (t) {
        t->slice_start = Timer::uptime_ms();
    }
}

} // namespace detail

uint64_t total_ticks() {
    return g_total_ticks;
}

uint64_t idle_ticks() {
    return g_idle_ticks;
}

void idle() {
    detail::reap_stale();
    asm volatile("cli" ::: "memory");
    g_idle_safe = true;
    // sti sets IF=1 after the following hlt (atomic interrupt enable + halt).
    // When the scheduler resumes pid 0 it clears g_idle_safe before iretq.
    asm volatile("sti\n\thlt" ::: "memory");
    g_idle_safe = false;
    g_last_kernel_ms = Timer::uptime_ms();
}

} // namespace ttos::proc
