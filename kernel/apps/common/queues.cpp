#include "apps/common/util.hpp"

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
CommandQueue g_ai_queue{};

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

void enqueue_ai_query(const char* text) {
    push_queue(g_ai_queue, text);
}

bool dequeue_ai_query(char* out, size_t cap) {
    return pop_queue(g_ai_queue, out, cap);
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

} // namespace ttos::apps::util
