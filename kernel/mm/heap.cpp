#include "mm/heap.hpp"
#include "mm/pmm.hpp"

namespace ttos::mm {

Heap::BlockHeader* Heap::head_ = nullptr;
Heap::BlockHeader* Heap::tail_ = nullptr;
size_t Heap::total_bytes_ = 0;
size_t Heap::used_bytes_ = 0;
size_t Heap::alloc_count_ = 0;
bool Heap::ready_ = false;

namespace {

constexpr uint64_t HEAP_MAGIC = 0x54544F5348454150ULL; // "TTOSHEAP"
constexpr size_t MIN_BLOCK_PAYLOAD = 16;
constexpr size_t MIN_GROW_PAGES    = 64;

inline size_t align16(size_t val) {
    return (val + 15ULL) & ~15ULL;
}

class HeapIrqGuard {
public:
    HeapIrqGuard() {
        asm volatile("pushfq; pop %0; cli" : "=r"(rflags_) :: "memory");
    }
    ~HeapIrqGuard() {
        if (rflags_ & (1ULL << 9)) {
            asm volatile("sti" ::: "memory");
        }
    }
private:
    uint64_t rflags_ = 0;
};

} // namespace

bool Heap::is_contiguous(const BlockHeader* a, const BlockHeader* b) {
    if (!a || !b) {
        return false;
    }
    const uint8_t* a_end = reinterpret_cast<const uint8_t*>(a) + sizeof(BlockHeader) + a->size;
    return a_end == reinterpret_cast<const uint8_t*>(b);
}

bool Heap::grow(size_t min_bytes) {
    size_t needed = align16(min_bytes) + sizeof(BlockHeader);
    size_t pages = (needed + Pmm::PAGE_SIZE - 1ULL) / Pmm::PAGE_SIZE;
    if (pages < MIN_GROW_PAGES) {
        pages = MIN_GROW_PAGES;
    }

    uint64_t phys = Pmm::alloc_pages(pages);
    if (phys == 0) {
        return false;
    }

    size_t region_size = pages * static_cast<size_t>(Pmm::PAGE_SIZE);
    auto* blk = reinterpret_cast<BlockHeader*>(Pmm::phys_to_virt(phys));
    blk->magic = HEAP_MAGIC;
    blk->size  = region_size - sizeof(BlockHeader);
    blk->free  = true;
    blk->next  = nullptr;
    blk->prev  = tail_;

    if (!head_) {
        head_ = blk;
        tail_ = blk;
    } else {
        tail_->next = blk;
        if (tail_->free && is_contiguous(tail_, blk)) {
            tail_->size += sizeof(BlockHeader) + blk->size;
            tail_->next = nullptr;
            total_bytes_ += sizeof(BlockHeader);
        } else {
            tail_ = blk;
        }
    }

    total_bytes_ += blk->size;
    return true;
}

bool Heap::init(size_t initial_pages) {
    if (!Pmm::is_ready() || initial_pages == 0) {
        ready_ = false;
        return false;
    }

    head_ = nullptr;
    tail_ = nullptr;
    total_bytes_ = 0;
    used_bytes_ = 0;
    alloc_count_ = 0;

    uint64_t phys = Pmm::alloc_pages(initial_pages);
    if (phys == 0) {
        ready_ = false;
        return false;
    }

    size_t region_size = initial_pages * static_cast<size_t>(Pmm::PAGE_SIZE);
    auto* blk = reinterpret_cast<BlockHeader*>(Pmm::phys_to_virt(phys));
    blk->magic = HEAP_MAGIC;
    blk->size  = region_size - sizeof(BlockHeader);
    blk->free  = true;
    blk->next  = nullptr;
    blk->prev  = nullptr;

    head_ = blk;
    tail_ = blk;
    total_bytes_ = blk->size;
    ready_ = true;
    return true;
}

bool Heap::is_ready() { return ready_; }

void* Heap::kmalloc(size_t size) {
    if (!ready_) {
        return nullptr;
    }
    if (size == 0) {
        size = MIN_BLOCK_PAYLOAD;
    }
    size_t req = align16(size);

    HeapIrqGuard guard;

    for (int pass = 0; pass < 2; ++pass) {
        for (BlockHeader* cur = head_; cur != nullptr; cur = cur->next) {
            if (cur->magic != HEAP_MAGIC || !cur->free || cur->size < req) {
                continue;
            }

            if (cur->size >= req + sizeof(BlockHeader) + MIN_BLOCK_PAYLOAD) {
                auto* split = reinterpret_cast<BlockHeader*>(
                    reinterpret_cast<uint8_t*>(cur) + sizeof(BlockHeader) + req
                );
                split->magic = HEAP_MAGIC;
                split->size  = cur->size - req - sizeof(BlockHeader);
                split->free  = true;
                split->next  = cur->next;
                split->prev  = cur;

                if (cur->next) {
                    cur->next->prev = split;
                } else {
                    tail_ = split;
                }
                cur->next = split;
                cur->size = req;
                total_bytes_ -= sizeof(BlockHeader);
            }

            cur->free = false;
            used_bytes_ += cur->size;
            ++alloc_count_;
            return reinterpret_cast<uint8_t*>(cur) + sizeof(BlockHeader);
        }

        if (pass == 0 && !grow(req)) {
            return nullptr;
        }
    }

    return nullptr;
}

void* Heap::kzalloc(size_t size) {
    void* ptr = kmalloc(size);
    if (!ptr) {
        return nullptr;
    }
    size_t req = align16(size == 0 ? MIN_BLOCK_PAYLOAD : size);
    auto* bytes = static_cast<uint8_t*>(ptr);
    for (size_t i = 0; i < req; ++i) {
        bytes[i] = 0;
    }
    return ptr;
}

void Heap::kfree(void* ptr) {
    if (!ready_ || !ptr) {
        return;
    }

    HeapIrqGuard guard;

    auto* hdr = reinterpret_cast<BlockHeader*>(static_cast<uint8_t*>(ptr) - sizeof(BlockHeader));
    if (hdr->magic != HEAP_MAGIC || hdr->free) {
        return;
    }

    // Secure zeroing of freed heap payload
    volatile uint8_t* payload = static_cast<volatile uint8_t*>(ptr);
    for (size_t i = 0; i < hdr->size; ++i) {
        payload[i] = 0;
    }

    used_bytes_ -= hdr->size;
    if (alloc_count_ > 0) {
        --alloc_count_;
    }
    hdr->free = true;

    // Coalesce with next block if contiguous and free
    if (hdr->next && hdr->next->free && is_contiguous(hdr, hdr->next)) {
        BlockHeader* nxt = hdr->next;
        hdr->size += sizeof(BlockHeader) + nxt->size;
        hdr->next = nxt->next;
        if (nxt->next) {
            nxt->next->prev = hdr;
        } else {
            tail_ = hdr;
        }
        nxt->magic = 0;
        total_bytes_ += sizeof(BlockHeader);
    }

    // Coalesce with previous block if contiguous and free
    if (hdr->prev && hdr->prev->free && is_contiguous(hdr->prev, hdr)) {
        BlockHeader* prv = hdr->prev;
        prv->size += sizeof(BlockHeader) + hdr->size;
        prv->next = hdr->next;
        if (hdr->next) {
            hdr->next->prev = prv;
        } else {
            tail_ = prv;
        }
        hdr->magic = 0;
        total_bytes_ += sizeof(BlockHeader);
    }
}

size_t Heap::total_bytes() { return total_bytes_; }
size_t Heap::used_bytes() { return used_bytes_; }
size_t Heap::free_bytes() { return (total_bytes_ >= used_bytes_) ? (total_bytes_ - used_bytes_) : 0; }
size_t Heap::alloc_count() { return alloc_count_; }

size_t Heap::wipe_free() {
    if (!ready_) {
        return 0;
    }
    HeapIrqGuard guard;
    size_t cleared = 0;
    for (BlockHeader* blk = head_; blk != nullptr; blk = blk->next) {
        if (blk->magic != HEAP_MAGIC) {
            break;   // corrupted list: stop instead of writing through it
        }
        if (!blk->free || blk->size == 0) {
            continue;
        }
        uint8_t* payload = reinterpret_cast<uint8_t*>(blk) + sizeof(BlockHeader);
        size_t count = blk->size;
        asm volatile("rep stosb"
                     : "+D"(payload), "+c"(count)
                     : "a"(0)
                     : "memory");
        cleared += blk->size;
    }
    return cleared;
}

} // namespace ttos::mm

extern "C" {

void* kmalloc(size_t size) {
    return ttos::mm::Heap::kmalloc(size);
}

void* kzalloc(size_t size) {
    return ttos::mm::Heap::kzalloc(size);
}

void kfree(void* ptr) {
    ttos::mm::Heap::kfree(ptr);
}

} // extern "C"

void* operator new(size_t size) {
    return ttos::mm::Heap::kmalloc(size);
}

void* operator new[](size_t size) {
    return ttos::mm::Heap::kmalloc(size);
}

void operator delete(void* ptr) noexcept {
    ttos::mm::Heap::kfree(ptr);
}

void operator delete(void* ptr, size_t) noexcept {
    ttos::mm::Heap::kfree(ptr);
}

void operator delete[](void* ptr) noexcept {
    ttos::mm::Heap::kfree(ptr);
}

void operator delete[](void* ptr, size_t) noexcept {
    ttos::mm::Heap::kfree(ptr);
}
