/*
 * TTOS 1.0 - llama2.c port: minimal <unistd.h> for upstream/run.c (spec rev 8 §7.18).
 */
#ifndef TTOS_LLM_COMPAT_UNISTD_H
#define TTOS_LLM_COMPAT_UNISTD_H

#ifdef __cplusplus
extern "C" {
#endif

#ifndef TTOS_LLM_SSIZE_T_DEFINED
#define TTOS_LLM_SSIZE_T_DEFINED
typedef long ssize_t;
#endif

int close(int fd);   /* 0, or -1 for an unknown fd */

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LLM_COMPAT_UNISTD_H */
