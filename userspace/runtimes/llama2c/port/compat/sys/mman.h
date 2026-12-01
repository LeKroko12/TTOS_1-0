/*
 * TTOS 1.0 - llama2.c port: minimal <sys/mman.h> for upstream/run.c (spec rev 8 §7.18).
 * mmap() maps a read-only boot-module file through ttos_map_file (MAP_FILE,
 * spec rev 8 §4.8); there is no unmap, munmap() only returns 0.
 */
#ifndef TTOS_LLM_COMPAT_SYS_MMAN_H
#define TTOS_LLM_COMPAT_SYS_MMAN_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROT_READ   0x1
#define MAP_PRIVATE 0x02
#define MAP_FAILED  ((void*)-1)

/* Only mmap(NULL, n, PROT_READ, MAP_PRIVATE, fd, 0) is supported. */
void* mmap(void* addr, size_t len, int prot, int flags, int fd, long offset);
int   munmap(void* addr, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LLM_COMPAT_SYS_MMAN_H */
