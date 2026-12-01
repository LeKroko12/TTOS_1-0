// TTOS 1.0 - Persistence & Vault Boot Selftest Hooks (spec rev 7 §3.6, §8.9)
// Phase 1: seed /system/sandbox.db (selftest + nettest grants, persistent port 7778 rule)
//          and run vault test phase 1.
// Phase 2: verify vault persistence across reboot (vault test phase 2).

#include "fs/sbdb.hpp"
#include "fs/vfs.hpp"
#include "drivers/serial.hpp"
#include "ttos/abi/ai.h"
#include "ttos/abi/caps.h"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/net.h"
#include "ttos/abi/types.h"

namespace ttos::fs {

namespace {

void copy_cstr(char* dst, size_t dst_cap, const char* src) {
    size_t i = 0;
    if (src) {
        while (i + 1 < dst_cap && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
    }
    while (i < dst_cap) {
        dst[i] = '\0';
        ++i;
    }
}

bool bytes_eq(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

void run_phase1() {
    using ttos::drivers::Serial;

    // 1. Hash /bin/selftest.elf and /bin/nettest.elf from initrd
    const uint8_t* st_data = nullptr;
    uint64_t st_size = 0;
    const uint8_t* nt_data = nullptr;
    uint64_t nt_size = 0;

    if (!Vfs::initrd_file("/bin/selftest.elf", &st_data, &st_size) || !st_data || st_size == 0) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=1");
        return;
    }
    if (!Vfs::initrd_file("/bin/nettest.elf", &nt_data, &nt_size) || !nt_data || nt_size == 0) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=2");
        return;
    }

    uint64_t now_sec = ttos_k_unix_time();

    // 2. Seed DB entry for selftest: allow PROC|FS_READ (0x24), deny FS_WRITE (0x8)
    ttsb_db_entry_t e_selftest{};
    copy_cstr(e_selftest.app, sizeof(e_selftest.app), "selftest");
    copy_cstr(e_selftest.path, sizeof(e_selftest.path), "/bin/selftest.elf");
    ttcrypto_sha256(st_data, static_cast<size_t>(st_size), e_selftest.elf_sha256);
    e_selftest.allow = TTOS_CAP_PROC | TTOS_CAP_FS_READ;
    e_selftest.deny = TTOS_CAP_FS_WRITE;
    e_selftest.updated = now_sec;
    if (ttsb_db_set(&e_selftest) != TTOS_OK) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=3");
        return;
    }

    // 3. Seed DB entry for nettest: allow NET (0x80), deny 0
    ttsb_db_entry_t e_nettest{};
    copy_cstr(e_nettest.app, sizeof(e_nettest.app), "nettest");
    copy_cstr(e_nettest.path, sizeof(e_nettest.path), "/bin/nettest.elf");
    ttcrypto_sha256(nt_data, static_cast<size_t>(nt_size), e_nettest.elf_sha256);
    e_nettest.allow = TTOS_CAP_NET;
    e_nettest.deny = 0;
    e_nettest.updated = now_sec;
    if (ttsb_db_set(&e_nettest) != TTOS_OK) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=4");
        return;
    }

