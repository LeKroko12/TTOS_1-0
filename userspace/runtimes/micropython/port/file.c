/* TTOS 1.0 - MicroPython file I/O, import loader and sys stdfiles (spec rev 5 §7.7)
 *
 * Provides:
 *   - mp_import_stat() via ttos_stat
 *   - mp_lexer_new_from_file() via ttos_open/ttos_read/ttos_close
 *   - mp_builtin_open_obj (open(path, mode="r") for r/w/a/rb/wb/ab); upstream registers
 *     it as builtins.open and io.open (MICROPY_PY_IO = 1)
 *   - mp_sys_stdin_obj, mp_sys_stdout_obj, mp_sys_stderr_obj
 *
 * File objects and the std objects implement the stream protocol (mp_stream_p_t),
 * so json.load/json.dump, print(..., file=f) and the default print() path
 * (MP_PYTHON_PRINTER = sys.stdout) work on them.
 */

#include <stdlib.h>
#include <string.h>
#include "ttos.h"

#include "py/builtin.h"
#include "py/lexer.h"
#include "py/mperrno.h"
#include "py/mphal.h"
#include "py/obj.h"
#include "py/objlist.h"
#include "py/objstr.h"
#include "py/runtime.h"
#include "py/stream.h"

/* ---- import hooks ----------------------------------------------------------- */

mp_import_stat_t mp_import_stat(const char *path) {
    if (!path || path[0] == '\0') {
        return MP_IMPORT_STAT_NO_EXIST;
    }
    ttos_stat_t st;
    memset(&st, 0, sizeof(st));
    if (ttos_stat(path, &st) != TTOS_OK) {
        return MP_IMPORT_STAT_NO_EXIST;
    }
    if (st.type == TTOS_FT_DIR) {
        return MP_IMPORT_STAT_DIR;
    }
    if (st.type == TTOS_FT_FILE) {
        return MP_IMPORT_STAT_FILE;
    }
    return MP_IMPORT_STAT_NO_EXIST;
}

mp_lexer_t *mp_lexer_new_from_file(qstr filename) {
    const char *path = qstr_str(filename);
    int64_t fd = ttos_open(path, TTOS_O_READ);
    if (fd < 0) {
        mp_ttos_raise_oserror(fd);
    }

    size_t cap = 4096;
    size_t len = 0;
    char *buf = m_new(char, cap);

    for (;;) {
        if (len == cap) {
            if (cap >= TTOS_FILE_MAX) {
                (void)ttos_close((int)fd);
                m_del(char, buf, cap);
                mp_ttos_raise_oserror(TTOS_ERR_TOOBIG);
            }
            size_t ncap = cap * 2u;
            if (ncap > TTOS_FILE_MAX) {
                ncap = TTOS_FILE_MAX;
            }
            buf = m_renew(char, buf, cap, ncap);
            cap = ncap;
        }
        int64_t r = ttos_read((int)fd, buf + len, cap - len);
        if (r < 0) {
            (void)ttos_close((int)fd);
            m_del(char, buf, cap);
            mp_ttos_raise_oserror(r);
        }
        if (r == 0) {
            break;
        }
        len += (size_t)r;
    }
    (void)ttos_close((int)fd);

    return mp_lexer_new_from_str_len(filename, buf, len, cap);
}

/* ---- TTOS file object ------------------------------------------------------- */

typedef struct _ttos_file_obj_t {
    mp_obj_base_t base;
    int  fd;
    bool binary;
    bool readable;
    bool writable;
    bool closed;
} ttos_file_obj_t;

static void check_open(const ttos_file_obj_t *self) {
    if (self->closed) {
        mp_raise_ValueError(MP_ERROR_TEXT("I/O operation on closed file"));
    }
}

static mp_obj_t make_text_or_bytes(const char *data, size_t len, bool binary) {
    if (binary) {
        return mp_obj_new_bytes((const byte *)data, len);
    }
    return mp_obj_new_str(data, len);
}

