/* TTOS 1.0 - MicroPython v1.24.1 entry point (spec rev 4 §7.7)
 *
 * - 4 MiB GC heap allocated via ttos_mmap_anon() (exit 3 on failure)
 * - Stack limit 48 KiB on the 64 KiB user stack
 * - Script mode (`python <file.py> [args...]`) and line-based REPL (`python`)
 * - Exit codes: 0 normal, SystemExit(n) -> n, uncaught exception -> 1,
 *   unreadable script -> 2, GC heap allocation failure -> 3
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ttos.h"

#include "py/compile.h"
#include "py/cstack.h"
#include "py/gc.h"
#include "py/lexer.h"
#include "py/mphal.h"
#include "py/mpstate.h"
#include "py/nlr.h"
#include "py/objexcept.h"
#include "py/objlist.h"
#include "py/objstr.h"
#include "py/repl.h"
#include "py/runtime.h"
#include "shared/readline/readline.h"

#define MP_GC_HEAP_SIZE     (4u * 1024u * 1024u)
#define MP_STACK_LIMIT_SIZE (48u * 1024u + MICROPY_STACK_CHECK_MARGIN)

static void normalize_script_path(const char *in, char *out, size_t cap) {
    char tmp[TTOS_PATH_MAX];
    if (in[0] == '/') {
        strlcpy(tmp, in, sizeof(tmp));
    } else {
        snprintf(tmp, sizeof(tmp), "/home/%s", in);
    }

    /* Collapse duplicate slashes, '.' and '..' components. */
    const char *parts[64];
    size_t lens[64];
    size_t depth = 0;

    const char *p = tmp;
    while (*p != '\0') {
        while (*p == '/') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        const char *start = p;
        while (*p != '\0' && *p != '/') {
            ++p;
        }
        size_t len = (size_t)(p - start);
        if (len == 1 && start[0] == '.') {
            continue;
        }
        if (len == 2 && start[0] == '.' && start[1] == '.') {
            if (depth > 0) {
                --depth;
            }
            continue;
        }
        if (depth < 64) {
            parts[depth] = start;
            lens[depth] = len;
            ++depth;
        }
    }

    if (depth == 0) {
        strlcpy(out, "/", cap);
        return;
    }

    size_t pos = 0;
    for (size_t i = 0; i < depth; ++i) {
        if (pos + 1u + lens[i] >= cap) {
            break;
        }
        out[pos++] = '/';
        memcpy(out + pos, parts[i], lens[i]);
        pos += lens[i];
    }
    out[pos] = '\0';
}

static void dirname_of(const char *norm_path, char *out, size_t cap) {
    const char *slash = strrchr(norm_path, '/');
    if (!slash || slash == norm_path) {
        strlcpy(out, "/", cap);
        return;
    }
    size_t len = (size_t)(slash - norm_path);
    if (len >= cap) {
        len = cap - 1u;
    }
    memcpy(out, norm_path, len);
    out[len] = '\0';
}

static int handle_uncaught_exception(mp_obj_t exc, bool *out_is_sysexit) {
    if (mp_obj_exception_match(exc, &mp_type_SystemExit)) {
        if (out_is_sysexit) {
            *out_is_sysexit = true;
        }
        mp_obj_exception_t *e = MP_OBJ_TO_PTR(exc);
        if (e->args == NULL || e->args->len == 0 || e->args->items[0] == mp_const_none) {
            return 0;
        }
        mp_obj_t code_obj = e->args->items[0];
        if (mp_obj_is_int(code_obj)) {
            return (int)mp_obj_get_int(code_obj);
        }
        mp_obj_print_helper(&mp_ttos_stderr_print, code_obj, PRINT_STR);
        mp_ttos_write_fd(TTOS_FD_STDERR, "\n", 1);
        return 1;
    }
    if (out_is_sysexit) {
        *out_is_sysexit = false;
    }
    mp_obj_print_exception(&mp_ttos_stderr_print, exc);
    return 1;
}

static void setup_sys_path(const char *first_dir) {
    mp_obj_list_t *path_list = MP_OBJ_TO_PTR(mp_sys_path);
    path_list->len = 0;
    mp_obj_list_append(mp_sys_path, mp_obj_new_str(first_dir, strlen(first_dir)));
    mp_obj_list_append(mp_sys_path, mp_obj_new_str("/home/lib", 9));
    mp_obj_list_append(mp_sys_path, mp_obj_new_str("/share/python/lib", 17));
}

