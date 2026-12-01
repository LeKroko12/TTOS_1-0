#pragma once

/*
 * TTOS 1.0 - Persistent policy database /system/sandbox.db (C++ glue)
 *
 * FROZEN INTERFACE (owner: architect, spec rev 7 §8.9, §8.10). Implementation:
 * rust_drivers (kernel/fs/sbdb.cpp, kernel/fs/fs_selftest.cpp). The file format
 * is parsed and produced in Rust (ttsb_db_*). Consumers: kmain, ttos::power,
 * kernel/fs/vfs.cpp. pid 0 only.
 */

#include <stdint.h>

namespace ttos::fs {

class Sbdb {
public:
    static constexpr const char* PATH = "/system/sandbox.db";

    // Boot step 8d: marks the subsystem ready and loads the DB if TTFS is unlocked.
    static void boot_init();
    // Called by Vfs::unlock() after a successful unlock: loads once per boot.
    static void on_unlock();
    // pid-0 main loop: writes the DB if dirty and TTFS is unlocked, at most
    // once per 1000 ms.
    static void flush_if_dirty(uint64_t now_ms);
    // Writes immediately (shutdown, selftest seed). 0 or TTOS_ERR_*.
    static int  flush();
    // Test hooks (dev kernel, selftest=1, spec rev 7 §3.6, §8.9):
    // phase 1 = seed grants/rule + vault test 1, phase 2 = vault test 2.
    static void boot_selftest(int phase);
};

} // namespace ttos::fs
