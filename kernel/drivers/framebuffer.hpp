#pragma once

#include <stdint.h>
#include "include/limine.h"

namespace ttos::drivers {

/**
 * @brief Double-buffered 32-bit ARGB Linear Framebuffer and 2D graphics engine.
 */
class Framebuffer {
public:
    static constexpr int MAX_WIDTH  = 1920;
    static constexpr int MAX_HEIGHT = 1080;

    static bool init(limine_framebuffer* hw_fb);
    static bool is_ready();

    static int width();
    static int height();
    static uint16_t bpp();
    static uint64_t pitch();

    static uint32_t get_pixel(int x, int y);
    static void put_pixel(int x, int y, uint32_t argb);
    static void blend_pixel(int x, int y, uint32_t argb);

    static void clear(uint32_t color);
    static void draw_rect(int x, int y, int w, int h, uint32_t color);
    static void draw_gradient_v(int x, int y, int w, int h, uint32_t top_color, uint32_t bottom_color);
    static void draw_gradient_h(int x, int y, int w, int h, uint32_t left_color, uint32_t right_color);
    static void draw_rounded_rect(int x, int y, int w, int h, int radius, uint32_t color);
    static void draw_rounded_rect_outline(int x, int y, int w, int h, int radius, int thickness, uint32_t color);
    static void draw_shadow(int x, int y, int w, int h, int radius, int spread, uint8_t max_alpha);
    static void draw_circle(int cx, int cy, int radius, uint32_t color);
    static void blit_opaque(int x, int y, const uint32_t* pixels, int w, int h, int stride_px);

    static void set_clip_rect(int x, int y, int w, int h);
    static void reset_clip_rect();
    static void clip_rect(int* x0, int* y0, int* x1, int* y1);

    static void present();
    static void present_rect(int x, int y, int w, int h);
    static void wipe_all();

private:
    static limine_framebuffer* hw_fb_;
    static int width_;
    static int height_;
    static int clip_x0_;
    static int clip_y0_;
    static int clip_x1_;
    static int clip_y1_;
    static uint16_t bpp_;
    static uint64_t pitch_;
    static uint8_t red_shift_;
    static uint8_t green_shift_;
    static uint8_t blue_shift_;
    static bool standard_argb_;
    static bool ready_;

    static uint32_t backbuffer_[MAX_WIDTH * MAX_HEIGHT];
};

} // namespace ttos::drivers
