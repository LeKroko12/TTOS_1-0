/*
 * TTOS 1.0 - Shared ABI: sandbox capabilities & manifest format
 *
 * FROZEN INTERFACE (owner: architect). Policy engine: rust_modules/sandbox (ttsb_*).
 *
 * Manifest (initrd: bin/<name>.manifest, plain ASCII, one key=value per line,
 * '#' starts a comment, unknown keys are ignored, max 1024 bytes):
 *     name=Calculator
 *     caps=gui,console
 *     description=Simple integer calculator
 * Capability keywords: console gui fs_read fs_write fs_system proc sysinfo net vault clipboard ai net_raw sys_admin
 * Manifest key system=1: boot-module programs get declared & TTSB_SYSTEM_GRANT at start (spec rev 9 §9.11).
 * A program without manifest gets TTOS_CAP_CONSOLE only.
 *
 * Policy (implemented in Rust, see kernel_rust.h ttsb_check):
 *   - capability NOT declared in manifest          -> DENY
 *   - declared and in TTOS_CAP_AUTO_GRANT          -> ALLOW (granted at register)
 *   - declared, not auto-granted, not yet decided  -> ASK (kernel shows prompt)
 *   - TTOS_CAP_NET -> ASK like other non-auto caps (spec rev 6 §9.1)
 *   - TTOS_CAP_AI is auto-granted when declared (spec rev 8 §9.1)
 *   - TTOS_CAP_NET_RAW and TTOS_CAP_SYS_ADMIN -> ASK; SYS_ADMIN is never stored permanently (spec rev 9 §9.1)
 *   - user decision is remembered for the lifetime of the process, or permanently in /system/sandbox.db ("Immer erlauben", spec rev 7 §8.9)
 */
#pragma once

#include "ttos/abi/types.h"

#define TTOS_CAP_CONSOLE    (1ull << 0)  /* stdin/stdout via host console          */
#define TTOS_CAP_GUI        (1ull << 1)  /* create user windows                    */
#define TTOS_CAP_FS_READ    (1ull << 2)  /* read /home /tmp /apps /bin /share      */
#define TTOS_CAP_FS_WRITE   (1ull << 3)  /* create/modify/delete in /home /tmp     */
#define TTOS_CAP_FS_SYSTEM  (1ull << 4)  /* any access below /system, writes below /models */
#define TTOS_CAP_PROC       (1ull << 5)  /* spawn programs, kill own children      */
#define TTOS_CAP_SYSINFO    (1ull << 6)  /* sysinfo, process list                  */
#define TTOS_CAP_NET        (1ull << 7)  /* sockets, ping, DNS, AI host bridge (ASK) */
#define TTOS_CAP_VAULT      (1ull << 8)  /* any access below /home/vault           */
#define TTOS_CAP_CLIPBOARD  (1ull << 9)  /* clipboard without focus (ASK, spec rev 7 §4.7) */
#define TTOS_CAP_AI         (1ull << 10) /* local AI engine, reading /models (AUTO, spec rev 8 §9.1) */
#define TTOS_CAP_NET_RAW    (1ull << 11) /* packet capture & scanner (ASK, spec rev 9 §4.11)      */
#define TTOS_CAP_SYS_ADMIN  (1ull << 12) /* firewall, policy DB, power, foreign processes (ASK)   */

#define TTOS_CAP_ALL_DEFINED (0x1FFFull)
#define TTOS_CAP_AUTO_GRANT  (TTOS_CAP_CONSOLE | TTOS_CAP_GUI | TTOS_CAP_SYSINFO | TTOS_CAP_AI)

/* ttsb_check() decisions */
#define TTSB_ALLOW 0
#define TTSB_DENY  1
#define TTSB_ASK   2

#define TTOS_PROMPT_TIMEOUT_MS 30000u  /* unanswered prompt -> deny */
