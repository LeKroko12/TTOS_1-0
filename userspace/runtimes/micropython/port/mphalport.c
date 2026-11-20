/* TTOS 1.0 - MicroPython HAL implementation (spec rev 4 §7.7) */

#include <stdio.h>
#include <string.h>
#include "ttos.h"

#include "py/mpprint.h"
#include "py/mphal.h"
#include "py/nlr.h"
#include "py/obj.h"
#include "py/runtime.h"
#include "shared/readline/readline.h"

void mp_ttos_write_fd(int fd, const char *data, size_t len) {
    size_t off = 0;
    while (off < len) {
        int64_t r = ttos_write(fd, data + off, len - off);
        if (r <= 0) {
            break;
        }
        off += (size_t)r;
    }
}

static void stderr_print_strn(void *env, const char *str, size_t len) {
    (void)env;
    mp_ttos_write_fd(TTOS_FD_STDERR, str, len);
}

const mp_print_t mp_ttos_stderr_print = {
    .data = NULL,
    .print_strn = stderr_print_strn,
};

NORETURN void mp_ttos_raise_oserror(int64_t ttos_err) {
    const char *msg = ttos_strerror(ttos_err);
    mp_obj_t args[2] = {
        mp_obj_new_int((mp_int_t)ttos_err),
        mp_obj_new_str(msg, strlen(msg)),
    };
    nlr_raise(mp_obj_new_exception_args(&mp_type_OSError, 2, args));
}

mp_uint_t mp_hal_stdout_tx_strn(const char *str, size_t len) {
    mp_ttos_write_fd(TTOS_FD_STDOUT, str, len);
    return (mp_uint_t)len;
}

void mp_hal_stdout_tx_strn_cooked(const char *str, size_t len) {
    mp_ttos_write_fd(TTOS_FD_STDOUT, str, len);
}

void mp_hal_stdout_tx_str(const char *str) {
    mp_ttos_write_fd(TTOS_FD_STDOUT, str, strlen(str));
}

mp_uint_t mp_hal_ticks_ms(void) {
    return (mp_uint_t)ttos_uptime_ms();
}

mp_uint_t mp_hal_ticks_us(void) {
    return (mp_uint_t)(ttos_uptime_ms() * 1000ULL);
}

mp_uint_t mp_hal_ticks_cpu(void) {
    return (mp_uint_t)ttos_uptime_ms();
}

void mp_hal_delay_ms(mp_uint_t ms) {
    uint64_t rem = (uint64_t)ms;
    while (rem > 0) {
        uint64_t step = rem > 3600000ULL ? 3600000ULL : rem;
        ttos_sleep_ms(step);
        rem -= step;
    }
}

void mp_hal_delay_us(mp_uint_t us) {
    if (us >= 1000u) {
        mp_hal_delay_ms(us / 1000u);
    } else if (us > 0) {
        ttos_yield();
    }
}

int mp_hal_stdin_rx_chr(void) {
    unsigned char ch = 0;
    int64_t r = ttos_read(TTOS_FD_STDIN, &ch, 1);
    if (r <= 0) {
        return CHAR_CTRL_D;
    }
    return (int)ch;
}

int mp_hal_readline(vstr_t *line, const char *prompt) {
    if (prompt && prompt[0] != '\0') {
        mp_hal_stdout_tx_str(prompt);
    }
    char buf[1024];
    int64_t r = ttos_readline(buf, sizeof(buf));
    if (r <= 0) {
        /* 0 = EOF, <0 = error (no console / denied). */
        return CHAR_CTRL_D;
    }
    vstr_add_strn(line, buf, (size_t)r);
    return '\r';
}
