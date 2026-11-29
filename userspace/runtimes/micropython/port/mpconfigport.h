/* TTOS 1.0 - MicroPython v1.24.1 port configuration (spec rev 5 §7.7) */
#ifndef TTOS_MPCONFIGPORT_H
#define TTOS_MPCONFIGPORT_H

#include <alloca.h>
#include <stddef.h>
#include <stdint.h>

/* ---- ROM feature level & numeric representations ---------------------------- */
#define MICROPY_CONFIG_ROM_LEVEL                (MICROPY_CONFIG_ROM_LEVEL_CORE_FEATURES)
#define MICROPY_FLOAT_IMPL                      (MICROPY_FLOAT_IMPL_DOUBLE)
#define MICROPY_FLOAT_USE_NATIVE_FLT16          (0)
#define MICROPY_LONGINT_IMPL                    (MICROPY_LONGINT_IMPL_MPZ)

/* ---- Language & compiler features (spec §7.7 mandatory set) ----------------- */
#define MICROPY_ENABLE_COMPILER                 (1)
#define MICROPY_ENABLE_GC                       (1)
#define MICROPY_ENABLE_FINALISER                (1)
#define MICROPY_ENABLE_EXTERNAL_IMPORT          (1)
#define MICROPY_ENABLE_SOURCE_LINE              (1)
#define MICROPY_ERROR_REPORTING                 (MICROPY_ERROR_REPORTING_DETAILED)
#define MICROPY_STACK_CHECK                     (1)
#define MICROPY_STACK_CHECK_MARGIN              (2048)
#define MICROPY_GCREGS_SETJMP                   (1)
#define MICROPY_NLR_SETJMP                      (0)
#define MICROPY_USE_INTERNAL_ERRNO              (1)
#define MICROPY_ROM_TEXT_COMPRESSION            (0)
#define MICROPY_HELPER_REPL                     (1)
#define MICROPY_CPYTHON_COMPAT                  (1)
#define MICROPY_PERSISTENT_CODE_LOAD            (0)
#define MICROPY_READER_POSIX                    (0)
#define MICROPY_VFS                             (0)

/* ---- Builtins & core modules ------------------------------------------------ */
#define MICROPY_PY_FSTRINGS                     (1)
#define MICROPY_PY_BUILTINS_SET                 (1)
#define MICROPY_PY_BUILTINS_FROZENSET           (1)
#define MICROPY_PY_BUILTINS_PROPERTY            (1)
#define MICROPY_PY_BUILTINS_STR_UNICODE         (1)
#define MICROPY_PY_BUILTINS_STR_OP_MODULO       (1)
#define MICROPY_PY_BUILTINS_INPUT               (1)
#define MICROPY_PY_BUILTINS_SLICE               (1)
#define MICROPY_PY_BUILTINS_ENUMERATE           (1)
#define MICROPY_PY_BUILTINS_REVERSED            (1)
#define MICROPY_PY_BUILTINS_MIN_MAX             (1)
#define MICROPY_PY_BUILTINS_FILTER              (1)
#define MICROPY_PY_BUILTINS_BYTEARRAY           (1)
#define MICROPY_PY_BUILTINS_MEMORYVIEW          (1)
#define MICROPY_PY_BUILTINS_EVAL_EXEC           (1)
#define MICROPY_PY_BUILTINS_SUPER               (1)
#define MICROPY_PY_ALL_SPECIAL_METHODS          (1)
#define MICROPY_PY_DELATTR_SETATTR              (1)
#define MICROPY_PY_BUILTINS_HELP                (0)

#define MICROPY_PY_MATH                         (1)
#define MICROPY_PY_MATH_SPECIAL_FUNCTIONS       (1)
#define MICROPY_PY_MATH_ISCLOSE                 (1)
#define MICROPY_PY_GC                           (1)
#define MICROPY_PY_MICROPYTHON                  (1)
#define MICROPY_PY_THREAD                       (0)
#define MICROPY_PY_IO                           (1)
#define MICROPY_PY_IO_IOBASE                    (0)
#define MICROPY_PY_IO_BYTESIO                   (1)
#define MICROPY_PY_JSON                         (1)
#define MICROPY_PY_JSON_SEPARATORS              (1)
#define MICROPY_PY_RE                           (1)
#define MICROPY_PY_RE_MATCH_GROUPS              (1)
#define MICROPY_PY_RE_MATCH_SPAN_START_END      (1)
#define MICROPY_PY_RE_SUB                       (1)
#define MICROPY_PY_ERRNO                        (0)

#define MICROPY_PY_SYS                          (1)
#define MICROPY_PY_SYS_ARGV                     (1)
#define MICROPY_PY_SYS_EXIT                     (1)
#define MICROPY_PY_SYS_PATH                     (1)
#define MICROPY_PY_SYS_STDFILES                 (1)
#define MICROPY_PY_SYS_MODULES                  (1)
#define MICROPY_PY_SYS_ATTR_DELEGATION          (1)
#define MICROPY_MODULE_ATTR_DELEGATION          (1)
#define MICROPY_PY_SYS_PATH_ARGV_DEFAULTS       (1)
#define MICROPY_PY_SYS_PLATFORM                 "ttos"

/* ---- Platform definitions --------------------------------------------------- */
#define MP_ENDIANNESS_LITTLE                    (1)
#define MICROPY_HW_BOARD_NAME                   "TTOS"
#define MICROPY_HW_MCU_NAME                     "x86_64"
#define MICROPY_MPHALPORT_H                     "mphalport.h"

typedef intptr_t  mp_int_t;
typedef uintptr_t mp_uint_t;
typedef intptr_t  mp_off_t;

#define MP_STATE_PORT MP_STATE_VM

/* Direct un-cooked stdout printing to fd 1 (spec §7.7). */
#define MP_PLAT_PRINT_STRN(str, len) mp_hal_stdout_tx_strn((str), (len))

/* open() is port/file.c's mp_builtin_open_obj. With MICROPY_PY_IO = 1 upstream
 * registers it in builtins and io itself, so the port adds no builtins entry
 * (builtins.open is io.open, spec §7.7). */

#endif /* TTOS_MPCONFIGPORT_H */
