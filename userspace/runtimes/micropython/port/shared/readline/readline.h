/* TTOS 1.0 - minimal shared/readline/readline.h shim for py/modbuiltins.c */
#ifndef TTOS_MP_SHARED_READLINE_H
#define TTOS_MP_SHARED_READLINE_H

#include "py/misc.h"

#define CHAR_CTRL_C (3)
#define CHAR_CTRL_D (4)

int mp_hal_readline(vstr_t *line, const char *prompt);
#define mp_hal_readline mp_hal_readline

#endif /* TTOS_MP_SHARED_READLINE_H */
