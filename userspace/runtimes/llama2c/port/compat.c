/*
 * TTOS 1.0 - llama2.c port: POSIX shims for upstream/run.c (spec rev 8 §7.18)
 *
 *   llm_sscanf : exactly the format "<0x%02hhX>" used by decode()
 *   open/close : remember up to 8 paths (fd >= 3), no file is opened
 *   mmap       : mmap(NULL, n, PROT_READ, MAP_PRIVATE, fd, 0) -> ttos_map_file
 *   munmap     : MAP_FILE mappings live until the process exits -> 0
 *
 * The engine itself (llm_engine.c) calls ttos_map_file directly; these shims
 * only make the unused upstream loaders link and behave sanely.
 */

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ttos.h"
#include "llm_compat.h"
#include "compat/fcntl.h"
#include "compat/unistd.h"
#include "compat/sys/mman.h"

#define LLM_FD_MAX   8
#define LLM_FD_FIRST 3

static const char LLM_HEX_FORMAT[] = "<0x%02hhX>";

static int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

int llm_sscanf(const char* s, const char* fmt, ...) {
    if (s == NULL || fmt == NULL || strcmp(fmt, LLM_HEX_FORMAT) != 0) {
        return 0;
    }
    if (s[0] != '<' || s[1] != '0' || s[2] != 'x') {
        return 0;
    }
    const int hi = hex_value(s[3]);
    const int lo = (hi < 0) ? -1 : hex_value(s[4]);
    if (hi < 0 || lo < 0 || s[5] != '>') {
        return 0;
    }
    va_list ap;
    va_start(ap, fmt);
    unsigned char* out = va_arg(ap, unsigned char*);
    va_end(ap);
    if (out == NULL) {
        return 0;
    }
    *out = (unsigned char)((hi << 4) | lo);
    return 1;
}

/* ---- open / close / mmap ------------------------------------------------------ */

typedef struct {
    int  used;
    char path[TTOS_PATH_MAX];
} llm_fd_entry_t;

static llm_fd_entry_t g_fds[LLM_FD_MAX];

int open(const char* path, int flags, ...) {
    if (path == NULL || flags != O_RDONLY) {
        return -1;
    }
    const size_t len = strlen(path);
    if (len == 0 || len >= TTOS_PATH_MAX) {
        return -1;
    }
    ttos_stat_t st;
    if (ttos_stat(path, &st) < 0 || st.type == TTOS_FT_DIR) {
        return -1;
    }
    for (int i = 0; i < LLM_FD_MAX; ++i) {
        if (!g_fds[i].used) {
            g_fds[i].used = 1;
            memcpy(g_fds[i].path, path, len + 1);
            return LLM_FD_FIRST + i;
        }
    }
    return -1;
}

static llm_fd_entry_t* fd_entry(int fd) {
    if (fd < LLM_FD_FIRST || fd >= LLM_FD_FIRST + LLM_FD_MAX) {
        return NULL;
    }
    llm_fd_entry_t* e = &g_fds[fd - LLM_FD_FIRST];
    return e->used ? e : NULL;
}

int close(int fd) {
    llm_fd_entry_t* e = fd_entry(fd);
    if (e == NULL) {
        return -1;
    }
    memset(e, 0, sizeof(*e));
    return 0;
}

void* mmap(void* addr, size_t len, int prot, int flags, int fd, long offset) {
    llm_fd_entry_t* e = fd_entry(fd);
    if (addr != NULL || len == 0 || prot != PROT_READ || flags != MAP_PRIVATE || offset != 0 ||
        e == NULL) {
        return MAP_FAILED;
    }
    const void* data = NULL;
    uint64_t size = 0;
    if (ttos_map_file(e->path, &data, &size) != 0 || data == NULL || (uint64_t)len > size) {
        return MAP_FAILED;
    }
    return (void*)(uintptr_t)data;
}

int munmap(void* addr, size_t len) {
    (void)addr;
    (void)len;
    return 0;
}
