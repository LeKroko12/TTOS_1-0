#include "syscall/syscall.hpp"
#include "drivers/timer.hpp"
#include "mm/heap.hpp"
#include "ttos/abi/ai.h"
#include "ttos/abi/caps.h"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/net.h"

/*
 * TTOS 1.0 - Network & AI bridge syscalls 29..44 (spec rev 6 §4.4, §4.6;
 * AI_ASK routing spec rev 8 §4.6).
 *
 * Every handler follows the order of spec §4.6:
 *   1. check and copy arguments (§4.5, ttos_sockaddr_t._pad != 0 -> INVAL),
 *   2. capability through the prompt flow (§9.4; NET is ASK, SYSINFO for
 *      NET_INFO / NET_CONNS, none for NET_CLOSE),
 *   3. ttnet_poll() once (E13.2),
 *   4. the Rust call (rust_modules/net_sec, ai_bridge). TTOS_ERR_AGAIN with a
 *      timeout that allows waiting blocks the task by restart (E7) until the
 *      deadline, then TTOS_ERR_TIMEOUT with the cleanup of §4.6,
 *   5. copy the result back to user memory.
 * User buffers larger than 256 bytes are staged in kmalloc buffers (§4.5).
 */

static_assert(TTOS_SYS_NET_SOCKET == 29 && TTOS_SYS_AI_ASK == 44 && TTOS_SYS_COUNT == 66,
              "network syscall numbering (spec rev 9 4.4)");
static_assert(sizeof(ttos_sockaddr_t) == 8, "ttos_sockaddr_t (spec rev 6 10.8)");

