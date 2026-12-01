#include "syscall/syscall.hpp"
#include "drivers/serial.hpp"
#include "drivers/timer.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "ttos/abi/caps.h"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/net.h"

/*
 * TTOS 1.0 - Event multiplexing and ring-3 network tools, syscalls 48..54
 * (spec rev 9 §4.10, §4.11, E19).
 *
 *   48 NET_POLL          sockets, user windows and AI streams in one call
 *   49 NET_CAP_START     capture ring, owner = caller          (cap NET_RAW)
 *   50 NET_CAP_READ      records: meta + frame bytes + padding (owner only)
 *   51 NET_CAP_STOP      stop / release the capture ring       (owner only)
 *   52 NET_SCAN_START    scanner, owner = caller               (cap NET_RAW)
 *   53 NET_SCAN_STATUS   status / stop / release               (owner only)
 *   54 NET_SCAN_RESULTS  results                               (owner only)
 *
 * Ownership of the capture ring and the scanner lives in rust_modules/net_sec
 * (A.5c). Capture contents and scan targets are never logged (spec rev 9 §4.11,
 * R21). Buffers holding captured frames or banners are kmalloc'd and
 * zero-filled before kfree (§0.4.11).
 */

static_assert(TTOS_SYS_NET_POLL == 48 && TTOS_SYS_NET_CAP_START == 49 && TTOS_SYS_NET_CAP_READ == 50 &&
                  TTOS_SYS_NET_CAP_STOP == 51 && TTOS_SYS_NET_SCAN_START == 52 &&
                  TTOS_SYS_NET_SCAN_STATUS == 53 && TTOS_SYS_NET_SCAN_RESULTS == 54 &&
                  TTOS_SYS_COUNT == 66,
              "syscall numbering (spec rev 9 4.4)");

// ---- NET_POLL constants (spec rev 9 §4.10, §8.14) ---------------------------
static_assert(sizeof(ttos_poll_item_t) == 16, "ttos_poll_item_t (spec rev 9 10.11)");
static_assert(TTOS_POLL_IN == TTNET_POLL_IN && TTOS_POLL_OUT == TTNET_POLL_OUT &&
                  TTOS_POLL_ERR == TTNET_POLL_ERR && TTOS_POLL_HUP == TTNET_POLL_HUP,
              "TTOS_POLL_* == TTNET_POLL_* (spec rev 9 8.14)");

