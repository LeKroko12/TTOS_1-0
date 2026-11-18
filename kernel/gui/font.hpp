#pragma once

#include <stdint.h>

namespace ttos::gui {

struct TextStyle {
    uint32_t color        = 0xFF1D1D1F;
    int      scale        = 1;
    bool     bold         = false;
    bool     shadow       = false;
    uint32_t shadow_color = 0x40000000;
};

/**
 * @brief Embedded freestanding anti-aliased bitmap font renderer (8x16 base).
 */
class Font {
public:
    static constexpr int GLYPH_WIDTH  = 8;
    static constexpr int GLYPH_HEIGHT = 16;

    static int char_advance(int scale = 1, bool bold = false);
    static int line_height(int scale = 1);
    static int measure_string(const char* text, int scale = 1, bool bold = false);

    static void draw_char(int x, int y, char c, const TextStyle& style);
    static void draw_string(int x, int y, const char* text, const TextStyle& style);
    static void draw_string(int x, int y, const char* text, uint32_t color, int scale = 1, bool bold = false);
};

} // namespace ttos::gui
