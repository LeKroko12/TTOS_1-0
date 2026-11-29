/*
 * TTOS 1.0 - Shared ABI: basic types & system-wide status codes
 *
 * FROZEN INTERFACE (owner: architect, .agents/state/architecture_spec.md).
 * Used by: kernel (C++), rust_modules (mirrored in rust_modules/abi.rs), userspace (C11).
 * Changes only via the architecture spec. Workers must not edit this file.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
#define TTOS_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#define TTOS_EXTERN_C_BEGIN extern "C" {
#define TTOS_EXTERN_C_END }
#else
#define TTOS_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#define TTOS_EXTERN_C_BEGIN
#define TTOS_EXTERN_C_END
#endif

/* A status is >= 0 on success (may carry a value: count, fd, pid, bytes)
 * and one of the negative TTOS_ERR_* codes on failure. One code space for
 * kernel C++, Rust FFI (as int32_t/int64_t) and syscall return values. */
typedef int64_t ttos_status_t;
typedef uint32_t ttos_pid_t;

#define TTOS_OK              0
#define TTOS_ERR_PERM       (-1)  /* denied by sandbox / protected object      */
#define TTOS_ERR_NOENT      (-2)  /* no such file, directory or object         */
#define TTOS_ERR_EXIST      (-3)  /* already exists                            */
#define TTOS_ERR_NOTDIR     (-4)  /* path component is not a directory         */
#define TTOS_ERR_ISDIR      (-5)  /* operation not valid on a directory        */
#define TTOS_ERR_NOSPC      (-6)  /* no free blocks / inodes                   */
#define TTOS_ERR_LOCKED     (-7)  /* TTFS volume is locked (no passphrase yet) */
#define TTOS_ERR_ROFS       (-8)  /* read-only (initrd)                        */
#define TTOS_ERR_INVAL      (-9)  /* invalid argument                          */
#define TTOS_ERR_TOOBIG     (-10) /* exceeds TTOS_FILE_MAX / buffer capacity   */
#define TTOS_ERR_NOTEMPTY   (-11) /* directory not empty                       */
#define TTOS_ERR_IO         (-12) /* block device / AEAD verification failure  */
#define TTOS_ERR_NOMEM      (-13) /* out of memory                             */
#define TTOS_ERR_BADF       (-14) /* bad file descriptor / handle              */
#define TTOS_ERR_FAULT      (-15) /* invalid user pointer                      */
#define TTOS_ERR_NOSYS      (-16) /* unknown syscall                           */
#define TTOS_ERR_SRCH       (-17) /* no such process                           */
#define TTOS_ERR_LIMIT      (-18) /* table full (fds, windows, processes)      */
#define TTOS_ERR_AGAIN      (-19) /* would block (non-blocking request)        */
#define TTOS_ERR_TIMEOUT    (-20) /* timed out                                 */
#define TTOS_ERR_NOEXEC     (-21) /* not a valid TTOS ELF64 executable         */
#define TTOS_ERR_NAMETOOLONG (-22) /* path > TTOS_PATH_MAX or name > NAME_MAX  */
#define TTOS_ERR_NETDOWN     (-23) /* no NIC/link/address, or kill switch active */
#define TTOS_ERR_CONNREFUSED (-24) /* connection attempt reset by the peer      */
#define TTOS_ERR_CONNRESET   (-25) /* established connection reset / aborted    */
#define TTOS_ERR_NOTCONN     (-26) /* socket is not connected                   */
#define TTOS_ERR_ADDRINUSE   (-27) /* local port already in use                 */
#define TTOS_ERR_UNREACH     (-28) /* no route to the destination               */
#define TTOS_ERR_BLOCKED     (-29) /* blocked by a firewall rule                */

#define TTOS_PATH_MAX   256          /* incl. terminating NUL                  */
#define TTOS_NAME_MAX   63           /* bytes per path component (TTFS limit)  */
#define TTOS_FILE_MAX   (48u * 1024u) /* max file size (TTFS 12 direct blocks) */

#define TTOS_VERSION_STRING "TTOS 1.0"
