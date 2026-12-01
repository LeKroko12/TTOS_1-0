#pragma once

/*
 * TTOS 1.0 - TT-UI Kernel Toolkit: App interface, Canvas, widgets, text models
 *
 * FROZEN INTERFACE (owner of the implementation: wm, kernel/gui/ui.cpp + window server).
 * Consumers: shell_ui (all built-in apps in kernel/apps/).
 *
 * Model (spec §6):
 *   - Every built-in app is a subclass of ttos::ui::App, created by its factory
 *     in the app registry (kernel/apps/registry.hpp) with `new`.
 *   - The window server owns the window (decorations, move, resize, focus,
 *     z-order) and calls the App hooks from the desktop context (pid 0).
 *   - Rendering is immediate mode: paint() draws the WHOLE content area through
 *     the Canvas; the Canvas translates to content coordinates (0,0 = top-left
 *     of the content area, below the title bar) and clips to the damaged region.
 *   - Apps never touch ttos::drivers::Framebuffer directly.
 *   - Widgets are stateless draw helpers + hit tests; state (text, selection,
 *     scroll) lives in the app (LineEdit / TextBuffer for text input).
 *   - No global objects with constructors: create everything at runtime.
 */

#include <stddef.h>
#include <stdint.h>
#include "drivers/keyboard.hpp"
#include "gui/theme.hpp"

namespace ttos::ui {

// Metrics of the built-in 8x16 font (gui/font.hpp), scale 1.
constexpr int CHAR_W      = 8;    // advance, regular
constexpr int CHAR_W_BOLD = 9;    // advance, bold
constexpr int LINE_H      = 16;   // glyph height
constexpr int ROW_H       = 24;   // standard list row / button height
constexpr int PAD         = 12;   // standard inner padding

struct Rect {
    int x;
    int y;
    int w;
    int h;
};
bool rect_contains(const Rect& r, int px, int py);

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
enum class MouseKind : uint8_t {
    MOVE  = 0,
    DOWN  = 1,
    UP    = 2,
    WHEEL = 3,
};

enum : uint8_t {
    MOUSE_LEFT   = 1,
    MOUSE_RIGHT  = 2,
    MOUSE_MIDDLE = 4,
};

struct MouseEvent {
    MouseKind kind;
    uint8_t   buttons;   // buttons currently held (MOUSE_*)
    uint8_t   button;    // button that changed for DOWN/UP, else 0
    uint8_t   clicks;    // DOWN: 2 = double click (<= 400 ms, <= 4 px), else 1
    int       x;         // content-relative
    int       y;
    int       wheel;     // WHEEL: +1 = up, -1 = down
    bool      shift;
    bool      ctrl;
    bool      alt;
};

// ---------------------------------------------------------------------------
// Canvas (implemented by the window server)
// ---------------------------------------------------------------------------
class Canvas {
public:
    virtual ~Canvas();

    virtual int  width() const = 0;     // content area size
    virtual int  height() const = 0;
    virtual const ttos::gui::ThemePalette& theme() const = 0;
    virtual bool dark() const = 0;

    // Colors are 0xAARRGGBB; alpha < 0xFF blends.
    virtual void fill_rect(int x, int y, int w, int h, uint32_t argb) = 0;
    virtual void fill_round_rect(int x, int y, int w, int h, int radius, uint32_t argb) = 0;
    virtual void stroke_rect(int x, int y, int w, int h, int thickness, uint32_t argb) = 0;
    virtual void stroke_round_rect(int x, int y, int w, int h, int radius, int thickness, uint32_t argb) = 0;
    virtual void fill_circle(int cx, int cy, int radius, uint32_t argb) = 0;
    virtual void hline(int x, int y, int w, uint32_t argb) = 0;
    virtual void vline(int x, int y, int h, uint32_t argb) = 0;

    // Text at top-left (x, y), single line, no wrapping, '\n' not interpreted.
    // Text is UTF-8, drawn with the 8x16 font of spec rev 7 §6.10; n counts bytes.
    virtual void text(int x, int y, const char* s, uint32_t argb, bool bold) = 0;
    virtual void text_n(int x, int y, const char* s, size_t n, uint32_t argb, bool bold) = 0;
    // Per-character colors (syntax highlighting), regular weight.
    virtual void text_colored(int x, int y, const char* s, size_t n, const uint32_t* colors) = 0;
    virtual int  text_width(const char* s, bool bold) const = 0;

    // Opaque copy of a pixel block (user surfaces, icons), clipped.
    virtual void blit(int x, int y, const uint32_t* pixels, int w, int h, int stride_px) = 0;

