#include "proc/internal.hpp"
#include "mm/heap.hpp"

/*
 * TTOS 1.0 - Bidirectional byte-ring host consoles (spec §4.3, proc.hpp).
 */

namespace ttos::proc {

struct Console {
    uint32_t refcount;
    uint32_t proc_refs;
    bool     in_closed;
    uint8_t  _pad[7];

    size_t out_head;
    size_t out_tail;
    size_t out_count;
    char   out_ring[CONSOLE_RING];

    size_t in_head;
    size_t in_tail;
    size_t in_count;
    char   in_ring[CONSOLE_RING];
};

Console* console_create() {
    auto* c = static_cast<Console*>(kzalloc(sizeof(Console)));
    if (!c) {
        return nullptr;
    }
    c->refcount = 1;
    c->proc_refs = 0;
    c->in_closed = false;
    return c;
}

void console_retain(Console* c) {
    if (!c) {
        return;
    }
    ++c->refcount;
}

void console_release(Console* c) {
    if (!c || c->refcount == 0) {
        return;
    }
    --c->refcount;
    if (c->refcount == 0) {
        kfree(c);
    } else if (c->refcount == c->proc_refs) {
        // Last host reference dropped; wake blocked readers/writers so they see EOF.
        detail::wake_console_waiters(c);
    }
}

size_t console_write_out(Console* c, const char* data, size_t len) {
    if (!c || !data || len == 0) {
        return 0;
    }
    size_t written = 0;
    while (written < len && c->out_count < CONSOLE_RING) {
        c->out_ring[c->out_head] = data[written++];
        c->out_head = (c->out_head + 1) % CONSOLE_RING;
        ++c->out_count;
    }
    return written;
}

size_t console_read_out(Console* c, char* out, size_t cap) {
    if (!c || !out || cap == 0) {
        return 0;
    }
    size_t read = 0;
    while (read < cap && c->out_count > 0) {
        out[read++] = c->out_ring[c->out_tail];
        c->out_tail = (c->out_tail + 1) % CONSOLE_RING;
        --c->out_count;
    }
    if (read > 0) {
        detail::wake_console_waiters(c);
    }
    return read;
}

size_t console_write_in(Console* c, const char* data, size_t len) {
    if (!c || !data || len == 0 || c->in_closed) {
        return 0;
    }
    size_t written = 0;
    while (written < len && c->in_count < CONSOLE_RING) {
        c->in_ring[c->in_head] = data[written++];
        c->in_head = (c->in_head + 1) % CONSOLE_RING;
        ++c->in_count;
    }
    if (written > 0) {
        detail::wake_console_waiters(c);
    }
    return written;
}

size_t console_read_in(Console* c, char* out, size_t cap) {
    if (!c || !out || cap == 0) {
        return 0;
    }
    size_t read = 0;
    while (read < cap && c->in_count > 0) {
        out[read++] = c->in_ring[c->in_tail];
        c->in_tail = (c->in_tail + 1) % CONSOLE_RING;
        --c->in_count;
    }
    return read;
}

void console_close_in(Console* c) {
    if (!c) {
        return;
    }
    c->in_closed = true;
    detail::wake_console_waiters(c);
}

bool console_in_closed(const Console* c) {
    return !c || c->in_closed;
}

namespace detail {

void console_attach_proc(Console* c) {
    if (!c) {
        return;
    }
    ++c->refcount;
    ++c->proc_refs;
}

void console_detach_proc(Console* c) {
    if (!c) {
        return;
    }
    if (c->proc_refs > 0) {
        --c->proc_refs;
    }
    console_release(c);
}

bool console_has_host(const Console* c) {
    return c && (c->refcount > c->proc_refs);
}

size_t console_out_free(const Console* c) {
    if (!c || c->out_count >= CONSOLE_RING) {
        return 0;
    }
    return CONSOLE_RING - c->out_count;
}

size_t console_in_count(const Console* c) {
    return c ? c->in_count : 0;
}

} // namespace detail

} // namespace ttos::proc
