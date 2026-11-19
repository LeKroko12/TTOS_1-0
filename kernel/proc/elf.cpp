#include "proc/internal.hpp"
#include "mm/address_space.hpp"
#include "mm/pmm.hpp"

/*
 * TTOS 1.0 - Static ELF64 executable loader & initial user stack (spec §9.5, §10.1).
 */

namespace ttos::proc::detail {

namespace {

constexpr uint8_t  ELFCLASS64   = 2;
constexpr uint8_t  ELFDATA2LSB  = 1;
constexpr uint16_t ET_EXEC      = 2;
constexpr uint16_t EM_X86_64    = 62;
constexpr uint32_t PT_LOAD      = 1;
constexpr uint32_t PT_DYNAMIC   = 2;
constexpr uint32_t PT_INTERP    = 3;
constexpr uint32_t PF_X         = 0x1;
constexpr uint32_t PF_W         = 0x2;

constexpr uint64_t IMAGE_LIMIT  = mm::USER_IMAGE_BASE + (16ULL * 1024ULL * 1024ULL);
constexpr uint64_t PAGE_SIZE    = mm::Pmm::PAGE_SIZE;
constexpr uint64_t PAGE_MASK    = PAGE_SIZE - 1ULL;
constexpr size_t   MAX_PHDRS    = 64;
constexpr size_t   MAX_ARGV     = 16;

struct [[gnu::packed]] Elf64Ehdr {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
};

struct [[gnu::packed]] Elf64Phdr {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
};

static_assert(sizeof(Elf64Ehdr) == 64, "Elf64Ehdr must be 64 bytes");
static_assert(sizeof(Elf64Phdr) == 56, "Elf64Phdr must be 56 bytes");

} // namespace

int64_t load_elf(const uint8_t* data, uint64_t size, const char* const* argv, size_t argc,
                 LoadedImage* out) {
    if (!data || !out || size < sizeof(Elf64Ehdr) || argc == 0 || argc > MAX_ARGV) {
        return TTOS_ERR_NOEXEC;
    }

    Elf64Ehdr ehdr{};
    mem_copy(&ehdr, data, sizeof(ehdr));

    if (ehdr.e_ident[0] != 0x7Fu || ehdr.e_ident[1] != 'E' ||
        ehdr.e_ident[2] != 'L'  || ehdr.e_ident[3] != 'F') {
        return TTOS_ERR_NOEXEC;
    }
    if (ehdr.e_ident[4] != ELFCLASS64 || ehdr.e_ident[5] != ELFDATA2LSB ||
        ehdr.e_ident[6] != 1) {
        return TTOS_ERR_NOEXEC;
    }
    if (ehdr.e_type != ET_EXEC || ehdr.e_machine != EM_X86_64 || ehdr.e_version != 1) {
        return TTOS_ERR_NOEXEC;
    }
    if (ehdr.e_phentsize != sizeof(Elf64Phdr) || ehdr.e_phnum == 0 || ehdr.e_phnum > MAX_PHDRS) {
        return TTOS_ERR_NOEXEC;
    }

    const uint64_t ph_bytes = static_cast<uint64_t>(ehdr.e_phnum) * sizeof(Elf64Phdr);
    if (ehdr.e_phoff > size || ph_bytes > size - ehdr.e_phoff) {
        return TTOS_ERR_NOEXEC;
    }

    // Pass 1: validate every program header before touching the PMM.
    bool entry_in_exec = false;
    size_t load_count = 0;

    for (uint16_t i = 0; i < ehdr.e_phnum; ++i) {
        Elf64Phdr ph{};
        mem_copy(&ph, data + ehdr.e_phoff + static_cast<uint64_t>(i) * sizeof(Elf64Phdr), sizeof(ph));

        if (ph.p_type == PT_INTERP || ph.p_type == PT_DYNAMIC) {
            return TTOS_ERR_NOEXEC;
        }
        if (ph.p_type != PT_LOAD) {
            continue;
        }

        if (ph.p_filesz > ph.p_memsz) {
            return TTOS_ERR_NOEXEC;
        }
        if ((ph.p_flags & (PF_W | PF_X)) == (PF_W | PF_X)) {
            return TTOS_ERR_NOEXEC;
        }
        if (ph.p_offset > size || ph.p_filesz > size - ph.p_offset) {
            return TTOS_ERR_NOEXEC;
        }
        if (ph.p_memsz == 0) {
            continue;
        }
        if (ph.p_vaddr < mm::USER_IMAGE_BASE || ph.p_vaddr >= IMAGE_LIMIT ||
            ph.p_memsz > IMAGE_LIMIT - ph.p_vaddr) {
            return TTOS_ERR_NOEXEC;
        }

        const uint64_t seg_start = ph.p_vaddr & ~PAGE_MASK;
        const uint64_t seg_end_raw = ph.p_vaddr + ph.p_memsz;
        if (seg_end_raw > IMAGE_LIMIT || seg_end_raw < ph.p_vaddr) {
            return TTOS_ERR_NOEXEC;
        }
        const uint64_t seg_end = (seg_end_raw + PAGE_MASK) & ~PAGE_MASK;
        if (seg_start < mm::USER_IMAGE_BASE || seg_end > IMAGE_LIMIT || seg_end <= seg_start) {
            return TTOS_ERR_NOEXEC;
        }

        if ((ph.p_flags & PF_X) != 0 &&
            ehdr.e_entry >= ph.p_vaddr && ehdr.e_entry < seg_end_raw) {
            entry_in_exec = true;
        }
        ++load_count;
    }

    if (load_count == 0 || !entry_in_exec) {
        return TTOS_ERR_NOEXEC;
    }

    // Pass 2: create address space and map validated PT_LOAD segments.
    mm::AddressSpace* as = mm::as_create();
    if (!as) {
        return TTOS_ERR_NOMEM;
    }

    for (uint16_t i = 0; i < ehdr.e_phnum; ++i) {
        Elf64Phdr ph{};
        mem_copy(&ph, data + ehdr.e_phoff + static_cast<uint64_t>(i) * sizeof(Elf64Phdr), sizeof(ph));
        if (ph.p_type != PT_LOAD || ph.p_memsz == 0) {
            continue;
        }

        const uint64_t seg_start = ph.p_vaddr & ~PAGE_MASK;
        const uint64_t seg_end = (ph.p_vaddr + ph.p_memsz + PAGE_MASK) & ~PAGE_MASK;
        const size_t pages = static_cast<size_t>((seg_end - seg_start) / PAGE_SIZE);

        uint32_t flags = 0;
        if (ph.p_flags & PF_W) {
            flags |= mm::AS_WRITE;
        }
        if (ph.p_flags & PF_X) {
            flags |= mm::AS_EXEC;
        }

        if (!mm::as_map_anon(as, seg_start, pages, flags)) {
            mm::as_destroy(as);
            return TTOS_ERR_NOEXEC;
        }
        if (ph.p_filesz > 0) {
            if (!mm::as_write(as, ph.p_vaddr, data + ph.p_offset, static_cast<size_t>(ph.p_filesz))) {
                mm::as_destroy(as);
                return TTOS_ERR_NOEXEC;
            }
        }
    }

    // Map user stack (guard page below USER_STACK_TOP - USER_STACK_SIZE stays unmapped).
    const uint64_t stack_base = mm::USER_STACK_TOP - mm::USER_STACK_SIZE;
    const size_t stack_pages = static_cast<size_t>(mm::USER_STACK_SIZE / PAGE_SIZE);
    if (!mm::as_map_anon(as, stack_base, stack_pages, mm::AS_WRITE)) {
        mm::as_destroy(as);
        return TTOS_ERR_NOMEM;
    }

    // Build initial stack (spec §10.1): strings -> 8-byte aligned argv[0..argc] -> 16-byte aligned rsp.
    uint64_t sp = mm::USER_STACK_TOP;
    uint64_t arg_vas[MAX_ARGV]{};

    for (size_t i = argc; i > 0; --i) {
        const char* s = argv[i - 1] ? argv[i - 1] : "";
        const size_t slen = str_len(s, TTOS_PATH_MAX) + 1;
        if (slen > sp - stack_base) {
            mm::as_destroy(as);
            return TTOS_ERR_NOMEM;
        }
        sp -= slen;
        if (!mm::as_write(as, sp, s, slen)) {
            mm::as_destroy(as);
            return TTOS_ERR_NOMEM;
        }
        arg_vas[i - 1] = sp;
    }

    // Align down to 8 bytes for argv array.
    sp &= ~7ULL;
    const uint64_t argv_bytes = static_cast<uint64_t>(argc + 1) * sizeof(uint64_t);
    if (argv_bytes + 16ULL > sp - stack_base) {
        mm::as_destroy(as);
        return TTOS_ERR_NOMEM;
    }
    sp -= argv_bytes;
    const uint64_t argv_va = sp;

    uint64_t argv_table[MAX_ARGV + 1]{};
    for (size_t i = 0; i < argc; ++i) {
        argv_table[i] = arg_vas[i];
    }
    argv_table[argc] = 0;

    if (!mm::as_write(as, argv_va, argv_table, static_cast<size_t>(argv_bytes))) {
        mm::as_destroy(as);
        return TTOS_ERR_NOMEM;
    }

    // rsp 16-byte aligned at or below argv so `_start` can `call main` directly.
    const uint64_t user_rsp = sp & ~15ULL;

    out->as = as;
    out->entry = ehdr.e_entry;
    out->user_rsp = user_rsp;
    out->argc = argc;
    out->argv = argv_va;
    return TTOS_OK;
}

} // namespace ttos::proc::detail