    // Nested clipping in content coordinates (intersected), max depth 8.
    virtual void push_clip(int x, int y, int w, int h) = 0;
    virtual void pop_clip() = 0;
};

// ---------------------------------------------------------------------------
// Window handle (implemented by the window server)
// ---------------------------------------------------------------------------
class Window {
public:
    virtual ~Window();

    virtual uint32_t id() const = 0;
    virtual void invalidate() = 0;                                   // whole content
    virtual void invalidate_rect(int x, int y, int w, int h) = 0;    // content-relative
    virtual void set_title(const char* title) = 0;                   // copied, max 63 chars
    virtual void close() = 0;            // deferred until the current callback returns;
                                         // the server then deletes the App
    virtual int  content_width() const = 0;
    virtual int  content_height() const = 0;
    virtual bool focused() const = 0;
    virtual void focus() = 0;            // raise, un-minimize and focus
};

// ---------------------------------------------------------------------------
// App base class (default hook implementations live in kernel/gui/ui.cpp)
// ---------------------------------------------------------------------------
class App {
public:
    virtual ~App();

    // Called once right after the window was created. Keep the reference.
    virtual void on_create(Window& win);

    // Draw the whole content area. Called whenever any part is damaged.
    virtual void paint(Canvas& canvas) = 0;

    // Mouse events inside the content area (and captured drags that started there).
    virtual void on_mouse(const MouseEvent& ev);

    // Key presses (ev.pressed == true only) while this window has focus and the
    // key is not a global shortcut (spec §6.4).
    virtual void on_key(const ttos::drivers::KeyEvent& ev);

    // Every 100 ms for every open window (also minimized ones).
    virtual void on_tick(uint64_t now_ms);

    virtual void on_resize(int content_w, int content_h);
    virtual void on_focus(bool focused);

    // "Open with": absolute path to show (file or directory). Also called when
    // an already running app is launched again with a path.
    virtual void on_open_path(const char* abs_path);

    // Close button / Alt+F4. Return false to veto (e.g. unsaved changes; the
    // app then shows its own confirmation and calls Window::close() later).
    virtual bool on_close_request();

    // pid of the ring-3 process this window currently fronts (TT-Term: its
    // foreground console process), 0 = none. Clipboard focus rule (spec rev 7
    // §4.7). Default implementation returns 0.
    virtual uint32_t foreground_pid() const;
};

// ---------------------------------------------------------------------------
// Widgets: stateless draw helpers in the "Klassisch Clean" style (theme-aware)
// ---------------------------------------------------------------------------
enum class ButtonKind : uint8_t {
    PRIMARY   = 0,   // accent background, white text
    SECONDARY = 1,   // subtle background, border
    DANGER    = 2,   // red background
    GHOST     = 3,   // text only, hover-less
};

void draw_panel(Canvas& c, const Rect& r);                          // surface_subtle + border, radius 8
void draw_separator(Canvas& c, int x, int y, int w);
void draw_button(Canvas& c, const Rect& r, const char* label, ButtonKind kind, bool enabled);
void draw_label(Canvas& c, int x, int y, const char* text, bool secondary, bool bold);
void draw_badge(Canvas& c, int x, int y, const char* text, uint32_t color);   // pill, returns nothing
void draw_list_row(Canvas& c, const Rect& r, const char* text, const char* right_text,
                   bool selected, uint32_t tag_color);              // tag_color 0 = no tag dot
void draw_progress(Canvas& c, const Rect& r, uint64_t value, uint64_t max, uint32_t color);
void draw_toggle(Canvas& c, const Rect& r, bool on);                // 44x24 recommended
void draw_checkbox(Canvas& c, int x, int y, bool checked, const char* label);
void draw_sparkline(Canvas& c, const Rect& r, const uint8_t* percent_samples, size_t count, uint32_t color);

// Tabs: `count` equal-width segments across r.
void draw_tabs(Canvas& c, const Rect& r, const char* const* labels, int count, int active);
int  tabs_hit(const Rect& r, int count, int x, int y);              // -1 = none

// Vertical scrollbar for a list of `total` rows of which `visible` fit, first row `first`.
void   draw_scrollbar(Canvas& c, const Rect& track, size_t total, size_t visible, size_t first);
size_t scrollbar_first_for(const Rect& track, size_t total, size_t visible, int y);   // click/drag at y

// ---------------------------------------------------------------------------
// LineEdit: single-line text input model (prompt lines, path fields, search)
// ---------------------------------------------------------------------------
class LineEdit {
public:
    static constexpr size_t CAPACITY = 255;

