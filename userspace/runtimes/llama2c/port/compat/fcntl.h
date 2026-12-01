/*
 * TTOS 1.0 - llama2.c port: minimal <fcntl.h> for upstream/run.c (spec rev 8 §7.18).
 * open() only remembers the path for a later mmap() (compat.c).
 */
#ifndef TTOS_LLM_COMPAT_FCNTL_H
#define TTOS_LLM_COMPAT_FCNTL_H

#ifdef __cplusplus
extern "C" {
#endif

#define O_RDONLY 0

int open(const char* path, int flags, ...);   /* fd >= 3, or -1 */

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LLM_COMPAT_FCNTL_H */
