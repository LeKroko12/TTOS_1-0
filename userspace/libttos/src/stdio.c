/* TTOS 1.0 - libttos stdio streams (spec rev 5 §10.3, §10.5, §10.7)
 *
 * stdin : fd 0, read only, BUFSIZ-byte read buffer (stdout is flushed before
 *         every blocking read).
 * stdout: fd 1, BUFSIZ-byte line buffer (flushed on '\n', when full, by
 *         fflush, exit(), ttos_exit() and before reads from fd 0).
 * stderr: fd 2, unbuffered.
 * File streams: the whole file content (<= TTOS_FILE_MAX) lives in a user
 * buffer. The kernel fd is only open inside fopen() and fflush(), so a
 * stream never needs a seek syscall and at most one kernel fd is in use.
 * A stream sees the snapshot taken at fopen(); fflush() rewrites the file.
 *
 * No allocation happens before main(): the three standard streams and the
 * table of file streams are static. Memory is only allocated by fopen().
 */

#include "ttos.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libc_internal.h"

/* ---- stream objects --------------------------------------------------------- */

#define KIND_IN   1u   /* stdin                    */
#define KIND_OUT  2u   /* stdout / stderr          */
#define KIND_FILE 3u   /* stream created by fopen  */

#define MODE_READ   0x1u
#define MODE_WRITE  0x2u
#define MODE_APPEND 0x4u

#define FILE_CHUNK  4096u

struct ttos_libc_file {
    uint8_t kind;
    uint8_t mode;      /* MODE_* */
    uint8_t buffered;  /* stdout only */
    uint8_t eof;
    uint8_t err;
    uint8_t dirty;     /* file content differs from the disk copy */
    int     fd;        /* standard streams only */
    int     ungot;     /* pushed-back character or -1 */
    size_t  pos;       /* stdout: fill level, stdin: read index, file: position */
    size_t  len;       /* stdin: valid bytes, file: content size */
    size_t  cap;       /* file: capacity of data */
    char*   data;      /* file: content */
    char    buf[BUFSIZ];
    char    path[TTOS_PATH_MAX];
};

static struct ttos_libc_file g_stdin_file = {
    .kind = KIND_IN, .mode = MODE_READ, .fd = TTOS_FD_STDIN, .ungot = -1,
};
static struct ttos_libc_file g_stdout_file = {
    .kind = KIND_OUT, .mode = MODE_WRITE, .buffered = 1, .fd = TTOS_FD_STDOUT, .ungot = -1,
};
static struct ttos_libc_file g_stderr_file = {
    .kind = KIND_OUT, .mode = MODE_WRITE, .buffered = 0, .fd = TTOS_FD_STDERR, .ungot = -1,
};

FILE* stdin  = &g_stdin_file;
FILE* stdout = &g_stdout_file;
FILE* stderr = &g_stderr_file;

static FILE* g_open_files[FOPEN_MAX];

static int stream_valid(const FILE* f) {
    if (!f) {
        return 0;
    }
    if (f == &g_stdin_file || f == &g_stdout_file || f == &g_stderr_file) {
        return 1;
    }
    for (size_t i = 0; i < FOPEN_MAX; ++i) {
        if (g_open_files[i] == f) {
            return 1;
        }
    }
    return 0;
}

static void fail_badf(FILE* f) {
    if (f) {
        f->err = 1;
    }
    errno = EBADF;
}

/* ---- standard output streams ------------------------------------------------ */

static int fd_write_all(int fd, const char* data, size_t len) {
    size_t off = 0;
    while (off < len) {
        int64_t r = ttos_write(fd, data + off, len - off);
        if (r < 0) {
            __ttos_set_errno(r);
            return -1;
        }
        if (r == 0) {
            errno = EIO;
            return -1;
        }
        off += (size_t)r;
    }
    return 0;
}

static int out_flush(FILE* f) {
    if (!f->buffered || f->pos == 0) {
        return 0;
    }
    size_t n = f->pos;
    f->pos = 0;
    if (fd_write_all(f->fd, f->buf, n) < 0) {
        f->err = 1;
        return -1;
    }
    return 0;
}

void __ttos_stdio_flush(void) {
    (void)out_flush(&g_stdout_file);
}