    LineEdit();
    void        clear();
    void        set_text(const char* text);         // truncates to CAPACITY, cursor at end
    const char* text() const;                        // NUL-terminated
    size_t      length() const;
    size_t      cursor() const;
    void        set_cursor(size_t pos);
    bool        insert(const char* text);           // at cursor
    // Handles printable code points ev.cp (0x20..0x7E, >= 0xA0; without ctrl/alt, inserted as UTF-8, spec rev 9 §5.14), BACKSPACE, DELETE, LEFT,
    // RIGHT, HOME, END and the clipboard keys Ctrl+C (copy whole text), Ctrl+X
    // (cut whole text), Ctrl+V (insert the first clipboard line at the cursor).
    // Cursor movement and deletion work on whole UTF-8 code points
    // (spec rev 7 §6.9, §6.10). Returns true if text or cursor changed.
    bool        handle_key(const ttos::drivers::KeyEvent& ev);
    // Secret fields (passwords): Ctrl+C and Ctrl+X do nothing (spec rev 7 §6.9).
    void        set_secret(bool secret);
    bool        secret() const;

private:
    char   buf_[CAPACITY + 1];
    size_t len_;
    size_t cursor_;
    bool   secret_;
};

// password = true renders '*' per character.
void draw_line_edit(Canvas& c, const Rect& r, const LineEdit& edit, bool focused,
                    const char* placeholder, bool password);
// Places the cursor for a click at x inside r. Returns true if the cursor moved.
bool line_edit_click(LineEdit& edit, const Rect& r, int x);

// ---------------------------------------------------------------------------
// TextBuffer: multi-line editor model (TT-Code, notes), max CAPACITY bytes
// ---------------------------------------------------------------------------
class TextBuffer {
public:
    static constexpr size_t CAPACITY = 48 * 1024;   // == TTOS_FILE_MAX

    TextBuffer();                                    // allocates CAPACITY+1 bytes (kmalloc)
    ~TextBuffer();
    TextBuffer(const TextBuffer&) = delete;
    TextBuffer& operator=(const TextBuffer&) = delete;

    bool        ok() const;                          // allocation succeeded
    void        set_text(const char* data, size_t len);   // cursor 0, scroll 0, unmodified
    const char* data() const;                        // NUL-terminated
    size_t      size() const;

    size_t      line_count() const;                  // >= 1
    size_t      line_start(size_t line) const;       // byte offset
    size_t      line_length(size_t line) const;      // without '\n'

    size_t      cursor() const;                      // byte offset
    size_t      cursor_line() const;
    size_t      cursor_col() const;
    void        set_cursor_line_col(size_t line, size_t col);   // clamped

    bool        insert(const char* text, size_t len);
    // printable code points ev.cp as UTF-8 (no ctrl/alt), ENTER (keeps indentation of current line), TAB (4 spaces),
    // BACKSPACE, DELETE, UP, DOWN, LEFT, RIGHT, HOME, END, PAGE_UP, PAGE_DOWN,
    // Ctrl+C (copy current line incl. '\n'), Ctrl+X (cut current line),
    // Ctrl+V (insert clipboard at the cursor, '\r' dropped). cursor()/line_start()/
    // line_length() count bytes, cursor_col()/set_cursor_line_col() count UTF-8
    // code points (spec rev 7 §6.9, §6.10). Returns true if text or cursor changed.
    bool        handle_key(const ttos::drivers::KeyEvent& ev, size_t page_lines);

    bool        modified() const;
    void        set_modified(bool modified);

    size_t      scroll_line() const;                 // first visible line
    void        set_scroll_line(size_t line);
    void        ensure_cursor_visible(size_t visible_lines);

private:
    char*  buf_;
    size_t len_;
    size_t cursor_;
    size_t scroll_;
    size_t want_col_;
    bool   modified_;
};

// Syntax highlighting callback: fill colors[0..len) for one line (len <= 256).
using Highlighter = void (*)(const char* line, size_t len, uint32_t* colors,
                             const ttos::gui::ThemePalette& theme, bool dark);

// Draws visible lines from buf.scroll_line(), optional line-number gutter (5 chars),
// caret when focused, vertical scrollbar. hl may be nullptr (plain text).
void draw_text_area(Canvas& c, const Rect& r, const TextBuffer& buf, bool focused,
                    bool line_numbers, Highlighter hl);
// Maps a click to (line, col). Returns false outside the text.
bool text_area_hit(const Rect& r, const TextBuffer& buf, bool line_numbers,
                   int x, int y, size_t* line, size_t* col);
size_t text_area_visible_lines(const Rect& r);

} // namespace ttos::ui
