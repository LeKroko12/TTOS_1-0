// TTOS 1.0 - Persistent policy database /system/sandbox.db (C++ glue)
// Spec rev 7 §8.9, §8.10, A79. Reads/writes raw bytes via Vfs; parsing/serialization is in Rust.

#include "fs/sbdb.hpp"
#include "fs/vfs.hpp"
#include "drivers/serial.hpp"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/types.h"

namespace ttos::fs {

namespace {

constexpr size_t SBDB_IO_BUF_SIZE = 16384;
constexpr uint64_t SBDB_FLUSH_INTERVAL_MS = 1000;

bool     g_ready = false;
bool     g_loaded = false;
bool     g_retry_flush = false;
bool     g_has_flush_attempt = false;
uint64_t g_last_flush_ms = 0;

// Static 16 KiB I/O buffer in .bss (never on stack, zeroed after every read/write).
uint8_t  g_io_buf[SBDB_IO_BUF_SIZE];

void zero_io_buf() {
    volatile uint8_t* p = g_io_buf;
    for (size_t i = 0; i < SBDB_IO_BUF_SIZE; ++i) {
        p[i] = 0;
    }
}

void load_from_vfs() {
    using ttos::drivers::Serial;

    int64_t rd = Vfs::read_all(
        Sbdb::PATH,
        reinterpret_cast<char*>(g_io_buf),
        SBDB_IO_BUF_SIZE);

    if (rd == TTOS_ERR_NOENT) {
        zero_io_buf();
        Serial::info("TTOS_SBDB_LOAD none");
        g_loaded = true;
        return;
    }

    if (rd < 0) {
        zero_io_buf();
        Serial::warn("TTOS_SBDB_LOAD fail err=%lld", static_cast<long long>(rd));
        g_loaded = true;
        return;
    }

    int32_t rc = ttsb_db_load(g_io_buf, static_cast<size_t>(rd));
    zero_io_buf();

    if (rc == TTOS_OK) {
        uint32_t grants = 0;
        uint32_t rules = 0;
        uint32_t netcfg = 0;
        ttsb_db_counts(&grants, &rules, &netcfg);
        Serial::ok("TTOS_SBDB_LOAD ok grants=%u rules=%u netcfg=%u", grants, rules, netcfg);
    } else {
        Serial::warn("TTOS_SBDB_CORRUPT err=%d", rc);
    }

    g_loaded = true;
}

} // namespace

void Sbdb::boot_init() {
    g_ready = true;
    if (Vfs::is_unlocked() && !g_loaded) {
        load_from_vfs();
    }
}

void Sbdb::on_unlock() {
    if (g_ready && !g_loaded && Vfs::is_unlocked()) {
        load_from_vfs();
    }
}

void Sbdb::flush_if_dirty(uint64_t now_ms) {
    if (!g_loaded || !Vfs::is_unlocked()) {
        return;
    }
    if (!ttsb_db_dirty() && !g_retry_flush) {
        return;
    }
    if (g_has_flush_attempt && now_ms >= g_last_flush_ms
        && (now_ms - g_last_flush_ms) < SBDB_FLUSH_INTERVAL_MS) {
        return;
    }
    g_last_flush_ms = now_ms;
    g_has_flush_attempt = true;
    (void)flush();
}

int Sbdb::flush() {
    using ttos::drivers::Serial;

    if (!Vfs::is_unlocked()) {
        return TTOS_ERR_LOCKED;
    }

    int64_t n = ttsb_db_serialize(g_io_buf, SBDB_IO_BUF_SIZE);
    if (n < 0) {
        zero_io_buf();
        g_retry_flush = true;
        Serial::warn("TTOS_SBDB_SAVE fail err=%lld", static_cast<long long>(n));
        return static_cast<int>(n);
    }

    int wrc = Vfs::write_all(
        Sbdb::PATH,
        reinterpret_cast<const char*>(g_io_buf),
        static_cast<size_t>(n));
    zero_io_buf();

    if (wrc != TTOS_OK) {
        g_retry_flush = true;
        Serial::warn("TTOS_SBDB_SAVE fail err=%d", wrc);
        return wrc;
    }

    g_retry_flush = false;
    uint32_t grants = 0;
    uint32_t rules = 0;
    uint32_t netcfg = 0;
    ttsb_db_counts(&grants, &rules, &netcfg);
    Serial::ok(
        "TTOS_SBDB_SAVE ok grants=%u rules=%u netcfg=%u bytes=%lld",
        grants,
        rules,
        netcfg,
        static_cast<long long>(n));
    return TTOS_OK;
}

} // namespace ttos::fs