    // 4. Add persistent firewall rule: IN ALLOW TCP port 7778 pid 0 app "nettest" PERSIST
    ttnet_fw_rule_t rule{};
    rule.id = 0;
    rule.dir = TTNET_DIR_IN;
    rule.action = TTNET_FW_ALLOW;
    rule.proto = TTOS_NET_TCP;
    rule.flags = TTNET_FW_F_PERSIST;
    rule.port = 7778;
    rule._pad1 = 0;
    rule.pid = 0;
    copy_cstr(rule.app, sizeof(rule.app), "nettest");
    rule.hits = 0;
    int32_t frc = ttnet_fw_add(&rule);
    if (frc <= 0 && frc != TTOS_ERR_EXIST) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=5");
        return;
    }

    // 4b. Persist AI route LOCAL in /system/sandbox.db (spec rev 8 §8.3, §8.9)
    if (ttai_set_route(TTOS_AI_ROUTE_LOCAL, true) != TTOS_OK) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=5b");
        return;
    }

    // 5. Flush /system/sandbox.db
    if (Sbdb::flush() != TTOS_OK) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=6");
        return;
    }

    // 6. Vault test phase 1
    static constexpr const char* VAULT_PATH = "/home/vault/m7.txt";
    static constexpr const char* VAULT_PW   = "tresor-test";
    static constexpr const char* VAULT_DATA = "TTOS-VAULT-M7\n";
    static constexpr size_t      VAULT_LEN  = 14;

    if (Vfs::vault_state() != Vfs::VAULT_NONE) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=7");
        return;
    }
    if (Vfs::vault_setup(VAULT_PW) != TTOS_OK) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=8");
        return;
    }
    if (Vfs::write_all(VAULT_PATH, VAULT_DATA, VAULT_LEN) != TTOS_OK) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=9");
        return;
    }
    Vfs::vault_lock();

    char buf[32]{};
    if (Vfs::read_all(VAULT_PATH, buf, sizeof(buf)) != TTOS_ERR_LOCKED) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=10");
        return;
    }
    if (Vfs::vault_unlock("falsch") != TTOS_ERR_PERM) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=11");
        return;
    }
    if (Vfs::vault_unlock(VAULT_PW) != TTOS_OK) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=12");
        return;
    }
    int64_t rd = Vfs::read_all(VAULT_PATH, buf, sizeof(buf));
    if (rd != static_cast<int64_t>(VAULT_LEN) || !bytes_eq(buf, VAULT_DATA, VAULT_LEN)) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=13");
        return;
    }
    Vfs::vault_lock();
    if (Vfs::vault_state() != Vfs::VAULT_LOCKED) {
        Serial::error("TTOS_VAULT_TEST phase=1 FAIL step=14");
        return;
    }

    Serial::ok("TTOS_VAULT_TEST phase=1 ok");
}

void run_phase2() {
    using ttos::drivers::Serial;

    static constexpr const char* VAULT_PATH = "/home/vault/m7.txt";
    static constexpr const char* VAULT_PW   = "tresor-test";
    static constexpr const char* VAULT_DATA = "TTOS-VAULT-M7\n";
    static constexpr size_t      VAULT_LEN  = 14;

    if (Vfs::vault_state() != Vfs::VAULT_LOCKED) {
        Serial::error("TTOS_VAULT_TEST phase=2 FAIL step=1");
        return;
    }
    if (Vfs::vault_unlock(VAULT_PW) != TTOS_OK) {
        Serial::error("TTOS_VAULT_TEST phase=2 FAIL step=2");
        return;
    }
    char buf[32]{};
    int64_t rd = Vfs::read_all(VAULT_PATH, buf, sizeof(buf));
    if (rd != static_cast<int64_t>(VAULT_LEN) || !bytes_eq(buf, VAULT_DATA, VAULT_LEN)) {
        Serial::error("TTOS_VAULT_TEST phase=2 FAIL step=3");
        return;
    }
    Vfs::vault_lock();
    if (Vfs::vault_state() != Vfs::VAULT_LOCKED) {
        Serial::error("TTOS_VAULT_TEST phase=2 FAIL step=4");
        return;
    }

    Serial::ok("TTOS_VAULT_TEST phase=2 ok");
}

} // namespace

void Sbdb::boot_selftest(int phase) {
    using ttos::drivers::Serial;

    if (!Vfs::is_unlocked()) {
        Serial::error("TTOS_VAULT_TEST phase=%d FAIL step=0", phase);
        return;
    }
    if (phase == 1) {
        run_phase1();
    } else if (phase == 2) {
        run_phase2();
    } else {
        Serial::error("TTOS_VAULT_TEST phase=%d FAIL step=0", phase);
    }
}

} // namespace ttos::fs
