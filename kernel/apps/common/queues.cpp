#include "apps/common/util.hpp"
#include "fs/vfs.hpp"
#include "mm/heap.hpp"
#include "ttos/abi/types.h"

namespace ttos::apps::util {

namespace {

constexpr size_t QUEUE_CAP = 8;
constexpr size_t ITEM_CAP  = 256;

struct CommandQueue {
    char   items[QUEUE_CAP][ITEM_CAP];
    size_t head;
    size_t tail;
    size_t count;
};

CommandQueue g_term_queue{};

struct TermHandoffQueue {
    char   lines[QUEUE_CAP][ITEM_CAP];
    char   senders[QUEUE_CAP][32];
    size_t head;
    size_t tail;
    size_t count;
};

TermHandoffQueue g_term_handoff_queue{};

struct ScanQueue {
    char   targets[QUEUE_CAP][64];
    char   ports[QUEUE_CAP][128];
    size_t head;
    size_t tail;
    size_t count;
};

ScanQueue g_scan_queue{};

void push_queue(CommandQueue& q, const char* text) {
    if (!text) {
        return;
    }
    if (q.count == QUEUE_CAP) {
        q.head = (q.head + 1) % QUEUE_CAP;
        --q.count;
    }
    str_copy(q.items[q.tail], ITEM_CAP, text);
    q.tail = (q.tail + 1) % QUEUE_CAP;
    ++q.count;
}

bool pop_queue(CommandQueue& q, char* out, size_t cap) {
    if (q.count == 0 || !out || cap == 0) {
        return false;
    }
    str_copy(out, cap, q.items[q.head]);
    mem_zero(q.items[q.head], ITEM_CAP);
    q.head = (q.head + 1) % QUEUE_CAP;
    --q.count;
    return true;
}

} // namespace

void enqueue_term_command(const char* cmd) {
    push_queue(g_term_queue, cmd);
}

bool dequeue_term_command(char* out, size_t cap) {
    return pop_queue(g_term_queue, out, cap);
}

void enqueue_term_handoff(const char* line, const char* sender) {
    if (!line || line[0] == '\0') {
        return;
    }
    if (g_term_handoff_queue.count == QUEUE_CAP) {
        g_term_handoff_queue.head = (g_term_handoff_queue.head + 1) % QUEUE_CAP;
        --g_term_handoff_queue.count;
    }
    str_copy(g_term_handoff_queue.lines[g_term_handoff_queue.tail], ITEM_CAP, line);
    str_copy(g_term_handoff_queue.senders[g_term_handoff_queue.tail], 32,
             (sender && sender[0] != '\0') ? sender : "Desktop");
    g_term_handoff_queue.tail = (g_term_handoff_queue.tail + 1) % QUEUE_CAP;
    ++g_term_handoff_queue.count;
}

bool dequeue_term_handoff(char* line_out, size_t line_cap, char* sender_out, size_t sender_cap) {
    if (g_term_handoff_queue.count == 0 || !line_out || line_cap == 0) {
        return false;
    }
    str_copy(line_out, line_cap, g_term_handoff_queue.lines[g_term_handoff_queue.head]);
    if (sender_out && sender_cap > 0) {
        str_copy(sender_out, sender_cap, g_term_handoff_queue.senders[g_term_handoff_queue.head]);
    }
    mem_zero(g_term_handoff_queue.lines[g_term_handoff_queue.head], ITEM_CAP);
    mem_zero(g_term_handoff_queue.senders[g_term_handoff_queue.head], 32);
    g_term_handoff_queue.head = (g_term_handoff_queue.head + 1) % QUEUE_CAP;
    --g_term_handoff_queue.count;
    return true;
}

void enqueue_sec_scan(const char* target, const char* ports) {
    if (!target || target[0] == '\0') {
        return;
    }
    if (g_scan_queue.count == QUEUE_CAP) {
        g_scan_queue.head = (g_scan_queue.head + 1) % QUEUE_CAP;
        --g_scan_queue.count;
    }
    str_copy(g_scan_queue.targets[g_scan_queue.tail], 64, target);
    str_copy(g_scan_queue.ports[g_scan_queue.tail], 128, ports ? ports : "");
    g_scan_queue.tail = (g_scan_queue.tail + 1) % QUEUE_CAP;
    ++g_scan_queue.count;
}

bool dequeue_sec_scan(char* target_out, size_t target_cap, char* ports_out, size_t ports_cap) {
    if (g_scan_queue.count == 0 || !target_out || target_cap == 0) {
        return false;
    }
    str_copy(target_out, target_cap, g_scan_queue.targets[g_scan_queue.head]);
    if (ports_out && ports_cap > 0) {
        str_copy(ports_out, ports_cap, g_scan_queue.ports[g_scan_queue.head]);
    }
    mem_zero(g_scan_queue.targets[g_scan_queue.head], 64);
    mem_zero(g_scan_queue.ports[g_scan_queue.head], 128);
    g_scan_queue.head = (g_scan_queue.head + 1) % QUEUE_CAP;
    --g_scan_queue.count;
    return true;
}

bool resolve_default_model_name(char* out, size_t cap) {
    if (!out || cap == 0) {
        return false;
    }
    out[0] = '\0';

    char def_buf[48];
    int64_t dn = ttos::fs::Vfs::read_all("/models/default", def_buf, sizeof(def_buf));
    if (dn > 0) {
        size_t s = 0;
        size_t e = static_cast<size_t>(dn);
        while (s < e && is_space(def_buf[s])) {
            ++s;
        }
        while (e > s && is_space(def_buf[e - 1])) {
            --e;
        }
        if (e > s) {
            size_t take = (e - s < cap - 1) ? (e - s) : (cap - 1);
            mem_copy(out, def_buf + s, take);
            out[take] = '\0';
            return true;
        }
    }

    auto* ents = static_cast<ttos::fs::VfsDirEntry*>(
        kmalloc(sizeof(ttos::fs::VfsDirEntry) * 16));
    if (!ents) {
        return false;
    }
    size_t cnt = 0;
    bool found = false;
    if (ttos::fs::Vfs::list("/models", ents, 16, &cnt) == TTOS_OK) {
        for (size_t i = 0; i < cnt; ++i) {
            if (ents[i].file_type != ttos::fs::VFS_TYPE_DIR) {
                continue;
            }
            char mpath[128];
            size_t p = str_copy(mpath, sizeof(mpath), "/models/");
            p = str_append(mpath, p, sizeof(mpath), ents[i].name);
            str_append(mpath, p, sizeof(mpath), "/model.bin");
            ttos::fs::VfsStat st{};
            if (ttos::fs::Vfs::stat(mpath, &st) == TTOS_OK &&
                st.file_type != ttos::fs::VFS_TYPE_DIR) {
                str_copy(out, cap, ents[i].name);
                found = true;
                break;
            }
        }
    }
    kfree(ents);
    return found;
}

} // namespace ttos::apps::util
