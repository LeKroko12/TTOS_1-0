#include <stddef.h>
#include "drivers/framebuffer.hpp"
#include "gui/theme.hpp"

namespace ttos::drivers {

using ttos::gui::blend_argb;
using ttos::gui::lerp_color;
using ttos::gui::with_alpha;

limine_framebuffer* Framebuffer::hw_fb_ = nullptr;
int Framebuffer::width_ = 0;
int Framebuffer::height_ = 0;
int Framebuffer::clip_x0_ = 0;
int Framebuffer::clip_y0_ = 0;
int Framebuffer::clip_x1_ = 0;
int Framebuffer::clip_y1_ = 0;
uint16_t Framebuffer::bpp_ = 0;
uint64_t Framebuffer::pitch_ = 0;
uint8_t Framebuffer::red_shift_ = 16;
uint8_t Framebuffer::green_shift_ = 8;
uint8_t Framebuffer::blue_shift_ = 0;
bool Framebuffer::standard_argb_ = true;
bool Framebuffer::ready_ = false;
uint32_t Framebuffer::backbuffer_[Framebuffer::MAX_WIDTH * Framebuffer::MAX_HEIGHT];

namespace {

inline int clamp_int(int val, int min_v, int max_v) {
    if (val < min_v) return min_v;
    if (val > max_v) return max_v;
    return val;
}

inline int abs_int(int val) {
    return val < 0 ? -val : val;
}

inline int64_t isqrt_i64(int64_t n) {
    if (n <= 0) return 0;
    int64_t x = n;
    int64_t y = (x + 1) >> 1;
    while (y < x) {
        x = y;
        y = (x + n / x) >> 1;
    }
    return x;
}

inline bool point_in_rounded_corner_8x(int px8, int py8, int cx8, int cy8, int r8) {
    int64_t dx = static_cast<int64_t>(px8 - cx8);
    int64_t dy = static_cast<int64_t>(py8 - cy8);
    return (dx * dx + dy * dy) <= (static_cast<int64_t>(r8) * r8);
}

} // namespace

bool Framebuffer::init(limine_framebuffer* hw_fb) {
    if (!hw_fb || !hw_fb->address || hw_fb->bpp != 32) {
        ready_ = false;
        return false;
    }

    hw_fb_ = hw_fb;
    width_ = static_cast<int>(hw_fb->width > static_cast<uint64_t>(MAX_WIDTH) ? MAX_WIDTH : hw_fb->width);
    height_ = static_cast<int>(hw_fb->height > static_cast<uint64_t>(MAX_HEIGHT) ? MAX_HEIGHT : hw_fb->height);
    bpp_ = hw_fb->bpp;
    pitch_ = hw_fb->pitch;
    red_shift_ = hw_fb->red_mask_shift;
    green_shift_ = hw_fb->green_mask_shift;
    blue_shift_ = hw_fb->blue_mask_shift;
    standard_argb_ = (red_shift_ == 16 && green_shift_ == 8 && blue_shift_ == 0);
    ready_ = true;

    reset_clip_rect();
    clear(0xFF000000U);
    return true;
}

void Framebuffer::set_clip_rect(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) {
        clip_x0_ = 0;
        clip_y0_ = 0;
        clip_x1_ = 0;
        clip_y1_ = 0;
        return;
    }
    clip_x0_ = clamp_int(x, 0, width_);
    clip_y0_ = clamp_int(y, 0, height_);
    clip_x1_ = clamp_int(x + w, 0, width_);
    clip_y1_ = clamp_int(y + h, 0, height_);
}

void Framebuffer::reset_clip_rect() {
    clip_x0_ = 0;
    clip_y0_ = 0;
    clip_x1_ = width_;
    clip_y1_ = height_;
}

void Framebuffer::clip_rect(int* x0, int* y0, int* x1, int* y1) {
    if (x0) *x0 = clip_x0_;
    if (y0) *y0 = clip_y0_;
    if (x1) *x1 = clip_x1_;
    if (y1) *y1 = clip_y1_;
}

bool Framebuffer::is_ready() { return ready_; }
int Framebuffer::width() { return width_; }
int Framebuffer::height() { return height_; }
uint16_t Framebuffer::bpp() { return bpp_; }
uint64_t Framebuffer::pitch() { return pitch_; }

