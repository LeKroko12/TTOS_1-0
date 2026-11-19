#pragma once

#include <stdint.h>
#include "drivers/keyboard.hpp"
#include "gui/theme.hpp"

namespace ttos::gui {

/**
 * @brief Double-buffered Dirty-Rectangle Desktop Compositor & Window Server.
 *
 * Public entry points used by kmain() (spec sec 6.1):
 *   - Compositor::init(stealth_mode, heap_ok)
 *   - Compositor::handle_key_event(ev)
 *   - Compositor::tick_and_render()
 */
class Compositor {
public:
    static constexpr int TOPBAR_HEIGHT = 28;
    static constexpr int DOCK_HEIGHT   = 56;
    static constexpr int DOCK_MARGIN   = 12;
    static constexpr int TITLEBAR_H    = 36;
    static constexpr int SHADOW_MARGIN = 26;

    static void init(bool stealth_mode, bool heap_ok);
    static void handle_key_event(const ttos::drivers::KeyEvent& ev);
    static void tick_and_render();

    static void toggle_theme();
    static void invalidate_rect(int x, int y, int w, int h);
    static void invalidate_all();
};

} // namespace ttos::gui
