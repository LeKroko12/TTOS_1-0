/* TTOS 1.0 - MicroPython GC collector & NLR failure handler (spec rev 4 §7.7) */

#include <string.h>
#include "ttos.h"

#include "py/gc.h"
#include "py/mphal.h"
#include "py/nlr.h"
#include "shared/runtime/gchelper.h"

void gc_collect(void) {
    gc_collect_start();
    gc_helper_collect_regs_and_stack();
    gc_collect_end();
}

NORETURN void nlr_jump_fail(void *val) {
    (void)val;
    const char *msg = "python: fatal uncaught exception\n";
    mp_ttos_write_fd(TTOS_FD_STDERR, msg, strlen(msg));
    ttos_exit(1);
}
