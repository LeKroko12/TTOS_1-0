#pragma once

#include <stddef.h>
#include <stdint.h>

namespace ttos::mm {

/**
 * @brief Kernel Heap allocator with 16-byte alignment, coalescing, and secure zeroing on free.
 */
class Heap {
public:
    static bool init(size_t initial_pages = 256);
    static bool is_ready();

    static void* kmalloc(size_t size);
    static void* kzalloc(size_t size);
    static void kfree(void* ptr);

    static size_t total_bytes();
    static size_t used_bytes();
    static size_t free_bytes();
    static size_t alloc_count();
    // Zero-trace shutdown (spec rev 7 §5.1): zero-fills the payload of every
    // free heap block and returns the number of bytes cleared.
    static size_t wipe_free();

private:
    struct alignas(16) BlockHeader {
        uint64_t magic;
        size_t size;
        bool free;
        BlockHeader* next;
        BlockHeader* prev;
    };

    static bool grow(size_t min_bytes);
    static bool is_contiguous(const BlockHeader* a, const BlockHeader* b);

    static BlockHeader* head_;
    static BlockHeader* tail_;
    static size_t total_bytes_;
    static size_t used_bytes_;
    static size_t alloc_count_;
    static bool ready_;
};

} // namespace ttos::mm

extern "C" {
void* kmalloc(size_t size);
void* kzalloc(size_t size);
void kfree(void* ptr);
}
