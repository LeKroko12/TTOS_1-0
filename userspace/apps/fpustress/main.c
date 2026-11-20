#include "ttos.h"

/* ~2 ms pure integer busy loop without any function calls or XMM usage. */
#define FPUSTRESS_SPIN_ITERS 250000ULL
#define FPUSTRESS_DURATION_MS 150ULL

int main(int argc, char** argv) {
    if (argc != 2 || !argv[1] || argv[1][0] < '1' || argv[1][0] > '9' || argv[1][1] != '\0') {
        return 2;
    }

    int s = argv[1][0] - '0';
    uint32_t expected_rc = (uint32_t)(s % 4);

    uint32_t mxcsr = 0;
    __asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
    mxcsr = (mxcsr & ~0x6000u) | (expected_rc << 13);
    __asm__ volatile("ldmxcsr %0" : : "m"(mxcsr));

    double expected[16];
    double observed[16];
    for (int i = 0; i < 16; ++i) {
        expected[i] = (double)(s * 1000 + i) + 0.5;
        observed[i] = 0.0;
    }

    int ok = 1;
    uint64_t start_ms = ttos_uptime_ms();

    do {
        __asm__ volatile(
            "movsd   0(%0), %%xmm0\n\t"
            "movsd   8(%0), %%xmm1\n\t"
            "movsd  16(%0), %%xmm2\n\t"
            "movsd  24(%0), %%xmm3\n\t"
            "movsd  32(%0), %%xmm4\n\t"
            "movsd  40(%0), %%xmm5\n\t"
            "movsd  48(%0), %%xmm6\n\t"
            "movsd  56(%0), %%xmm7\n\t"
            "movsd  64(%0), %%xmm8\n\t"
            "movsd  72(%0), %%xmm9\n\t"
            "movsd  80(%0), %%xmm10\n\t"
            "movsd  88(%0), %%xmm11\n\t"
            "movsd  96(%0), %%xmm12\n\t"
            "movsd 104(%0), %%xmm13\n\t"
            "movsd 112(%0), %%xmm14\n\t"
            "movsd 120(%0), %%xmm15\n\t"
            :
            : "r"(expected)
            : "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7",
              "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15", "memory"
        );

        for (volatile uint64_t k = 0; k < FPUSTRESS_SPIN_ITERS; ++k) {
        }

        __asm__ volatile(
            "movsd %%xmm0,   0(%0)\n\t"
            "movsd %%xmm1,   8(%0)\n\t"
            "movsd %%xmm2,  16(%0)\n\t"
            "movsd %%xmm3,  24(%0)\n\t"
            "movsd %%xmm4,  32(%0)\n\t"
            "movsd %%xmm5,  40(%0)\n\t"
            "movsd %%xmm6,  48(%0)\n\t"
            "movsd %%xmm7,  56(%0)\n\t"
            "movsd %%xmm8,  64(%0)\n\t"
            "movsd %%xmm9,  72(%0)\n\t"
            "movsd %%xmm10, 80(%0)\n\t"
            "movsd %%xmm11, 88(%0)\n\t"
            "movsd %%xmm12, 96(%0)\n\t"
            "movsd %%xmm13, 104(%0)\n\t"
            "movsd %%xmm14, 112(%0)\n\t"
            "movsd %%xmm15, 120(%0)\n\t"
            :
            : "r"(observed)
            : "memory"
        );

        uint32_t cur_mxcsr = 0;
        __asm__ volatile("stmxcsr %0" : "=m"(cur_mxcsr));
        if (((cur_mxcsr >> 13) & 3u) != expected_rc) {
            ok = 0;
            break;
        }

        if (memcmp(observed, expected, sizeof(expected)) != 0) {
            ok = 0;
            break;
        }
    } while ((ttos_uptime_ms() - start_ms) < FPUSTRESS_DURATION_MS);

    if (ok) {
        printf("fpustress %d ok\n", s);
        return 0;
    }
    printf("fpustress %d FAIL\n", s);
    return 1;
}