namespace ttos::sys::detail {

namespace {

using ttos::drivers::Timer;
using ttos::proc::detail::Task;

constexpr size_t   STACK_BUF_MAX   = 256;            // larger buffers go to the heap (§4.5)
constexpr uint64_t DEADLINE_FOREVER = UINT64_MAX;    // TTOS_NET_FOREVER while blocked

// ---- staging buffer: stack for <= 256 bytes, kmalloc above ------------------
struct StageBuf {
    uint8_t  local[STACK_BUF_MAX];
    uint8_t* ptr;
    bool     heap;
};

// Returns false on TTOS_ERR_NOMEM. `len` may be 0 (ptr then points to `local`).
bool stage_alloc(StageBuf* b, size_t len) {
    b->heap = false;
    b->ptr = b->local;
    if (len > STACK_BUF_MAX) {
        b->ptr = static_cast<uint8_t*>(kmalloc(len));
        if (!b->ptr) {
            return false;
        }
        b->heap = true;
    }
    return true;
}

void stage_free(StageBuf* b) {
    if (b->heap && b->ptr) {
        kfree(b->ptr);
    }
    b->ptr = nullptr;
    b->heap = false;
}

// ---- argument helpers ---------------------------------------------------------

// Socket handles are >= 1 and fit into int32 (Rust side). Anything else can
// never name an open socket of the caller -> TTOS_ERR_BADF.
bool handle_ok(uint64_t raw, int32_t* out) {
    const int64_t h = static_cast<int64_t>(raw);
    if (h < 1 || h > static_cast<int64_t>(INT32_MAX)) {
        return false;
    }
    *out = static_cast<int32_t>(h);
    return true;
}

enum class TimeoutKind : uint8_t {
    NORMAL,        // 0 .. TTOS_NET_TIMEOUT_MAX
    FOREVER_OK,    // additionally TTOS_NET_FOREVER (ACCEPT, SEND, RECV, RECVFROM)
    POSITIVE,      // 1 .. TTOS_NET_TIMEOUT_MAX (PING, RESOLVE, AI_ASK)
};

bool timeout_ok(uint64_t raw, TimeoutKind kind) {
    const int64_t to = static_cast<int64_t>(raw);
    if (to == TTOS_NET_FOREVER) {
        return kind == TimeoutKind::FOREVER_OK;
    }
    if (to < 0 || to > TTOS_NET_TIMEOUT_MAX) {
        return false;
    }
    if (to == TTOS_NET_NOWAIT) {
        return kind != TimeoutKind::POSITIVE;
    }
    return true;
}

// Copies a ttos_sockaddr_t from user memory and checks the padding (§4.6.1).
int64_t sockaddr_in(uint64_t uptr, ttos_sockaddr_t* out) {
    if (uptr == 0) {
        return TTOS_ERR_FAULT;
    }
    int64_t rc = copy_from_user(out, uptr, sizeof(*out));
    if (rc != TTOS_OK) {
        return rc;
    }
    if (out->_pad != 0) {
        return TTOS_ERR_INVAL;
    }
    return TTOS_OK;
}

// Clears the network part of the restart context (start of a new operation).
void net_ctx_reset(Task* t) {
    t->restart.net_started = false;
    t->restart.ai_req_id = 0;
}

// Decides what to do after the Rust side answered TTOS_ERR_AGAIN.
// Returns TTOS_ERR_AGAIN (NOWAIT), SYS_BLOCK (keep waiting) or TTOS_ERR_TIMEOUT
// (deadline reached; the caller performs the cleanup of §4.6.4).
int64_t net_wait(Task* t, uint64_t raw_to) {
    const int64_t to = static_cast<int64_t>(raw_to);
    if (to == TTOS_NET_NOWAIT) {
        return TTOS_ERR_AGAIN;
    }
    const uint64_t now = Timer::uptime_ms();
    // The deadline starts with the first wait of the network operation, so an
    // answered permission prompt does not eat up the caller's timeout.
    if (t->restart.deadline_ms == 0) {
        if (!t->restart.valid) {
            t->restart.start_ms = now;
        }
        t->restart.deadline_ms = (to == TTOS_NET_FOREVER)
                                     ? DEADLINE_FOREVER
                                     : now + static_cast<uint64_t>(to);
    }
    if (t->restart.deadline_ms != DEADLINE_FOREVER && now >= t->restart.deadline_ms) {
        return TTOS_ERR_TIMEOUT;
    }
    return block_until(t, t->restart.deadline_ms);
}

// Capability check for NET (ASK) and the mandatory ttnet_poll (E13.2).
int64_t net_enter(Task* t, uint64_t cap) {
    if (cap != 0) {
        const int64_t rc = require_cap(t, cap);
        if (rc != TTOS_OK) {
            return rc;
        }
    }
    ttnet_poll();
    return TTOS_OK;
}

bool resolve_name_char_ok(uint8_t c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '.' || c == '-';
}

// ---- AI request helpers (spec rev 8 §4.5, §4.6) ------------------------------

// Zero-fills and frees a prompt / answer buffer (§4.5).
void secure_free(uint8_t* p, size_t len) {
    if (!p) {
        return;
    }
    proc::detail::mem_zero(p, len);
    kfree(p);
}

// Every parameter at its default (§7.20), route already resolved.
void ai_default_params(ttos_ai_params_t* p, uint32_t route) {
    proc::detail::mem_zero(p, sizeof(*p));
    p->route = route;
    p->max_tokens = 0;                              // -> TTOS_AI_MAX_TOKENS_DEFAULT
    p->temperature_milli = TTOS_AI_TEMP_DEFAULT;    // -> 800
    p->top_p_milli = 0;                             // -> 900
    p->seed = 0;                                    // -> random, != 0
}

// True while the process owns an open AI_STREAM on `route` (spec rev 8 §4.9).
bool ai_stream_open_on(Task* t, uint32_t route) {
    if (t->ai_stream_id <= 0) {
        return false;
    }
    if (ttai_request_owner(t->ai_stream_id) != static_cast<int64_t>(t->pid)) {
        return false;   // the request vanished in ai_bridge; READ closes the stream
    }
    return t->ai_stream_route == route;
}

} // namespace

// 29: NET_SOCKET(type)
int64_t sys_net_socket(Task* t, uint64_t type) {
    if (type != TTOS_NET_TCP && type != TTOS_NET_UDP) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = net_enter(t, TTOS_CAP_NET);
    if (rc != TTOS_OK) {
        return rc;
    }
    return ttnet_socket(t->pid, static_cast<uint32_t>(type));
}

// 30: NET_BIND(h, port)
int64_t sys_net_bind(Task* t, uint64_t h_raw, uint64_t port) {
    int32_t h = 0;
    if (!handle_ok(h_raw, &h)) {
        return TTOS_ERR_BADF;
    }
    if (port > 0xFFFFULL) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = net_enter(t, TTOS_CAP_NET);
    if (rc != TTOS_OK) {
        return rc;
    }
    return ttnet_bind(t->pid, h, static_cast<uint16_t>(port));
}

// 31: NET_LISTEN(h)
int64_t sys_net_listen(Task* t, uint64_t h_raw) {
    int32_t h = 0;
    if (!handle_ok(h_raw, &h)) {
        return TTOS_ERR_BADF;
    }
    int64_t rc = net_enter(t, TTOS_CAP_NET);
    if (rc != TTOS_OK) {
        return rc;
    }
    return ttnet_listen(t->pid, h);
}

// 32: NET_ACCEPT(h, peer_or_null, timeout_ms)
int64_t sys_net_accept(Task* t, uint64_t h_raw, uint64_t peer_u, uint64_t to) {
    int32_t h = 0;
    if (!handle_ok(h_raw, &h)) {
        return TTOS_ERR_BADF;
    }
    if (!timeout_ok(to, TimeoutKind::FOREVER_OK)) {
        return TTOS_ERR_INVAL;
    }
    if (peer_u != 0 && !user_range_ok(peer_u, sizeof(ttos_sockaddr_t), true)) {
        return TTOS_ERR_FAULT;
    }
    int64_t rc = net_enter(t, TTOS_CAP_NET);
    if (rc != TTOS_OK) {
        return rc;
    }
    ttos_sockaddr_t peer{};
    const int32_t nh = ttnet_accept(t->pid, h, &peer);
    if (nh == TTOS_ERR_AGAIN) {
        return net_wait(t, to);   // no cleanup on timeout: the listener stays
    }
    if (nh < 0) {
        return nh;
    }
    if (peer_u != 0) {
        peer._pad = 0;
        rc = copy_to_user(peer_u, &peer, sizeof(peer));
        if (rc != TTOS_OK) {
            return rc;
        }
    }
    return nh;
}

// 33: NET_CONNECT(h, to, timeout_ms)
int64_t sys_net_connect(Task* t, uint64_t h_raw, uint64_t addr_u, uint64_t to) {
    int32_t h = 0;
    if (!handle_ok(h_raw, &h)) {
        return TTOS_ERR_BADF;
    }
    if (!timeout_ok(to, TimeoutKind::NORMAL)) {
        return TTOS_ERR_INVAL;
    }
    ttos_sockaddr_t addr{};
    int64_t rc = sockaddr_in(addr_u, &addr);
    if (rc != TTOS_OK) {
        return rc;
    }
    rc = net_enter(t, TTOS_CAP_NET);
    if (rc != TTOS_OK) {
        return rc;
    }
    const int32_t res = ttnet_connect(t->pid, h, &addr);
    if (res != TTOS_ERR_AGAIN) {
        return res;
    }
    rc = net_wait(t, to);
    if (rc == TTOS_ERR_TIMEOUT) {
        (void)ttnet_reset(t->pid, h);   // abort the handshake, socket unbound again
    }
    return rc;
}

// 34: NET_SEND(h, buf, len, timeout_ms)
int64_t sys_net_send(Task* t, uint64_t h_raw, uint64_t buf_u, uint64_t len_raw, uint64_t to) {
    int32_t h = 0;
    if (!handle_ok(h_raw, &h)) {
        return TTOS_ERR_BADF;
    }
    if (!timeout_ok(to, TimeoutKind::FOREVER_OK)) {
        return TTOS_ERR_INVAL;
    }
    const size_t len = (len_raw > TTOS_NET_IO_MAX) ? TTOS_NET_IO_MAX : static_cast<size_t>(len_raw);
    if (!user_range_ok(buf_u, len, false)) {
        return TTOS_ERR_FAULT;
    }
    int64_t rc = net_enter(t, TTOS_CAP_NET);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (len == 0) {
        return 0;
    }
    StageBuf b;
    if (!stage_alloc(&b, len)) {
        return TTOS_ERR_NOMEM;
    }
    rc = copy_from_user(b.ptr, buf_u, len);
    if (rc == TTOS_OK) {
        rc = ttnet_send(t->pid, h, b.ptr, len);
        if (rc == TTOS_ERR_AGAIN) {
            rc = net_wait(t, to);
        }
    }
    stage_free(&b);
    return rc;
}

// 35: NET_RECV(h, buf, len, timeout_ms)
int64_t sys_net_recv(Task* t, uint64_t h_raw, uint64_t buf_u, uint64_t len_raw, uint64_t to) {
    int32_t h = 0;
    if (!handle_ok(h_raw, &h)) {
        return TTOS_ERR_BADF;
    }
    if (!timeout_ok(to, TimeoutKind::FOREVER_OK)) {
        return TTOS_ERR_INVAL;
    }
    const size_t len = (len_raw > TTOS_NET_IO_MAX) ? TTOS_NET_IO_MAX : static_cast<size_t>(len_raw);
    if (len == 0) {
        return TTOS_ERR_INVAL;   // 0 is reserved for EOF
    }
    // Validated before data is taken from the socket, so the copy-out cannot fail.
    if (!user_range_ok(buf_u, len, true)) {
        return TTOS_ERR_FAULT;
    }
    int64_t rc = net_enter(t, TTOS_CAP_NET);
    if (rc != TTOS_OK) {
        return rc;
    }
    StageBuf b;
    if (!stage_alloc(&b, len)) {
        return TTOS_ERR_NOMEM;
    }
    rc = ttnet_recv(t->pid, h, b.ptr, len);
    if (rc == TTOS_ERR_AGAIN) {
        rc = net_wait(t, to);
    } else if (rc > 0) {
        const size_t n = (static_cast<uint64_t>(rc) > len) ? len : static_cast<size_t>(rc);
        const int64_t crc = copy_to_user(buf_u, b.ptr, n);
        rc = (crc == TTOS_OK) ? static_cast<int64_t>(n) : crc;
    }
    stage_free(&b);
    return rc;
}

// 36: NET_SENDTO(h, buf, len, to)
int64_t sys_net_sendto(Task* t, uint64_t h_raw, uint64_t buf_u, uint64_t len_raw, uint64_t addr_u) {
    int32_t h = 0;
    if (!handle_ok(h_raw, &h)) {
        return TTOS_ERR_BADF;
    }
    ttos_sockaddr_t addr{};
    int64_t rc = sockaddr_in(addr_u, &addr);
    if (rc != TTOS_OK) {
        return rc;
    }
    // Only UDP: the Rust side classifies the handle (BADF, INVAL for TCP) and
    // rejects payloads > TTOS_NET_UDP_MAX with TOOBIG. The copy is limited to
    // TTOS_NET_IO_MAX like every network buffer (E11); a longer request stays
    // > TTOS_NET_UDP_MAX and therefore still yields TOOBIG.
    const size_t len = (len_raw > TTOS_NET_IO_MAX) ? TTOS_NET_IO_MAX : static_cast<size_t>(len_raw);
    if (!user_range_ok(buf_u, len, false)) {
        return TTOS_ERR_FAULT;
    }
    rc = net_enter(t, TTOS_CAP_NET);
    if (rc != TTOS_OK) {
        return rc;
    }
    StageBuf b;
    if (!stage_alloc(&b, len)) {
        return TTOS_ERR_NOMEM;
    }
    rc = copy_from_user(b.ptr, buf_u, len);
    if (rc == TTOS_OK) {
        rc = ttnet_sendto(t->pid, h, b.ptr, len, &addr);
    }
    stage_free(&b);
    return rc;
}

// 37: NET_RECVFROM(h, buf, len, from_or_null, timeout_ms)
int64_t sys_net_recvfrom(Task* t, uint64_t h_raw, uint64_t buf_u, uint64_t len_raw, uint64_t from_u,
                         uint64_t to) {
    int32_t h = 0;
    if (!handle_ok(h_raw, &h)) {
        return TTOS_ERR_BADF;
    }
    if (!timeout_ok(to, TimeoutKind::FOREVER_OK)) {
        return TTOS_ERR_INVAL;
    }
    const size_t len = (len_raw > TTOS_NET_IO_MAX) ? TTOS_NET_IO_MAX : static_cast<size_t>(len_raw);
    if (len == 0) {
        return TTOS_ERR_INVAL;
    }
    if (!user_range_ok(buf_u, len, true)) {
        return TTOS_ERR_FAULT;
    }
    if (from_u != 0 && !user_range_ok(from_u, sizeof(ttos_sockaddr_t), true)) {
        return TTOS_ERR_FAULT;
    }
    int64_t rc = net_enter(t, TTOS_CAP_NET);
    if (rc != TTOS_OK) {
        return rc;
    }
    StageBuf b;
    if (!stage_alloc(&b, len)) {
        return TTOS_ERR_NOMEM;
    }
    ttos_sockaddr_t from{};
    rc = ttnet_recvfrom(t->pid, h, b.ptr, len, &from);
    if (rc == TTOS_ERR_AGAIN) {
        rc = net_wait(t, to);
    } else if (rc >= 0) {
        const size_t n = (static_cast<uint64_t>(rc) > len) ? len : static_cast<size_t>(rc);
        int64_t crc = copy_to_user(buf_u, b.ptr, n);
        if (crc == TTOS_OK && from_u != 0) {
            from._pad = 0;
            crc = copy_to_user(from_u, &from, sizeof(from));
        }
        rc = (crc == TTOS_OK) ? static_cast<int64_t>(n) : crc;
    }
    stage_free(&b);
    return rc;
}

// 38: NET_CLOSE(h) - no capability (spec §9.5)
int64_t sys_net_close(Task* t, uint64_t h_raw) {
    int32_t h = 0;
    if (!handle_ok(h_raw, &h)) {
        return TTOS_ERR_BADF;
    }
    (void)net_enter(t, 0);
    return ttnet_close(t->pid, h);
}

// 39: NET_INFO(out) - cap SYSINFO
int64_t sys_net_info(Task* t, uint64_t out_u) {
    if (!user_range_ok(out_u, sizeof(ttos_net_info_t), true) || out_u == 0) {
        return TTOS_ERR_FAULT;
    }
    int64_t rc = net_enter(t, TTOS_CAP_SYSINFO);
    if (rc != TTOS_OK) {
        return rc;
    }
    ttos_net_info_t info{};
    proc::detail::mem_zero(&info, sizeof(info));
    ttnet_get_info(&info);
    return copy_to_user(out_u, &info, sizeof(info));
}

// 40: NET_CONNS(out, max) - cap SYSINFO
int64_t sys_net_conns(Task* t, uint64_t out_u, uint64_t max) {
    if (max > TTOS_NET_CONN_MAX) {
        return TTOS_ERR_INVAL;
    }
    const size_t bytes = static_cast<size_t>(max) * sizeof(ttos_net_conn_t);
    if (max > 0 && (out_u == 0 || !user_range_ok(out_u, bytes, true))) {
        return TTOS_ERR_FAULT;
    }
    int64_t rc = net_enter(t, TTOS_CAP_SYSINFO);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (max == 0) {
        return 0;
    }
    auto* buf = static_cast<ttos_net_conn_t*>(kzalloc(bytes));
    if (!buf) {
        return TTOS_ERR_NOMEM;
    }
    size_t n = ttnet_conn_list(buf, static_cast<size_t>(max));
    if (n > static_cast<size_t>(max)) {
        n = static_cast<size_t>(max);
    }
    rc = TTOS_OK;
    if (n > 0) {
        rc = copy_to_user(out_u, buf, n * sizeof(ttos_net_conn_t));
    }
    kfree(buf);
    return (rc == TTOS_OK) ? static_cast<int64_t>(n) : rc;
}

// 41: NET_RESOLVE(name, len, out, timeout_ms)
int64_t sys_net_resolve(Task* t, uint64_t name_u, uint64_t len, uint64_t out_u, uint64_t to) {
    if (len == 0 || len > TTOS_NET_NAME_MAX) {
        return TTOS_ERR_INVAL;
    }
    if (!timeout_ok(to, TimeoutKind::POSITIVE)) {
        return TTOS_ERR_INVAL;
    }
    if (out_u == 0 || !user_range_ok(out_u, sizeof(ttos_sockaddr_t), true)) {
        return TTOS_ERR_FAULT;
    }
    uint8_t name[TTOS_NET_NAME_MAX + 1];
    int64_t rc = copy_from_user(name, name_u, static_cast<size_t>(len));
    if (rc != TTOS_OK) {
        return rc;
    }
    for (size_t i = 0; i < static_cast<size_t>(len); ++i) {
        if (!resolve_name_char_ok(name[i])) {
            return TTOS_ERR_INVAL;
        }
    }
    rc = net_enter(t, TTOS_CAP_NET);
    if (rc != TTOS_OK) {
        return rc;
    }
    const bool first = !t->restart.net_started;
    uint8_t addr[4] = {0, 0, 0, 0};
    const int32_t res = ttnet_resolve(t->pid, name, static_cast<size_t>(len), first, addr);
    if (res == TTOS_ERR_AGAIN) {
        t->restart.net_started = true;
        rc = net_wait(t, to);
        if (rc == TTOS_ERR_TIMEOUT) {
            ttnet_cancel(t->pid);
            net_ctx_reset(t);
        }
        return rc;
    }
    if (res < 0) {
        return res;
    }
    ttos_sockaddr_t out{};
    for (size_t i = 0; i < 4; ++i) {
        out.addr[i] = addr[i];
    }
    out.port = 0;
    out._pad = 0;
    return copy_to_user(out_u, &out, sizeof(out));
}

// 42: NET_PING(to, timeout_ms)
int64_t sys_net_ping(Task* t, uint64_t addr_u, uint64_t to) {
    if (!timeout_ok(to, TimeoutKind::POSITIVE)) {
        return TTOS_ERR_INVAL;
    }
    ttos_sockaddr_t addr{};
    int64_t rc = sockaddr_in(addr_u, &addr);
    if (rc != TTOS_OK) {
        return rc;
    }
    rc = net_enter(t, TTOS_CAP_NET);
    if (rc != TTOS_OK) {
        return rc;
    }
    const bool first = !t->restart.net_started;
    const int32_t res = ttnet_ping(t->pid, addr.addr, first);
    if (res == TTOS_ERR_AGAIN) {
        t->restart.net_started = true;
        rc = net_wait(t, to);
        if (rc == TTOS_ERR_TIMEOUT) {
            ttnet_cancel(t->pid);
            net_ctx_reset(t);
        }
        return rc;
    }
    return res;
}

// 43: NET_KILLSWITCH(on) - ring 3 may only switch it on (spec §9.8)
int64_t sys_net_killswitch(Task* t, uint64_t on) {
    if (on == 0) {
        return TTOS_ERR_PERM;
    }
    if (on != TTOS_NET_KILL_ON) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = net_enter(t, TTOS_CAP_NET);
    if (rc != TTOS_OK) {
        return rc;
    }
    // net_sec logs "TTOS_NET_KILLSWITCH on=1 by=<pid>" (spec §8.5, §9.8).
    ttnet_set_killswitch(true, t->pid);
    return TTOS_OK;
}

// 44: AI_ASK(prompt, plen, out, cap, timeout_ms) - blocking variant of the
// AI request path (spec rev 8 §4.6): route from the setting, capability AI
// (LOCAL) or NET (HOST), ttai_submit_ex with every parameter at its default.
int64_t sys_ai_ask(Task* t, uint64_t prompt_u, uint64_t plen, uint64_t out_u, uint64_t cap,
                   uint64_t to) {
    // 1. Arguments as before.
    if (plen == 0) {
        return TTOS_ERR_INVAL;
    }
    if (plen > TTOS_AI_PROMPT_MAX) {
        return TTOS_ERR_TOOBIG;
    }
    if (cap == 0 || cap > TTOS_AI_ANSWER_MAX) {
        return TTOS_ERR_INVAL;
    }
    if (!timeout_ok(to, TimeoutKind::POSITIVE)) {
        return TTOS_ERR_INVAL;
    }
    if (!user_range_ok(prompt_u, static_cast<size_t>(plen), false) ||
        !user_range_ok(out_u, static_cast<size_t>(cap), true) || prompt_u == 0 || out_u == 0) {
        return TTOS_ERR_FAULT;
    }

    // 2. Route: the setting, or the route of the request this call already owns.
    const bool submitted = t->restart.ai_req_id > 0;
    const uint32_t route = submitted ? t->restart.ai_route : ttai_route();
    const bool host = (route == TTOS_AI_ROUTE_HOST);

    // 3. Capability through the prompt flow: LOCAL -> AI, HOST -> NET. Only the
    //    host route touches the NIC (E13.2, §9.5).
    int64_t rc = host ? net_enter(t, TTOS_CAP_NET) : require_cap(t, TTOS_CAP_AI);
    if (rc != TTOS_OK) {
        return rc;
    }

    // First phase: submit once the slot of the route is free.
    if (!submitted) {
        // 4. An open AI_STREAM of this process on the same route -> LIMIT.
        if (ai_stream_open_on(t, route)) {
            return TTOS_ERR_LIMIT;
        }
        // 5. ttai_submit_ex with default parameters and the resolved route.
        const size_t n = static_cast<size_t>(plen);
        auto* p = static_cast<uint8_t*>(kmalloc(n));
        if (!p) {
            return TTOS_ERR_NOMEM;
        }
        rc = copy_from_user(p, prompt_u, n);
        int32_t id = TTOS_ERR_FAULT;
        if (rc == TTOS_OK) {
            ttos_ai_params_t params;
            ai_default_params(&params, route);
            id = ttai_submit_ex(t->pid, &params, p, n);
        }
        secure_free(p, n);
        if (rc != TTOS_OK) {
            return rc;
        }
        if (id == TTOS_ERR_AGAIN) {
            return net_wait(t, to);   // slot busy; nothing to cancel on timeout
        }
        if (id < 0) {
            return id;                // HOST: NETDOWN, PERM; LOCAL: NOENT; INVAL, TOOBIG
        }
        t->restart.ai_req_id = id;
        t->restart.ai_route = route;
        t->restart.net_started = true;
    }

    // Second phase: poll the request state.
    const int32_t id = t->restart.ai_req_id;
    int32_t status = TTAI_REQ_RUNNING;
    uint8_t probe = 0;
    const int64_t pr = ttai_read(id, 0, &probe, 1, &status);
    probe = 0;
    if (pr < 0) {
        net_ctx_reset(t);
        return TTOS_ERR_IO;           // request vanished (bridge reset / wipe)
    }
    if (status == TTAI_REQ_RUNNING) {
        rc = net_wait(t, to);
        if (rc == TTOS_ERR_TIMEOUT) {
            ttai_cancel(id);
            net_ctx_reset(t);
        }
        return rc;
    }
    if (status != TTAI_REQ_DONE) {
        net_ctx_reset(t);
        if (host) {
            // 6. HOST as in rev 6: kill switch or lost bridge -> NETDOWN, else IO.
            if (ttnet_killswitch() || ttai_state() != TTAI_STATE_CONNECTED) {
                return TTOS_ERR_NETDOWN;
            }
            return TTOS_ERR_IO;
        }
        // 6. LOCAL: engine unavailable / start failed -> NOENT, engine error -> IO.
        //    The kill switch never affects the local route.
        return (ttai_request_error(id) == TTOS_ERR_NOENT) ? TTOS_ERR_NOENT : TTOS_ERR_IO;
    }

    // Done: copy the answer (truncated to `cap`) in the same syscall, so no
    // other user of the slot can replace the result in between.
    const size_t acap = static_cast<size_t>(cap);
    auto* a = static_cast<uint8_t*>(kmalloc(acap));
    if (!a) {
        net_ctx_reset(t);
        return TTOS_ERR_NOMEM;
    }
    int32_t st2 = TTAI_REQ_DONE;
    rc = ttai_read(id, 0, a, acap, &st2);
    if (rc >= 0) {
        const size_t n = (static_cast<uint64_t>(rc) > cap) ? acap : static_cast<size_t>(rc);
        const int64_t crc = copy_to_user(out_u, a, n);
        rc = (crc == TTOS_OK) ? static_cast<int64_t>(n) : crc;
    } else {
        rc = TTOS_ERR_IO;
    }
    secure_free(a, acap);
    net_ctx_reset(t);
    return rc;
}

} // namespace ttos::sys::detail
