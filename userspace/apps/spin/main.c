#include "ttos.h"

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    uint64_t next_dot = ttos_uptime_ms() + 500ull;
    volatile uint64_t work = 0;

    for (;;) {
        work += 1ull;
        if ((work & 0x3FFFull) == 0ull) {
            uint64_t now = ttos_uptime_ms();
            if (now >= next_dot) {
                ttos_write(TTOS_FD_STDOUT, ".", 1);
                next_dot = now + 500ull;
            }
        }
    }
    return 0;
}