static int run_script(int argc, char **argv) {
    char norm_path[TTOS_PATH_MAX];
    normalize_script_path(argv[1], norm_path, sizeof(norm_path));

    int64_t fd = ttos_open(norm_path, TTOS_O_READ);
    if (fd < 0) {
        char msg[384];
        int n = snprintf(msg, sizeof(msg), "python: %s: %s\n", norm_path, ttos_strerror(fd));
        if (n > 0) {
            size_t len = (size_t)n >= sizeof(msg) ? sizeof(msg) - 1u : (size_t)n;
            mp_ttos_write_fd(TTOS_FD_STDERR, msg, len);
        }
        return 2;
    }

    char *src = (char *)malloc(TTOS_FILE_MAX + 1u);
    if (!src) {
        (void)ttos_close((int)fd);
        const char *msg = "python: out of memory reading script\n";
        mp_ttos_write_fd(TTOS_FD_STDERR, msg, strlen(msg));
        return 3;
    }

    size_t len = 0;
    int64_t read_err = TTOS_OK;
    for (;;) {
        if (len >= TTOS_FILE_MAX) {
            /* Check if there are still unread bytes beyond TTOS_FILE_MAX. */
            char probe = 0;
            int64_t pr = ttos_read((int)fd, &probe, 1);
            if (pr > 0) {
                read_err = TTOS_ERR_TOOBIG;
            } else if (pr < 0) {
                read_err = pr;
            }
            break;
        }
        int64_t r = ttos_read((int)fd, src + len, TTOS_FILE_MAX - len);
        if (r < 0) {
            read_err = r;
            break;
        }
        if (r == 0) {
            break;
        }
        len += (size_t)r;
    }
    (void)ttos_close((int)fd);

    if (read_err < 0) {
        free(src);
        char msg[384];
        int n = snprintf(msg, sizeof(msg), "python: %s: %s\n", norm_path, ttos_strerror(read_err));
        if (n > 0) {
            size_t mlen = (size_t)n >= sizeof(msg) ? sizeof(msg) - 1u : (size_t)n;
            mp_ttos_write_fd(TTOS_FD_STDERR, msg, mlen);
        }
        return 2;
    }
    src[len] = '\0';

    /* Populate sys.argv = [norm_path, argv[2], ...] and sys.path. */
    mp_obj_list_t *argv_list = MP_OBJ_TO_PTR(mp_sys_argv);
    argv_list->len = 0;
    mp_obj_list_append(mp_sys_argv, mp_obj_new_str(norm_path, strlen(norm_path)));
    for (int i = 2; i < argc; ++i) {
        mp_obj_list_append(mp_sys_argv, mp_obj_new_str(argv[i], strlen(argv[i])));
    }

    char dir[TTOS_PATH_MAX];
    dirname_of(norm_path, dir, sizeof(dir));
    setup_sys_path(dir);

    int exit_code = 0;
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        qstr src_name = qstr_from_str(norm_path);
        mp_lexer_t *lex = mp_lexer_new_from_str_len(src_name, src, len, 0);
        mp_parse_tree_t pt = mp_parse(lex, MP_PARSE_FILE_INPUT);
        mp_obj_t mod_fun = mp_compile(&pt, src_name, false);
        mp_call_function_0(mod_fun);
        nlr_pop();
    } else {
        exit_code = handle_uncaught_exception(MP_OBJ_FROM_PTR(nlr.ret_val), NULL);
    }

    free(src);
    return exit_code;
}

static int run_repl(void) {
    mp_obj_list_t *argv_list = MP_OBJ_TO_PTR(mp_sys_argv);
    argv_list->len = 0;
    mp_obj_list_append(mp_sys_argv, mp_obj_new_str("", 0));
    setup_sys_path("/home");

    mp_hal_stdout_tx_str("MicroPython 1.24.1 on TTOS 1.0 (Ctrl+D to exit)\n");

    vstr_t buf;
    vstr_init(&buf, 128);
    int exit_code = 0;

    for (;;) {
        vstr_reset(&buf);
        int rc = mp_hal_readline(&buf, ">>> ");
        if (rc == CHAR_CTRL_D) {
            break;
        }
        if (buf.len == 0) {
            continue;
        }

        while (mp_repl_continue_with_input(vstr_null_terminated_str(&buf))) {
            vstr_add_byte(&buf, '\n');
            size_t before = buf.len;
            int cont_rc = mp_hal_readline(&buf, "... ");
            if (cont_rc == CHAR_CTRL_D) {
                vstr_clear(&buf);
                return 0;
            }
            if (buf.len == before) {
                break;
            }
        }

        nlr_buf_t nlr;
        if (nlr_push(&nlr) == 0) {
            mp_lexer_t *lex = mp_lexer_new_from_str_len(MP_QSTR__lt_stdin_gt_, buf.buf, buf.len, 0);
            mp_parse_tree_t pt = mp_parse(lex, MP_PARSE_SINGLE_INPUT);
            mp_obj_t fn = mp_compile(&pt, MP_QSTR__lt_stdin_gt_, true);
            mp_call_function_0(fn);
            nlr_pop();
        } else {
            bool is_sysexit = false;
            int code = handle_uncaught_exception(MP_OBJ_FROM_PTR(nlr.ret_val), &is_sysexit);
            if (is_sysexit) {
                exit_code = code;
                break;
            }
        }
    }

    vstr_clear(&buf);
    return exit_code;
}

int main(int argc, char **argv) {
    mp_cstack_init_with_sp_here(MP_STACK_LIMIT_SIZE);

    void *heap = ttos_mmap_anon(MP_GC_HEAP_SIZE);
    if (!heap) {
        const char *msg = "python: failed to allocate 4 MiB GC heap\n";
        mp_ttos_write_fd(TTOS_FD_STDERR, msg, strlen(msg));
        return 3;
    }

    gc_init(heap, (char *)heap + MP_GC_HEAP_SIZE);
    mp_init();
    MP_STATE_PORT(ttui_win_head) = NULL;
    MP_STATE_PORT(ttui_pending_sysexit) = MP_OBJ_NULL;

    int exit_code = (argc >= 2) ? run_script(argc, argv) : run_repl();

    mp_ttui_cleanup_all();
    mp_deinit();
    fflush(NULL);
    return exit_code;
}