static mp_obj_t ttos_file_read(size_t n_args, const mp_obj_t *args) {
    ttos_file_obj_t *self = MP_OBJ_TO_PTR(args[0]);
    check_open(self);
    if (!self->readable) {
        mp_raise_ValueError(MP_ERROR_TEXT("file not open for reading"));
    }

    mp_int_t want = -1;
    if (n_args >= 2 && args[1] != mp_const_none) {
        want = mp_obj_get_int(args[1]);
    }
    if (want == 0) {
        return make_text_or_bytes("", 0, self->binary);
    }

    size_t max_bytes = (want > 0) ? (size_t)want : (size_t)TTOS_FILE_MAX;
    size_t cap = (max_bytes < 512u) ? max_bytes : 512u;
    size_t len = 0;
    char *buf = m_new(char, cap);

    while (len < max_bytes) {
        if (len == cap) {
            size_t ncap = cap * 2u;
            if (ncap > max_bytes) {
                ncap = max_bytes;
            }
            buf = m_renew(char, buf, cap, ncap);
            cap = ncap;
        }
        size_t chunk = cap - len;
        if (chunk > max_bytes - len) {
            chunk = max_bytes - len;
        }
        int64_t r = ttos_read(self->fd, buf + len, chunk);
        if (r < 0) {
            m_del(char, buf, cap);
            mp_ttos_raise_oserror(r);
        }
        if (r == 0) {
            break;
        }
        len += (size_t)r;
    }

    mp_obj_t res = make_text_or_bytes(buf, len, self->binary);
    m_del(char, buf, cap);
    return res;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(ttos_file_read_obj, 1, 2, ttos_file_read);

static mp_obj_t ttos_file_readline_impl(ttos_file_obj_t *self) {
    check_open(self);
    if (!self->readable) {
        mp_raise_ValueError(MP_ERROR_TEXT("file not open for reading"));
    }

    vstr_t vstr;
    vstr_init(&vstr, 64);
    for (;;) {
        char c = 0;
        int64_t r = ttos_read(self->fd, &c, 1);
        if (r < 0) {
            vstr_clear(&vstr);
            mp_ttos_raise_oserror(r);
        }
        if (r == 0) {
            break;
        }
        vstr_add_byte(&vstr, (byte)c);
        if (c == '\n') {
            break;
        }
    }

    mp_obj_t res = make_text_or_bytes(vstr.buf, vstr.len, self->binary);
    vstr_clear(&vstr);
    return res;
}

static mp_obj_t ttos_file_readline(mp_obj_t self_in) {
    return ttos_file_readline_impl(MP_OBJ_TO_PTR(self_in));
}
static MP_DEFINE_CONST_FUN_OBJ_1(ttos_file_readline_obj, ttos_file_readline);

static mp_obj_t ttos_file_readlines(mp_obj_t self_in) {
    ttos_file_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_obj_t list = mp_obj_new_list(0, NULL);
    for (;;) {
        mp_obj_t line = ttos_file_readline_impl(self);
        size_t len = 0;
        (void)mp_obj_str_get_data(line, &len);
        if (len == 0) {
            break;
        }
        mp_obj_list_append(list, line);
    }
    return list;
}
static MP_DEFINE_CONST_FUN_OBJ_1(ttos_file_readlines_obj, ttos_file_readlines);

static mp_obj_t ttos_file_write(mp_obj_t self_in, mp_obj_t data_obj) {
    ttos_file_obj_t *self = MP_OBJ_TO_PTR(self_in);
    check_open(self);
    if (!self->writable) {
        mp_raise_ValueError(MP_ERROR_TEXT("file not open for writing"));
    }

    mp_buffer_info_t bufinfo;
    if (self->binary) {
        if (mp_obj_is_str(data_obj)) {
            mp_raise_TypeError(MP_ERROR_TEXT("a bytes-like object is required, not 'str'"));
        }
        mp_get_buffer_raise(data_obj, &bufinfo, MP_BUFFER_READ);
    } else {
        if (!mp_obj_is_str(data_obj)) {
            mp_raise_TypeError(MP_ERROR_TEXT("write() argument must be str"));
        }
        bufinfo.buf = (void *)mp_obj_str_get_data(data_obj, &bufinfo.len);
    }

    const char *p = (const char *)bufinfo.buf;
    size_t off = 0;
    while (off < bufinfo.len) {
        int64_t r = ttos_write(self->fd, p + off, bufinfo.len - off);
        if (r < 0) {
            mp_ttos_raise_oserror(r);
        }
        if (r == 0) {
            break;
        }
        off += (size_t)r;
    }
    return mp_obj_new_int_from_uint(off);
}
static MP_DEFINE_CONST_FUN_OBJ_2(ttos_file_write_obj, ttos_file_write);

static mp_obj_t ttos_file_close(mp_obj_t self_in) {
    ttos_file_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (!self->closed) {
        self->closed = true;
        int64_t rc = ttos_close(self->fd);
        self->fd = -1;
        if (rc < 0) {
            mp_ttos_raise_oserror(rc);
        }
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(ttos_file_close_obj, ttos_file_close);

static mp_obj_t ttos_file_enter(mp_obj_t self_in) {
    ttos_file_obj_t *self = MP_OBJ_TO_PTR(self_in);
    check_open(self);
    return self_in;
}
static MP_DEFINE_CONST_FUN_OBJ_1(ttos_file_enter_obj, ttos_file_enter);

static mp_obj_t ttos_file_exit(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    (void)ttos_file_close(args[0]);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(ttos_file_exit_obj, 1, 4, ttos_file_exit);

static mp_obj_t ttos_file_del(mp_obj_t self_in) {
    ttos_file_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (!self->closed && self->fd >= 3) {
        self->closed = true;
        (void)ttos_close(self->fd);
        self->fd = -1;
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(ttos_file_del_obj, ttos_file_del);

static mp_obj_t ttos_file_iternext(mp_obj_t self_in) {
    ttos_file_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_obj_t line = ttos_file_readline_impl(self);
    size_t len = 0;
    (void)mp_obj_str_get_data(line, &len);
    if (len == 0) {
        return MP_OBJ_STOP_ITERATION;
    }
    return line;
}

/* ---- stream protocol of file objects ----------------------------------------- */

static mp_uint_t ttos_file_stream_read(mp_obj_t self_in, void *buf, mp_uint_t size, int *errcode) {
    ttos_file_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->closed || !self->readable) {
        *errcode = MP_EBADF;
        return MP_STREAM_ERROR;
    }
    if (size == 0) {
        return 0;
    }
    int64_t r = ttos_read(self->fd, buf, (size_t)size);
    if (r < 0) {
        mp_ttos_raise_oserror(r);
    }
    return (mp_uint_t)r;
}

static mp_uint_t ttos_file_stream_write(mp_obj_t self_in, const void *buf, mp_uint_t size, int *errcode) {
    ttos_file_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->closed || !self->writable) {
        *errcode = MP_EBADF;
        return MP_STREAM_ERROR;
    }
    if (size == 0) {
        return 0;
    }
    int64_t r = ttos_write(self->fd, buf, (size_t)size);
    if (r < 0) {
        mp_ttos_raise_oserror(r);
    }
    return (mp_uint_t)r;
}

static mp_uint_t ttos_file_stream_ioctl(mp_obj_t self_in, mp_uint_t request, uintptr_t arg, int *errcode) {
    (void)arg;
    ttos_file_obj_t *self = MP_OBJ_TO_PTR(self_in);
    switch (request) {
        case MP_STREAM_CLOSE:
            (void)ttos_file_close(self_in);
            return 0;
        case MP_STREAM_FLUSH:
            /* Writes go straight into the kernel buffer of the fd (written back on close). */
            if (self->closed) {
                *errcode = MP_EBADF;
                return MP_STREAM_ERROR;
            }
            return 0;
        default:
            *errcode = MP_EINVAL;
            return MP_STREAM_ERROR;
    }
}

static const mp_stream_p_t ttos_textfile_stream_p = {
    .read = ttos_file_stream_read,
    .write = ttos_file_stream_write,
    .ioctl = ttos_file_stream_ioctl,
    .is_text = true,
};

static const mp_stream_p_t ttos_binfile_stream_p = {
    .read = ttos_file_stream_read,
    .write = ttos_file_stream_write,
    .ioctl = ttos_file_stream_ioctl,
    .is_text = false,
};

static mp_obj_t ttos_file_flush(mp_obj_t self_in) {
    ttos_file_obj_t *self = MP_OBJ_TO_PTR(self_in);
    check_open(self);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(ttos_file_flush_obj, ttos_file_flush);

static const mp_rom_map_elem_t ttos_file_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_read),      MP_ROM_PTR(&ttos_file_read_obj) },
    { MP_ROM_QSTR(MP_QSTR_readline),  MP_ROM_PTR(&ttos_file_readline_obj) },
    { MP_ROM_QSTR(MP_QSTR_readlines), MP_ROM_PTR(&ttos_file_readlines_obj) },
    { MP_ROM_QSTR(MP_QSTR_write),     MP_ROM_PTR(&ttos_file_write_obj) },
    { MP_ROM_QSTR(MP_QSTR_close),     MP_ROM_PTR(&ttos_file_close_obj) },
    { MP_ROM_QSTR(MP_QSTR_flush),     MP_ROM_PTR(&ttos_file_flush_obj) },
    { MP_ROM_QSTR(MP_QSTR___enter__), MP_ROM_PTR(&ttos_file_enter_obj) },
    { MP_ROM_QSTR(MP_QSTR___exit__),  MP_ROM_PTR(&ttos_file_exit_obj) },
    { MP_ROM_QSTR(MP_QSTR___del__),   MP_ROM_PTR(&ttos_file_del_obj) },
};
static MP_DEFINE_CONST_DICT(ttos_file_locals_dict, ttos_file_locals_table);

/* Text mode files (r, w, a): str I/O, is_text = 1. */
static MP_DEFINE_CONST_OBJ_TYPE(
    ttos_file_type,
    MP_QSTR_TextIOWrapper,
    MP_TYPE_FLAG_ITER_IS_ITERNEXT,
    iter, ttos_file_iternext,
    protocol, &ttos_textfile_stream_p,
    locals_dict, &ttos_file_locals_dict
);

/* Binary mode files (rb, wb, ab): bytes I/O, is_text = 0. Same methods. */
static MP_DEFINE_CONST_OBJ_TYPE(
    ttos_bfile_type,
    MP_QSTR_FileIO,
    MP_TYPE_FLAG_ITER_IS_ITERNEXT,
    iter, ttos_file_iternext,
    protocol, &ttos_binfile_stream_p,
    locals_dict, &ttos_file_locals_dict
);

mp_obj_t mp_builtin_open(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_file, ARG_mode };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_file, MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_mode, MP_ARG_OBJ,                   { .u_rom_obj = MP_ROM_QSTR(MP_QSTR_r) } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    const char *path = mp_obj_str_get_str(args[ARG_file].u_obj);
    const char *mode = mp_obj_str_get_str(args[ARG_mode].u_obj);

    uint32_t flags = 0;
    bool binary = false;
    bool readable = false;
    bool writable = false;

    if (strcmp(mode, "r") == 0 || strcmp(mode, "rt") == 0) {
        flags = TTOS_O_READ;
        readable = true;
    } else if (strcmp(mode, "rb") == 0) {
        flags = TTOS_O_READ;
        readable = true;
        binary = true;
    } else if (strcmp(mode, "w") == 0 || strcmp(mode, "wt") == 0) {
        flags = TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_TRUNC;
        writable = true;
    } else if (strcmp(mode, "wb") == 0) {
        flags = TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_TRUNC;
        writable = true;
        binary = true;
    } else if (strcmp(mode, "a") == 0 || strcmp(mode, "at") == 0) {
        flags = TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_APPEND;
        writable = true;
    } else if (strcmp(mode, "ab") == 0) {
        flags = TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_APPEND;
        writable = true;
        binary = true;
    } else {
        mp_raise_ValueError(MP_ERROR_TEXT("unsupported open mode"));
    }

    int64_t fd = ttos_open(path, flags);
    if (fd < 0) {
        mp_ttos_raise_oserror(fd);
    }

    ttos_file_obj_t *self = mp_obj_malloc_with_finaliser(ttos_file_obj_t,
                                                         binary ? &ttos_bfile_type : &ttos_file_type);
    self->fd = (int)fd;
    self->binary = binary;
    self->readable = readable;
    self->writable = writable;
    self->closed = false;
    return MP_OBJ_FROM_PTR(self);
}
MP_DEFINE_CONST_FUN_OBJ_KW(mp_builtin_open_obj, 1, mp_builtin_open);

/* ---- sys.stdin / sys.stdout / sys.stderr (spec §7.7) ------------------------ */

typedef struct _ttos_stdfile_obj_t {
    mp_obj_base_t base;
    int fd;
} ttos_stdfile_obj_t;

static mp_obj_t stdfile_write(mp_obj_t self_in, mp_obj_t data_obj) {
    const ttos_stdfile_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->fd != TTOS_FD_STDOUT && self->fd != TTOS_FD_STDERR) {
        mp_raise_ValueError(MP_ERROR_TEXT("stream not writable"));
    }
    size_t len = 0;
    const char *str = mp_obj_str_get_data(data_obj, &len);
    mp_ttos_write_fd(self->fd, str, len);
    return mp_obj_new_int_from_uint(len);
}
static MP_DEFINE_CONST_FUN_OBJ_2(stdfile_write_obj, stdfile_write);

