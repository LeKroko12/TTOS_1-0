/* TTOS 1.0 - QuickJS port: memory allocator (spec rev 5 §7.9.6).
 *
 * Small requests (<= 2048 bytes) use size classes: 16-byte steps up to 256,
 * then 512, 1024, 2048. Every class has a LIFO free list and a bump cursor in
 * its current 64-KiB slab. Slabs are cut 64-KiB aligned from 1-MiB arenas
 * obtained with ttos_mmap_anon. The class of a small block is found in O(1)
 * through a table indexed by the 64-KiB granule of the anonymous mmap region
 * (spec §5.1: base 0x1000_0000_0000, at most 256 MiB). Everything outside our
 * slabs belongs to libttos malloc (large requests).
 *
 * All pointers are 16-byte aligned. Memory is never returned to the kernel.
 * The JSMallocState accounting (malloc_count, malloc_size, malloc_limit) is
 * maintained like upstream's default allocator so JS_SetMemoryLimit works.
 */

#include <malloc.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ttos.h"
#include "qjs_internal.h"

#define MMAP_BASE        0x0000100000000000ull   /* spec §5.1 / address_space.hpp */
#define MMAP_LIMIT       (256ull * 1024u * 1024u)
#define GRANULE_SHIFT    16u                     /* 64 KiB */
#define SLAB_SIZE        (1u << GRANULE_SHIFT)
#define ARENA_SIZE       (1024u * 1024u)
#define GRANULE_COUNT    (MMAP_LIMIT >> GRANULE_SHIFT)
#define SMALL_MAX        2048u
#define CLASS_COUNT      19u
#define LARGE_OVERHEAD   16u                     /* libttos block header estimate */

typedef struct free_block {
    struct free_block* next;
} free_block_t;

typedef struct size_class {
    free_block_t* free_list;
    uintptr_t     bump;       /* next unused block in the current slab */
    uintptr_t     bump_end;   /* end of the current slab */
} size_class_t;

static const uint16_t g_class_size[CLASS_COUNT] = {
    16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 208, 224, 240, 256,
    512, 1024, 2048,
};

static size_class_t g_classes[CLASS_COUNT];
/* class index + 1 for every 64-KiB granule that is a slab of this allocator. */
static uint8_t g_granule_class[GRANULE_COUNT];
static uintptr_t g_arena_cur;   /* next free 64-KiB aligned slab address */
static uintptr_t g_arena_end;

static inline unsigned class_of_size(size_t size) {
    if (size <= 256u) {
        return (unsigned)((size + 15u) >> 4) - 1u;   /* size >= 1 */
    }
    if (size <= 512u) {
        return 16u;
    }
    if (size <= 1024u) {
        return 17u;
    }
    return 18u;
}

/* Class index of a pointer handed out by this allocator, or -1 for libttos blocks. */
static inline int class_of_ptr(const void* ptr) {
    uintptr_t a = (uintptr_t)ptr;
    if (a < MMAP_BASE || a - MMAP_BASE >= MMAP_LIMIT) {
        return -1;
    }
    uint8_t c = g_granule_class[(a - MMAP_BASE) >> GRANULE_SHIFT];
    return c ? (int)c - 1 : -1;
}

static bool new_slab(unsigned cls) {
    if (g_arena_cur + SLAB_SIZE > g_arena_end || g_arena_cur == 0) {
        uint8_t* arena = (uint8_t*)ttos_mmap_anon(ARENA_SIZE);
        if (!arena) {
            return false;
        }
        uintptr_t start = ((uintptr_t)arena + SLAB_SIZE - 1u) & ~(uintptr_t)(SLAB_SIZE - 1u);
        uintptr_t end = ((uintptr_t)arena + ARENA_SIZE) & ~(uintptr_t)(SLAB_SIZE - 1u);
        if (start < MMAP_BASE || end - MMAP_BASE > MMAP_LIMIT || start + SLAB_SIZE > end) {
            return false;
        }
        g_arena_cur = start;
        g_arena_end = end;
    }
    uintptr_t slab = g_arena_cur;
    g_arena_cur += SLAB_SIZE;
    g_granule_class[(slab - MMAP_BASE) >> GRANULE_SHIFT] = (uint8_t)(cls + 1u);
    g_classes[cls].bump = slab;
    g_classes[cls].bump_end = slab + SLAB_SIZE;
    return true;
}

