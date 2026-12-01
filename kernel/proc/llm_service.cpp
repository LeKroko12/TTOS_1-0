#include "proc/internal.hpp"
#include "proc/proc.hpp"
#include "drivers/serial.hpp"
#include "ttos/abi/ai.h"
#include "ttos/abi/kernel_rust.h"

/*
 * TTOS 1.0 - Local AI engine service glue (spec rev 8 §7.18, §4.3 E16).
 *
 * proc::llm_service_poll runs only in the pid-0 main loop (step 4b, right after
 * ttai_poll). It is the only place that starts the engine process
 * "/bin/llm.elf --serve" (E16.1) and the only caller of ttai_local_wanted /
 * ttai_local_attach / ttai_local_start_failed (R18).
 *
 * Per call, in this order (§7.18 "Dienst-Glue"):
 *   1. reap an exited engine ("TTOS_LLM_SERVICE exit pid=<n> code=<c>"); an
 *      engine that died while still STARTING starts the 10 s back-off,
 *   2. STARTING for more than 30 s -> kill, "TTOS_LLM_SERVICE timeout pid=<n>",
 *      ttai_local_start_failed(TIMEOUT), back-off,
 *   3. a queued local job without engine -> spawn ("TTOS_LLM_SERVICE start
 *      pid=<n>"), on failure "TTOS_LLM_SERVICE fail err=<e>" + back-off,
 *   4. during the back-off queued local jobs fail with NOENT,
 *   5. after proc::shutdown_all() nothing is started any more (spawn returns
 *      PERM; handled like a failed start, without a log line).
 *
 * ttai_proc_exited(pid) is called by the exit path (teardown) of every process,
 * not here. No prompt or answer content is ever seen or logged here.
 */

namespace ttos::proc {

namespace {

using ttos::drivers::Serial;

constexpr const char* ENGINE_PATH      = "/bin/llm.elf";
constexpr const char* ENGINE_ARGS      = "--serve";
constexpr uint64_t    START_TIMEOUT_MS = 30000;   // §7.18 no. 2
constexpr uint64_t    BACKOFF_MS       = 10000;   // §7.18 no. 1-3
constexpr int64_t     CODE_SHUTDOWN    = -9;      // exit code of killed processes

uint32_t g_engine_pid    = 0;      // pid spawned by this service, 0 = none
uint64_t g_start_ms      = 0;      // spawn time of g_engine_pid
uint8_t  g_last_state    = TTOS_AI_LOCAL_NONE;   // local_state seen while the engine lived
bool     g_backoff       = false;
uint64_t g_backoff_until = 0;

void start_backoff(uint64_t now_ms) {
    g_backoff = true;
    g_backoff_until = now_ms + BACKOFF_MS;
}

bool in_backoff(uint64_t now_ms) {
    if (g_backoff && now_ms >= g_backoff_until) {
        g_backoff = false;
    }
    return g_backoff;
}

uint8_t local_state() {
    ttos_ai_info_t info;
    detail::mem_zero(&info, sizeof(info));
    ttai_get_info(&info);
    const uint8_t state = info.local_state;
    detail::mem_zero(&info, sizeof(info));
    return state;
}

void forget_engine() {
    g_engine_pid = 0;
    g_start_ms = 0;
    g_last_state = TTOS_AI_LOCAL_NONE;
}

} // namespace

void llm_service_poll(uint64_t now_ms) {
    // 1. Reap the engine. The exit path already ran ttai_proc_exited(pid), so
    //    the state seen on the previous call tells whether it was STARTING.
    if (g_engine_pid != 0) {
        int64_t code = 0;
        bool exited = poll_exit(g_engine_pid, &code);
        if (!exited && detail::task_by_pid(g_engine_pid) == nullptr) {
            // Reaped elsewhere (only proc::shutdown_all() does that for a
            // parent-0 process that is polled every loop): it ended with -9.
            exited = true;
            code = CODE_SHUTDOWN;
        }
        if (exited) {
            Serial::info("TTOS_LLM_SERVICE exit pid=%u code=%ld", g_engine_pid, code);
            if (g_last_state == TTOS_AI_LOCAL_STARTING) {
                start_backoff(now_ms);
            }
            forget_engine();
        }
    }

    // 2. Start timeout: STARTING for more than 30 s.
    if (g_engine_pid != 0) {
        const uint8_t state = local_state();
        if (state == TTOS_AI_LOCAL_STARTING && now_ms - g_start_ms > START_TIMEOUT_MS) {
            const uint32_t pid = g_engine_pid;
            (void)kill(pid);   // exit path: ttai_proc_exited(pid); reaped by step 1 later
            Serial::warn("TTOS_LLM_SERVICE timeout pid=%u", pid);
            ttai_local_start_failed(TTOS_ERR_TIMEOUT);
            start_backoff(now_ms);
            g_last_state = TTOS_AI_LOCAL_NONE;   // back-off already running
        } else {
            g_last_state = state;
        }
    }

    if (g_engine_pid != 0 || !ttai_local_wanted()) {
        return;
    }

    // 4. Back-off: waiting local requests fail right away.
    if (in_backoff(now_ms)) {
        ttai_local_start_failed(TTOS_ERR_NOENT);
        return;
    }

    // 3. Start the engine on demand (E16.1). 5. After shutdown_all() spawn
    //    returns PERM: treated as a failed start, without a log line.
    const bool shutting_down = detail::shutting_down();
    const int64_t pid = spawn(ENGINE_PATH, ENGINE_ARGS, nullptr, KERNEL_PID);
    if (pid > 0) {
        g_engine_pid = static_cast<uint32_t>(pid);
        g_start_ms = now_ms;
        g_last_state = TTOS_AI_LOCAL_STARTING;
        ttai_local_attach(g_engine_pid);
        Serial::info("TTOS_LLM_SERVICE start pid=%u", g_engine_pid);
        return;
    }
    const int32_t err = static_cast<int32_t>(pid);
    ttai_local_start_failed(err);
    if (!shutting_down) {
        Serial::warn("TTOS_LLM_SERVICE fail err=%d", err);
    }
    start_backoff(now_ms);
}

} // namespace ttos::proc
