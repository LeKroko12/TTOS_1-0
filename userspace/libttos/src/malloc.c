/* TTOS 1.0 - libttos first-fit heap allocator over ttos_mmap_anon (spec rev 5 §10.3, §10.5)
 * Failing allocations set errno = ENOMEM. malloc_usable_size() reports the
 * payload size of a block (>= the requested size). */

#include "ttos.h"
#include <errno.h>
#include <malloc.h>

#define HEAP_MAGIC      0x54544F5348454150ULL
#define HEAP_MIN_REGION (64u * 1024u)
#define HEAP_ALIGN      16u

typedef struct heap_block {
    uint64_t magic;
    size_t size;
    uint32_t free;
    uint32_t _pad;
    struct heap_block* next;
    struct heap_block* prev;
    uint64_t _align_pad;
} heap_block_t;

_Static_assert((sizeof(heap_block_t) % HEAP_ALIGN) == 0, "heap_block_t must be 16-byte aligned");

static heap_block_t* g_head = NULL;
static heap_block_t* g_tail = NULL;

static size_t align16(size_t n) {
    if (n > (SIZE_MAX - (HEAP_ALIGN - 1u))) {
        return 0;
    }
    return (n + (HEAP_ALIGN - 1u)) & ~(size_t)(HEAP_ALIGN - 1u);
}

static int blocks_contiguous(const heap_block_t* a, const heap_block_t* b) {
    if (!a || !b) {
        return 0;
    }
    const uint8_t* a_end = (const uint8_t*)(a + 1) + a->size;
    return a_end == (const uint8_t*)b;
}

static heap_block_t* grow_heap(size_t min_payload) {
    size_t needed = min_payload;
    if (needed > SIZE_MAX - sizeof(heap_block_t) - 4096u) {
        return NULL;
    }
    needed += sizeof(heap_block_t);
    if (needed < HEAP_MIN_REGION) {
        needed = HEAP_MIN_REGION;
    }
    needed = (needed + 4095u) & ~(size_t)4095u;

    void* mem = ttos_mmap_anon(needed);
    if (!mem) {
        return NULL;
    }

    heap_block_t* blk = (heap_block_t*)mem;
    blk->magic = HEAP_MAGIC;
    blk->size = needed - sizeof(heap_block_t);
    blk->free = 1;
    blk->_pad = 0;
    blk->next = NULL;
    blk->prev = g_tail;

    if (g_tail) {
        g_tail->next = blk;
    } else {
        g_head = blk;
    }
    g_tail = blk;

    if (blk->prev && blk->prev->free && blocks_contiguous(blk->prev, blk)) {
        heap_block_t* prev = blk->prev;
        prev->size += sizeof(heap_block_t) + blk->size;
        prev->next = blk->next;
        if (blk->next) {
            blk->next->prev = prev;
        } else {
            g_tail = prev;
        }
        return prev;
    }
    return blk;
}

void* malloc(size_t n) {
    if (n == 0) {
        n = 1;
    }
    size_t req = align16(n);
    if (req == 0) {
        errno = ENOMEM;
        return NULL;
    }

    heap_block_t* cur = g_head;
    while (cur) {
        if (cur->free && cur->size >= req) {
            break;
        }
        cur = cur->next;
    }

    if (!cur) {
        cur = grow_heap(req);
        if (!cur) {
            errno = ENOMEM;
            return NULL;
        }
    }

    if (cur->size >= req + sizeof(heap_block_t) + HEAP_ALIGN) {
        heap_block_t* split = (heap_block_t*)((uint8_t*)(cur + 1) + req);
        split->magic = HEAP_MAGIC;
        split->size = cur->size - req - sizeof(heap_block_t);
        split->free = 1;
        split->_pad = 0;
        split->next = cur->next;
        split->prev = cur;
        if (cur->next) {
            cur->next->prev = split;
        } else {
            g_tail = split;
        }
        cur->next = split;
        cur->size = req;
    }

    cur->free = 0;
    return (void*)(cur + 1);
}

void free(void* p) {
    if (!p) {
        return;
    }
    heap_block_t* blk = ((heap_block_t*)p) - 1;
    if (blk->magic != HEAP_MAGIC || blk->free) {
        return;
    }
    blk->free = 1;

    if (blk->next && blk->next->free && blocks_contiguous(blk, blk->next)) {
        heap_block_t* nxt = blk->next;
        blk->size += sizeof(heap_block_t) + nxt->size;
        blk->next = nxt->next;
        if (nxt->next) {
            nxt->next->prev = blk;
        } else {
            g_tail = blk;
        }
    }

    if (blk->prev && blk->prev->free && blocks_contiguous(blk->prev, blk)) {
        heap_block_t* prev = blk->prev;
        prev->size += sizeof(heap_block_t) + blk->size;
        prev->next = blk->next;
        if (blk->next) {
            blk->next->prev = prev;
        } else {
            g_tail = prev;
        }
    }
}

void* calloc(size_t count, size_t size) {
    if (count == 0 || size == 0) {
        return malloc(1);
    }
    if (count > SIZE_MAX / size) {
        errno = ENOMEM;
        return NULL;
    }
    size_t total = count * size;
    void* p = malloc(total);
    if (p) {
        memset(p, 0, total);
    }
    return p;
}

void* realloc(void* p, size_t n) {
    if (!p) {
        return malloc(n);
    }
    if (n == 0) {
        free(p);
        return NULL;
    }
    heap_block_t* blk = ((heap_block_t*)p) - 1;
    if (blk->magic != HEAP_MAGIC) {
        return NULL;
    }
    size_t req = align16(n);
    if (req == 0) {
        errno = ENOMEM;
        return NULL;
    }
    if (blk->size >= req) {
        return p;
    }

    /* Try in-place expansion into a contiguous free successor. */
    if (blk->next && blk->next->free && blocks_contiguous(blk, blk->next)) {
        size_t combined = blk->size + sizeof(heap_block_t) + blk->next->size;
        if (combined >= req) {
            heap_block_t* nxt = blk->next;
            blk->size = combined;
            blk->next = nxt->next;
            if (nxt->next) {
                nxt->next->prev = blk;
            } else {
                g_tail = blk;
            }
            if (blk->size >= req + sizeof(heap_block_t) + HEAP_ALIGN) {
                heap_block_t* split = (heap_block_t*)((uint8_t*)(blk + 1) + req);
                split->magic = HEAP_MAGIC;
                split->size = blk->size - req - sizeof(heap_block_t);
                split->free = 1;
                split->_pad = 0;
                split->next = blk->next;
                split->prev = blk;
                if (blk->next) {
                    blk->next->prev = split;
                } else {
                    g_tail = split;
                }
                blk->next = split;
                blk->size = req;
            }
            return p;
        }
    }

    void* np = malloc(req);
    if (!np) {
        return NULL;
    }
    memcpy(np, p, blk->size);
    free(p);
    return np;
}

size_t malloc_usable_size(void* p) {
    if (!p) {
        return 0;
    }
    const heap_block_t* blk = ((const heap_block_t*)p) - 1;
    if (blk->magic != HEAP_MAGIC || blk->free) {
        return 0;
    }
    return blk->size;
}
