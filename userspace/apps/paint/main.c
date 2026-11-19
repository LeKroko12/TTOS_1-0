#include "ttos.h"

#define BG_COLOR   0xFFF8FAFCu
#define BRUSH_HALF 8

static const uint32_t PALETTE[] = {
    0xFF007AFFu, /* blue   */
    0xFFFF3B30u, /* red    */
    0xFF28CD41u, /* green  */
    0xFFFF9F0Au, /* orange */
    0xFF5856D6u, /* indigo */
    0xFF1D1D1Fu, /* dark   */
};
#define PALETTE_COUNT (sizeof(PALETTE) / sizeof(PALETTE[0]))

static void clear_surface(const ttos_win_info_t* info) {
    uint32_t* px = (uint32_t*)(uintptr_t)info->surface;
    for (int32_t y = 0; y < info->height; ++y) {
        for (int32_t x = 0; x < info->width; ++x) {
            px[y * info->stride_px + x] = BG_COLOR;
        }
    }
}

static void draw_square(int64_t handle, const ttos_win_info_t* info, int32_t cx, int32_t cy, uint32_t color) {
    int32_t x0 = cx - BRUSH_HALF;
    int32_t y0 = cy - BRUSH_HALF;
    int32_t x1 = cx + BRUSH_HALF;
    int32_t y1 = cy + BRUSH_HALF;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > info->width)  x1 = info->width;
    if (y1 > info->height) y1 = info->height;

    if (x0 >= x1 || y0 >= y1) {
        return;
    }

    uint32_t* px = (uint32_t*)(uintptr_t)info->surface;
    for (int32_t y = y0; y < y1; ++y) {
        for (int32_t x = x0; x < x1; ++x) {
            px[y * info->stride_px + x] = color;
        }
    }

    ttos_rect_t dirty;
    dirty.x = x0;
    dirty.y = y0;
    dirty.w = x1 - x0;
    dirty.h = y1 - y0;
    ttos_win_present(handle, &dirty);
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    ttos_win_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.width = 480;
    desc.height = 320;
    strlcpy(desc.title, "TT-Paint (Klick: Malen | C: Leeren)", sizeof(desc.title));

    ttos_win_info_t info;
    memset(&info, 0, sizeof(info));
    int64_t handle = ttos_win_create(&desc, &info);
    if (handle < 0 || info.surface == 0) {
        return 1;
    }

    clear_surface(&info);
    ttos_win_present(handle, NULL);

    size_t color_idx = 0;
    ttos_event_t ev;
    for (;;) {
        memset(&ev, 0, sizeof(ev));
        int64_t rc = ttos_win_poll(handle, &ev, TTOS_POLL_INFINITE);
        if (rc < 0) {
            break;
        }
        if (rc == 0) {
            continue;
        }
        if (ev.type == TTOS_EV_CLOSE) {
            break;
        } else if (ev.type == TTOS_EV_REDRAW) {
            ttos_win_present(handle, NULL);
        } else if (ev.type == TTOS_EV_KEY_DOWN) {
            if (ev.ch == 'c' || ev.ch == 'C') {
                clear_surface(&info);
                ttos_win_present(handle, NULL);
            }
        } else if (ev.type == TTOS_EV_MOUSE_DOWN) {
            if (ev.buttons & TTOS_BTN_LEFT) {
                color_idx = (color_idx + 1) % PALETTE_COUNT;
                draw_square(handle, &info, ev.x, ev.y, PALETTE[color_idx]);
            }
        } else if (ev.type == TTOS_EV_MOUSE_MOVE) {
            if (ev.buttons & TTOS_BTN_LEFT) {
                draw_square(handle, &info, ev.x, ev.y, PALETTE[color_idx]);
            }
        }
    }

    ttos_win_destroy(handle);
    return 0;
}
