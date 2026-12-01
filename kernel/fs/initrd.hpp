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
 * models.tar (second module) is served below /models, see ModelStore (spec rev 8 §5.13).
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

    // Parses the USTAR image (zero-fills the rest of the last page, spec rev 8 §5.2). Missing parent directories are synthesised.
    // Logs "TTOS_INITRD_OK files=<n>" or a warning and returns false.
    static bool init(const void* base, uint64_t size);
    static bool ready();
    static size_t count();
    static const InitrdEntry* at(size_t index);
    static const InitrdEntry* find(const char* rel_path);   // exact match
};

// Second Limine module boot():/boot/models.tar (spec rev 8 §5.13), served
// read-only below /models by Vfs. Same USTAR rules as the initrd; data pointers
// are HHDM addresses into the physically contiguous module.
class ModelStore {
public:
    static constexpr size_t MAX_ENTRIES = 64;

    // Parses the archive, zero-fills the rest of the module's last page and logs
    // "TTOS_MODELS_OK files=<n> models=<m> bytes=<size>", or logs
    // "TTOS_MODELS_BAD reason=<text>" and returns false (store stays empty).
    static bool init(const void* base, uint64_t size);
    static bool ready();
    static size_t count();
    static const InitrdEntry* at(size_t index);
    static const InitrdEntry* find(const char* rel_path);   // relative to /models, exact
    // Number of directories <name> that contain <name>/model.bin.
    static size_t model_count();
};

} // namespace ttos::fs