uint32_t Framebuffer::get_pixel(int x, int y) {
    if (x < 0 || x >= width_ || y < 0 || y >= height_) {
        return 0;
    }
    return backbuffer_[y * MAX_WIDTH + x];
}

void Framebuffer::put_pixel(int x, int y, uint32_t argb) {
    if (x < clip_x0_ || x >= clip_x1_ || y < clip_y0_ || y >= clip_y1_) {
        return;
    }
    backbuffer_[y * MAX_WIDTH + x] = argb;
}

void Framebuffer::blend_pixel(int x, int y, uint32_t argb) {
    if (x < clip_x0_ || x >= clip_x1_ || y < clip_y0_ || y >= clip_y1_) {
        return;
    }
    uint32_t a = (argb >> 24) & 0xFFU;
    if (a == 0) {
        return;
    }
    int idx = y * MAX_WIDTH + x;
    if (a == 255) {
        backbuffer_[idx] = argb;
        return;
    }
    backbuffer_[idx] = blend_argb(backbuffer_[idx], argb);
}

void Framebuffer::clear(uint32_t color) {
    uint32_t opaque = color | 0xFF000000U;
    for (int y = 0; y < height_; ++y) {
        uint32_t* row = &backbuffer_[y * MAX_WIDTH];
        for (int x = 0; x < width_; ++x) {
            row[x] = opaque;
        }
    }
}

void Framebuffer::draw_rect(int x, int y, int w, int h, uint32_t color) {
    if (w <= 0 || h <= 0) {
        return;
    }
    uint32_t alpha = (color >> 24) & 0xFFU;
    if (alpha == 0) {
        return;
    }

    int x0 = clamp_int(x, clip_x0_, clip_x1_);
    int y0 = clamp_int(y, clip_y0_, clip_y1_);
    int x1 = clamp_int(x + w, clip_x0_, clip_x1_);
    int y1 = clamp_int(y + h, clip_y0_, clip_y1_);

    if (alpha == 255) {
        for (int py = y0; py < y1; ++py) {
            uint32_t* row = &backbuffer_[py * MAX_WIDTH];
            for (int px = x0; px < x1; ++px) {
                row[px] = color;
            }
        }
    } else {
        for (int py = y0; py < y1; ++py) {
            uint32_t* row = &backbuffer_[py * MAX_WIDTH];
            for (int px = x0; px < x1; ++px) {
                row[px] = blend_argb(row[px], color);
            }
        }
    }
}

void Framebuffer::draw_gradient_v(int x, int y, int w, int h, uint32_t top_color, uint32_t bottom_color) {
    if (w <= 0 || h <= 0) {
        return;
    }
    int x0 = clamp_int(x, clip_x0_, clip_x1_);
    int x1 = clamp_int(x + w, clip_x0_, clip_x1_);
    int y0 = clamp_int(y, clip_y0_, clip_y1_);
    int y1 = clamp_int(y + h, clip_y0_, clip_y1_);

    uint32_t denom = (h > 1) ? static_cast<uint32_t>(h - 1) : 1U;
    for (int py = y0; py < y1; ++py) {
        uint32_t t_256 = (static_cast<uint32_t>(py - y) * 256U) / denom;
        uint32_t row_color = lerp_color(top_color, bottom_color, t_256);
        uint32_t alpha = (row_color >> 24) & 0xFFU;
        uint32_t* row = &backbuffer_[py * MAX_WIDTH];
        if (alpha == 255) {
            for (int px = x0; px < x1; ++px) {
                row[px] = row_color;
            }
        } else if (alpha > 0) {
            for (int px = x0; px < x1; ++px) {
                row[px] = blend_argb(row[px], row_color);
            }
        }
    }
}