static size_t out_write(FILE* f, const char* data, size_t len) {
    if (!f->buffered) {
        if (fd_write_all(f->fd, data, len) < 0) {
            f->err = 1;
            return 0;
        }
        return len;
    }
    int failed = 0;
    for (size_t i = 0; i < len; ++i) {
        f->buf[f->pos++] = data[i];
        if (data[i] == '\n' || f->pos >= sizeof(f->buf)) {
            if (out_flush(f) < 0) {
                failed = 1;
            }
        }
    }
    return failed ? 0 : len;
}

/* ---- file streams: buffer & disk -------------------------------------------- */

static int file_reserve(FILE* f, size_t need) {
    if (need <= f->cap) {
        return 0;
    }
    if (need > TTOS_FILE_MAX) {
        errno = EFBIG;
        return -1;
    }
    size_t ncap = f->cap ? f->cap : BUFSIZ;
    while (ncap < need) {
        ncap *= 2u;
    }
    if (ncap > TTOS_FILE_MAX) {
        ncap = TTOS_FILE_MAX;
    }
    char* nd = (char*)realloc(f->data, ncap);
    if (!nd) {
        errno = ENOMEM;
        return -1;
    }
    f->data = nd;
    f->cap = ncap;
    return 0;
}

/* Reads the whole file behind fd into f->data. 0 or -1 with errno. */
static int file_load(FILE* f, int fd) {
    for (;;) {
        if (f->len == TTOS_FILE_MAX) {
            char probe = 0;
            int64_t r = ttos_read(fd, &probe, 1);
            if (r < 0) {
                __ttos_set_errno(r);
                return -1;
            }
            if (r > 0) {
                errno = EFBIG;
                return -1;
            }
            return 0;
        }
        size_t want = f->len + FILE_CHUNK;
        if (want > TTOS_FILE_MAX) {
            want = TTOS_FILE_MAX;
        }
        if (file_reserve(f, want) < 0) {
            return -1;
        }
        int64_t r = ttos_read(fd, f->data + f->len, f->cap - f->len);
        if (r < 0) {
            __ttos_set_errno(r);
            return -1;
        }
        if (r == 0) {
            return 0;
        }
        f->len += (size_t)r;
    }
}

/* Rewrites the file from the buffer if it is dirty. 0 or EOF with errno. */
static int file_flush(FILE* f) {
    if (!f->dirty) {
        return 0;
    }
    int64_t fd = ttos_open(f->path, TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_TRUNC);
    if (fd < 0) {
        __ttos_set_errno(fd);
        f->err = 1;
        return EOF;
    }
    size_t off = 0;
    while (off < f->len) {
        int64_t r = ttos_write((int)fd, f->data + off, f->len - off);
        if (r <= 0) {
            if (r < 0) {
                __ttos_set_errno(r);
            } else {
                errno = EIO;
            }
            (void)ttos_close((int)fd);
            f->err = 1;
            return EOF;
        }
        off += (size_t)r;
    }
    int64_t rc = ttos_close((int)fd);
    if (rc < 0) {
        __ttos_set_errno(rc);
        f->err = 1;
        return EOF;
    }
    f->dirty = 0;
    return 0;
}

static size_t file_write(FILE* f, const char* data, size_t len) {
    if (f->ungot >= 0) {
        if (f->pos > 0) {
            --f->pos;
        }
        f->ungot = -1;
    }
    if (f->mode & MODE_APPEND) {
        f->pos = f->len;
    }
    size_t room = TTOS_FILE_MAX - f->pos;
    size_t n = len < room ? len : room;
    if (n > 0) {
        if (file_reserve(f, f->pos + n) < 0) {
            f->err = 1;
            return 0;
        }
        memcpy(f->data + f->pos, data, n);
        f->pos += n;
        if (f->pos > f->len) {
            f->len = f->pos;
        }
        f->dirty = 1;
    }
    if (n < len) {
        f->err = 1;
        errno = EFBIG;
    }
    return n;
}

/* ---- generic stream I/O ----------------------------------------------------- */

int __ttos_file_writable(FILE* f) {
    if (!stream_valid(f)) {
        errno = EBADF;
        return 0;
    }
    if (!(f->mode & MODE_WRITE)) {
        fail_badf(f);
        return 0;
    }
    return 1;
}

