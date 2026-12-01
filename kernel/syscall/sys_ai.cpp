#include "syscall/syscall.hpp"
#include "drivers/timer.hpp"
#include "fs/vfs.hpp"
#include "mm/address_space.hpp"
#include "mm/heap.hpp"
#include "mm/pmm.hpp"
#include "ttos/abi/ai.h"
#include "ttos/abi/caps.h"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/net.h"

/*
 * TTOS 1.0 - Boot-module files and AI requests (spec rev 8 §4.8, §4.9, E16):
 *   45 MAP_FILE   zero-copy, read-only mapping of an initrd / models.tar file
 *   46 AI_STREAM  streaming AI requests (SUBMIT / READ / CANCEL / INFO)
 *   47 AI_SERVE   pull interface of the local engine process (READY / TAKE /
 *                 EMIT / DONE); rust_modules/ai_bridge checks the engine pid
 *
 * Waiting calls block by restart (E7) with a deadline, never on the kernel
 * stack. Prompt and answer bytes travel through kmalloc buffers that are
 * zero-filled before they are freed (§4.5); nothing of them is ever logged
 * (R19, §9.5).
 */

static_assert(TTOS_SYS_MAP_FILE == 45 && TTOS_SYS_AI_STREAM == 46 && TTOS_SYS_AI_SERVE == 47 &&
                  TTOS_SYS_COUNT == 66,
              "AI syscall numbering (spec rev 9 4.4)");
static_assert(sizeof(ttos_ai_params_t) == 48 && sizeof(ttos_ai_job_t) == 56 &&
                  sizeof(ttos_ai_info_t) == 88,
              "abi/ai.h layout (spec rev 8 10.10)");

