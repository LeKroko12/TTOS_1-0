#pragma once

/*
 * TTOS 1.0 - Read-only initrd (USTAR archive loaded by Limine as module
 * boot():/boot/initrd.tar)
 *
 * FROZEN INTERFACE (owner of the implementation: sched_abi, kernel/fs/initrd.cpp).
 * Consumers: kernel_core (kmain passes the module), rust_drivers (Vfs routing),
 *            sched_abi (ELF loader).
 *
 * Archive layout (produced by scripts/build_iso.py):
 *   bin/<prog>.elf        static ELF64 user programs
 *   bin/<prog>.manifest   sandbox manifest (abi/caps.h)
 *   share/...             read-only examples & docs
 * VFS mapping: an absolute path whose first component equals a top-level
 * initrd directory ("/bin/...", "/share/...") is served from the initrd.
 */

#include <stddef.h>
#include <stdint.h>

namespace ttos::fs {

struct InitrdEntry {
    const char*    path;     // relative, no leading/trailing '/', e.g. "bin/hello.elf"
    const uint8_t* data;     // points into the module (HHDM), nullptr for dirs
    uint64_t       size;     // bytes, 0 for dirs
    bool           is_dir;
};

class Initrd {
public:
    static constexpr size_t MAX_ENTRIES = 256;

    // Parses the USTAR image. Missing parent directories are synthesised.
    // Logs "TTOS_INITRD_OK files=<n>" or a warning and returns false.
    static bool init(const void* base, uint64_t size);
    static bool ready();
    static size_t count();
    static const InitrdEntry* at(size_t index);
    static const InitrdEntry* find(const char* rel_path);   // exact match
};

} // namespace ttos::fs