size_t __ttos_file_write(FILE* f, const char* data, size_t len) {
    if (len == 0) {
        return 0;
    }
    if (f->kind == KIND_OUT) {
        return out_write(f, data, len);
    }
    return file_write(f, data, len);
}

/* Refills the stdin buffer. 1 = data available, 0 = EOF, -1 = error. */
static int stdin_fill(FILE* f) {
    __ttos_stdio_flush();
    int64_t r = ttos_read(f->fd, f->buf, sizeof(f->buf));
    if (r < 0) {
        __ttos_set_errno(r);
        f->err = 1;
        return -1;
    }
    if (r == 0) {
        f->eof = 1;
        return 0;
    }
    f->pos = 0;
    f->len = (size_t)r;
    return 1;
}

/* Reads up to n bytes. Sets the EOF / error flags. */
static size_t stream_read(FILE* f, char* dst, size_t n) {
    if (!stream_valid(f)) {
        errno = EBADF;
        return 0;
    }
    if (!(f->mode & MODE_READ)) {
        fail_badf(f);
        return 0;
    }
    size_t got = 0;
    if (n > 0 && f->ungot >= 0) {
        dst[got++] = (char)f->ungot;
        f->ungot = -1;
    }
    if (f->kind == KIND_IN) {
        while (got < n) {
            if (f->pos >= f->len) {
                if (stdin_fill(f) <= 0) {
                    break;
                }
            }
            size_t avail = f->len - f->pos;
            size_t take = (n - got) < avail ? (n - got) : avail;
            memcpy(dst + got, f->buf + f->pos, take);
            f->pos += take;
            got += take;
        }
        return got;
    }
    size_t avail = f->pos < f->len ? f->len - f->pos : 0;
    size_t take = (n - got) < avail ? (n - got) : avail;
    if (take > 0) {
        memcpy(dst + got, f->data + f->pos, take);
        f->pos += take;
        got += take;
    }
    if (got < n) {
        f->eof = 1;
    }
    return got;
}

/* ---- fopen / fclose --------------------------------------------------------- */

/* Parses r w a r+ w+ a+ with an optional 'b' anywhere after the first letter. */
static int parse_mode(const char* mode, uint8_t* out_mode) {
    uint8_t m;
    switch (mode[0]) {
        case 'r': m = MODE_READ; break;
        case 'w': m = MODE_WRITE; break;
        case 'a': m = MODE_WRITE | MODE_APPEND; break;
        default:  return -1;
    }
    int plus = 0;
    int bin = 0;
    for (const char* p = mode + 1; *p != '\0'; ++p) {
        if (*p == '+' && !plus) {
            plus = 1;
        } else if (*p == 'b' && !bin) {
            bin = 1;
        } else {
            return -1;
        }
    }
    if (plus) {
        m |= MODE_READ | MODE_WRITE;
    }
    *out_mode = m;
    return 0;
}

FILE* fopen(const char* path, const char* mode) {
    if (!path || !mode) {
        errno = EINVAL;
        return NULL;
    }
    uint8_t m = 0;
    if (parse_mode(mode, &m) < 0) {
        errno = EINVAL;
        return NULL;
    }
    size_t plen = strlen(path);
    if (plen >= TTOS_PATH_MAX) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    size_t slot = FOPEN_MAX;
    for (size_t i = 0; i < FOPEN_MAX; ++i) {
        if (!g_open_files[i]) {
            slot = i;
            break;
        }
    }
    if (slot == FOPEN_MAX) {
        errno = EMFILE;
        return NULL;
    }

    FILE* f = (FILE*)malloc(sizeof(*f));
    if (!f) {
        errno = ENOMEM;
        return NULL;
    }
    memset(f, 0, sizeof(*f));
    f->kind = KIND_FILE;
    f->mode = m;
    f->fd = -1;
    f->ungot = -1;
    memcpy(f->path, path, plen + 1u);

    int truncate = (mode[0] == 'w');
    uint32_t oflags;
    if (truncate) {
        oflags = TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_TRUNC;
    } else if (mode[0] == 'a') {
        oflags = TTOS_O_READ | TTOS_O_WRITE | TTOS_O_CREATE;
    } else {
        oflags = (m & MODE_WRITE) ? (TTOS_O_READ | TTOS_O_WRITE) : TTOS_O_READ;
    }

    int64_t fd = ttos_open(path, oflags);
    if (fd < 0) {
        __ttos_set_errno(fd);
        free(f);
        return NULL;
    }
    if (!truncate && file_load(f, (int)fd) < 0) {
        int saved = errno;
        (void)ttos_close((int)fd);
        free(f->data);
        free(f);
        errno = saved;
        return NULL;
    }
    int64_t rc = ttos_close((int)fd);
    if (rc < 0) {
        __ttos_set_errno(rc);
        free(f->data);
        free(f);
        return NULL;
    }

    /* "a" starts at the end, "a+" reads from the start (writes always append). */
    f->pos = (mode[0] == 'a' && !(m & MODE_READ)) ? f->len : 0;
    g_open_files[slot] = f;
    return f;
}