static mp_obj_t stdfile_readline(mp_obj_t self_in) {
    const ttos_stdfile_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->fd != TTOS_FD_STDIN) {
        mp_raise_ValueError(MP_ERROR_TEXT("stream not readable"));
    }
    char buf[1024];
    int64_t r = ttos_readline(buf, sizeof(buf) - 1u);
    if (r <= 0) {
        return mp_obj_new_str("", 0);
    }
    buf[r] = '\n';
    return mp_obj_new_str(buf, (size_t)r + 1u);
}
static MP_DEFINE_CONST_FUN_OBJ_1(stdfile_readline_obj, stdfile_readline);

static mp_obj_t stdfile_flush(mp_obj_t self_in) {
    (void)self_in;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(stdfile_flush_obj, stdfile_flush);

static mp_uint_t stdfile_stream_read(mp_obj_t self_in, void *buf, mp_uint_t size, int *errcode) {
    const ttos_stdfile_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->fd != TTOS_FD_STDIN) {
        *errcode = MP_EBADF;
        return MP_STREAM_ERROR;
    }
    if (size == 0) {
        return 0;
    }
    int64_t r = ttos_read(TTOS_FD_STDIN, buf, (size_t)size);
    if (r < 0) {
        mp_ttos_raise_oserror(r);
    }
    return (mp_uint_t)r;
}

