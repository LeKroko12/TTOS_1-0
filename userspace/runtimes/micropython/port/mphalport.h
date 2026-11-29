/* TTOS 1.0 - MicroPython HAL & port-internal helpers (spec rev 6 §7.7) */
#ifndef TTOS_MPHALPORT_H
#define TTOS_MPHALPORT_H

#include <stddef.h>
#include <stdint.h>
#include "py/mpprint.h"
#include "py/obj.h"

/* Suppress inclusion of extmod/virtpin.h from py/mphal.h */
#define mp_hal_pin_obj_t mp_obj_t
#define mp_hal_get_pin_obj(pin) (pin)

mp_uint_t mp_hal_stdout_tx_strn(const char *str, size_t len);
void      mp_hal_stdout_tx_strn_cooked(const char *str, size_t len);
void      mp_hal_stdout_tx_str(const char *str);
mp_uint_t mp_hal_ticks_ms(void);
mp_uint_t mp_hal_ticks_us(void);
mp_uint_t mp_hal_ticks_cpu(void);
void      mp_hal_delay_ms(mp_uint_t ms);
void      mp_hal_delay_us(mp_uint_t us);
int       mp_hal_stdin_rx_chr(void);
int       mp_hal_readline(vstr_t *line, const char *prompt);

/* Port-internal helpers shared between main.c, file.c and port modules. */
extern const mp_print_t mp_ttos_stderr_print;

void mp_ttos_write_fd(int fd, const char *data, size_t len);
NORETURN void mp_ttos_raise_oserror(int64_t ttos_err);
void mp_ttui_cleanup_all(void);

/* Network helpers shared by modsocket.c and modttos.c (spec rev 6 §7.7, §7.12).
 * mp_ttos_resolve_host: dotted quad or DNS name (5000 ms) -> 0 / TTOS_ERR_*.
 * mp_ttos_ipv4_str    : {a,b,c,d} -> "a.b.c.d".
 * mp_ttos_new_str_lossy: UTF-8 bytes -> str, invalid sequences become U+FFFD. */
int64_t  mp_ttos_resolve_host(const char *host, uint8_t out[4]);
mp_obj_t mp_ttos_ipv4_str(const uint8_t addr[4]);
mp_obj_t mp_ttos_new_str_lossy(const uint8_t *data, size_t len);

#endif /* TTOS_MPHALPORT_H */