int fclose(FILE* f) {
    if (!stream_valid(f)) {
        errno = EBADF;
        return EOF;
    }
    if (f->kind != KIND_FILE) {
        /* Standard streams stay usable; closing them only flushes. */
        if (f->kind == KIND_OUT) {
            return out_flush(f) < 0 ? EOF : 0;
        }
        return 0;
    }
    int rc = file_flush(f);
    for (size_t i = 0; i < FOPEN_MAX; ++i) {
        if (g_open_files[i] == f) {
            g_open_files[i] = NULL;
        }
    }
    free(f->data);
    free(f);
    return rc;
}

/* ---- flushing --------------------------------------------------------------- */

int __ttos_stdio_flush_all(void) {
    int rc = 0;
    if (out_flush(&g_stdout_file) < 0) {
        rc = EOF;
    }
    for (size_t i = 0; i < FOPEN_MAX; ++i) {
        FILE* f = g_open_files[i];
        if (f && file_flush(f) != 0) {
            rc = EOF;
        }
    }
    return rc;
}

int fflush(FILE* f) {
    if (f == NULL) {
        return __ttos_stdio_flush_all();
    }
    if (!stream_valid(f)) {
        errno = EBADF;
        return EOF;
    }
    switch (f->kind) {
        case KIND_OUT:  return out_flush(f) < 0 ? EOF : 0;
        case KIND_FILE: return file_flush(f);
        default:        return 0;
    }
}

/* ---- input ------------------------------------------------------------------ */

size_t fread(void* data, size_t size, size_t count, FILE* f) {
    if (!data || size == 0 || count == 0) {
        return 0;
    }
    if (count > SIZE_MAX / size) {
        errno = EINVAL;
        return 0;
    }
    size_t got = stream_read(f, (char*)data, size * count);
    return got / size;
}

int fgetc(FILE* f) {
    unsigned char c = 0;
    if (stream_read(f, (char*)&c, 1) != 1) {
        return EOF;
    }
    return (int)c;
}

int getc(FILE* f) {
    return fgetc(f);
}

int getchar(void) {
    return fgetc(stdin);
}

char* fgets(char* buf, int cap, FILE* f) {
    if (!buf || cap <= 0) {
        errno = EINVAL;
        return NULL;
    }
    if (!stream_valid(f)) {
        errno = EBADF;
        return NULL;
    }
    int had_error = f->err;
    int i = 0;
    while (i < cap - 1) {
        int c = fgetc(f);
        if (c == EOF) {
            break;
        }
        buf[i++] = (char)c;
        if (c == '\n') {
            break;
        }
    }
    if (f->err && !had_error) {
        return NULL;   /* read error: contents indeterminate */
    }
    if (i == 0 && cap > 1) {
        return NULL;   /* end of file before any character */
    }
    buf[i] = '\0';
    return buf;
}

int ungetc(int c, FILE* f) {
    if (c == EOF || !stream_valid(f) || !(f->mode & MODE_READ) || f->ungot >= 0) {
        return EOF;
    }
    f->ungot = (int)(unsigned char)c;
    f->eof = 0;
    return f->ungot;
}

/* ---- positioning ------------------------------------------------------------ */

static long file_tell(const FILE* f) {
    size_t p = f->pos;
    if (f->ungot >= 0 && p > 0) {
        --p;
    }
    return (long)p;
}

