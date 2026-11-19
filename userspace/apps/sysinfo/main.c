#include "ttos.h"

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    ttos_sysinfo_t si;
    memset(&si, 0, sizeof(si));
    int64_t rc = ttos_sysinfo(&si);
    if (rc < 0) {
        printf("sysinfo error: %s (%lld)\n", ttos_strerror(rc), (long long)rc);
        return 1;
    }

    printf("System      : %s (%ux%u)\n", si.version, si.screen_w, si.screen_h);
    printf("Modus       : %s | TTFS: %s | Theme: %s\n",
           si.stealth ? "Stealth (RAM-Only)" : "Normal (TTFS)",
           si.ttfs_unlocked ? "entsperrt" : "gesperrt",
           si.theme_dark ? "Dunkel" : "Hell");
    printf("Uptime      : %llu ms | CPU-Last: %u.%u%%\n",
           (unsigned long long)si.uptime_ms,
           si.cpu_load_permille / 10u,
           si.cpu_load_permille % 10u);
    printf("RAM (PMM)   : %llu / %llu KiB\n",
           (unsigned long long)(si.mem_used / 1024ull),
           (unsigned long long)(si.mem_total / 1024ull));
    printf("Kernel-Heap : %llu / %llu KiB\n",
           (unsigned long long)(si.heap_used / 1024ull),
           (unsigned long long)(si.heap_total / 1024ull));
    printf("Prozesse    : %u\n", si.proc_count);

    ttos_proc_info_t procs[32];
    memset(procs, 0, sizeof(procs));
    int64_t n = ttos_proc_list(procs, 32);
    if (n < 0) {
        printf("proc_list error: %s (%lld)\n", ttos_strerror(n), (long long)n);
        return 1;
    }

    printf("\nPID   PPID  STATE   TICKS     MEM(KiB)  NAME\n");
    for (int64_t i = 0; i < n; ++i) {
        const char* state = "?";
        if (procs[i].state == TTOS_PS_RUNNABLE) {
            state = "RUN  ";
        } else if (procs[i].state == TTOS_PS_SLEEPING) {
            state = "SLEEP";
        } else if (procs[i].state == TTOS_PS_ZOMBIE) {
            state = "ZOMB ";
        }
        printf("%-4u  %-4u  %s  %-8llu  %-8llu  %s\n",
               procs[i].pid,
               procs[i].parent_pid,
               state,
               (unsigned long long)procs[i].cpu_ticks,
               (unsigned long long)(procs[i].mem_bytes / 1024ull),
               procs[i].name);
    }

    return 0;
}