void Framebuffer::draw_gradient_h(int x, int y, int w, int h, uint32_t left_color, uint32_t right_color) {
    if (w <= 0 || h <= 0) {
        return;
    }
    int x0 = clamp_int(x, clip_x0_, clip_x1_);
    int x1 = clamp_int(x + w, clip_x0_, clip_x1_);
    int y0 = clamp_int(y, clip_y0_, clip_y1_);
    int y1 = clamp_int(y + h, clip_y0_, clip_y1_);

    uint32_t denom = (w > 1) ? static_cast<uint32_t>(w - 1) : 1U;
    for (int px = x0; px < x1; ++px) {
        uint32_t t_256 = (static_cast<uint32_t>(px - x) * 256U) / denom;
        uint32_t col_color = lerp_color(left_color, right_color, t_256);
        uint32_t alpha = (col_color >> 24) & 0xFFU;
        if (alpha == 255) {
            for (int py = y0; py < y1; ++py) {
                backbuffer_[py * MAX_WIDTH + px] = col_color;
            }
        } else if (alpha > 0) {
            for (int py = y0; py < y1; ++py) {
                int idx = py * MAX_WIDTH + px;
                backbuffer_[idx] = blend_argb(backbuffer_[idx], col_color);
            }
        }
    }
}

void Framebuffer::draw_rounded_rect(int x, int y, int w, int h, int radius, uint32_t color) {
    if (w <= 0 || h <= 0) {
        return;
    }
    uint32_t base_alpha = (color >> 24) & 0xFFU;
    if (base_alpha == 0) {
        return;
    }
    if (radius <= 0) {
        draw_rect(x, y, w, h, color);
        return;
    }

    int r = radius;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;

    // Fast non-overlapping interior spans (100% coverage)
    draw_rect(x + r, y, w - 2 * r, r, color);
    draw_rect(x, y + r, w, h - 2 * r, color);
    draw_rect(x + r, y + h - r, w - 2 * r, r, color);

    // 4x4 sub-pixel coverage anti-aliasing for each corner quadrant
    struct CornerBox {
        int bx, by;
        int cx, cy;
    };
    const CornerBox corners[4] = {
        {x,         y,         x + r,     y + r},     // Top-Left
        {x + w - r, y,         x + w - r, y + r},     // Top-Right
        {x,         y + h - r, x + r,     y + h - r}, // Bottom-Left
        {x + w - r, y + h - r, x + w - r, y + h - r}, // Bottom-Right
    };

    const int r8 = r * 8;
    for (int c = 0; c < 4; ++c) {
        int cx8 = corners[c].cx * 8;
        int cy8 = corners[c].cy * 8;
        for (int dy_px = 0; dy_px < r; ++dy_px) {
            int py = corners[c].by + dy_px;
            if (py < clip_y0_ || py >= clip_y1_) continue;
            for (int dx_px = 0; dx_px < r; ++dx_px) {
                int px = corners[c].bx + dx_px;
                if (px < clip_x0_ || px >= clip_x1_) continue;

                int inside = 0;
                for (int sy = 1; sy <= 7; sy += 2) {
                    int py8 = py * 8 + sy;
                    for (int sx = 1; sx <= 7; sx += 2) {
                        int px8 = px * 8 + sx;
                        if (point_in_rounded_corner_8x(px8, py8, cx8, cy8, r8)) {
                            ++inside;
                        }
                    }
                }
                if (inside > 0) {
                    uint8_t a = static_cast<uint8_t>((base_alpha * static_cast<uint32_t>(inside) + 8U) / 16U);
                    blend_pixel(px, py, with_alpha(color, a));
                }
            }
        }
    }
}