int fseek(FILE* f, long offset, int whence) {
    if (!stream_valid(f) || f->kind != KIND_FILE) {
        errno = EBADF;
        return -1;
    }
    long base;
    switch (whence) {
        case SEEK_SET: base = 0; break;
        case SEEK_CUR: base = file_tell(f); break;
        case SEEK_END: base = (long)f->len; break;
        default:
            errno = EINVAL;
            return -1;
    }
    if (offset > 0 && offset > (long)TTOS_FILE_MAX) {
        errno = EINVAL;
        return -1;
    }
    if (offset < 0 && offset < -(long)TTOS_FILE_MAX) {
        errno = EINVAL;
        return -1;
    }
    long target = base + offset;
    if (target < 0 || (size_t)target > f->len) {
        errno = EINVAL;
        return -1;
    }
    f->pos = (size_t)target;
    f->eof = 0;
    f->ungot = -1;
    return 0;
}

long ftell(FILE* f) {
    if (!stream_valid(f) || f->kind != KIND_FILE) {
        errno = EBADF;
        return -1L;
    }
    return file_tell(f);
}

void rewind(FILE* f) {
    if (!stream_valid(f)) {
        return;
    }
    if (f->kind == KIND_FILE) {
        f->pos = 0;
        f->ungot = -1;
    }
    f->eof = 0;
    f->err = 0;
}

int feof(FILE* f) {
    return stream_valid(f) ? (int)f->eof : 0;
}

int ferror(FILE* f) {
    return stream_valid(f) ? (int)f->err : 0;
}

void clearerr(FILE* f) {
    if (stream_valid(f)) {
        f->eof = 0;
        f->err = 0;
    }
}

/* ---- output ----------------------------------------------------------------- */

int fputs(const char* str, FILE* f) {
    if (!__ttos_file_writable(f)) {
        return EOF;
    }
    if (!str) {
        str = "(null)";
    }
    size_t len = strlen(str);
    if (__ttos_file_write(f, str, len) != len) {
        return EOF;
    }
    return 0;
}

int puts(const char* str) {
    if (!str) {
        str = "(null)";
    }
    size_t len = strlen(str);
    if (__ttos_file_write(stdout, str, len) != len || __ttos_file_write(stdout, "\n", 1) != 1) {
        return EOF;
    }
    return len + 1u > 0x7FFFFFFFu ? 0x7FFFFFFF : (int)(len + 1u);
}

int fputc(int c, FILE* f) {
    if (!__ttos_file_writable(f)) {
        return EOF;
    }
    char ch = (char)c;
    if (__ttos_file_write(f, &ch, 1) != 1) {
        return EOF;
    }
    return (int)(unsigned char)ch;
}

int putc(int c, FILE* f) {
    return fputc(c, f);
}

int putchar(int c) {
    return fputc(c, stdout);
}

size_t fwrite(const void* data, size_t size, size_t count, FILE* f) {
    if (!data || size == 0 || count == 0) {
        return 0;
    }
    if (count > SIZE_MAX / size) {
        errno = EINVAL;
        return 0;
    }
    if (!__ttos_file_writable(f)) {
        return 0;
    }
    size_t n = __ttos_file_write(f, (const char*)data, size * count);
    return n / size;
}

/* ---- files by name ---------------------------------------------------------- */

int remove(const char* path) {
    if (!path) {
        errno = EINVAL;
        return -1;
    }
    int64_t r = ttos_unlink(path);
    if (r < 0) {
        __ttos_set_errno(r);
        return -1;
    }
    return 0;
}

int rename(const char* from, const char* to) {
    if (!from || !to) {
        errno = EINVAL;
        return -1;
    }
    int64_t r = ttos_rename(from, to);
    if (r < 0) {
        __ttos_set_errno(r);
        return -1;
    }
    return 0;
}

void perror(const char* s) {
    const char* msg = strerror(errno);
    char line[TTOS_PATH_MAX + 128];
    int n;
    if (s && s[0] != '\0') {
        n = snprintf(line, sizeof(line), "%s: %s\n", s, msg);
    } else {
        n = snprintf(line, sizeof(line), "%s\n", msg);
    }
    if (n <= 0) {
        return;
    }
    size_t len = (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1u;
    (void)__ttos_file_write(stderr, line, len);
}