// ---- layout identity ttos_* (abi/net.h) <-> ttnet_* (kernel_rust.h), §4.11 ----
#define TTOS_SAME_FIELD(a, b, f)                                                    \
    static_assert(offsetof(a, f) == offsetof(b, f) && sizeof(a::f) == sizeof(b::f), \
                  #a "." #f " == " #b "." #f)

static_assert(sizeof(ttos_capture_filter_t) == sizeof(ttnet_cap_filter_t), "capture filter size");
TTOS_SAME_FIELD(ttos_capture_filter_t, ttnet_cap_filter_t, proto);
TTOS_SAME_FIELD(ttos_capture_filter_t, ttnet_cap_filter_t, has_addr);
TTOS_SAME_FIELD(ttos_capture_filter_t, ttnet_cap_filter_t, port);
TTOS_SAME_FIELD(ttos_capture_filter_t, ttnet_cap_filter_t, addr);

static_assert(sizeof(ttos_capture_meta_t) == sizeof(ttnet_cap_meta_t), "capture meta size");
TTOS_SAME_FIELD(ttos_capture_meta_t, ttnet_cap_meta_t, seq);
TTOS_SAME_FIELD(ttos_capture_meta_t, ttnet_cap_meta_t, len);
TTOS_SAME_FIELD(ttos_capture_meta_t, ttnet_cap_meta_t, time_ms);
TTOS_SAME_FIELD(ttos_capture_meta_t, ttnet_cap_meta_t, dir);
TTOS_SAME_FIELD(ttos_capture_meta_t, ttnet_cap_meta_t, proto);
TTOS_SAME_FIELD(ttos_capture_meta_t, ttnet_cap_meta_t, verdict);
TTOS_SAME_FIELD(ttos_capture_meta_t, ttnet_cap_meta_t, src_addr);
TTOS_SAME_FIELD(ttos_capture_meta_t, ttnet_cap_meta_t, dst_addr);
TTOS_SAME_FIELD(ttos_capture_meta_t, ttnet_cap_meta_t, src_port);
TTOS_SAME_FIELD(ttos_capture_meta_t, ttnet_cap_meta_t, dst_port);

static_assert(sizeof(ttos_scan_req_t) == sizeof(ttnet_scan_req_t), "scan request size");
TTOS_SAME_FIELD(ttos_scan_req_t, ttnet_scan_req_t, first_addr);
TTOS_SAME_FIELD(ttos_scan_req_t, ttnet_scan_req_t, host_count);
TTOS_SAME_FIELD(ttos_scan_req_t, ttnet_scan_req_t, mode);
TTOS_SAME_FIELD(ttos_scan_req_t, ttnet_scan_req_t, parallel);
TTOS_SAME_FIELD(ttos_scan_req_t, ttnet_scan_req_t, timeout_ms);
TTOS_SAME_FIELD(ttos_scan_req_t, ttnet_scan_req_t, range_count);
TTOS_SAME_FIELD(ttos_scan_req_t, ttnet_scan_req_t, grab_banner);
TTOS_SAME_FIELD(ttos_scan_req_t, ttnet_scan_req_t, port_lo);
TTOS_SAME_FIELD(ttos_scan_req_t, ttnet_scan_req_t, port_hi);

static_assert(sizeof(ttos_scan_status_t) == sizeof(ttnet_scan_status_t), "scan status size");
TTOS_SAME_FIELD(ttos_scan_status_t, ttnet_scan_status_t, running);
TTOS_SAME_FIELD(ttos_scan_status_t, ttnet_scan_status_t, probes_total);
TTOS_SAME_FIELD(ttos_scan_status_t, ttnet_scan_status_t, probes_done);
TTOS_SAME_FIELD(ttos_scan_status_t, ttnet_scan_status_t, open_count);

static_assert(sizeof(ttos_scan_result_t) == sizeof(ttnet_scan_result_t), "scan result size");
TTOS_SAME_FIELD(ttos_scan_result_t, ttnet_scan_result_t, addr);
TTOS_SAME_FIELD(ttos_scan_result_t, ttnet_scan_result_t, port);
TTOS_SAME_FIELD(ttos_scan_result_t, ttnet_scan_result_t, state);
TTOS_SAME_FIELD(ttos_scan_result_t, ttnet_scan_result_t, banner_len);
TTOS_SAME_FIELD(ttos_scan_result_t, ttnet_scan_result_t, rtt_ms);
TTOS_SAME_FIELD(ttos_scan_result_t, ttnet_scan_result_t, banner);

static_assert(TTOS_CAPTURE_SNAPLEN == TTNET_CAP_SNAPLEN, "capture snap length");
static_assert(TTOS_NET_PROTO_ARP == TTNET_PROTO_ARP && TTOS_NET_PROTO_OTHER == TTNET_PROTO_OTHER,
              "capture protocol ids");
static_assert(TTOS_DIR_IN == TTNET_DIR_IN && TTOS_DIR_OUT == TTNET_DIR_OUT, "directions");
static_assert(TTOS_SCAN_TCP == TTNET_SCAN_TCP && TTOS_SCAN_PING == TTNET_SCAN_PING, "scan modes");
static_assert(TTOS_PROBE_OPEN == TTNET_PROBE_OPEN && TTOS_PROBE_UP == TTNET_PROBE_UP, "probe states");

namespace ttos::sys::detail {

namespace {

using ttos::drivers::Serial;
using ttos::drivers::Timer;
using ttos::gui::Wm;
using ttos::proc::detail::Task;

constexpr uint64_t DEADLINE_FOREVER = UINT64_MAX;     // NET_POLL with timeout -1
constexpr size_t   CAP_READ_MIN     = 2048;           // NET_CAP_READ len bounds (§4.11)
constexpr size_t   CAP_READ_MAX     = 65536;
constexpr size_t   CAP_RECORD_ALIGN = 8;
constexpr size_t   SCAN_RESULTS_MAX = 256;            // NET_SCAN_RESULTS max (§4.11)

static_assert(SCAN_RESULTS_MAX == TTNET_SCAN_RESULTS_MAX, "scan result limit");

// Zero-fills and frees a buffer that may hold captured frames or banners.
void secure_free(void* p, size_t len) {
    if (!p) {
        return;
    }
    proc::detail::mem_zero(p, len);
    kfree(p);
}

// True if the machine has a network interface (NET_CAP_START, §4.11).
bool nic_present() {
    ttos_net_info_t info;
    proc::detail::mem_zero(&info, sizeof(info));
    ttnet_get_info(&info);
    return info.nic[0] != '\0';
}

// ---- NET_POLL helpers (§4.10 no. 2) ---------------------------------------------

uint16_t poll_socket(Task* t, const ttos_poll_item_t& it) {
    if (it.handle < 1 || it.handle > static_cast<int64_t>(INT32_MAX)) {
        return static_cast<uint16_t>(TTOS_POLL_NVAL);   // can never be a socket of the caller
    }
    const int32_t m = ttnet_sock_poll(t->pid, static_cast<int32_t>(it.handle));
    if (m < 0) {
        return static_cast<uint16_t>(TTOS_POLL_NVAL);   // BADF: closed or foreign handle
    }
    const uint32_t want = (static_cast<uint32_t>(it.events) & (TTOS_POLL_IN | TTOS_POLL_OUT)) |
                          TTOS_POLL_ERR | TTOS_POLL_HUP;
    return static_cast<uint16_t>(static_cast<uint32_t>(m) & want);
}

uint16_t poll_window(Task* t, const ttos_poll_item_t& it) {
    const int64_t p = Wm::uwin_pending(t->pid, it.handle);
    if (p < 0) {
        return static_cast<uint16_t>(TTOS_POLL_NVAL);
    }
    if (p == 1 && (it.events & TTOS_POLL_IN) != 0) {
        return static_cast<uint16_t>(TTOS_POLL_IN);
    }
    return 0;
}

uint16_t poll_ai(Task* t, const ttos_poll_item_t& it) {
    if (t->ai_stream_id <= 0 || it.handle != static_cast<int64_t>(t->ai_stream_id)) {
        return static_cast<uint16_t>(TTOS_POLL_NVAL);
    }
    uint8_t tmp[1] = {0};
    int32_t st = TTAI_REQ_RUNNING;
    const int64_t got = ttai_read(t->ai_stream_id, static_cast<size_t>(t->ai_stream_off), tmp, 1, &st);
    tmp[0] = 0;
    if (got < 0) {
        // The request vanished in ai_bridge: AI_STREAM READ reports it (NOENT).
        return (it.events & TTOS_POLL_IN) ? static_cast<uint16_t>(TTOS_POLL_IN) : 0;
    }
    if ((got > 0 || st != TTAI_REQ_RUNNING) && (it.events & TTOS_POLL_IN) != 0) {
        return static_cast<uint16_t>(TTOS_POLL_IN);
    }
    return 0;
}

bool poll_timeout_ok(int64_t to) {
    return to == -1 || (to >= 0 && to <= TTOS_NET_TIMEOUT_MAX);
}

// Owner check shared by the capture and scanner calls after NET_CAP_START /
// NET_SCAN_START (cap NET_RAW, then "not the owner" -> NOENT).
int64_t netraw_enter(Task* t) {
    const int64_t rc = require_cap(t, TTOS_CAP_NET_RAW);
    if (rc != TTOS_OK) {
        return rc;
    }
    ttnet_poll();   // E13.2: drive the stack once before calling into net_sec
    return TTOS_OK;
}

} // namespace

// 48: NET_POLL(items, n, timeout_ms) -- spec rev 9 §4.10, E19.
int64_t sys_net_poll(Task* t, uint64_t items_u, uint64_t n_u, uint64_t to_u) {
    if (n_u == 0 || n_u > TTOS_POLL_MAX) {
        return TTOS_ERR_INVAL;
    }
    const size_t n = static_cast<size_t>(n_u);
    const size_t bytes = n * sizeof(ttos_poll_item_t);
    if (items_u == 0 || !user_range_ok(items_u, bytes, true)) {
        return TTOS_ERR_FAULT;
    }
    const int64_t to = static_cast<int64_t>(to_u);
    if (!poll_timeout_ok(to)) {
        return TTOS_ERR_INVAL;
    }

    ttos_poll_item_t items[TTOS_POLL_MAX];   // 512 bytes, no waiting lists in the kernel (E19)
    int64_t rc = copy_from_user(items, items_u, bytes);
    if (rc != TTOS_OK) {
        return rc;
    }

    bool net_polled = false;
    int64_t ready = 0;
    for (size_t i = 0; i < n; ++i) {
        ttos_poll_item_t& it = items[i];
        it.revents = 0;
        switch (it.kind) {
            case TTOS_POLL_SOCKET:
                if (!net_polled) {
                    ttnet_poll();   // E13.2, once per evaluation
                    net_polled = true;
                }
                it.revents = poll_socket(t, it);
                break;
            case TTOS_POLL_WINDOW:
                it.revents = poll_window(t, it);
                break;
            case TTOS_POLL_AI:
                it.revents = poll_ai(t, it);
                break;
            default:
                it.revents = static_cast<uint16_t>(TTOS_POLL_NVAL);
                break;
        }
        if (it.revents != 0) {
            ++ready;
        }
    }

    const uint64_t now = Timer::uptime_ms();
    if (ready == 0 && to != 0) {
        // The deadline is fixed on the first evaluation; every restart
        // re-evaluates all items (E7, E19).
        if (t->restart.deadline_ms == 0) {
            if (!t->restart.valid) {
                t->restart.start_ms = now;
            }
            t->restart.deadline_ms = (to < 0) ? DEADLINE_FOREVER : now + static_cast<uint64_t>(to);
        }
        if (t->restart.deadline_ms == DEADLINE_FOREVER) {
            return block_until(t, 0);
        }
        if (now < t->restart.deadline_ms) {
            return block_until(t, t->restart.deadline_ms);
        }
    }

    rc = copy_to_user(items_u, items, bytes);
    if (rc != TTOS_OK) {
        return rc;
    }
    return ready;
}

// 49: NET_CAP_START(filter_or_null) -- spec rev 9 §4.11.
int64_t sys_net_cap_start(Task* t, uint64_t filter_u) {
    int64_t rc = netraw_enter(t);
    if (rc != TTOS_OK) {
        return rc;
    }
    ttnet_cap_filter_t f;
    proc::detail::mem_zero(&f, sizeof(f));   // NULL -> capture everything
    if (filter_u != 0) {
        ttos_capture_filter_t uf;
        rc = copy_from_user(&uf, filter_u, sizeof(uf));
        if (rc != TTOS_OK) {
            return rc;
        }
        if (uf.proto > TTOS_NET_PROTO_ARP || uf.has_addr > 1) {
            return TTOS_ERR_INVAL;
        }
        f.proto = uf.proto;
        f.has_addr = uf.has_addr;
        f.port = uf.port;
        proc::detail::mem_copy(f.addr, uf.addr, sizeof(f.addr));
    }
    if (!nic_present()) {
        return TTOS_ERR_NETDOWN;
    }
    rc = ttnet_cap_acquire(t->pid, &f);
    if (rc != TTOS_OK) {
        return rc;   // LIMIT: another owner (TT-Sec or another process)
    }
    Serial::info("TTOS_NETRAW cap start pid=%u", t->pid);
    return TTOS_OK;
}

// 50: NET_CAP_READ(after_seq, buf, len) -- spec rev 9 §4.11.
int64_t sys_net_cap_read(Task* t, uint64_t after_u, uint64_t buf_u, uint64_t len_u) {
    int64_t rc = netraw_enter(t);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (ttnet_cap_owner() != t->pid) {
        return TTOS_ERR_NOENT;
    }
    if (len_u < CAP_READ_MIN || len_u > CAP_READ_MAX) {
        return TTOS_ERR_INVAL;
    }
    const size_t len = static_cast<size_t>(len_u);
    if (buf_u == 0 || !user_range_ok(buf_u, len, true)) {
        return TTOS_ERR_FAULT;
    }
    const uint32_t after_seq = static_cast<uint32_t>(after_u);

    const size_t meta_bytes = static_cast<size_t>(TTNET_CAP_RING) * sizeof(ttnet_cap_meta_t);
    auto* metas = static_cast<ttnet_cap_meta_t*>(kzalloc(meta_bytes));
    if (!metas) {
        return TTOS_ERR_NOMEM;
    }
    auto* out = static_cast<uint8_t*>(kzalloc(len));
    if (!out) {
        secure_free(metas, meta_bytes);
        return TTOS_ERR_NOMEM;
    }

    const size_t count = ttnet_cap_list(metas, TTNET_CAP_RING);   // oldest first
    size_t off = 0;
    for (size_t i = 0; i < count; ++i) {
        const ttnet_cap_meta_t& m = metas[i];
        if (m.seq <= after_seq) {
            continue;
        }
        const size_t caplen = (m.len < TTOS_CAPTURE_SNAPLEN) ? static_cast<size_t>(m.len)
                                                             : static_cast<size_t>(TTOS_CAPTURE_SNAPLEN);
        size_t rec = sizeof(ttos_capture_meta_t) + caplen;
        rec = (rec + CAP_RECORD_ALIGN - 1) & ~(CAP_RECORD_ALIGN - 1);
        if (rec > len - off) {
            break;   // the next record does not fit completely
        }
        uint8_t* data = out + off + sizeof(ttos_capture_meta_t);
        const int32_t got = ttnet_cap_data(m.seq, data, caplen);
        if (got < 0) {
            continue;   // NOENT: overwritten meanwhile, skip the entry
        }
        if (static_cast<size_t>(got) < caplen) {
            proc::detail::mem_zero(data + got, caplen - static_cast<size_t>(got));
        }
        proc::detail::mem_copy(out + off, &m, sizeof(ttos_capture_meta_t));
        off += rec;   // padding bytes are already zero (kzalloc)
    }

    rc = TTOS_OK;
    if (off > 0) {
        rc = copy_to_user(buf_u, out, off);
    }
    secure_free(out, len);
    secure_free(metas, meta_bytes);
    return (rc == TTOS_OK) ? static_cast<int64_t>(off) : rc;
}

// 51: NET_CAP_STOP(flags) -- spec rev 9 §4.11.
int64_t sys_net_cap_stop(Task* t, uint64_t flags) {
    int64_t rc = netraw_enter(t);
    if (rc != TTOS_OK) {
        return rc;
    }
    if ((flags & ~static_cast<uint64_t>(TTOS_CAPTURE_RELEASE)) != 0) {
        return TTOS_ERR_INVAL;
    }
    const bool release = (flags & TTOS_CAPTURE_RELEASE) != 0;
    rc = ttnet_cap_release(t->pid, release);
    if (rc != TTOS_OK) {
        return rc;   // NOENT: not the owner
    }
    Serial::info("TTOS_NETRAW cap stop pid=%u release=%u", t->pid, release ? 1U : 0U);
    return TTOS_OK;
}

// 52: NET_SCAN_START(req) -- spec rev 9 §4.11.
int64_t sys_net_scan_start(Task* t, uint64_t req_u) {
    int64_t rc = netraw_enter(t);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (req_u == 0) {
        return TTOS_ERR_FAULT;
    }
    ttnet_scan_req_t req;
    rc = copy_from_user(&req, req_u, sizeof(req));
    if (rc != TTOS_OK) {
        return rc;
    }
    rc = ttnet_scan_acquire(t->pid, &req);   // limits checked in Rust (rev 6 §8.5)
    if (rc != TTOS_OK) {
        proc::detail::mem_zero(&req, sizeof(req));
        return rc;   // LIMIT, INVAL, NETDOWN
    }
    // No target addresses or ports in the log (§4.11).
    Serial::info("TTOS_NETRAW scan start pid=%u hosts=%u mode=%s", t->pid,
                 static_cast<unsigned>(req.host_count),
                 (req.mode == TTOS_SCAN_PING) ? "ping" : "tcp");
    proc::detail::mem_zero(&req, sizeof(req));
    return TTOS_OK;
}

// 53: NET_SCAN_STATUS(out_or_null, flags) -- spec rev 9 §4.11.
int64_t sys_net_scan_status(Task* t, uint64_t out_u, uint64_t flags) {
    int64_t rc = netraw_enter(t);
    if (rc != TTOS_OK) {
        return rc;
    }
    if ((flags & ~static_cast<uint64_t>(TTOS_SCAN_STOP | TTOS_SCAN_RELEASE)) != 0) {
        return TTOS_ERR_INVAL;
    }
    if (ttnet_scan_owner() != t->pid) {
        return TTOS_ERR_NOENT;
    }
    if (out_u != 0 && !user_range_ok(out_u, sizeof(ttos_scan_status_t), true)) {
        return TTOS_ERR_FAULT;
    }
    if ((flags & TTOS_SCAN_STOP) != 0) {
        (void)ttnet_scan_release(t->pid, false);   // scan ends, results and owner stay
    }
    if (out_u != 0) {
        ttnet_scan_status_t st;
        proc::detail::mem_zero(&st, sizeof(st));
        ttnet_scan_status(&st);   // before RELEASE
        rc = copy_to_user(out_u, &st, sizeof(st));
        if (rc != TTOS_OK) {
            return rc;
        }
    }
    if ((flags & TTOS_SCAN_RELEASE) != 0) {
        (void)ttnet_scan_release(t->pid, true);    // results zeroed, owner free
    }
    return TTOS_OK;
}

// 54: NET_SCAN_RESULTS(out, start, max) -- spec rev 9 §4.11.
int64_t sys_net_scan_results(Task* t, uint64_t out_u, uint64_t start_u, uint64_t max_u) {
    int64_t rc = netraw_enter(t);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (ttnet_scan_owner() != t->pid) {
        return TTOS_ERR_NOENT;
    }
    if (max_u < 1 || max_u > SCAN_RESULTS_MAX) {
        return TTOS_ERR_INVAL;
    }
    const size_t max = static_cast<size_t>(max_u);
    const size_t bytes = max * sizeof(ttnet_scan_result_t);
    if (out_u == 0 || !user_range_ok(out_u, bytes, true)) {
        return TTOS_ERR_FAULT;
    }
    const size_t start = (start_u > SCAN_RESULTS_MAX) ? SCAN_RESULTS_MAX : static_cast<size_t>(start_u);
    auto* buf = static_cast<ttnet_scan_result_t*>(kzalloc(bytes));
    if (!buf) {
        return TTOS_ERR_NOMEM;
    }
    size_t n = ttnet_scan_results(buf, start, max);
    if (n > max) {
        n = max;
    }
    rc = TTOS_OK;
    if (n > 0) {
        rc = copy_to_user(out_u, buf, n * sizeof(ttnet_scan_result_t));
    }
    secure_free(buf, bytes);
    return (rc == TTOS_OK) ? static_cast<int64_t>(n) : rc;
}

} // namespace ttos::sys::detail