void Framebuffer::draw_rounded_rect_outline(int x, int y, int w, int h, int radius, int thickness, uint32_t color) {
    if (w <= 0 || h <= 0 || thickness <= 0) {
        return;
    }
    uint32_t base_alpha = (color >> 24) & 0xFFU;
    if (base_alpha == 0) {
        return;
    }

    int r = radius < 0 ? 0 : radius;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;

    int t = thickness;
    if (t * 2 >= w || t * 2 >= h) {
        draw_rounded_rect(x, y, w, h, r, color);
        return;
    }

    int cr = (r > t) ? r : t;
    int ri = (r > t) ? (r - t) : 0;

    // Straight border spans (exact 100% coverage)
    draw_rect(x + cr, y, w - 2 * cr, t, color);
    draw_rect(x + cr, y + h - t, w - 2 * cr, t, color);
    draw_rect(x, y + cr, t, h - 2 * cr, color);
    draw_rect(x + w - t, y + cr, t, h - 2 * cr, color);

    // 4x4 sub-pixel AA for the four corner arcs
    struct OutlineCorner {
        int bx, by;
        int outer_cx, outer_cy;
        int inner_cx, inner_cy;
        bool left;
        bool top;
    };
    const OutlineCorner corners[4] = {
        {x,          y,          x + r,     y + r,     x + cr,     y + cr,     true,  true},
        {x + w - cr, y,          x + w - r, y + r,     x + w - cr, y + cr,     false, true},
        {x,          y + h - cr, x + r,     y + h - r, x + cr,     y + h - cr, true,  false},
        {x + w - cr, y + h - cr, x + w - r, y + h - r, x + w - cr, y + h - cr, false, false},
    };

    const int r_out8 = r * 8;
    const int r_in8 = ri * 8;
    const int x_min8 = x * 8;
    const int x_max8 = (x + w) * 8;
    const int y_min8 = y * 8;
    const int y_max8 = (y + h) * 8;
    const int xi_min8 = (x + t) * 8;
    const int xi_max8 = (x + w - t) * 8;
    const int yi_min8 = (y + t) * 8;
    const int yi_max8 = (y + h - t) * 8;

    for (int c = 0; c < 4; ++c) {
        const OutlineCorner& cn = corners[c];
        int ocx8 = cn.outer_cx * 8;
        int ocy8 = cn.outer_cy * 8;
        int icx8 = cn.inner_cx * 8;
        int icy8 = cn.inner_cy * 8;

        for (int dy_px = 0; dy_px < cr; ++dy_px) {
            int py = cn.by + dy_px;
            if (py < clip_y0_ || py >= clip_y1_) continue;
            for (int dx_px = 0; dx_px < cr; ++dx_px) {
                int px = cn.bx + dx_px;
                if (px < clip_x0_ || px >= clip_x1_) continue;

                int inside = 0;
                for (int sy = 1; sy <= 7; sy += 2) {
                    int py8 = py * 8 + sy;
                    for (int sx = 1; sx <= 7; sx += 2) {
                        int px8 = px * 8 + sx;

                        bool in_outer = (px8 >= x_min8 && px8 < x_max8 && py8 >= y_min8 && py8 < y_max8);
                        if (in_outer && r > 0) {
                            bool in_arc_quad = (cn.left ? (px8 < ocx8) : (px8 >= ocx8)) &&
                                               (cn.top  ? (py8 < ocy8) : (py8 >= ocy8));
                            if (in_arc_quad) {
                                in_outer = point_in_rounded_corner_8x(px8, py8, ocx8, ocy8, r_out8);
                            }
                        }
                        if (!in_outer) {
                            continue;
                        }

                        bool in_inner = (px8 >= xi_min8 && px8 < xi_max8 && py8 >= yi_min8 && py8 < yi_max8);
                        if (in_inner && ri > 0) {
                            bool in_inner_quad = (cn.left ? (px8 < icx8) : (px8 >= icx8)) &&
                                                 (cn.top  ? (py8 < icy8) : (py8 >= icy8));
                            if (in_inner_quad) {
                                in_inner = point_in_rounded_corner_8x(px8, py8, icx8, icy8, r_in8);
                            }
                        }
                        if (!in_inner) {
                            ++inside;
                        }
                    }
                }

                if (inside > 0) {
                    uint8_t a = static_cast<uint8_t>((base_alpha * static_cast<uint32_t>(inside) + 8U) / 16U);
                    blend_pixel(px, py, with_alpha(color, a));
                }
            }
        }
    }
}

