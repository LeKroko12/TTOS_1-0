#include "gui/ui.hpp"
#include "drivers/framebuffer.hpp"
#include "gui/font.hpp"
#include "gui/server_internal.hpp"
#include "gui/utf8.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"

namespace ttos::gui::detail {

using ttos::drivers::Framebuffer;
using ttos::ui::CHAR_W;
using ttos::ui::CHAR_W_BOLD;
using ttos::ui::LINE_H;
using ttos::ui::Rect;

namespace {

inline Rect intersect_rect(const Rect& a, const Rect& b) {
    int x0 = (a.x > b.x) ? a.x : b.x;
    int y0 = (a.y > b.y) ? a.y : b.y;
    int ax1 = a.x + a.w;
    int ay1 = a.y + a.h;
    int bx1 = b.x + b.w;
    int by1 = b.y + b.h;
    int x1 = (ax1 < bx1) ? ax1 : bx1;
    int y1 = (ay1 < by1) ? ay1 : by1;
    if (x1 <= x0 || y1 <= y0) {
        return Rect{0, 0, 0, 0};
    }
    return Rect{x0, y0, x1 - x0, y1 - y0};
}

} // namespace

ServerCanvas::ServerCanvas(int origin_x, int origin_y, int content_w, int content_h,
                           const Rect& screen_damage,
                           const ThemePalette& theme, bool dark)
    : ox_(origin_x),
      oy_(origin_y),
      cw_(content_w > 0 ? content_w : 0),
      ch_(content_h > 0 ? content_h : 0),
      theme_(theme),
      dark_(dark),
      clip_top_(0) {
    Rect content_screen{ox_, oy_, cw_, ch_};
    clips_[0] = intersect_rect(content_screen, screen_damage);
    apply_top_clip();
}

ServerCanvas::~ServerCanvas() = default;

void ServerCanvas::apply_top_clip() {
    const Rect& r = clips_[clip_top_];
    Framebuffer::set_clip_rect(r.x, r.y, r.w, r.h);
}

int ServerCanvas::width() const { return cw_; }
int ServerCanvas::height() const { return ch_; }
const ThemePalette& ServerCanvas::theme() const { return theme_; }
bool ServerCanvas::dark() const { return dark_; }

void ServerCanvas::fill_rect(int x, int y, int w, int h, uint32_t argb) {
    if (clips_[clip_top_].w <= 0 || clips_[clip_top_].h <= 0 || w <= 0 || h <= 0) {
        return;
    }
    Framebuffer::draw_rect(ox_ + x, oy_ + y, w, h, argb);
}

void ServerCanvas::fill_round_rect(int x, int y, int w, int h, int radius, uint32_t argb) {
    if (clips_[clip_top_].w <= 0 || clips_[clip_top_].h <= 0 || w <= 0 || h <= 0) {
        return;
    }
    Framebuffer::draw_rounded_rect(ox_ + x, oy_ + y, w, h, radius, argb);
}

void ServerCanvas::stroke_rect(int x, int y, int w, int h, int thickness, uint32_t argb) {
    if (clips_[clip_top_].w <= 0 || clips_[clip_top_].h <= 0 || w <= 0 || h <= 0 || thickness <= 0) {
        return;
    }
    if (thickness * 2 >= w || thickness * 2 >= h) {
        Framebuffer::draw_rect(ox_ + x, oy_ + y, w, h, argb);
        return;
    }
    int sx = ox_ + x;
    int sy = oy_ + y;
    Framebuffer::draw_rect(sx, sy, w, thickness, argb);
    Framebuffer::draw_rect(sx, sy + h - thickness, w, thickness, argb);
    Framebuffer::draw_rect(sx, sy + thickness, thickness, h - 2 * thickness, argb);
    Framebuffer::draw_rect(sx + w - thickness, sy + thickness, thickness, h - 2 * thickness, argb);
}

void ServerCanvas::stroke_round_rect(int x, int y, int w, int h, int radius, int thickness, uint32_t argb) {
    if (clips_[clip_top_].w <= 0 || clips_[clip_top_].h <= 0 || w <= 0 || h <= 0 || thickness <= 0) {
        return;
    }
    Framebuffer::draw_rounded_rect_outline(ox_ + x, oy_ + y, w, h, radius, thickness, argb);
}

void ServerCanvas::fill_circle(int cx, int cy, int radius, uint32_t argb) {
    if (clips_[clip_top_].w <= 0 || clips_[clip_top_].h <= 0 || radius <= 0) {
        return;
    }
    Framebuffer::draw_circle(ox_ + cx, oy_ + cy, radius, argb);
}

void ServerCanvas::hline(int x, int y, int w, uint32_t argb) {
    if (clips_[clip_top_].w <= 0 || clips_[clip_top_].h <= 0 || w <= 0) {
        return;
    }
    Framebuffer::draw_rect(ox_ + x, oy_ + y, w, 1, argb);
}

void ServerCanvas::vline(int x, int y, int h, uint32_t argb) {
    if (clips_[clip_top_].w <= 0 || clips_[clip_top_].h <= 0 || h <= 0) {
        return;
    }
    Framebuffer::draw_rect(ox_ + x, oy_ + y, 1, h, argb);
}

void ServerCanvas::text(int x, int y, const char* s, uint32_t argb, bool bold) {
    if (!s) {
        return;
    }
    text_n(x, y, s, str_len(s), argb, bold);
}

void ServerCanvas::text_n(int x, int y, const char* s, size_t n, uint32_t argb, bool bold) {
    const Rect& clip = clips_[clip_top_];
    if (!s || n == 0 || clip.w <= 0 || clip.h <= 0) {
        return;
    }
    int sx = ox_ + x;
    int sy = oy_ + y;
    if (sy + LINE_H <= clip.y || sy >= clip.y + clip.h) {
        return;
    }

    int adv = bold ? CHAR_W_BOLD : CHAR_W;
    TextStyle style{};
    style.color = argb;
    style.scale = 1;
    style.bold  = bold;

    int cx = sx;
    int clip_r = clip.x + clip.w;
    const auto* bytes = reinterpret_cast<const uint8_t*>(s);
    size_t pos = 0;
    while (pos < n) {
        if (cx >= clip_r) {
            break;
        }
        uint32_t cp = 0;
        bool trunc = false;
        size_t step = utf8::decode_next(bytes + pos, n - pos, &cp, &trunc);
        if (step == 0) {
            break;
        }
        pos += step;
        if (cx + adv > clip.x && cp >= 0x20U) {
            Font::draw_codepoint(cx, sy, cp, style);
        }
        cx += adv;
    }
}

void ServerCanvas::text_colored(int x, int y, const char* s, size_t n, const uint32_t* colors) {
    const Rect& clip = clips_[clip_top_];
    if (!s || n == 0 || clip.w <= 0 || clip.h <= 0) {
        return;
    }
    int sx = ox_ + x;
    int sy = oy_ + y;
    if (sy + LINE_H <= clip.y || sy >= clip.y + clip.h) {
        return;
    }

    TextStyle style{};
    style.scale = 1;
    style.bold  = false;

    int cx = sx;
    int clip_r = clip.x + clip.w;
    const auto* bytes = reinterpret_cast<const uint8_t*>(s);
    size_t pos = 0;
    while (pos < n) {
        if (cx >= clip_r) {
            break;
        }
        uint32_t cp = 0;
        bool trunc = false;
        size_t step = utf8::decode_next(bytes + pos, n - pos, &cp, &trunc);
        if (step == 0) {
            break;
        }
        if (cx + CHAR_W > clip.x && cp >= 0x20U) {
            style.color = colors ? colors[pos] : theme_.text_primary;
            Font::draw_codepoint(cx, sy, cp, style);
        }
        pos += step;
        cx += CHAR_W;
    }
}

int ServerCanvas::text_width(const char* s, bool bold) const {
    if (!s) {
        return 0;
    }
    return Font::measure_string(s, 1, bold);
}

void ServerCanvas::blit(int x, int y, const uint32_t* pixels, int w, int h, int stride_px) {
    if (clips_[clip_top_].w <= 0 || clips_[clip_top_].h <= 0) {
        return;
    }
    Framebuffer::blit_opaque(ox_ + x, oy_ + y, pixels, w, h, stride_px);
}

void ServerCanvas::push_clip(int x, int y, int w, int h) {
    if (clip_top_ >= MAX_CLIP_DEPTH) {
        return;
    }
    Rect req{ox_ + x, oy_ + y, w > 0 ? w : 0, h > 0 ? h : 0};
    clips_[clip_top_ + 1] = intersect_rect(clips_[clip_top_], req);
    ++clip_top_;
    apply_top_clip();
}

void ServerCanvas::pop_clip() {
    if (clip_top_ > 0) {
        --clip_top_;
        apply_top_clip();
    }
}

// ---------------------------------------------------------------------------
// ServerWindow
// ---------------------------------------------------------------------------

ServerWindow::ServerWindow(uint32_t win_id) : win_id_(win_id) {}
ServerWindow::~ServerWindow() = default;

uint32_t ServerWindow::id() const {
    return win_id_;
}

void ServerWindow::invalidate() {
    WinSlot* s = find_slot_by_id(win_id_);
    if (!s || s->minimized) {
        return;
    }
    Rect cr = content_screen_rect(*s);
    invalidate_slot_content_rect(*s, 0, 0, cr.w, cr.h);
}

void ServerWindow::invalidate_rect(int x, int y, int w, int h) {
    WinSlot* s = find_slot_by_id(win_id_);
    if (!s || s->minimized) {
        return;
    }
    invalidate_slot_content_rect(*s, x, y, w, h);
}

void ServerWindow::set_title(const char* title) {
    WinSlot* s = find_slot_by_id(win_id_);
    if (!s) {
        return;
    }
    set_slot_title(*s, title, 63);
}

void ServerWindow::close() {
    mark_slot_pending_close(win_id_);
}

int ServerWindow::content_width() const {
    WinSlot* s = find_slot_by_id(win_id_);
    if (!s) {
        return 0;
    }
    return content_screen_rect(*s).w;
}

int ServerWindow::content_height() const {
    WinSlot* s = find_slot_by_id(win_id_);
    if (!s) {
        return 0;
    }
    return content_screen_rect(*s).h;
}

bool ServerWindow::focused() const {
    return focused_win_id() == win_id_;
}

void ServerWindow::focus() {
    WinSlot* s = find_slot_by_id(win_id_);
    if (!s) {
        return;
    }
    if (s->minimized) {
        s->minimized = false;
        invalidate_dock();
    }
    int idx = slot_index_of(s);
    if (idx >= 0) {
        focus_slot(idx);
    }
}

} // namespace ttos::gui::detail

