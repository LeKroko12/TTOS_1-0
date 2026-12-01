/* TTOS 1.0 - libttos boot-module file mapping (spec rev 8 §4.8, §10.10)
 *
 * Thin wrapper around TTOS_SYS_MAP_FILE (45). The kernel maps a file of a
 * read-only boot module (/bin, /share, /models) without copying and returns
 * its user virtual address (> 0). The mapping is read-only, NX and lives until
 * the process exits (there is no unmap).
 */

#include "ttos.h"

int64_t ttos_map_file(const char* path, const void** out_data, uint64_t* out_size) {
    if (path == NULL) {
        return TTOS_ERR_FAULT;
    }
    int64_t r = ttos_syscall3(TTOS_SYS_MAP_FILE, (uint64_t)(uintptr_t)path,
                              (uint64_t)strlen(path), (uint64_t)(uintptr_t)out_size);
    if (r < 0) {
        return r;                       /* raw TTOS_ERR_*, *out_data untouched */
    }
    if (out_data != NULL) {
        *out_data = (const void*)(uintptr_t)r;
    }
    return 0;
}
