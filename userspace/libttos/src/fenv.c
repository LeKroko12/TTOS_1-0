/* TTOS 1.0 - libttos <fenv.h> (spec rev 5 §10.5)
 *
 * Rounding: MXCSR.RC (bits 13-14) and the x87 control word RC (bits 10-11)
 * are always set together; the FE_* rounding values are the x87 RC bits.
 * Exceptions: the five flags share bits 0, 2-5 in MXCSR and the x87 status
 * word. fetestexcept reports MXCSR (plus x87 for completeness); feclearexcept
 * clears both.
 */

#include <fenv.h>
#include <stdint.h>

#define MXCSR_RC_SHIFT 3        /* x87 RC bit 10 -> MXCSR RC bit 13 */
#define RC_MASK        0x0C00u

typedef struct {
    uint16_t control;
    uint16_t _r0;
    uint16_t status;
    uint16_t _r1;
    uint16_t tag;
    uint16_t _r2;
    uint32_t fip;
    uint16_t fcs;
    uint16_t fop;
    uint32_t fdp;
    uint16_t fds;
    uint16_t _r3;
} x87_env_t;

_Static_assert(sizeof(x87_env_t) == 28, "x87 environment is 28 bytes");

static uint32_t read_mxcsr(void) {
    uint32_t v = 0;
    __asm__ volatile("stmxcsr %0" : "=m"(v));
    return v;
}

static void write_mxcsr(uint32_t v) {
    __asm__ volatile("ldmxcsr %0" : : "m"(v));
}

static uint16_t read_x87_cw(void) {
    uint16_t v = 0;
    __asm__ volatile("fnstcw %0" : "=m"(v));
    return v;
}

static void write_x87_cw(uint16_t v) {
    __asm__ volatile("fldcw %0" : : "m"(v));
}

static uint16_t read_x87_sw(void) {
    uint16_t v = 0;
    __asm__ volatile("fnstsw %0" : "=m"(v));
    return v;
}

int fegetround(void) {
    return (int)((read_mxcsr() >> MXCSR_RC_SHIFT) & RC_MASK);
}

int fesetround(int mode) {
    if ((mode & ~(int)RC_MASK) != 0) {
        return 1;
    }
    uint32_t rc = (uint32_t)mode;
    uint16_t cw = read_x87_cw();
    cw = (uint16_t)((cw & ~RC_MASK) | rc);
    write_x87_cw(cw);
    uint32_t mx = read_mxcsr();
    mx = (mx & ~(RC_MASK << MXCSR_RC_SHIFT)) | (rc << MXCSR_RC_SHIFT);
    write_mxcsr(mx);
    return 0;
}

int feclearexcept(int excepts) {
    uint32_t bits = (uint32_t)excepts & FE_ALL_EXCEPT;
    if (bits == 0) {
        return 0;
    }
    write_mxcsr(read_mxcsr() & ~bits);
    if (read_x87_sw() & bits) {
        x87_env_t env;
        __asm__ volatile("fnstenv %0" : "=m"(env));
        env.status = (uint16_t)(env.status & ~bits);
        __asm__ volatile("fldenv %0" : : "m"(env));
    }
    return 0;
}

int fetestexcept(int excepts) {
    uint32_t raised = (read_mxcsr() | read_x87_sw()) & FE_ALL_EXCEPT;
    return (int)(raised & (uint32_t)excepts);
}