// ===========================================================================
// Public ttos::ui Toolkit Implementation
// ===========================================================================
namespace ttos::ui {

using ttos::drivers::KeyEvent;
using ttos::drivers::KeySpecial;
using ttos::gui::COLOR_STATUS_OK;
using ttos::gui::ThemePalette;
using ttos::gui::with_alpha;

namespace {

constexpr int TEXT_AREA_PAD_Y   = 6;
constexpr int TEXT_AREA_LINE_H  = LINE_H + 2; // 18 px per row
constexpr int TEXT_AREA_SB_W    = 12;
constexpr int TEXT_AREA_GUTTER  = 52;         // 5 chars + padding

inline int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

size_t line_edit_scroll_cp(const LineEdit& edit, const Rect& r) {
    int iw = r.w - 16;
    int max_chars = iw / CHAR_W;
    if (max_chars < 1) {
        max_chars = 1;
    }
    size_t cur_cp = ttos::gui::utf8::count_cps(edit.text(), edit.cursor());
    size_t mc = static_cast<size_t>(max_chars);
    if (cur_cp >= mc) {
        return cur_cp - mc + 1;
    }
    return 0;
}

void format_line_number(char out[6], size_t line_num_1based) {
    // Right-aligned in 4 columns + space
    for (int i = 0; i < 5; ++i) {
        out[i] = ' ';
    }
    out[5] = '\0';
    size_t v = line_num_1based;
    int pos = 3;
    if (v == 0) {
        out[pos] = '0';
        return;
    }
    while (v > 0 && pos >= 0) {
        out[pos--] = static_cast<char>('0' + (v % 10));
        v /= 10;
    }
}

} // namespace

bool rect_contains(const Rect& r, int px, int py) {
    return r.w > 0 && r.h > 0 && px >= r.x && px < (r.x + r.w) && py >= r.y && py < (r.y + r.h);
}

// Virtual destructors & default App hooks
Canvas::~Canvas() = default;
Window::~Window() = default;
App::~App() = default;

void App::on_create(Window&) {}
void App::on_mouse(const MouseEvent&) {}
void App::on_key(const KeyEvent&) {}
void App::on_tick(uint64_t) {}
void App::on_resize(int, int) {}
void App::on_focus(bool) {}
void App::on_open_path(const char*) {}
bool App::on_close_request() { return true; }
uint32_t App::foreground_pid() const { return 0; }

// ---------------------------------------------------------------------------
// Widgets
// ---------------------------------------------------------------------------

void draw_panel(Canvas& c, const Rect& r) {
    if (r.w <= 0 || r.h <= 0) {
        return;
    }
    const ThemePalette& t = c.theme();
    c.fill_round_rect(r.x, r.y, r.w, r.h, 8, t.surface_subtle);
    c.stroke_round_rect(r.x, r.y, r.w, r.h, 8, 1, t.surface_border);
}

void draw_separator(Canvas& c, int x, int y, int w) {
    if (w <= 0) {
        return;
    }
    c.hline(x, y, w, c.theme().surface_border);
}

void draw_button(Canvas& c, const Rect& r, const char* label, ButtonKind kind, bool enabled) {
    if (r.w <= 0 || r.h <= 0) {
        return;
    }
    const ThemePalette& t = c.theme();
    uint32_t bg = 0;
    uint32_t border = 0;
    uint32_t fg = t.text_primary;
    bool bold = false;

    switch (kind) {
        case ButtonKind::PRIMARY:
            bg = enabled ? t.accent : with_alpha(t.accent, 110);
            fg = enabled ? 0xFFFFFFFFU : 0xCCFFFFFFU;
            bold = true;
            break;
        case ButtonKind::SECONDARY:
            bg = t.surface_subtle;
            border = t.surface_border;
            fg = enabled ? t.text_primary : t.text_secondary;
            bold = false;
            break;
        case ButtonKind::DANGER:
            bg = enabled ? 0xFFFF3B30U : with_alpha(0xFFFF3B30U, 110);
            fg = enabled ? 0xFFFFFFFFU : 0xCCFFFFFFU;
            bold = true;
            break;
        case ButtonKind::GHOST:
            bg = 0;
            border = 0;
            fg = enabled ? t.accent : t.text_secondary;
            bold = false;
            break;
    }

    int rad = (r.h < 14) ? (r.h / 2) : 6;
    if ((bg >> 24) > 0) {
        c.fill_round_rect(r.x, r.y, r.w, r.h, rad, bg);
    }
    if ((border >> 24) > 0) {
        c.stroke_round_rect(r.x, r.y, r.w, r.h, rad, 1, border);
    }
    if (label && *label) {
        c.push_clip(r.x + 2, r.y, r.w - 4, r.h);
        int tw = c.text_width(label, bold);
        int tx = r.x + (r.w - tw) / 2;
        if (tx < r.x + 4) {
            tx = r.x + 4;
        }
        int ty = r.y + (r.h - LINE_H) / 2;
        c.text(tx, ty, label, fg, bold);
        c.pop_clip();
    }
}

void draw_label(Canvas& c, int x, int y, const char* text, bool secondary, bool bold) {
    if (!text) {
        return;
    }
    const ThemePalette& t = c.theme();
    c.text(x, y, text, secondary ? t.text_secondary : t.text_primary, bold);
}

void draw_badge(Canvas& c, int x, int y, const char* text, uint32_t color) {
    if (!text) {
        return;
    }
    int tw = c.text_width(text, true);
    int w = tw + 14;
    int h = 20;
    c.fill_round_rect(x, y, w, h, 6, with_alpha(color, c.dark() ? 52 : 34));
    c.stroke_round_rect(x, y, w, h, 6, 1, with_alpha(color, 130));
    c.text(x + 7, y + 2, text, color, true);
}

void draw_list_row(Canvas& c, const Rect& r, const char* text, const char* right_text,
                   bool selected, uint32_t tag_color) {
    if (r.w <= 0 || r.h <= 0) {
        return;
    }
    const ThemePalette& t = c.theme();
    if (selected) {
        c.fill_round_rect(r.x, r.y, r.w, r.h, 6, with_alpha(t.accent, c.dark() ? 70 : 38));
        c.stroke_round_rect(r.x, r.y, r.w, r.h, 6, 1, with_alpha(t.accent, 140));
    }

    c.push_clip(r.x + 2, r.y, r.w - 4, r.h);
    int tx = r.x + 8;
    int ty = r.y + (r.h - LINE_H) / 2;
    if (tag_color != 0) {
        c.fill_circle(tx + 4, r.y + r.h / 2, 4, tag_color);
        tx += 14;
    }

    int right_edge = r.x + r.w - 8;
    if (right_text && *right_text) {
        int rw = c.text_width(right_text, false);
        int rx = right_edge - rw;
        if (rx > tx + 16) {
            c.text(rx, ty, right_text, t.text_secondary, false);
            right_edge = rx - 8;
        }
    }

    if (text && *text && right_edge > tx) {
        c.push_clip(tx, r.y, right_edge - tx, r.h);
        c.text(tx, ty, text, t.text_primary, selected);
        c.pop_clip();
    }
    c.pop_clip();
}

void draw_progress(Canvas& c, const Rect& r, uint64_t value, uint64_t max, uint32_t color) {
    if (r.w <= 0 || r.h <= 0) {
        return;
    }
    int rad = r.h / 2;
    c.fill_round_rect(r.x, r.y, r.w, r.h, rad, c.theme().surface_border);
    if (max == 0 || value == 0) {
        return;
    }

    int fw = 0;
    if (value >= max) {
        fw = r.w;
    } else {
        uint64_t v = value;
        uint64_t m = max;
        while (v > (UINT64_MAX / static_cast<uint64_t>(r.w)) && m > 1) {
            v >>= 1;
            m >>= 1;
        }
        fw = static_cast<int>((v * static_cast<uint64_t>(r.w)) / m);
    }

    if (fw < r.h && r.w >= r.h) {
        fw = r.h;
    }
    if (fw > r.w) {
        fw = r.w;
    }
    if (fw > 0) {
        c.fill_round_rect(r.x, r.y, fw, r.h, rad, color);
    }
}

void draw_toggle(Canvas& c, const Rect& r, bool on) {
    if (r.w <= 0 || r.h <= 0) {
        return;
    }
    int rad = r.h / 2;
    uint32_t track_col = on ? COLOR_STATUS_OK : c.theme().surface_border;
    c.fill_round_rect(r.x, r.y, r.w, r.h, rad, track_col);

    int knob_r = (r.h - 4) / 2;
    if (knob_r < 2) {
        knob_r = 2;
    }
    int cy = r.y + r.h / 2;
    int cx = on ? (r.x + r.w - rad) : (r.x + rad);
    c.fill_circle(cx, cy, knob_r, 0xFFFFFFFFU);
}

void draw_checkbox(Canvas& c, int x, int y, bool checked, const char* label) {
    const ThemePalette& t = c.theme();
    constexpr int box = 16;
    if (checked) {
        c.fill_round_rect(x, y, box, box, 4, t.accent);
        // Crisp 2px checkmark inside 16x16 box
        c.fill_rect(x + 3,  y + 8, 2, 2, 0xFFFFFFFFU);
        c.fill_rect(x + 5,  y + 10, 2, 2, 0xFFFFFFFFU);
        c.fill_rect(x + 7,  y + 8, 2, 2, 0xFFFFFFFFU);
        c.fill_rect(x + 9,  y + 6, 2, 2, 0xFFFFFFFFU);
        c.fill_rect(x + 11, y + 4, 2, 2, 0xFFFFFFFFU);
    } else {
        c.fill_round_rect(x, y, box, box, 4, t.win_bg);
        c.stroke_round_rect(x, y, box, box, 4, 1, t.surface_border);
    }
    if (label && *label) {
        c.text(x + box + 8, y, label, t.text_primary, false);
    }
}

void draw_sparkline(Canvas& c, const Rect& r, const uint8_t* percent_samples, size_t count, uint32_t color) {
    if (r.w <= 0 || r.h <= 0) {
        return;
    }
    const ThemePalette& t = c.theme();
    c.fill_round_rect(r.x, r.y, r.w, r.h, 6, t.surface_subtle);
    c.stroke_round_rect(r.x, r.y, r.w, r.h, 6, 1, t.surface_border);

    int ix = r.x + 4;
    int iy = r.y + 4;
    int iw = r.w - 8;
    int ih = r.h - 8;
    if (iw <= 0 || ih <= 0) {
        return;
    }

    c.push_clip(ix, iy, iw, ih);

    // Subtle horizontal reference grid lines at 25%, 50%, 75%
    uint32_t grid_col = with_alpha(t.surface_border, 140);
    c.hline(ix, iy + ih / 4, iw, grid_col);
    c.hline(ix, iy + ih / 2, iw, grid_col);
    c.hline(ix, iy + (ih * 3) / 4, iw, grid_col);

    if (percent_samples && count > 0) {
        uint32_t fill_col = with_alpha(color, c.dark() ? 64 : 44);
        int prev_y = -1;
        for (size_t i = 0; i < count; ++i) {
            int x0 = ix + static_cast<int>((i * static_cast<size_t>(iw)) / count);
            int x1 = ix + static_cast<int>(((i + 1) * static_cast<size_t>(iw)) / count);
            int bw = x1 - x0;
            if (bw < 1) {
                bw = 1;
            }
            uint8_t pct = percent_samples[i] > 100 ? 100 : percent_samples[i];
            int bar_h = (static_cast<int>(pct) * ih) / 100;
            int top_y = iy + ih - bar_h;
            if (top_y >= iy + ih) {
                top_y = iy + ih - 1;
            }
            if (bar_h > 0) {
                c.fill_rect(x0, top_y, bw, iy + ih - top_y, fill_col);
            }
            c.fill_rect(x0, top_y, bw, 2, color);
            if (prev_y >= 0 && prev_y != top_y) {
                int vy0 = (prev_y < top_y) ? prev_y : top_y;
                int vy1 = (prev_y > top_y) ? prev_y : top_y;
                c.vline(x0, vy0, vy1 - vy0 + 1, color);
            }
            prev_y = top_y;
        }
    }

    c.pop_clip();
}

void draw_tabs(Canvas& c, const Rect& r, const char* const* labels, int count, int active) {
    if (count <= 0 || r.w <= 0 || r.h <= 0) {
        return;
    }
    const ThemePalette& t = c.theme();
    c.fill_round_rect(r.x, r.y, r.w, r.h, 7, t.surface_subtle);
    c.stroke_round_rect(r.x, r.y, r.w, r.h, 7, 1, t.surface_border);

    for (int i = 0; i < count; ++i) {
        int sx0 = r.x + (i * r.w) / count;
        int sx1 = r.x + ((i + 1) * r.w) / count;
        int sw = sx1 - sx0;
        bool is_active = (i == active);

        if (is_active && sw > 4 && r.h > 4) {
            c.fill_round_rect(sx0 + 2, r.y + 2, sw - 4, r.h - 4, 5, t.accent);
        }

        const char* lbl = (labels && labels[i]) ? labels[i] : "";
        if (*lbl) {
            c.push_clip(sx0 + 3, r.y, sw - 6, r.h);
            int tw = c.text_width(lbl, is_active);
            int tx = sx0 + (sw - tw) / 2;
            if (tx < sx0 + 4) {
                tx = sx0 + 4;
            }
            int ty = r.y + (r.h - LINE_H) / 2;
            c.text(tx, ty, lbl, is_active ? 0xFFFFFFFFU : t.text_secondary, is_active);
            c.pop_clip();
        }
    }
}

int tabs_hit(const Rect& r, int count, int x, int y) {
    if (count <= 0 || !rect_contains(r, x, y)) {
        return -1;
    }
    int idx = ((x - r.x) * count) / r.w;
    return clamp_int(idx, 0, count - 1);
}

void draw_scrollbar(Canvas& c, const Rect& track, size_t total, size_t visible, size_t first) {
    if (track.w <= 0 || track.h <= 0) {
        return;
    }
    const ThemePalette& t = c.theme();
    int rad = track.w / 2;
    c.fill_round_rect(track.x, track.y, track.w, track.h, rad, with_alpha(t.surface_border, 120));

    if (total <= visible || visible == 0) {
        return;
    }

    int thumb_h = static_cast<int>((visible * static_cast<size_t>(track.h)) / total);
    if (thumb_h < 20) {
        thumb_h = 20;
    }
    if (thumb_h > track.h) {
        thumb_h = track.h;
    }

    size_t max_first = total - visible;
    size_t clamped_first = (first > max_first) ? max_first : first;
    int travel = track.h - thumb_h;
    int thumb_y = track.y;
    if (travel > 0 && max_first > 0) {
        thumb_y += static_cast<int>((clamped_first * static_cast<size_t>(travel)) / max_first);
    }

    c.fill_round_rect(track.x, thumb_y, track.w, thumb_h, rad, with_alpha(t.text_secondary, 170));
}

size_t scrollbar_first_for(const Rect& track, size_t total, size_t visible, int y) {
    if (total <= visible || visible == 0 || track.h <= 0) {
        return 0;
    }
    size_t max_first = total - visible;
    int thumb_h = static_cast<int>((visible * static_cast<size_t>(track.h)) / total);
    if (thumb_h < 20) {
        thumb_h = 20;
    }
    if (thumb_h >= track.h) {
        return 0;
    }
    int travel = track.h - thumb_h;
    int rel = y - track.y - (thumb_h / 2);
    rel = clamp_int(rel, 0, travel);
    size_t pos = (static_cast<size_t>(rel) * max_first + static_cast<size_t>(travel / 2)) / static_cast<size_t>(travel);
    if (pos > max_first) {
        pos = max_first;
    }
    return pos;
}

// ---------------------------------------------------------------------------
// LineEdit
// ---------------------------------------------------------------------------

LineEdit::LineEdit() : len_(0), cursor_(0), secret_(false) {
    for (size_t i = 0; i <= CAPACITY; ++i) {
        buf_[i] = '\0';
    }
}

void LineEdit::set_secret(bool secret) { secret_ = secret; }
bool LineEdit::secret() const { return secret_; }

void LineEdit::clear() {
    volatile char* p = buf_;
    for (size_t i = 0; i <= CAPACITY; ++i) {
        p[i] = '\0';
    }
    len_ = 0;
    cursor_ = 0;
}

void LineEdit::set_text(const char* text) {
    clear();
    if (!text) {
        return;
    }
    char filtered[CAPACITY + 1];
    size_t fn = 0;
    for (size_t i = 0; text[i] != '\0' && fn < CAPACITY; ++i) {
        uint8_t u = static_cast<uint8_t>(text[i]);
        if (u < 0x20U || u == 0x7FU) {
            filtered[fn++] = ' ';
        } else {
            filtered[fn++] = text[i];
        }
    }
    size_t n = ttos::gui::utf8::truncate_boundary(filtered, fn, CAPACITY);
    for (size_t i = 0; i < n; ++i) {
        buf_[i] = filtered[i];
    }
    buf_[n] = '\0';
    len_ = n;
    cursor_ = n;
}

const char* LineEdit::text() const { return buf_; }
size_t LineEdit::length() const { return len_; }
size_t LineEdit::cursor() const { return cursor_; }

void LineEdit::set_cursor(size_t pos) {
    cursor_ = ttos::gui::utf8::snap_boundary(buf_, len_, pos);
}

bool LineEdit::insert(const char* text) {
    if (!text || !*text || len_ >= CAPACITY) {
        return false;
    }
    char filtered[CAPACITY + 1];
    size_t fn = 0;
    size_t avail = CAPACITY - len_;
    for (size_t i = 0; text[i] != '\0' && fn < avail; ++i) {
        uint8_t u = static_cast<uint8_t>(text[i]);
        if (u < 0x20U || u == 0x7FU) {
            continue;
        }
        filtered[fn++] = text[i];
    }
    size_t n = ttos::gui::utf8::truncate_boundary(filtered, fn, avail);
    if (n == 0) {
        return false;
    }
    for (size_t i = len_ + n; i > cursor_ + n; --i) {
        buf_[i - 1] = buf_[i - 1 - n];
    }
    for (size_t i = 0; i < n; ++i) {
        buf_[cursor_ + i] = filtered[i];
    }
    cursor_ += n;
    len_ += n;
    buf_[len_] = '\0';
    return true;
}

bool LineEdit::handle_key(const KeyEvent& ev) {
    if (!ev.pressed) {
        return false;
    }

    // Clipboard shortcuts Ctrl+C / Ctrl+X / Ctrl+V (spec rev 7 §6.9)
    if (ev.ctrl && !ev.alt) {
        char lc = (ev.ch >= 'A' && ev.ch <= 'Z') ? static_cast<char>(ev.ch - 'A' + 'a') : ev.ch;
        if (lc == 'c') {
            if (!secret_) {
                (void)ttos::gui::Wm::clipboard_set(buf_, len_, 0);
            }
            return false;
        }
        if (lc == 'x') {
            if (!secret_ && len_ > 0) {
                (void)ttos::gui::Wm::clipboard_set(buf_, len_, 0);
                clear();
                return true;
            }
            return false;
        }
        if (lc == 'v') {
            char clip_tmp[512];
            size_t total = ttos::gui::Wm::clipboard_get(clip_tmp, sizeof(clip_tmp) - 1);
            size_t got = (total < sizeof(clip_tmp) - 1) ? total : (sizeof(clip_tmp) - 1);
            size_t line_end = 0;
            while (line_end < got && clip_tmp[line_end] != '\n' && clip_tmp[line_end] != '\r') {
                ++line_end;
            }
            clip_tmp[line_end] = '\0';
            bool changed = insert(clip_tmp);
            ttos::gui::detail::secure_zero(clip_tmp, sizeof(clip_tmp));
            return changed;
        }
    }

    switch (ev.special) {
        case KeySpecial::BACKSPACE: {
            if (cursor_ == 0) {
                return false;
            }
            size_t prev = ttos::gui::utf8::prev_cp(buf_, cursor_);
            size_t del = cursor_ - prev;
            for (size_t i = prev; i + del <= len_; ++i) {
                buf_[i] = buf_[i + del];
            }
            cursor_ = prev;
            len_ -= del;
            buf_[len_] = '\0';
            return true;
        }

        case KeySpecial::DELETE: {
            if (cursor_ >= len_) {
                return false;
            }
            size_t next = ttos::gui::utf8::next_cp(buf_, len_, cursor_);
            size_t del = next - cursor_;
            for (size_t i = cursor_; i + del <= len_; ++i) {
                buf_[i] = buf_[i + del];
            }
            len_ -= del;
            buf_[len_] = '\0';
            return true;
        }

        case KeySpecial::LEFT:
            if (cursor_ == 0) {
                return false;
            }
            cursor_ = ttos::gui::utf8::prev_cp(buf_, cursor_);
            return true;

        case KeySpecial::RIGHT:
            if (cursor_ >= len_) {
                return false;
            }
            cursor_ = ttos::gui::utf8::next_cp(buf_, len_, cursor_);
            return true;

        case KeySpecial::HOME:
            if (cursor_ == 0) {
                return false;
            }
            cursor_ = 0;
            return true;

        case KeySpecial::END:
            if (cursor_ == len_) {
                return false;
            }
            cursor_ = len_;
            return true;

        default:
            break;
    }

    if (!ev.ctrl && !ev.alt) {
        uint32_t cp = (ev.cp != 0) ? ev.cp : static_cast<uint32_t>(static_cast<uint8_t>(ev.ch));
        if (ttos::gui::utf8::is_printable_cp(cp)) {
            char tmp[5];
            size_t n = ttos::gui::utf8::encode_cp(cp, tmp);
            if (n > 0) {
                tmp[n] = '\0';
                return insert(tmp);
            }
        }
    }

    return false;
}

void draw_line_edit(Canvas& c, const Rect& r, const LineEdit& edit, bool focused,
                    const char* placeholder, bool password) {
    if (r.w <= 0 || r.h <= 0) {
        return;
    }
    const ThemePalette& t = c.theme();
    c.fill_round_rect(r.x, r.y, r.w, r.h, 6, t.win_bg);
    c.stroke_round_rect(r.x, r.y, r.w, r.h, 6, 1, focused ? t.accent : t.surface_border);

    int ix = r.x + 8;
    int ty = r.y + (r.h - LINE_H) / 2;
    c.push_clip(r.x + 4, r.y + 2, r.w - 8, r.h - 4);

    size_t start_cp = line_edit_scroll_cp(edit, r);
    size_t start_byte = ttos::gui::utf8::byte_offset_for_col(edit.text(), edit.length(), start_cp);
    if (edit.length() == 0) {
        if (placeholder && *placeholder) {
            c.text(ix, ty, placeholder, t.text_secondary, false);
        }
    } else if (password) {
        char stars[LineEdit::CAPACITY + 1];
        size_t total_cps = ttos::gui::utf8::count_cps(edit.text(), edit.length());
        size_t vis_cps = (total_cps > start_cp) ? (total_cps - start_cp) : 0;
        if (vis_cps > LineEdit::CAPACITY) {
            vis_cps = LineEdit::CAPACITY;
        }
        for (size_t i = 0; i < vis_cps; ++i) {
            stars[i] = '*';
        }
        stars[vis_cps] = '\0';
        c.text_n(ix, ty, stars, vis_cps, t.text_primary, false);
    } else {
        size_t vis_len = (edit.length() > start_byte) ? (edit.length() - start_byte) : 0;
        c.text_n(ix, ty, edit.text() + start_byte, vis_len, t.text_primary, false);
    }

    if (focused) {
        size_t cur_cp = ttos::gui::utf8::count_cps(edit.text(), edit.cursor());
        int caret_x = ix + static_cast<int>(cur_cp - start_cp) * CHAR_W;
        c.fill_rect(caret_x, ty, 2, LINE_H, t.accent);
    }

    c.pop_clip();
}

bool line_edit_click(LineEdit& edit, const Rect& r, int x) {
    size_t start_cp = line_edit_scroll_cp(edit, r);
    int rel_px = x - (r.x + 8);
    size_t col_cp = start_cp;
    if (rel_px > 0) {
        col_cp = start_cp + static_cast<size_t>((rel_px + CHAR_W / 2) / CHAR_W);
    }
    size_t pos = ttos::gui::utf8::byte_offset_for_col(edit.text(), edit.length(), col_cp);
    bool moved = (pos != edit.cursor());
    edit.set_cursor(pos);
    return moved;
}

// ---------------------------------------------------------------------------
// TextBuffer
// ---------------------------------------------------------------------------

TextBuffer::TextBuffer()
    : buf_(static_cast<char*>(kmalloc(CAPACITY + 1))),
      len_(0),
      cursor_(0),
      scroll_(0),
      want_col_(0),
      modified_(false) {
    if (buf_) {
        buf_[0] = '\0';
    }
}

TextBuffer::~TextBuffer() {
    if (buf_) {
        kfree(buf_);
        buf_ = nullptr;
    }
}

bool TextBuffer::ok() const { return buf_ != nullptr; }

void TextBuffer::set_text(const char* data, size_t len) {
    if (!buf_) {
        return;
    }
    size_t n = 0;
    if (data && len > 0) {
        n = (len > CAPACITY) ? CAPACITY : len;
        for (size_t i = 0; i < n; ++i) {
            buf_[i] = data[i];
        }
    }
    buf_[n] = '\0';
    len_ = n;
    cursor_ = 0;
    scroll_ = 0;
    want_col_ = 0;
    modified_ = false;
}

const char* TextBuffer::data() const { return buf_ ? buf_ : ""; }
size_t TextBuffer::size() const { return len_; }

size_t TextBuffer::line_count() const {
    if (!buf_) {
        return 1;
    }
    size_t lines = 1;
    for (size_t i = 0; i < len_; ++i) {
        if (buf_[i] == '\n') {
            ++lines;
        }
    }
    return lines;
}

size_t TextBuffer::line_start(size_t line) const {
    if (!buf_ || line == 0) {
        return 0;
    }
    size_t cur = 0;
    for (size_t i = 0; i < len_; ++i) {
        if (buf_[i] == '\n') {
            ++cur;
            if (cur == line) {
                return i + 1;
            }
        }
    }
    return len_;
}

size_t TextBuffer::line_length(size_t line) const {
    if (!buf_) {
        return 0;
    }
    size_t start = line_start(line);
    size_t p = start;
    while (p < len_ && buf_[p] != '\n') {
        ++p;
    }
    return p - start;
}

size_t TextBuffer::cursor() const { return cursor_; }

size_t TextBuffer::cursor_line() const {
    if (!buf_) {
        return 0;
    }
    size_t line = 0;
    for (size_t i = 0; i < cursor_ && i < len_; ++i) {
        if (buf_[i] == '\n') {
            ++line;
        }
    }
    return line;
}

size_t TextBuffer::cursor_col() const {
    if (!buf_) {
        return 0;
    }
    size_t p = cursor_;
    while (p > 0 && buf_[p - 1] != '\n') {
        --p;
    }
    return ttos::gui::utf8::count_cps(buf_ + p, cursor_ - p);
}

void TextBuffer::set_cursor_line_col(size_t line, size_t col) {
    if (!buf_) {
        return;
    }
    size_t lc = line_count();
    if (line >= lc) {
        line = lc - 1;
    }
    size_t ls = line_start(line);
    size_t ll = line_length(line);
    size_t off = ttos::gui::utf8::byte_offset_for_col(buf_ + ls, ll, col);
    cursor_ = ls + off;
    want_col_ = ttos::gui::utf8::count_cps(buf_ + ls, off);
}

bool TextBuffer::insert(const char* text, size_t len) {
    if (!buf_ || !text || len == 0 || len_ >= CAPACITY) {
        return false;
    }
    size_t avail = CAPACITY - len_;
    size_t n = ttos::gui::utf8::truncate_boundary(text, len, avail);
    if (n == 0) {
        return false;
    }

    // Shift tail right
    for (size_t i = len_ + n; i > cursor_ + n; --i) {
        buf_[i - 1] = buf_[i - 1 - n];
    }
    for (size_t i = 0; i < n; ++i) {
        buf_[cursor_ + i] = text[i];
    }
    len_ += n;
    cursor_ += n;
    buf_[len_] = '\0';
    want_col_ = cursor_col();
    modified_ = true;
    return true;
}

bool TextBuffer::handle_key(const KeyEvent& ev, size_t page_lines) {
    if (!buf_ || !ev.pressed) {
        return false;
    }
    if (page_lines == 0) {
        page_lines = 1;
    }

    // Clipboard shortcuts Ctrl+C / Ctrl+X / Ctrl+V (spec rev 7 §6.9)
    if (ev.ctrl && !ev.alt) {
        char lc = (ev.ch >= 'A' && ev.ch <= 'Z') ? static_cast<char>(ev.ch - 'A' + 'a') : ev.ch;
        if (lc == 'c' || lc == 'x') {
            size_t cl = cursor_line();
            size_t ls = line_start(cl);
            size_t ll = line_length(cl);
            size_t copy_len = ll;
            if (ls + copy_len < len_ && buf_[ls + copy_len] == '\n') {
                ++copy_len;
            }
            if (copy_len > 0) {
                size_t clip_len = ttos::gui::utf8::truncate_boundary(
                    buf_ + ls, copy_len, ttos::gui::Wm::CLIPBOARD_MAX);
                (void)ttos::gui::Wm::clipboard_set(buf_ + ls, clip_len, 0);
            } else {
                ttos::gui::Wm::clipboard_clear();
            }
            if (lc == 'x' && copy_len > 0) {
                for (size_t i = ls; i + copy_len <= len_; ++i) {
                    buf_[i] = buf_[i + copy_len];
                }
                len_ -= copy_len;
                buf_[len_] = '\0';
                cursor_ = ls;
                want_col_ = 0;
                modified_ = true;
                return true;
            }
            return false;
        }
        if (lc == 'v') {
            size_t csz = ttos::gui::Wm::clipboard_size();
            if (csz == 0 || len_ >= CAPACITY) {
                return false;
            }
            if (csz > ttos::gui::Wm::CLIPBOARD_MAX) {
                csz = ttos::gui::Wm::CLIPBOARD_MAX;
            }
            char* tmp = static_cast<char*>(kmalloc(csz));
            if (!tmp) {
                return false;
            }
            size_t got = ttos::gui::Wm::clipboard_get(tmp, csz);
            if (got > csz) {
                got = csz;
            }
            // Strip '\r' in-place (spec rev 7 §6.9)
            size_t out_n = 0;
            for (size_t i = 0; i < got; ++i) {
                if (tmp[i] != '\r') {
                    tmp[out_n++] = tmp[i];
                }
            }
            bool changed = insert(tmp, out_n);
            ttos::gui::detail::secure_zero(tmp, csz);
            kfree(tmp);
            return changed;
        }
    }

    switch (ev.special) {
        case KeySpecial::ENTER: {
            size_t cl = cursor_line();
            size_t ls = line_start(cl);
            size_t indent = 0;
            while (ls + indent < cursor_ && buf_[ls + indent] == ' ' && indent < 64) {
                ++indent;
            }
            char tmp[66];
            tmp[0] = '\n';
            for (size_t i = 0; i < indent; ++i) {
                tmp[1 + i] = ' ';
            }
            return insert(tmp, 1 + indent);
        }

        case KeySpecial::TAB:
            return insert("    ", 4);

        case KeySpecial::BACKSPACE: {
            if (cursor_ == 0) {
                return false;
            }
            size_t prev = ttos::gui::utf8::prev_cp(buf_, cursor_);
            size_t del = cursor_ - prev;
            for (size_t i = prev; i + del <= len_; ++i) {
                buf_[i] = buf_[i + del];
            }
            cursor_ = prev;
            len_ -= del;
            buf_[len_] = '\0';
            want_col_ = cursor_col();
            modified_ = true;
            return true;
        }

        case KeySpecial::DELETE: {
            if (cursor_ >= len_) {
                return false;
            }
            size_t next = ttos::gui::utf8::next_cp(buf_, len_, cursor_);
            size_t del = next - cursor_;
            for (size_t i = cursor_; i + del <= len_; ++i) {
                buf_[i] = buf_[i + del];
            }
            len_ -= del;
            buf_[len_] = '\0';
            want_col_ = cursor_col();
            modified_ = true;
            return true;
        }

        case KeySpecial::LEFT:
            if (cursor_ == 0) {
                return false;
            }
            cursor_ = ttos::gui::utf8::prev_cp(buf_, cursor_);
            want_col_ = cursor_col();
            return true;

        case KeySpecial::RIGHT:
            if (cursor_ >= len_) {
                return false;
            }
            cursor_ = ttos::gui::utf8::next_cp(buf_, len_, cursor_);
            want_col_ = cursor_col();
            return true;

        case KeySpecial::UP: {
            size_t cl = cursor_line();
            if (cl == 0) {
                return false;
            }
            size_t target = cl - 1;
            size_t ls = line_start(target);
            size_t ll = line_length(target);
            cursor_ = ls + ttos::gui::utf8::byte_offset_for_col(buf_ + ls, ll, want_col_);
            return true;
        }

        case KeySpecial::DOWN: {
            size_t cl = cursor_line();
            size_t lc = line_count();
            if (cl + 1 >= lc) {
                return false;
            }
            size_t target = cl + 1;
            size_t ls = line_start(target);
            size_t ll = line_length(target);
            cursor_ = ls + ttos::gui::utf8::byte_offset_for_col(buf_ + ls, ll, want_col_);
            return true;
        }

        case KeySpecial::HOME: {
            size_t ls = line_start(cursor_line());
            if (cursor_ == ls) {
                return false;
            }
            cursor_ = ls;
            want_col_ = 0;
            return true;
        }

        case KeySpecial::END: {
            size_t cl = cursor_line();
            size_t le = line_start(cl) + line_length(cl);
            if (cursor_ == le) {
                return false;
            }
            cursor_ = le;
            want_col_ = cursor_col();
            return true;
        }

        case KeySpecial::PAGE_UP: {
            size_t cl = cursor_line();
            size_t target = (cl > page_lines) ? (cl - page_lines) : 0;
            if (target == cl) {
                return false;
            }
            size_t ls = line_start(target);
            size_t ll = line_length(target);
            cursor_ = ls + ttos::gui::utf8::byte_offset_for_col(buf_ + ls, ll, want_col_);
            return true;
        }

        case KeySpecial::PAGE_DOWN: {
            size_t cl = cursor_line();
            size_t lc = line_count();
            size_t target = cl + page_lines;
            if (target >= lc) {
                target = lc - 1;
            }
            if (target == cl) {
                return false;
            }
            size_t ls = line_start(target);
            size_t ll = line_length(target);
            cursor_ = ls + ttos::gui::utf8::byte_offset_for_col(buf_ + ls, ll, want_col_);
            return true;
        }

        default:
            break;
    }

    if (!ev.ctrl && !ev.alt) {
        uint32_t cp = (ev.cp != 0) ? ev.cp : static_cast<uint32_t>(static_cast<uint8_t>(ev.ch));
        if (ttos::gui::utf8::is_printable_cp(cp)) {
            char tmp[4];
            size_t n = ttos::gui::utf8::encode_cp(cp, tmp);
            if (n > 0) {
                return insert(tmp, n);
            }
        }
    }

    return false;
}

bool TextBuffer::modified() const { return modified_; }
void TextBuffer::set_modified(bool modified) { modified_ = modified; }
size_t TextBuffer::scroll_line() const { return scroll_; }

void TextBuffer::set_scroll_line(size_t line) {
    size_t lc = line_count();
    scroll_ = (line >= lc) ? (lc - 1) : line;
}

void TextBuffer::ensure_cursor_visible(size_t visible_lines) {
    if (visible_lines == 0) {
        return;
    }
    size_t cl = cursor_line();
    if (cl < scroll_) {
        scroll_ = cl;
    } else if (cl >= scroll_ + visible_lines) {
        scroll_ = cl - visible_lines + 1;
    }
}

size_t text_area_visible_lines(const Rect& r) {
    int ih = r.h - TEXT_AREA_PAD_Y * 2;
    if (ih < TEXT_AREA_LINE_H) {
        return (ih >= LINE_H) ? 1 : 0;
    }
    return static_cast<size_t>(ih / TEXT_AREA_LINE_H);
}

void draw_text_area(Canvas& c, const Rect& r, const TextBuffer& buf, bool focused,
                    bool line_numbers, Highlighter hl) {
    if (r.w <= 0 || r.h <= 0) {
        return;
    }
    const ThemePalette& t = c.theme();
    c.fill_round_rect(r.x, r.y, r.w, r.h, 6, t.win_bg);
    c.stroke_round_rect(r.x, r.y, r.w, r.h, 6, 1, focused ? t.accent : t.surface_border);

    int gutter_w = line_numbers ? TEXT_AREA_GUTTER : 0;
    int text_x = r.x + (line_numbers ? (gutter_w + 6) : 8);
    int text_right = r.x + r.w - TEXT_AREA_SB_W - 4;

    if (line_numbers && r.w > gutter_w + TEXT_AREA_SB_W + 8) {
        c.fill_rect(r.x + 1, r.y + 1, gutter_w, r.h - 2, t.surface_subtle);
        c.vline(r.x + 1 + gutter_w, r.y + 1, r.h - 2, t.surface_border);
    }

    size_t vis = text_area_visible_lines(r);
    size_t lc = buf.line_count();
    size_t first = buf.scroll_line();
    if (first >= lc) {
        first = lc - 1;
    }

    size_t cur_l = buf.cursor_line();
    size_t cur_c = buf.cursor_col();
    const char* raw = buf.data();
    size_t total_len = buf.size();
    size_t pos = buf.line_start(first);

    c.push_clip(r.x + 1, r.y + 1, r.w - TEXT_AREA_SB_W - 2, r.h - 2);

    uint32_t hl_colors[256];
    for (size_t row = 0; row < vis && (first + row) < lc; ++row) {
        size_t ln = first + row;
        int ly = r.y + TEXT_AREA_PAD_Y + static_cast<int>(row) * TEXT_AREA_LINE_H;

        size_t line_end = pos;
        while (line_end < total_len && raw[line_end] != '\n') {
            ++line_end;
        }
        size_t llen = line_end - pos;

        if (focused && ln == cur_l && text_right > text_x) {
            c.fill_rect(text_x - 4, ly - 1, text_right - text_x + 4, TEXT_AREA_LINE_H,
                        with_alpha(t.accent, c.dark() ? 24 : 16));
        }

        if (line_numbers) {
            char num_buf[6];
            format_line_number(num_buf, ln + 1);
            c.text(r.x + 6, ly, num_buf,
                   (focused && ln == cur_l) ? t.text_primary : t.text_secondary, false);
        }

        if (llen > 0 && text_right > text_x) {
            c.push_clip(text_x, ly, text_right - text_x, LINE_H);
            if (hl) {
                size_t hl_len = ttos::gui::utf8::truncate_boundary(raw + pos, llen, 256);
                for (size_t k = 0; k < hl_len; ++k) {
                    hl_colors[k] = t.text_primary;
                }
                hl(raw + pos, hl_len, hl_colors, t, c.dark());
                c.text_colored(text_x, ly, raw + pos, hl_len, hl_colors);
                if (llen > hl_len) {
                    size_t hl_cps = ttos::gui::utf8::count_cps(raw + pos, hl_len);
                    c.text_n(text_x + static_cast<int>(hl_cps) * CHAR_W, ly,
                             raw + pos + hl_len, llen - hl_len, t.text_primary, false);
                }
            } else {
                c.text_n(text_x, ly, raw + pos, llen, t.text_primary, false);
            }
            c.pop_clip();
        }

        if (focused && ln == cur_l) {
            int caret_x = text_x + static_cast<int>(cur_c) * CHAR_W;
            if (caret_x >= text_x && caret_x < text_right) {
                c.fill_rect(caret_x, ly, 2, LINE_H, t.accent);
            }
        }

        pos = (line_end < total_len) ? (line_end + 1) : total_len;
    }

    c.pop_clip();

    Rect sb{r.x + r.w - TEXT_AREA_SB_W + 1, r.y + 4, 8, r.h - 8};
    draw_scrollbar(c, sb, lc, vis, first);
}

bool text_area_hit(const Rect& r, const TextBuffer& buf, bool line_numbers,
                   int x, int y, size_t* line, size_t* col) {
    int text_x = r.x + (line_numbers ? (TEXT_AREA_GUTTER + 6) : 8);
    int text_right = r.x + r.w - TEXT_AREA_SB_W - 2;
    int text_top = r.y + TEXT_AREA_PAD_Y;
    int text_bottom = r.y + r.h - TEXT_AREA_PAD_Y;

    if (x < (line_numbers ? (r.x + TEXT_AREA_GUTTER) : r.x) || x >= text_right ||
        y < text_top || y >= text_bottom) {
        return false;
    }

    size_t row = static_cast<size_t>((y - text_top) / TEXT_AREA_LINE_H);
    size_t ln = buf.scroll_line() + row;
    size_t lc = buf.line_count();
    if (ln >= lc) {
        ln = lc - 1;
    }

    size_t ls = buf.line_start(ln);
    size_t ll = buf.line_length(ln);
    size_t max_col = ttos::gui::utf8::count_cps(buf.data() + ls, ll);
    size_t c = 0;
    if (x > text_x) {
        c = static_cast<size_t>((x - text_x + CHAR_W / 2) / CHAR_W);
    }
    if (c > max_col) {
        c = max_col;
    }

    if (line) *line = ln;
    if (col)  *col  = c;
    return true;
}

} // namespace ttos::ui