namespace ttos::sys::detail {

namespace {

using ttos::drivers::Timer;
using ttos::fs::Vfs;
using ttos::proc::detail::Task;

constexpr uint32_t MAP_FILE_MAX       = 16;         // per process (§4.8 no. 6)
constexpr size_t   STREAM_READ_MAX    = 16384;      // AI_STREAM READ len limit (§4.9)
constexpr uint64_t DEADLINE_FOREVER   = UINT64_MAX; // timeout -1 while blocked
constexpr uint64_t AI_TEMP_MAX_MILLI  = 2000;
constexpr uint64_t AI_TOP_P_MAX_MILLI = 1000;
constexpr size_t   SERVE_TAKE_BYTES   = sizeof(ttos_ai_job_t) + TTOS_AI_PROMPT_MAX;

// ---- buffers ---------------------------------------------------------------

void* buf_alloc(size_t len) {
    return kmalloc(len == 0 ? 1 : len);
}

// Zero-fills and frees a prompt/answer buffer (§4.5).
void buf_free(void* p, size_t len) {
    if (!p) {
        return;
    }
    proc::detail::mem_zero(p, len);
    kfree(p);
}

// ---- timeouts (Rev 6 §4.6 rules: 0 = no wait, 1..600000, -1 where allowed) --

bool timeout_ok(uint64_t raw, bool forever_ok) {
    const int64_t to = static_cast<int64_t>(raw);
    if (to == TTOS_NET_FOREVER) {
        return forever_ok;
    }
    return to >= 0 && to <= TTOS_NET_TIMEOUT_MAX;
}

// After a TTOS_ERR_AGAIN / "nothing new yet": AGAIN for timeout 0, otherwise
// block by restart until the deadline (started with the first wait, so an
// answered permission prompt does not consume the timeout), then TIMEOUT.
int64_t ai_wait(Task* t, uint64_t raw_to) {
    const int64_t to = static_cast<int64_t>(raw_to);
    if (to == TTOS_NET_NOWAIT) {
        return TTOS_ERR_AGAIN;
    }
    const uint64_t now = Timer::uptime_ms();
    if (t->restart.deadline_ms == 0) {
        if (!t->restart.valid) {
            t->restart.start_ms = now;
        }
        t->restart.deadline_ms = (to == TTOS_NET_FOREVER) ? DEADLINE_FOREVER
                                                          : now + static_cast<uint64_t>(to);
    }
    if (t->restart.deadline_ms != DEADLINE_FOREVER && now >= t->restart.deadline_ms) {
        return TTOS_ERR_TIMEOUT;
    }
    return block_until(t, t->restart.deadline_ms);
}

// ---- argument checks -------------------------------------------------------

bool model_char_ok(uint8_t c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '.' || c == '_' || c == '-';
}

// Request ids are int32 >= 1 (ai_bridge). Anything else can never match.
bool req_id_ok(uint64_t raw, int32_t* out) {
    const int64_t id = static_cast<int64_t>(raw);
    if (id < 1 || id > static_cast<int64_t>(INT32_MAX)) {
        return false;
    }
    *out = static_cast<int32_t>(id);
    return true;
}

// Parameter rules of §4.9 SUBMIT (route <= 2, max_tokens <= 1024,
// temperature <= 2000 or DEFAULT, top_p <= 1000, model NUL-terminated within
// 24 bytes and only [A-Za-z0-9._-]).
bool params_ok(const ttos_ai_params_t& p) {
    if (p.route > TTOS_AI_ROUTE_HOST || p.max_tokens > TTOS_AI_MAX_TOKENS_MAX) {
        return false;
    }
    if (p.temperature_milli != TTOS_AI_TEMP_DEFAULT && p.temperature_milli > AI_TEMP_MAX_MILLI) {
        return false;
    }
    if (p.top_p_milli > AI_TOP_P_MAX_MILLI) {
        return false;
    }
    size_t n = 0;
    while (n < TTOS_AI_MODEL_NAME_MAX && p.model[n] != '\0') {
        if (!model_char_ok(static_cast<uint8_t>(p.model[n]))) {
            return false;
        }
        ++n;
    }
    return n < TTOS_AI_MODEL_NAME_MAX;
}

uint64_t route_cap(uint32_t route) {
    return (route == TTOS_AI_ROUTE_HOST) ? TTOS_CAP_NET : TTOS_CAP_AI;
}

// Length of the longest prefix of `b[0..n)` that does not end inside a UTF-8
// sequence. Invalid bytes are passed through unchanged.
size_t utf8_complete_prefix(const uint8_t* b, size_t n) {
    if (n == 0) {
        return 0;
    }
    const size_t lowest = (n > 4) ? n - 4 : 0;
    size_t i = n;
    while (i > lowest) {
        --i;
        const uint8_t c = b[i];
        if ((c & 0xC0u) == 0x80u) {
            continue;   // continuation byte: keep looking for the lead byte
        }
        size_t need = 1;
        if ((c & 0xE0u) == 0xC0u) {
            need = 2;
        } else if ((c & 0xF0u) == 0xE0u) {
            need = 3;
        } else if ((c & 0xF8u) == 0xF0u) {
            need = 4;
        }
        return (i + need > n) ? i : n;
    }
    return n;
}

// The process' stream counts as open while its request still belongs to it.
// A request that vanished in ai_bridge (wipe, replaced) closes the stream.
bool stream_open(Task* t) {
    if (t->ai_stream_id <= 0) {
        return false;
    }
    if (ttai_request_owner(t->ai_stream_id) != static_cast<int64_t>(t->pid)) {
        t->ai_stream_id = 0;
        t->ai_stream_off = 0;
        return false;
    }
    return true;
}

void stream_close(Task* t) {
    t->ai_stream_id = 0;
    t->ai_stream_off = 0;
    t->ai_stream_route = 0;
}

// ---- AI_STREAM operations ----------------------------------------------------

int64_t stream_submit(Task* t, uint64_t buf_u, uint64_t len, uint64_t to) {
    if (len < sizeof(ttos_ai_params_t) + 1) {
        return TTOS_ERR_INVAL;
    }
    const uint64_t plen = len - sizeof(ttos_ai_params_t);
    if (plen > TTOS_AI_PROMPT_MAX) {
        return TTOS_ERR_TOOBIG;
    }
    if (!timeout_ok(to, false)) {
        return TTOS_ERR_INVAL;   // SUBMIT: 0 or 1..600000, -1 -> INVAL
    }
    if (buf_u == 0 || !user_range_ok(buf_u, static_cast<size_t>(len), false)) {
        return TTOS_ERR_FAULT;
    }

    const size_t total = static_cast<size_t>(len);
    auto* kbuf = static_cast<uint8_t*>(buf_alloc(total));
    if (!kbuf) {
        return TTOS_ERR_NOMEM;
    }
    int64_t rc = copy_from_user(kbuf, buf_u, total);
    if (rc != TTOS_OK) {
        buf_free(kbuf, total);
        return rc;
    }
    ttos_ai_params_t params;
    proc::detail::mem_copy(&params, kbuf, sizeof(params));
    if (!params_ok(params)) {
        buf_free(kbuf, total);
        return TTOS_ERR_INVAL;
    }
    if (stream_open(t)) {
        buf_free(kbuf, total);
        return TTOS_ERR_LIMIT;
    }

    const uint32_t route = (params.route == TTOS_AI_ROUTE_DEFAULT) ? ttai_route() : params.route;
    rc = require_cap(t, route_cap(route));
    if (rc != TTOS_OK) {
        buf_free(kbuf, total);
        return rc;   // PERM or SYS_BLOCK (prompt open, the call is re-executed)
    }
    if (route == TTOS_AI_ROUTE_HOST) {
        ttnet_poll();   // E13.2 for the host route only (local touches no NIC, §9.5)
    }

    params.route = route;
    const int32_t id = ttai_submit_ex(t->pid, &params, kbuf + sizeof(ttos_ai_params_t),
                                      static_cast<size_t>(plen));
    buf_free(kbuf, total);
    proc::detail::mem_zero(&params, sizeof(params));

    if (id == TTOS_ERR_AGAIN) {
        return ai_wait(t, to);   // route slot busy: retry until the deadline
    }
    if (id < 0) {
        return id;               // PERM, NETDOWN, NOENT, INVAL, TOOBIG
    }
    t->ai_stream_id = id;
    t->ai_stream_off = 0;
    t->ai_stream_route = route;
    return id;
}

int64_t stream_read(Task* t, uint64_t id_raw, uint64_t buf_u, uint64_t len, uint64_t to) {
    int32_t id = 0;
    if (!req_id_ok(id_raw, &id) || t->ai_stream_id <= 0 || id != t->ai_stream_id) {
        return TTOS_ERR_NOENT;
    }
    if (len == 0 || len > STREAM_READ_MAX) {
        return TTOS_ERR_INVAL;
    }
    if (!timeout_ok(to, true)) {
        return TTOS_ERR_INVAL;
    }
    if (buf_u == 0 || !user_range_ok(buf_u, static_cast<size_t>(len), true)) {
        return TTOS_ERR_FAULT;
    }

    const size_t cap = static_cast<size_t>(len);
    auto* kbuf = static_cast<uint8_t*>(buf_alloc(cap));
    if (!kbuf) {
        return TTOS_ERR_NOMEM;
    }
    int32_t status = TTAI_REQ_RUNNING;
    const int64_t got = ttai_read(id, static_cast<size_t>(t->ai_stream_off), kbuf, cap, &status);
    if (got < 0) {
        buf_free(kbuf, cap);
        stream_close(t);
        return TTOS_ERR_NOENT;   // request vanished in ai_bridge
    }

    if (status == TTAI_REQ_ERROR) {
        buf_free(kbuf, cap);
        const int32_t err = ttai_request_error(id);
        stream_close(t);
        return (err < 0) ? err : TTOS_ERR_IO;
    }

    size_t n = static_cast<size_t>(got);
    if (status == TTAI_REQ_RUNNING) {
        n = utf8_complete_prefix(kbuf, n);   // whole code points while running
    }
    if (n > 0) {
        const int64_t crc = copy_to_user(buf_u, kbuf, n);
        buf_free(kbuf, cap);
        if (crc != TTOS_OK) {
            return crc;
        }
        t->ai_stream_off += n;
        return static_cast<int64_t>(n);
    }
    buf_free(kbuf, cap);

    if (status == TTAI_REQ_DONE) {
        stream_close(t);
        return 0;
    }
    // Still running without new bytes: wait. TIMEOUT keeps request and stream.
    return ai_wait(t, to);
}

int64_t stream_cancel(Task* t, uint64_t id_raw) {
    int32_t id = 0;
    if (!req_id_ok(id_raw, &id) || t->ai_stream_id <= 0 || id != t->ai_stream_id) {
        return TTOS_ERR_NOENT;
    }
    ttai_cancel(id);
    stream_close(t);
    return TTOS_OK;
}

int64_t stream_info(Task* t, uint64_t buf_u, uint64_t len) {
    if (len < sizeof(ttos_ai_info_t)) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = require_cap(t, TTOS_CAP_SYSINFO);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (buf_u == 0 || !user_range_ok(buf_u, sizeof(ttos_ai_info_t), true)) {
        return TTOS_ERR_FAULT;
    }
    ttos_ai_info_t info;
    proc::detail::mem_zero(&info, sizeof(info));
    ttai_get_info(&info);
    return copy_to_user(buf_u, &info, sizeof(info));
}

// ---- AI_SERVE operations (engine process only; ai_bridge checks the pid) ----

int64_t serve_ready(Task* t, uint64_t buf_u, uint64_t len) {
    if (len == 0 || len > TTOS_AI_MODEL_NAME_MAX - 1) {
        return TTOS_ERR_INVAL;
    }
    uint8_t name[TTOS_AI_MODEL_NAME_MAX];
    int64_t rc = copy_from_user(name, buf_u, static_cast<size_t>(len));
    if (rc != TTOS_OK) {
        return rc;
    }
    for (size_t i = 0; i < static_cast<size_t>(len); ++i) {
        if (!model_char_ok(name[i])) {
            return TTOS_ERR_INVAL;
        }
    }
    return ttai_serve_ready(t->pid, name, static_cast<size_t>(len));
}

int64_t serve_take(Task* t, uint64_t buf_u, uint64_t len, uint64_t to) {
    if (len < SERVE_TAKE_BYTES) {
        return TTOS_ERR_INVAL;
    }
    if (!timeout_ok(to, true)) {
        return TTOS_ERR_INVAL;
    }
    // Validated before taking: a taken job must always reach the engine.
    if (buf_u == 0 || !user_range_ok(buf_u, SERVE_TAKE_BYTES, true)) {
        return TTOS_ERR_FAULT;
    }

    auto* kbuf = static_cast<uint8_t*>(buf_alloc(SERVE_TAKE_BYTES));
    if (!kbuf) {
        return TTOS_ERR_NOMEM;
    }
    proc::detail::mem_zero(kbuf, SERVE_TAKE_BYTES);
    auto* job = reinterpret_cast<ttos_ai_job_t*>(kbuf);
    uint8_t* prompt = kbuf + sizeof(ttos_ai_job_t);
    const int32_t id = ttai_serve_take(t->pid, job, prompt, TTOS_AI_PROMPT_MAX);
    if (id == TTOS_ERR_AGAIN) {
        buf_free(kbuf, SERVE_TAKE_BYTES);
        return ai_wait(t, to);
    }
    if (id < 0) {
        buf_free(kbuf, SERVE_TAKE_BYTES);
        return id;   // PERM, INVAL
    }
    size_t plen = job->prompt_len;
    if (plen > TTOS_AI_PROMPT_MAX) {
        plen = TTOS_AI_PROMPT_MAX;
    }
    const int64_t crc = copy_to_user(buf_u, kbuf, sizeof(ttos_ai_job_t) + plen);
    buf_free(kbuf, SERVE_TAKE_BYTES);
    return (crc == TTOS_OK) ? static_cast<int64_t>(id) : crc;
}

int32_t serve_id(uint64_t raw) {
    int32_t id = 0;
    return req_id_ok(raw, &id) ? id : 0;   // 0 never matches a request (NOENT / PERM)
}

int64_t serve_emit(Task* t, uint64_t id_raw, uint64_t buf_u, uint64_t len) {
    if (len == 0 || len > TTOS_AI_EMIT_MAX) {
        return TTOS_ERR_INVAL;
    }
    const size_t n = static_cast<size_t>(len);
    auto* kbuf = static_cast<uint8_t*>(buf_alloc(n));
    if (!kbuf) {
        return TTOS_ERR_NOMEM;
    }
    int64_t rc = copy_from_user(kbuf, buf_u, n);
    if (rc == TTOS_OK) {
        rc = ttai_serve_emit(t->pid, serve_id(id_raw), kbuf, n);
    }
    buf_free(kbuf, n);
    return rc;
}

int64_t serve_done(Task* t, uint64_t id_raw, uint64_t buf_u, uint64_t len) {
    if (len > TTOS_AI_ERRTEXT_MAX) {
        return TTOS_ERR_INVAL;
    }
    uint8_t text[TTOS_AI_ERRTEXT_MAX];
    const size_t n = static_cast<size_t>(len);
    if (n > 0) {
        int64_t rc = copy_from_user(text, buf_u, n);
        if (rc != TTOS_OK) {
            return rc;
        }
        for (size_t i = 0; i < n; ++i) {
            if (text[i] < 0x20u || text[i] > 0x7Eu) {
                return TTOS_ERR_INVAL;
            }
        }
    }
    return ttai_serve_done(t->pid, serve_id(id_raw), text, n);
}

} // namespace

// 45: MAP_FILE(path, plen, out_size*) -> user VA (spec rev 8 §4.8)
int64_t sys_map_file(Task* t, uint64_t path_u, uint64_t plen, uint64_t out_size_u) {
    // 1. Path: 0 -> INVAL, >= 256 -> NAMETOOLONG, copy and normalise.
    char norm[TTOS_PATH_MAX];
    int64_t rc = user_path(path_u, plen, norm);
    if (rc != TTOS_OK) {
        return rc;
    }
    // 2. out_size must be writable.
    if (out_size_u != 0 && !user_range_ok(out_size_u, sizeof(uint64_t), true)) {
        return TTOS_ERR_FAULT;
    }
    // 3. Read capability of the path through the prompt flow (§9.3, §9.4).
    rc = require_path_cap(t, norm, false);
    if (rc != TTOS_OK) {
        return rc;
    }
    // 4. stat: pass errors through, directories -> ISDIR.
    fs::VfsStat st{};
    const int src = Vfs::stat(norm, &st);
    if (src != TTOS_OK) {
        return src;
    }
    if (st.file_type == fs::VFS_TYPE_DIR) {
        return TTOS_ERR_ISDIR;
    }
    // 5. Only files of a boot module, size > 0.
    const uint8_t* data = nullptr;
    uint64_t size = 0;
    if (!Vfs::module_file(norm, &data, &size) || !data || size == 0) {
        return TTOS_ERR_INVAL;
    }
    // 6. At most 16 mappings per process.
    if (t->map_file_count >= MAP_FILE_MAX) {
        return TTOS_ERR_LIMIT;
    }
    // 7. Map the frames read-only, NX, user into the MMAP region.
    const uint64_t hhdm = mm::Pmm::hhdm_offset();
    const uint64_t vaddr = reinterpret_cast<uint64_t>(data);
    if (vaddr < hhdm) {
        return TTOS_ERR_INVAL;
    }
    const uint64_t phys = vaddr - hhdm;
    const uint64_t page_off = phys & (mm::Pmm::PAGE_SIZE - 1ULL);
    const uint64_t first = phys & ~(mm::Pmm::PAGE_SIZE - 1ULL);
    if (size > mm::USER_MMAP_LIMIT) {
        return TTOS_ERR_NOMEM;
    }
    const uint64_t pages = (page_off + size + mm::Pmm::PAGE_SIZE - 1ULL) / mm::Pmm::PAGE_SIZE;
    const uint64_t bytes = pages * mm::Pmm::PAGE_SIZE;
    if (bytes > mm::USER_MMAP_LIMIT - t->mmap_used) {
        return TTOS_ERR_NOMEM;
    }
    const uint64_t va = mm::USER_MMAP_BASE + t->mmap_used;
    if (!mm::as_map_phys(t->as, va, first, static_cast<size_t>(pages), 0)) {
        return TTOS_ERR_NOMEM;
    }
    t->mmap_used += bytes;
    ++t->map_file_count;
    // 8. Size out, return the address of the first data byte.
    if (out_size_u != 0) {
        rc = copy_to_user(out_size_u, &size, sizeof(size));
        if (rc != TTOS_OK) {
            return rc;
        }
    }
    return static_cast<int64_t>(va + page_off);
}

// 46: AI_STREAM(op, id, buf, len, timeout_ms) (spec rev 8 §4.9)
int64_t sys_ai_stream(Task* t, uint64_t op, uint64_t id, uint64_t buf, uint64_t len, uint64_t to) {
    switch (op) {
        case TTOS_AI_OP_SUBMIT: return stream_submit(t, buf, len, to);
        case TTOS_AI_OP_READ:   return stream_read(t, id, buf, len, to);
        case TTOS_AI_OP_CANCEL: return stream_cancel(t, id);
        case TTOS_AI_OP_INFO:   return stream_info(t, buf, len);
        default:                return TTOS_ERR_INVAL;
    }
}

// 47: AI_SERVE(op, id, buf, len, timeout_ms) (spec rev 8 §4.9, E16)
int64_t sys_ai_serve(Task* t, uint64_t op, uint64_t id, uint64_t buf, uint64_t len, uint64_t to) {
    switch (op) {
        case TTOS_AI_SERVE_READY: return serve_ready(t, buf, len);
        case TTOS_AI_SERVE_TAKE:  return serve_take(t, buf, len, to);
        case TTOS_AI_SERVE_EMIT:  return serve_emit(t, id, buf, len);   // timeout ignored
        case TTOS_AI_SERVE_DONE:  return serve_done(t, id, buf, len);
        default:                  return TTOS_ERR_INVAL;
    }
}

} // namespace ttos::sys::detail
