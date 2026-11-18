#pragma once

#include <stdint.h>

namespace ttos::gui {

enum class ThemeMode : uint8_t {
    LIGHT = 0,
    DARK  = 1,
};

/**
 * @brief Theme color definitions matching the "Klassisch Clean" specification.
 */
struct ThemePalette {
    uint32_t bg_grad_top;
    uint32_t bg_grad_bottom;
    uint32_t win_bg;
    uint32_t win_border;
    uint32_t bar_bg;
    uint32_t accent;
    uint32_t text_primary;
    uint32_t text_secondary;
    uint32_t surface_subtle;
    uint32_t surface_border;
};

inline constexpr ThemePalette CLEAN_LIGHT = {
    .bg_grad_top    = 0xFFE8EEF5,
    .bg_grad_bottom = 0xFFC9D6EA,
    .win_bg         = 0xFFFFFFFF,
    .win_border     = 0xFFD0D7DE,
    .bar_bg         = 0xE6F6F8FA, // ~90% opacity frosted light glass
    .accent         = 0xFF007AFF,
    .text_primary   = 0xFF1D1D1F,
    .text_secondary = 0xFF57606A,
    .surface_subtle = 0xFFF3F6FA,
    .surface_border = 0xFFE1E6ED,
};

inline constexpr ThemePalette CLEAN_DARK = {
    .bg_grad_top    = 0xFF161922,
    .bg_grad_bottom = 0xFF0F1117,
    .win_bg         = 0xFF1E222D,
    .win_border     = 0xFF323846,
    .bar_bg         = 0xE6181B24, // ~90% opacity frosted dark glass
    .accent         = 0xFF0A84FF,
    .text_primary   = 0xFFF5F5F7,
    .text_secondary = 0xFF8B949E,
    .surface_subtle = 0xFF262B38,
    .surface_border = 0xFF363D4E,
};

inline const ThemePalette& palette_for(ThemeMode mode) {
    return (mode == ThemeMode::DARK) ? CLEAN_DARK : CLEAN_LIGHT;
}

// macOS-style window traffic lights & status badge constants
inline constexpr uint32_t COLOR_TRAFFIC_CLOSE   = 0xFFFF5F56;
inline constexpr uint32_t COLOR_TRAFFIC_MIN     = 0xFFFFBD2E;
inline constexpr uint32_t COLOR_TRAFFIC_MAX     = 0xFF27C93F;

inline constexpr uint32_t COLOR_STATUS_OK       = 0xFF28CD41;
inline constexpr uint32_t COLOR_STATUS_WARN     = 0xFFFF9F0A;
inline constexpr uint32_t COLOR_STATUS_STEALTH  = 0xFFAF52DE;
inline constexpr uint32_t COLOR_STATUS_INFO     = 0xFF007AFF;
inline constexpr uint32_t COLOR_INDIGO_ACCENT   = 0xFF5856D6;

constexpr uint32_t rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return (static_cast<uint32_t>(a) << 24) |
           (static_cast<uint32_t>(r) << 16) |
           (static_cast<uint32_t>(g) << 8)  |
           static_cast<uint32_t>(b);
}

constexpr uint32_t with_alpha(uint32_t color, uint8_t alpha) {
    return (color & 0x00FFFFFFU) | (static_cast<uint32_t>(alpha) << 24);
}

inline uint32_t blend_argb(uint32_t bg, uint32_t fg) {
    uint32_t a = (fg >> 24) & 0xFFU;
    if (a == 0) {
        return bg;
    }
    if (a == 255) {
        return fg | 0xFF000000U;
    }

    uint32_t inv = 255U - a;
    uint32_t r = (((fg >> 16) & 0xFFU) * a + ((bg >> 16) & 0xFFU) * inv + 127U) / 255U;
    uint32_t g = (((fg >> 8)  & 0xFFU) * a + ((bg >> 8)  & 0xFFU) * inv + 127U) / 255U;
    uint32_t b = ((fg & 0xFFU) * a + (bg & 0xFFU) * inv + 127U) / 255U;
    return 0xFF000000U | (r << 16) | (g << 8) | b;
}

inline uint32_t lerp_color(uint32_t c1, uint32_t c2, uint32_t t_256) {
    if (t_256 >= 256U) {
        return c2;
    }
    uint32_t inv = 256U - t_256;
    uint32_t a = ((((c1 >> 24) & 0xFFU) * inv) + (((c2 >> 24) & 0xFFU) * t_256)) >> 8;
    uint32_t r = ((((c1 >> 16) & 0xFFU) * inv) + (((c2 >> 16) & 0xFFU) * t_256)) >> 8;
    uint32_t g = ((((c1 >> 8)  & 0xFFU) * inv) + (((c2 >> 8)  & 0xFFU) * t_256)) >> 8;
    uint32_t b = (((c1 & 0xFFU) * inv) + ((c2 & 0xFFU) * t_256)) >> 8;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

} // namespace ttos::gui
