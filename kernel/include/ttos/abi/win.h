/*
 * TTOS 1.0 - Shared ABI: user windows, input events & key codes
 *
 * FROZEN INTERFACE (owner: architect). Kernel side: wm (kernel/gui/wm.cpp).
 *
 * Model: a user window owns one ARGB8888 surface (0xAARRGGBB, alpha ignored)
 * that is mapped into the process (ttos_win_info_t.surface). The process draws
 * into it and calls TTOS_SYS_WIN_PRESENT; the compositor copies the surface into
 * the window's content area. Decorations (title bar, traffic lights, shadow)
 * are always drawn by the kernel.
 * Rev 9: resizable windows, wheel and open-path events, Unicode code points (spec rev 9 §6.13).
 * Rev 10: TTOS_EV_HANDOFF (spec rev 10 §6.16).
 */
#pragma once

#include "ttos/abi/types.h"

#define TTOS_WIN_MIN_W     120
#define TTOS_WIN_MIN_H      80
#define TTOS_WIN_MAX_W    1024
#define TTOS_WIN_MAX_H     680
#define TTOS_WIN_MAX_PER_PROC 4

typedef struct ttos_rect {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} ttos_rect_t;
TTOS_STATIC_ASSERT(sizeof(ttos_rect_t) == 16, "ttos_rect_t must be 16 bytes");

typedef struct ttos_win_desc {
    int32_t  width;        /* content size in pixels, clamped to MIN/MAX   */
    int32_t  height;
    uint32_t flags;        /* TTOS_WIN_F_*, other bits must be 0           */
    uint32_t _pad;
    char     title[56];    /* NUL-terminated                               */
} ttos_win_desc_t;
TTOS_STATIC_ASSERT(sizeof(ttos_win_desc_t) == 72, "ttos_win_desc_t must be 72 bytes");

#define TTOS_WIN_F_RESIZABLE  0x01u  /* surface allocated at MAX size, stride TTOS_WIN_MAX_W */

typedef struct ttos_win_info {
    uint64_t surface;      /* user VA of the ARGB8888 surface              */
    int32_t  width;
    int32_t  height;
    int32_t  stride_px;    /* pixels per row (>= width)                    */
    uint32_t flags;        /* reserved                                     */
    uint64_t _reserved;
} ttos_win_info_t;
TTOS_STATIC_ASSERT(sizeof(ttos_win_info_t) == 32, "ttos_win_info_t must be 32 bytes");

/* Event types */
#define TTOS_EV_NONE        0
#define TTOS_EV_MOUSE_MOVE  1
#define TTOS_EV_MOUSE_DOWN  2
#define TTOS_EV_MOUSE_UP    3
#define TTOS_EV_KEY_DOWN    4
#define TTOS_EV_CLOSE       5   /* user clicked the close button; app should exit */
#define TTOS_EV_FOCUS_IN    6
#define TTOS_EV_FOCUS_OUT   7
#define TTOS_EV_REDRAW      8   /* surface content must be presented again        */
#define TTOS_EV_WHEEL       9   /* x/y = position, (int32_t)key = steps, +1 up / -1 down  */
#define TTOS_EV_RESIZE     10   /* x = new content width, y = new content height          */
#define TTOS_EV_OPEN_PATH  11   /* a path waits: TTOS_SYS_DESKTOP / TTOS_DESK_TAKE_PATH    */
#define TTOS_EV_HANDOFF    12   /* a handoff waits: TTOS_SYS_DESKTOP / TTOS_DESK_TAKE_HANDOFF  */

/* Mouse buttons (ttos_event_t.buttons) */
#define TTOS_BTN_LEFT    0x01u
#define TTOS_BTN_RIGHT   0x02u
#define TTOS_BTN_MIDDLE  0x04u

/* Modifiers (ttos_event_t.mods) */
#define TTOS_MOD_SHIFT   0x01u
#define TTOS_MOD_CTRL    0x02u
#define TTOS_MOD_ALT     0x04u

/* Special keys (ttos_event_t.key). Numerically identical to
 * ttos::drivers::KeySpecial (kernel/drivers/keyboard.hpp). */
#define TTOS_KEY_NONE       0
#define TTOS_KEY_BACKSPACE  1
#define TTOS_KEY_ENTER      2
#define TTOS_KEY_TAB        3
#define TTOS_KEY_ESCAPE     4
#define TTOS_KEY_F1         5
#define TTOS_KEY_F2         6
#define TTOS_KEY_UP         7
#define TTOS_KEY_DOWN       8
#define TTOS_KEY_LEFT       9
#define TTOS_KEY_RIGHT     10
#define TTOS_KEY_HOME      11
#define TTOS_KEY_END       12
#define TTOS_KEY_PAGE_UP   13
#define TTOS_KEY_PAGE_DOWN 14
#define TTOS_KEY_DELETE    15
#define TTOS_KEY_INSERT    16
#define TTOS_KEY_F3        17
#define TTOS_KEY_F4        18
#define TTOS_KEY_F5        19
#define TTOS_KEY_F6        20
#define TTOS_KEY_F7        21
#define TTOS_KEY_F8        22
#define TTOS_KEY_F9        23
#define TTOS_KEY_F10       24
#define TTOS_KEY_F11       25
#define TTOS_KEY_F12       26

typedef struct ttos_event {
    uint32_t type;         /* TTOS_EV_*                                    */
    uint16_t buttons;      /* TTOS_BTN_* held (mouse events)               */
    uint16_t mods;         /* TTOS_MOD_*                                   */
    int32_t  x;            /* content-relative mouse position              */
    int32_t  y;
    uint32_t key;          /* TTOS_KEY_* for KEY_DOWN, wheel steps for WHEEL, else 0 */
    uint32_t ch;           /* KEY_DOWN: Unicode code point (0x20..0x7E, 0xA0..0xFFFF) or 0 */
    uint64_t time_ms;      /* uptime when the event was generated          */
} ttos_event_t;
TTOS_STATIC_ASSERT(sizeof(ttos_event_t) == 32, "ttos_event_t must be 32 bytes");

#define TTOS_WIN_EVENT_QUEUE 64   /* per window; MOUSE_MOVE events are coalesced */