void Framebuffer::draw_shadow(int x, int y, int w, int h, int radius, int spread, uint8_t max_alpha) {
    if (w <= 0 || h <= 0 || spread <= 0 || max_alpha == 0) {
        return;
    }

    int r = radius < 0 ? 0 : radius;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;

    // Subtle downward shift for realistic macOS-style window elevation
    int y_off = (spread / 4) + 1;
    int sx = x;
    int sy = y + y_off;

    int x0 = clamp_int(sx - spread, clip_x0_, clip_x1_);
    int y0 = clamp_int(sy - spread, clip_y0_, clip_y1_);
    int x1 = clamp_int(sx + w + spread, clip_x0_, clip_x1_);
    int y1 = clamp_int(sy + h + spread, clip_y0_, clip_y1_);

    // Work in 16x sub-pixel fixed point around box center (scaled by 2 for integer half-width)
    int cx2 = sx * 2 + w;
    int cy2 = sy * 2 + h;
    int inner_hw2 = (w - 2 * r);
    int inner_hh2 = (h - 2 * r);
    int r2 = r * 2;
    int spread2 = spread * 2;

    for (int py = y0; py < y1; ++py) {
        int dy2 = abs_int((py * 2 + 1) - cy2) - inner_hh2;
        uint32_t* row = &backbuffer_[py * MAX_WIDTH];

        // Skip opaque interior pixels covered by the window body for fast 60-FPS dragging
        int skip_x0 = x1;
        int skip_x1 = x1;
        if (py >= sy + r && py < sy + h - r && w > 4) {
            skip_x0 = clamp_int(sx + 2, x0, x1);
            skip_x1 = clamp_int(sx + w - 2, x0, x1);
        } else if (py >= sy + 2 && py < sy + h - 2 && w > 2 * r + 2) {
            skip_x0 = clamp_int(sx + r, x0, x1);
            skip_x1 = clamp_int(sx + w - r, x0, x1);
        }

        for (int px = x0; px < x1; ++px) {
            if (px == skip_x0 && skip_x0 < skip_x1) {
                px = skip_x1 - 1;
                continue;
            }
            int dx2 = abs_int((px * 2 + 1) - cx2) - inner_hw2;

            int dist2;
            if (dx2 <= 0 && dy2 <= 0) {
                dist2 = (dx2 > dy2 ? dx2 : dy2) - r2;
            } else if (dx2 > 0 && dy2 > 0) {
                int64_t sq = static_cast<int64_t>(dx2) * dx2 + static_cast<int64_t>(dy2) * dy2;
                dist2 = static_cast<int>(isqrt_i64(sq)) - r2;
            } else {
                dist2 = (dx2 > dy2 ? dx2 : dy2) - r2;
            }

            // Keep translucent window interiors clean while preventing anti-aliased edge halos
            if (dist2 < -2 || dist2 >= spread2) {
                continue;
            }
            uint32_t alpha;
            if (dist2 <= 0) {
                alpha = max_alpha;
            } else {
                uint32_t t = 256U - (static_cast<uint32_t>(dist2) * 256U) / static_cast<uint32_t>(spread2);
                alpha = (static_cast<uint32_t>(max_alpha) * t * t) >> 16;
            }
            if (alpha > 0) {
                row[px] = blend_argb(row[px], with_alpha(0x00000000U, static_cast<uint8_t>(alpha)));
            }
        }
    }
}

void Framebuffer::draw_circle(int cx, int cy, int radius, uint32_t color) {
    if (radius <= 0) {
        return;
    }
    uint32_t base_alpha = (color >> 24) & 0xFFU;
    if (base_alpha == 0) {
        return;
    }

    int x0 = clamp_int(cx - radius - 1, clip_x0_, clip_x1_);
    int y0 = clamp_int(cy - radius - 1, clip_y0_, clip_y1_);
    int x1 = clamp_int(cx + radius + 2, clip_x0_, clip_x1_);
    int y1 = clamp_int(cy + radius + 2, clip_y0_, clip_y1_);

    int cx8 = cx * 8;
    int cy8 = cy * 8;
    int64_t r8_sq = static_cast<int64_t>(radius * 8) * (radius * 8);

    for (int py = y0; py < y1; ++py) {
        for (int px = x0; px < x1; ++px) {
            int inside = 0;
            for (int sy = 1; sy <= 7; sy += 2) {
                int64_t dy = static_cast<int64_t>(py * 8 + sy - cy8);
                for (int sx = 1; sx <= 7; sx += 2) {
                    int64_t dx = static_cast<int64_t>(px * 8 + sx - cx8);
                    if (dx * dx + dy * dy <= r8_sq) {
                        ++inside;
                    }
                }
            }
            if (inside > 0) {
                uint8_t a = static_cast<uint8_t>((base_alpha * static_cast<uint32_t>(inside) + 8U) / 16U);
                blend_pixel(px, py, with_alpha(color, a));
            }
        }
    }
}