static void* small_alloc(unsigned cls) {
    size_class_t* c = &g_classes[cls];
    free_block_t* b = c->free_list;
    if (b) {
        c->free_list = b->next;
        return b;
    }
    size_t sz = g_class_size[cls];
    if (c->bump == 0 || c->bump + sz > c->bump_end) {
        if (!new_slab(cls)) {
            return NULL;
        }
    }
    void* p = (void*)c->bump;
    c->bump += sz;
    return p;
}

static inline void small_free(void* ptr, unsigned cls) {
    free_block_t* b = (free_block_t*)ptr;
    b->next = g_classes[cls].free_list;
    g_classes[cls].free_list = b;
}

static size_t block_usable_size(const void* ptr) {
    if (!ptr) {
        return 0;
    }
    int cls = class_of_ptr(ptr);
    if (cls >= 0) {
        return g_class_size[cls];
    }
    return malloc_usable_size((void*)ptr);
}

static size_t block_charge(const void* ptr) {
    int cls = class_of_ptr(ptr);
    if (cls >= 0) {
        return g_class_size[cls];
    }
    return malloc_usable_size((void*)ptr) + LARGE_OVERHEAD;
}

/* Allocation without accounting. */
static void* raw_alloc(size_t size) {
    if (size == 0) {
        size = 1;
    }
    if (size <= SMALL_MAX) {
        return small_alloc(class_of_size(size));
    }
    return malloc(size);
}

static void raw_free(void* ptr) {
    int cls = class_of_ptr(ptr);
    if (cls >= 0) {
        small_free(ptr, (unsigned)cls);
    } else {
        free(ptr);
    }
}

static void* qjs_js_malloc(JSMallocState* s, size_t size) {
    if (s->malloc_size + size > s->malloc_limit) {
        return NULL;
    }
    void* p = raw_alloc(size);
    if (!p) {
        return NULL;
    }
    s->malloc_count++;
    s->malloc_size += block_charge(p);
    return p;
}

static void qjs_js_free(JSMallocState* s, void* ptr) {
    if (!ptr) {
        return;
    }
    s->malloc_count--;
    s->malloc_size -= block_charge(ptr);
    raw_free(ptr);
}

static void* qjs_js_realloc(JSMallocState* s, void* ptr, size_t size) {
    if (!ptr) {
        if (size == 0) {
            return NULL;
        }
        return qjs_js_malloc(s, size);
    }
    if (size == 0) {
        qjs_js_free(s, ptr);
        return NULL;
    }

    int cls = class_of_ptr(ptr);
    size_t old_usable = block_usable_size(ptr);
    if (cls >= 0) {
        if (size <= SMALL_MAX && class_of_size(size) == (unsigned)cls) {
            return ptr;   /* same class: stays in place */
        }
    } else if (size > SMALL_MAX && size <= old_usable) {
        return ptr;       /* large block that is big enough already */
    }

    size_t old_charge = block_charge(ptr);
    if (s->malloc_size - old_charge + size > s->malloc_limit) {
        return NULL;
    }
    void* np = raw_alloc(size);
    if (!np) {
        return NULL;
    }
    memcpy(np, ptr, old_usable < size ? old_usable : size);
    raw_free(ptr);
    s->malloc_size = s->malloc_size - old_charge + block_charge(np);
    return np;
}

static size_t qjs_js_malloc_usable_size(const void* ptr) {
    return block_usable_size(ptr);
}

const JSMallocFunctions qjs_malloc_funcs = {
    .js_malloc = qjs_js_malloc,
    .js_free = qjs_js_free,
    .js_realloc = qjs_js_realloc,
    .js_malloc_usable_size = qjs_js_malloc_usable_size,
};
