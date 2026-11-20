/*
 * TTOS 1.0 - libttos <assert.h> (spec rev 4 §10.4, §10.5, owner kernel_core)
 * A failed assert writes a message to fd 2 and exits with code -6.
 * Like the C standard header, this file may be included repeatedly; the
 * meaning of assert() follows the NDEBUG setting at the point of inclusion.
 */
#ifndef TTOS_LIBC_ASSERT_DECL
#define TTOS_LIBC_ASSERT_DECL

#ifdef __cplusplus
extern "C" {
#endif

__attribute__((__noreturn__)) void __ttos_assert_fail(const char* expr, const char* file, int line);

#ifdef __cplusplus
}
#endif

#if !defined(__cplusplus) && !defined(static_assert)
#define static_assert _Static_assert
#endif

#endif /* TTOS_LIBC_ASSERT_DECL */

#undef assert
#ifdef NDEBUG
#define assert(e) ((void)0)
#else
#define assert(e) ((e) ? (void)0 : __ttos_assert_fail(#e, __FILE__, __LINE__))
#endif