void Framebuffer::blit_opaque(int x, int y, const uint32_t* pixels, int w, int h, int stride_px) {
    if (!pixels || w <= 0 || h <= 0 || stride_px <= 0) {
        return;
    }

    int x0 = clamp_int(x, clip_x0_, clip_x1_);
    int y0 = clamp_int(y, clip_y0_, clip_y1_);
    int x1 = clamp_int(x + w, clip_x0_, clip_x1_);
    int y1 = clamp_int(y + h, clip_y0_, clip_y1_);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }

    int src_x0 = x0 - x;
    int src_y0 = y0 - y;
    int copy_w = x1 - x0;
    for (int py = y0; py < y1; ++py) {
        uint32_t* dst_row = &backbuffer_[py * MAX_WIDTH + x0];
        const uint32_t* src_row = pixels + static_cast<size_t>(src_y0 + (py - y0)) * static_cast<size_t>(stride_px) + src_x0;
        for (int i = 0; i < copy_w; ++i) {
            dst_row[i] = src_row[i] | 0xFF000000U;
        }
    }
}

void Framebuffer::present_rect(int x, int y, int w, int h) {
    if (!ready_ || !hw_fb_ || !hw_fb_->address || w <= 0 || h <= 0) {
        return;
    }

    int x0 = clamp_int(x, 0, width_);
    int y0 = clamp_int(y, 0, height_);
    int x1 = clamp_int(x + w, 0, width_);
    int y1 = clamp_int(y + h, 0, height_);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }

    uint8_t* dst_bytes = reinterpret_cast<uint8_t*>(hw_fb_->address);
    const size_t copy_px = static_cast<size_t>(x1 - x0);
    if (standard_argb_) {
        const size_t qwords = copy_px >> 1;
        const size_t tail_dw = copy_px & 1U;
        for (int py = y0; py < y1; ++py) {
            uint32_t* dst = reinterpret_cast<uint32_t*>(dst_bytes + static_cast<uint64_t>(py) * pitch_) + x0;
            const uint32_t* src = &backbuffer_[py * MAX_WIDTH + x0];
            if (qwords > 0) {
                uint32_t* d = dst;
                const uint32_t* s = src;
                size_t c = qwords;
                asm volatile("cld; rep movsq" : "+D"(d), "+S"(s), "+c"(c) :: "memory");
                dst = d;
                src = s;
            }
            if (tail_dw > 0) {
                uint32_t* d = dst;
                const uint32_t* s = src;
                size_t c = tail_dw;
                asm volatile("cld; rep movsd" : "+D"(d), "+S"(s), "+c"(c) :: "memory");
            }
        }
    } else {
        for (int py = y0; py < y1; ++py) {
            uint32_t* dst_row = reinterpret_cast<uint32_t*>(dst_bytes + static_cast<uint64_t>(py) * pitch_);
            const uint32_t* src_row = &backbuffer_[py * MAX_WIDTH];
            for (int px = x0; px < x1; ++px) {
                uint32_t c = src_row[px];
                uint32_t r = (c >> 16) & 0xFFU;
                uint32_t g = (c >> 8) & 0xFFU;
                uint32_t b = c & 0xFFU;
                dst_row[px] = (r << red_shift_) | (g << green_shift_) | (b << blue_shift_);
            }
        }
    }
}

void Framebuffer::present() {
    present_rect(0, 0, width_, height_);
}

void Framebuffer::wipe_all() {
    // Zero-fill backbuffer with rep stosq (no SSE, E12).
    {
        void* dst = backbuffer_;
        size_t qwords = sizeof(backbuffer_) / 8;
        asm volatile("cld; rep stosq" : "+D"(dst), "+c"(qwords) : "a"(0ULL) : "memory");
    }
    if (ready_ && hw_fb_ && hw_fb_->address && height_ > 0 && pitch_ > 0) {
        uint8_t* dst_bytes = reinterpret_cast<uint8_t*>(hw_fb_->address);
        size_t total_bytes = static_cast<size_t>(height_) * static_cast<size_t>(pitch_);
        void* dst = dst_bytes;
        size_t qwords = total_bytes / 8;
        if (qwords > 0) {
            asm volatile("cld; rep stosq" : "+D"(dst), "+c"(qwords) : "a"(0ULL) : "memory");
        }
        size_t rem = total_bytes & 7U;
        if (rem > 0) {
            asm volatile("cld; rep stosb" : "+D"(dst), "+c"(rem) : "a"(0ULL) : "memory");
        }
    }
}

} // namespace ttos::drivers
