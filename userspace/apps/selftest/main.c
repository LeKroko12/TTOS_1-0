#include "ttos.h"
#include "tt_ui.h"
#include <math.h>
#include <setjmp.h>
#include <stdlib.h>

static int first_fail = 0;

static uint32_t st_read_mxcsr(void) {
    uint32_t val = 0;
    __asm__ volatile("stmxcsr %0" : "=m"(val));
    return val;
}

static void st_write_mxcsr(uint32_t val) {
    __asm__ volatile("ldmxcsr %0" : : "m"(val));
}

static void report(int num, const char* name, const char* status) {
    char buf[192];
    snprintf(buf, sizeof(buf), "[selftest] %d %s %s", num, name, status);
    ttos_log(buf);
    if (strcmp(status, "FAIL") == 0 && first_fail == 0) {
        first_fail = num;
    }
}

static void report_bool(int num, const char* name, int ok) {
    report(num, name, ok ? "ok" : "FAIL");
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    /* 1. getpid > 0 */
    uint32_t my_pid = ttos_getpid();
    report_bool(1, "getpid", my_pid > 0);

    /* 2. uptime increases */
    uint64_t t0 = ttos_uptime_ms();
    ttos_sleep_ms(5);
    uint64_t t1 = ttos_uptime_ms();
    report_bool(2, "uptime", t1 > t0);

    /* 3. sleep_ms(50) >= 50 ms */
    uint64_t s0 = ttos_uptime_ms();
    ttos_sleep_ms(50);
    uint64_t s1 = ttos_uptime_ms();
    report_bool(3, "sleep_ms", (s1 >= s0) && ((s1 - s0) >= 50));

    /* 4. write(1, ...) succeeds */
    const char* hello_msg = "[selftest] stdout write ok\n";
    size_t hello_len = strlen(hello_msg);
    int64_t wr = ttos_write(TTOS_FD_STDOUT, hello_msg, hello_len);
    report_bool(4, "write_stdout", wr == (int64_t)hello_len);

    /* 5. mmap_anon(64 KiB) + malloc/free/realloc */
    int mem_ok = 1;
    uint8_t* mmap_buf = (uint8_t*)ttos_mmap_anon(64u * 1024u);
    if (!mmap_buf) {
        mem_ok = 0;
    } else {
        mmap_buf[0] = 0x5Au;
        mmap_buf[4096] = 0xA5u;
        mmap_buf[65535] = 0x3Cu;
        if (mmap_buf[0] != 0x5Au || mmap_buf[4096] != 0xA5u || mmap_buf[65535] != 0x3Cu) {
            mem_ok = 0;
        }
    }
    char* heap_p = (char*)malloc(128);
    if (!heap_p) {
        mem_ok = 0;
    } else {
        for (size_t i = 0; i < 128; ++i) {
            heap_p[i] = (char)('A' + (i % 26));
        }
        char* heap_p2 = (char*)realloc(heap_p, 512);
        if (!heap_p2) {
            free(heap_p);
            mem_ok = 0;
        } else {
            for (size_t i = 0; i < 128; ++i) {
                if (heap_p2[i] != (char)('A' + (i % 26))) {
                    mem_ok = 0;
                    break;
                }
            }
            heap_p2[511] = 'Z';
            if (heap_p2[511] != 'Z') {
                mem_ok = 0;
            }
            free(heap_p2);
        }
    }
    report_bool(5, "mmap_malloc", mem_ok);

    /* 6. stat + open + read ELF magic on /bin/hello.elf */
    int elf_ok = 0;
    ttos_stat_t st;
    memset(&st, 0, sizeof(st));
    if (ttos_stat("/bin/hello.elf", &st) == TTOS_OK && st.read_only == 1 && st.type == TTOS_FT_FILE && st.size > 4) {
        int64_t fd = ttos_open("/bin/hello.elf", TTOS_O_READ);
        if (fd >= 3) {
            uint8_t magic[4] = {0, 0, 0, 0};
            int64_t rd = ttos_read((int)fd, magic, sizeof(magic));
            if (rd == 4 && magic[0] == 0x7Fu && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F') {
                elf_ok = 1;
            }
            if (ttos_close((int)fd) != TTOS_OK) {
                elf_ok = 0;
            }
        }
    }
    report_bool(6, "initrd_elf", elf_ok);

    /* 7. open("/bin/x", O_WRITE|O_CREATE) -> PERM */
    report_bool(7, "deny_fs_system", ttos_open("/bin/x", TTOS_O_WRITE | TTOS_O_CREATE) == TTOS_ERR_PERM);

    /* 8. open("/home/vault/x", O_READ) -> PERM */
    report_bool(8, "deny_vault", ttos_open("/home/vault/x", TTOS_O_READ) == TTOS_ERR_PERM);

    /* 9. cap_request(TTOS_CAP_NET) -> PERM */
    report_bool(9, "deny_cap_net", ttos_cap_request(TTOS_CAP_NET) == TTOS_ERR_PERM);

    /* 10. TTFS roundtrip in /tmp/selftest */
    ttos_stat_t tmp_st;
    memset(&tmp_st, 0, sizeof(tmp_st));
    int64_t tmp_rc = ttos_stat("/tmp", &tmp_st);
    if (tmp_rc == TTOS_ERR_LOCKED) {
        report(10, "ttfs_roundtrip", "skip");
    } else if (tmp_rc != TTOS_OK) {
        report(10, "ttfs_roundtrip", "FAIL");
    } else {
        /* Clean any stale artifacts from a previous persistent run */
        ttos_unlink("/tmp/selftest/a.txt");
        ttos_unlink("/tmp/selftest/b.txt");
        ttos_unlink("/tmp/selftest");

        int fs_ok = 1;
        if (ttos_mkdir("/tmp/selftest") != TTOS_OK) {
            fs_ok = 0;
        }
        const char* payload = "ttos_selftest_payload";
        size_t plen = strlen(payload);
        if (fs_ok) {
            int64_t wfd = ttos_open("/tmp/selftest/a.txt", TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_TRUNC);
            if (wfd < 3) {
                fs_ok = 0;
            } else {
                if (ttos_write((int)wfd, payload, plen) != (int64_t)plen) {
                    fs_ok = 0;
                }
                if (ttos_close((int)wfd) != TTOS_OK) {
                    fs_ok = 0;
                }
            }
        }
        if (fs_ok) {
            int64_t rfd = ttos_open("/tmp/selftest/a.txt", TTOS_O_READ);
            if (rfd < 3) {
                fs_ok = 0;
            } else {
                char rbuf[64];
                memset(rbuf, 0, sizeof(rbuf));
                int64_t rd = ttos_read((int)rfd, rbuf, sizeof(rbuf) - 1);
                if (rd != (int64_t)plen || memcmp(rbuf, payload, plen) != 0) {
                    fs_ok = 0;
                }
                if (ttos_close((int)rfd) != TTOS_OK) {
                    fs_ok = 0;
                }
            }
        }
        if (fs_ok && ttos_rename("/tmp/selftest/a.txt", "/tmp/selftest/b.txt") != TTOS_OK) {
            fs_ok = 0;
        }
        if (fs_ok) {
            ttos_dirent_t ents[8];
            memset(ents, 0, sizeof(ents));
            int64_t cnt = ttos_readdir("/tmp/selftest", ents, 8, 0);
            if (cnt != 1 || strcmp(ents[0].name, "b.txt") != 0) {
                fs_ok = 0;
            }
        }
        if (fs_ok && ttos_unlink("/tmp/selftest/b.txt") != TTOS_OK) {
            fs_ok = 0;
        }
        if (fs_ok && ttos_unlink("/tmp/selftest") != TTOS_OK) {
            fs_ok = 0;
        }
        report_bool(10, "ttfs_roundtrip", fs_ok);
    }

    /* 11. spawn("/bin/hello.elf", "a b") + wait -> status 0 */
    int hello_ok = 0;
    int64_t hpid = ttos_spawn("/bin/hello.elf", "a b");
    if (hpid > 0) {
        int64_t status = -1;
        if (ttos_wait((uint32_t)hpid, &status, 0) == hpid && status == 0) {
            hello_ok = 1;
        }
    }
    report_bool(11, "spawn_hello", hello_ok);

    /* 12. spawn("/bin/spin.elf") + sleep_ms(100) + proc_list(cpu_ticks > 0) + kill -> 0 + wait -> -9 */
    int spin_ok = 0;
    int64_t spid = ttos_spawn("/bin/spin.elf", NULL);
    if (spid > 0) {
        ttos_sleep_ms(100);
        ttos_proc_info_t procs[32];
        memset(procs, 0, sizeof(procs));
        int64_t pcnt = ttos_proc_list(procs, 32);
        int found_ticks = 0;
        for (int64_t i = 0; i < pcnt; ++i) {
            if (procs[i].pid == (uint32_t)spid && procs[i].cpu_ticks > 0) {
                found_ticks = 1;
                break;
            }
        }
        int64_t krc = ttos_kill((uint32_t)spid);
        int64_t status = 0;
        int64_t wrc = ttos_wait((uint32_t)spid, &status, 0);
        if (found_ticks && krc == TTOS_OK && wrc == spid && status == -9) {
            spin_ok = 1;
        }
    }
    report_bool(12, "preempt_kill_spin", spin_ok);

    /* 13. spawn("/bin/crash.elf") + wait -> -11 */
    int crash_ok = 0;
    int64_t cpid = ttos_spawn("/bin/crash.elf", NULL);
    if (cpid > 0) {
        int64_t status = 0;
        if (ttos_wait((uint32_t)cpid, &status, 0) == cpid && status == -11) {
            crash_ok = 1;
        }
    }
    report_bool(13, "fault_crash", crash_ok);

    /* 14. win_create(200x120) + surface + present + poll + set_title + destroy + BADF */
    int win_ok = 0;
    ttos_win_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.width = 200;
    desc.height = 120;
    strlcpy(desc.title, "selftest_win", sizeof(desc.title));

    ttos_win_info_t winfo;
    memset(&winfo, 0, sizeof(winfo));
    int64_t wh = ttos_win_create(&desc, &winfo);
    if (wh >= 1 && winfo.surface != 0 && winfo.width == 200 && winfo.height == 120 && winfo.stride_px >= 200) {
        uint32_t* px = (uint32_t*)(uintptr_t)winfo.surface;
        for (int y = 0; y < winfo.height; ++y) {
            for (int x = 0; x < winfo.width; ++x) {
                px[y * winfo.stride_px + x] = 0xFF007AFFu;
            }
        }
        ttos_event_t ev;
        memset(&ev, 0, sizeof(ev));
        int64_t pr_rc = ttos_win_present(wh, NULL);
        int64_t pl_rc = ttos_win_poll(wh, &ev, TTOS_POLL_NONBLOCK);
        int64_t st_rc = ttos_win_set_title(wh, "selftest_v2");
        int64_t ds_rc = ttos_win_destroy(wh);
        int64_t bad_rc = ttos_win_destroy(wh);
        if (pr_rc == TTOS_OK && (pl_rc == 0 || pl_rc == 1) &&
            st_rc == TTOS_OK && ds_rc == TTOS_OK && bad_rc == TTOS_ERR_BADF) {
            win_ok = 1;
        }
    }
    report_bool(14, "user_window", win_ok);

    /* 15. sysinfo */
    ttos_sysinfo_t si;
    memset(&si, 0, sizeof(si));
    int sys_ok = (ttos_sysinfo(&si) == TTOS_OK &&
                  si.proc_count >= 2 &&
                  si.mem_total > 0 &&
                  strcmp(si.version, TTOS_VERSION_STRING) == 0);
    report_bool(15, "sysinfo", sys_ok);

    /* 16. fpu_basic: double math, float printf, strtod, sqrt, setjmp/longjmp */
    int fpu_ok = 1;
    volatile double fa = 1.5;
    volatile double fb = 2.25;
    volatile double fc = fa * fb;
    if (fc != 3.375) {
        fpu_ok = 0;
    }
    char fbuf[64];
    snprintf(fbuf, sizeof(fbuf), "%.3f", 3.14159);
    if (strcmp(fbuf, "3.142") != 0) {
        fpu_ok = 0;
    }
    snprintf(fbuf, sizeof(fbuf), "%g", 0.0001);
    if (strcmp(fbuf, "0.0001") != 0) {
        fpu_ok = 0;
    }
    snprintf(fbuf, sizeof(fbuf), "%e", 12345.678);
    if (strcmp(fbuf, "1.234568e+04") != 0) {
        fpu_ok = 0;
    }
    const char* snum = "2.5e3";
    char* send = NULL;
    double dval = strtod(snum, &send);
    if (dval != 2500.0 || send != snum + 5) {
        fpu_ok = 0;
    }
    double r2 = sqrt(2.0);
    if (fabs(r2 * r2 - 2.0) > 4.5e-16) {
        fpu_ok = 0;
    }
    volatile int jmp_val = 0;
    jmp_buf jb;
    int jrc = setjmp(jb);
    if (jrc == 0) {
        longjmp(jb, 7);
    } else {
        jmp_val = jrc;
    }
    if (jmp_val != 7) {
        fpu_ok = 0;
    }
    report_bool(16, "fpu_basic", fpu_ok);

    /* 17. fpu_isolation: MXCSR RC=3 preserved across concurrent fpustress */
    uint32_t orig_mxcsr = st_read_mxcsr();
    st_write_mxcsr((orig_mxcsr & ~0x6000u) | (3u << 13));
    int64_t fp1 = ttos_spawn("/bin/fpustress.elf", "1");
    int64_t fp2 = ttos_spawn("/bin/fpustress.elf", "2");
    int iso_ok = (fp1 > 0 && fp2 > 0);
    if (fp1 > 0) {
        int64_t fst1 = -1;
        if (ttos_wait((uint32_t)fp1, &fst1, 0) != fp1 || fst1 != 0) {
            iso_ok = 0;
        }
    }
    if (fp2 > 0) {
        int64_t fst2 = -1;
        if (ttos_wait((uint32_t)fp2, &fst2, 0) != fp2 || fst2 != 0) {
            iso_ok = 0;
        }
    }
    uint32_t cur_mxcsr = st_read_mxcsr();
    if (((cur_mxcsr >> 13) & 3u) != 3u) {
        iso_ok = 0;
    }
    st_write_mxcsr(0x1F80u);
    report_bool(17, "fpu_isolation", iso_ok);

    /* 18. time: RTC unix timestamp >= 2024-01-01 and advances after sleep_ms(1100) */
    int64_t t_a = ttos_time();
    if (t_a == TTOS_ERR_IO) {
        report(18, "time", "skip");
    } else if (t_a < 1704067200LL) {
        report(18, "time", "FAIL");
    } else {
        ttos_sleep_ms(1100);
        int64_t t_b = ttos_time();
        report_bool(18, "time", (t_b == t_a + 1) || (t_b == t_a + 2));
    }

    /* 19. tt_ui: window, widgets, text roundtrip, progress clamp, pump, close -> BADF */
    int ui_ok = 0;
    ttui_window_t* uwin = ttui_window_create("st", 200, 120);
    if (uwin != NULL) {
        ui_ok = 1;
        ttui_id_t lbl = ttui_add_label(uwin, "init", 10, 10);
        ttui_id_t btn = ttui_add_button(uwin, "ok", 10, 34, 0, NULL, NULL);
        ttui_id_t inp = ttui_add_input(uwin, "ph", 10, 68, 120, NULL, NULL);
        ttui_id_t prg = ttui_add_progress(uwin, 10, 102, 120);
        if (lbl < 1 || btn < 1 || inp < 1 || prg < 1 ||
            lbl == btn || lbl == inp || lbl == prg ||
            btn == inp || btn == prg || inp == prg) {
            ui_ok = 0;
        }
        char utxt[64];
        if (ttui_set_text(uwin, lbl, "hello_lbl") < 0 ||
            ttui_get_text(uwin, lbl, utxt, sizeof(utxt)) != 9 ||
            strcmp(utxt, "hello_lbl") != 0) {
            ui_ok = 0;
        }
        if (ttui_set_text(uwin, inp, "abc_123") < 0 ||
            ttui_get_text(uwin, inp, utxt, sizeof(utxt)) != 7 ||
            strcmp(utxt, "abc_123") != 0) {
            ui_ok = 0;
        }
        if (ttui_set_value(uwin, prg, 150) < 0 ||
            ttui_get_value(uwin, prg) != 100) {
            ui_ok = 0;
        }
        if (ttui_pump(0) < 0) {
            ui_ok = 0;
        }
        ttui_close(uwin);
        if (ttui_get_text(uwin, lbl, utxt, sizeof(utxt)) != TTOS_ERR_BADF) {
            ui_ok = 0;
        }
        ttui_window_destroy(uwin);
    }
    report_bool(19, "tt_ui", ui_ok);

    /* 20. libm: spawn /bin/mathtest.elf -> status 0 */
    int libm_ok = 0;
    int64_t mpid = ttos_spawn("/bin/mathtest.elf", NULL);
    if (mpid > 0) {
        int64_t mstatus = -1;
        if (ttos_wait((uint32_t)mpid, &mstatus, 0) == mpid && mstatus == 0) {
            libm_ok = 1;
        }
    }
    report_bool(20, "libm", libm_ok);

    /* 21. python: spawn /bin/python.elf /share/python/selftest.py with 40s timeout */
    int py_ok = 0;
    int64_t pypid = ttos_spawn("/bin/python.elf", "/share/python/selftest.py");
    if (pypid > 0) {
        uint64_t py_start = ttos_uptime_ms();
        int py_done = 0;
        int64_t pystatus = -1;
        for (;;) {
            int64_t wrc = ttos_wait((uint32_t)pypid, &pystatus, TTOS_WAIT_NOHANG);
            if (wrc == pypid) {
                py_done = 1;
                break;
            }
            if (wrc != TTOS_ERR_AGAIN) {
                break;
            }
            if ((ttos_uptime_ms() - py_start) >= 40000ULL) {
                break;
            }
            ttos_sleep_ms(50);
        }
        if (!py_done) {
            ttos_kill((uint32_t)pypid);
            ttos_wait((uint32_t)pypid, &pystatus, 0);
        } else if (pystatus == 0) {
            py_ok = 1;
        }
    }
    report_bool(21, "python", py_ok);

    return first_fail;
}
