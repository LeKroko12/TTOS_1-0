#pragma once

/*
 * TTOS 1.0 - Internal syscall layer interface (sched_abi only).
 * Included by kernel/arch/x86_64/idt.cpp, kernel/proc/ and kernel/syscall/.
 */

#include <stddef.h>
#include <stdint.h>

#include "arch/x86_64/idt.hpp"
#include "proc/internal.hpp"

namespace ttos::sys {

// Executes the syscall described by frame->rax and the argument registers of
// the current task (spec §4.4). Writes the result to frame->rax, or rewinds
// frame->rip for a blocking restart (spec §4.3 E7).
void dispatch(arch::InterruptFrame* frame);

// Closes every file descriptor of `t`. With `writeback` dirty buffers are
// written back via Vfs::write_all (EXIT), otherwise discarded (KILL/FAULT).
void close_all_fds(proc::detail::Task* t, bool writeback);

// Emits a pending stdout line of a console-less process to the serial log.
void flush_serial_line(proc::detail::Task* t);

// Unmaps and forgets the window surface slots of `t` (no Wm call).
void drop_surface_slots(proc::detail::Task* t);

// Sentinel result of a handler that must block (restartable syscall).
constexpr int64_t SYS_BLOCK    = INT64_MIN;
// Sentinel result of EXIT: the task is gone, frame->rax must not be written.
constexpr int64_t SYS_NORETURN = INT64_MIN + 1;

namespace detail {

// ---- user memory access (usercopy.cpp, spec §4.5) -------------------------
bool    user_range_ok(uint64_t uptr, size_t len, bool write);
int64_t copy_from_user(void* dst, uint64_t usrc, size_t len);
int64_t copy_to_user(uint64_t udst, const void* src, size_t len);
// Copies a (ptr, len) path, rejects embedded NUL and over-long paths, then
// normalizes it relative to "/home". `out` must hold TTOS_PATH_MAX bytes.
int64_t user_path(uint64_t uptr, uint64_t len, char* out);

// ---- sandbox / prompt flow (syscall.cpp, spec §9.4) ------------------------
// TTOS_OK, TTOS_ERR_PERM or SYS_BLOCK.
int64_t require_cap(proc::detail::Task* t, uint64_t cap);
int64_t require_path_cap(proc::detail::Task* t, const char* norm_path, bool write);
// Blocks the current syscall until `deadline_ms` (0 = no deadline: plain retry).
int64_t block_until(proc::detail::Task* t, uint64_t deadline_ms);

// ---- handler groups ----------------------------------------------------------
int64_t sys_write(proc::detail::Task* t, uint64_t fd, uint64_t buf, uint64_t len);
int64_t sys_read(proc::detail::Task* t, uint64_t fd, uint64_t buf, uint64_t len);
int64_t sys_open(proc::detail::Task* t, uint64_t path, uint64_t len, uint64_t flags);
int64_t sys_close(proc::detail::Task* t, uint64_t fd);
int64_t sys_stat(proc::detail::Task* t, uint64_t path, uint64_t len, uint64_t out);
int64_t sys_readdir(proc::detail::Task* t, uint64_t path, uint64_t len, uint64_t out,
                    uint64_t max, uint64_t start);
int64_t sys_mkdir(proc::detail::Task* t, uint64_t path, uint64_t len);
int64_t sys_unlink(proc::detail::Task* t, uint64_t path, uint64_t len);
int64_t sys_rename(proc::detail::Task* t, uint64_t from, uint64_t flen, uint64_t to, uint64_t tlen);

int64_t sys_win_create(proc::detail::Task* t, uint64_t desc, uint64_t info);
int64_t sys_win_present(proc::detail::Task* t, uint64_t handle, uint64_t dirty);
int64_t sys_win_poll(proc::detail::Task* t, uint64_t handle, uint64_t ev, uint64_t timeout);
int64_t sys_win_destroy(proc::detail::Task* t, uint64_t handle);
int64_t sys_win_set_title(proc::detail::Task* t, uint64_t handle, uint64_t title, uint64_t len);

// Network & AI bridge syscalls 29..44 (sys_net.cpp, spec rev 6 §4.4, §4.6).
int64_t sys_net_socket(proc::detail::Task* t, uint64_t type);
int64_t sys_net_bind(proc::detail::Task* t, uint64_t h, uint64_t port);
int64_t sys_net_listen(proc::detail::Task* t, uint64_t h);
int64_t sys_net_accept(proc::detail::Task* t, uint64_t h, uint64_t peer, uint64_t to);
int64_t sys_net_connect(proc::detail::Task* t, uint64_t h, uint64_t addr, uint64_t to);
int64_t sys_net_send(proc::detail::Task* t, uint64_t h, uint64_t buf, uint64_t len, uint64_t to);
int64_t sys_net_recv(proc::detail::Task* t, uint64_t h, uint64_t buf, uint64_t len, uint64_t to);
int64_t sys_net_sendto(proc::detail::Task* t, uint64_t h, uint64_t buf, uint64_t len, uint64_t addr);
int64_t sys_net_recvfrom(proc::detail::Task* t, uint64_t h, uint64_t buf, uint64_t len,
                         uint64_t from, uint64_t to);
int64_t sys_net_close(proc::detail::Task* t, uint64_t h);
int64_t sys_net_info(proc::detail::Task* t, uint64_t out);
int64_t sys_net_conns(proc::detail::Task* t, uint64_t out, uint64_t max);
int64_t sys_net_resolve(proc::detail::Task* t, uint64_t name, uint64_t len, uint64_t out, uint64_t to);
int64_t sys_net_ping(proc::detail::Task* t, uint64_t addr, uint64_t to);
int64_t sys_net_killswitch(proc::detail::Task* t, uint64_t on);
int64_t sys_ai_ask(proc::detail::Task* t, uint64_t prompt, uint64_t plen, uint64_t out, uint64_t cap,
                   uint64_t to);

} // namespace detail

} // namespace ttos::sys
