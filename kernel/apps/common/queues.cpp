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

} // namespace ttos::apps::util