static mp_uint_t stdfile_stream_write(mp_obj_t self_in, const void *buf, mp_uint_t size, int *errcode) {
    const ttos_stdfile_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->fd != TTOS_FD_STDOUT && self->fd != TTOS_FD_STDERR) {
        *errcode = MP_EBADF;
        return MP_STREAM_ERROR;
    }
    mp_ttos_write_fd(self->fd, (const char *)buf, (size_t)size);
    return size;
}

static mp_uint_t stdfile_stream_ioctl(mp_obj_t self_in, mp_uint_t request, uintptr_t arg, int *errcode) {
    (void)self_in;
    (void)arg;
    switch (request) {
        case MP_STREAM_FLUSH:
        case MP_STREAM_CLOSE:
            /* Std streams are unbuffered and stay open for the whole process. */
            return 0;
        default:
            *errcode = MP_EINVAL;
            return MP_STREAM_ERROR;
    }
}

static const mp_stream_p_t ttos_stdfile_stream_p = {
    .read = stdfile_stream_read,
    .write = stdfile_stream_write,
    .ioctl = stdfile_stream_ioctl,
    .is_text = true,
};

static const mp_rom_map_elem_t ttos_stdfile_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_write),    MP_ROM_PTR(&stdfile_write_obj) },
    { MP_ROM_QSTR(MP_QSTR_read),     MP_ROM_PTR(&mp_stream_read_obj) },
    { MP_ROM_QSTR(MP_QSTR_readline), MP_ROM_PTR(&stdfile_readline_obj) },
    { MP_ROM_QSTR(MP_QSTR_flush),    MP_ROM_PTR(&stdfile_flush_obj) },
};
static MP_DEFINE_CONST_DICT(ttos_stdfile_locals_dict, ttos_stdfile_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(
    ttos_stdfile_type,
    MP_QSTR_StdFile,
    MP_TYPE_FLAG_NONE,
    protocol, &ttos_stdfile_stream_p,
    locals_dict, &ttos_stdfile_locals_dict
);

const ttos_stdfile_obj_t mp_sys_stdin_obj  = { { &ttos_stdfile_type }, TTOS_FD_STDIN };
const ttos_stdfile_obj_t mp_sys_stdout_obj = { { &ttos_stdfile_type }, TTOS_FD_STDOUT };
const ttos_stdfile_obj_t mp_sys_stderr_obj = { { &ttos_stdfile_type }, TTOS_FD_STDERR };
