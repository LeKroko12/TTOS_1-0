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
 * Capability keywords: console gui fs_read fs_write fs_system proc sysinfo net vault
 * A program without manifest gets TTOS_CAP_CONSOLE only.
 *
 * Policy (implemented in Rust, see kernel_rust.h ttsb_check):
 *   - capability NOT declared in manifest          -> DENY
 *   - declared and in TTOS_CAP_AUTO_GRANT          -> ALLOW (granted at register)
 *   - declared, not auto-granted, not yet decided  -> ASK (kernel shows prompt)
 *   - TTOS_CAP_NET                                  -> DENY (no network stack yet)
 *   - user decision is remembered for the lifetime of the process
 */
#pragma once

#include "ttos/abi/types.h"

#define TTOS_CAP_CONSOLE    (1ull << 0)  /* stdin/stdout via host console          */
#define TTOS_CAP_GUI        (1ull << 1)  /* create user windows                    */
#define TTOS_CAP_FS_READ    (1ull << 2)  /* read /home /tmp /apps /bin /share      */
#define TTOS_CAP_FS_WRITE   (1ull << 3)  /* create/modify/delete in /home /tmp     */
#define TTOS_CAP_FS_SYSTEM  (1ull << 4)  /* any access below /system /models       */
#define TTOS_CAP_PROC       (1ull << 5)  /* spawn programs, kill own children      */
#define TTOS_CAP_SYSINFO    (1ull << 6)  /* sysinfo, process list                  */
#define TTOS_CAP_NET        (1ull << 7)  /* reserved for Phase 6 (always denied)   */
#define TTOS_CAP_VAULT      (1ull << 8)  /* any access below /home/vault           */

#define TTOS_CAP_ALL_DEFINED (0x1FFull)
#define TTOS_CAP_AUTO_GRANT  (TTOS_CAP_CONSOLE | TTOS_CAP_GUI | TTOS_CAP_SYSINFO)

/* ttsb_check() decisions */
#define TTSB_ALLOW 0
#define TTSB_DENY  1
#define TTSB_ASK   2

#define TTOS_PROMPT_TIMEOUT_MS 30000u  /* unanswered prompt -> deny */
