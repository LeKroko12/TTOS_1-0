#include "apps/app_factories.hpp"
#include "apps/common/util.hpp"
#include "apps/registry.hpp"
#include "fs/vfs.hpp"
#include "gui/ui.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "proc/proc.hpp"
#include "ttos/abi/proc.h"
#include "ttos/abi/types.h"

namespace ttos::apps {

namespace {

using ttos::drivers::KeyEvent;
using ttos::drivers::KeySpecial;
using ttos::fs::Vfs;
using ttos::fs::VfsStat;
using ttos::gui::COLOR_INDIGO_ACCENT;
using ttos::gui::COLOR_STATUS_WARN;
using ttos::gui::ThemePalette;
using ttos::gui::Wm;
using ttos::ui::App;
using ttos::ui::ButtonKind;
using ttos::ui::CHAR_W;
using ttos::ui::Canvas;
using ttos::ui::LINE_H;
using ttos::ui::LineEdit;
using ttos::ui::MouseEvent;
using ttos::ui::MouseKind;
using ttos::ui::PAD;
using ttos::ui::Rect;
using ttos::ui::Window;

constexpr size_t MAX_MSGS = 64;
constexpr size_t MSG_CAP  = 384;

struct ChatMsg {
    bool is_user;
    char text[MSG_CAP];
};

struct AiStorage {
    ChatMsg msgs[MAX_MSGS];
};

class AiApp final : public App {
public:
    AiApp();
    ~AiApp() override;

    void on_create(Window& win) override;
    void paint(Canvas& c) override;
    void on_mouse(const MouseEvent& ev) override;
    void on_key(const KeyEvent& ev) override;
    void on_tick(uint64_t now_ms) override;
    void on_resize(int content_w, int content_h) override;
    void on_focus(bool focused) override;

private:
    Window*    win_;
    AiStorage* st_;
    size_t     msg_count_;
    size_t     scroll_from_bottom_;
    bool       dragging_scroll_;
    LineEdit   input_;

    Rect       banner_rect() const;
    Rect       chat_rect() const;
    Rect       input_rect() const;
    Rect       send_rect() const;

    void       add_message(bool is_user, const char* text);
    void       process_query(const char* raw);
    void       drain_pending_queries();

    static size_t count_wrapped_lines(const char* s, size_t cols);
};

AiApp::AiApp()
    : win_(nullptr),
      st_(static_cast<AiStorage*>(kzalloc(sizeof(AiStorage)))),
      msg_count_(0),
      scroll_from_bottom_(0),
      dragging_scroll_(false) {}

AiApp::~AiApp() {
    if (st_) {
        kfree(st_);
        st_ = nullptr;
    }
}

Rect AiApp::banner_rect() const {
    int w = win_ ? win_->content_width() : 600;
    return Rect{PAD, PAD, w - PAD * 2, 32};
}

Rect AiApp::chat_rect() const {
    int w = win_ ? win_->content_width() : 600;
    int h = win_ ? win_->content_height() : 460;
    return Rect{PAD, PAD + 40, w - PAD * 2, h - PAD * 2 - 40 - 38};
}

Rect AiApp::input_rect() const {
    int w = win_ ? win_->content_width() : 600;
    int h = win_ ? win_->content_height() : 460;
    return Rect{PAD, h - PAD - 28, w - PAD * 2 - 96, 28};
}

Rect AiApp::send_rect() const {
    int w = win_ ? win_->content_width() : 600;
    int h = win_ ? win_->content_height() : 460;
    return Rect{w - PAD - 88, h - PAD - 28, 88, 28};
}

void AiApp::on_create(Window& win) {
    win_ = &win;
    add_message(false,
                "Willkommen bei TT-AI! Ich arbeite im Offline-Regelmodus.\n"
                "Tippe 'hilfe' fuer moegliche Befehle.");
    drain_pending_queries();
    win_->invalidate();
}

void AiApp::on_focus(bool focused) {
    if (focused) {
        drain_pending_queries();
    }
    if (win_) {
        win_->invalidate();
    }
}

void AiApp::on_tick(uint64_t) {
    drain_pending_queries();
}

void AiApp::drain_pending_queries() {
    char q[256];
    while (util::dequeue_ai_query(q, sizeof(q))) {
        const char* p = q;
        while (*p != '\0' && util::is_space(*p)) {
            ++p;
        }
        if (*p != '\0') {
            process_query(p);
        }
    }
}

void AiApp::add_message(bool is_user, const char* text) {
    if (!st_ || !text) {
        return;
    }
    if (msg_count_ == MAX_MSGS) {
        for (size_t i = 1; i < MAX_MSGS; ++i) {
            st_->msgs[i - 1] = st_->msgs[i];
        }
        --msg_count_;
    }
    st_->msgs[msg_count_].is_user = is_user;
    util::str_copy(st_->msgs[msg_count_].text, MSG_CAP, text);
    ++msg_count_;
    scroll_from_bottom_ = 0;
    if (win_) {
        win_->invalidate();
    }
}

void AiApp::process_query(const char* raw) {
    if (!raw) {
        return;
    }
    char trimmed[256];
    while (*raw != '\0' && util::is_space(*raw)) {
        ++raw;
    }
    size_t len = util::str_copy(trimmed, sizeof(trimmed), raw);
    while (len > 0 && util::is_space(trimmed[len - 1])) {
        trimmed[--len] = '\0';
    }
    if (len == 0) {
        return;
    }

    add_message(true, trimmed);

    if (util::str_eq_ci(trimmed, "hilfe") || util::str_eq_ci(trimmed, "help") || util::str_eq_ci(trimmed, "?")) {
        add_message(false,
                    "Verfuegbare Befehle im Offline-Regelmodus:\n"
                    "- oeffne <app>      (z.B. oeffne term, code, files)\n"
                    "- dunkel / hell     (Farbschema wechseln)\n"
                    "- starte <prog>     (z.B. starte hello, sysinfo, paint, python)\n"
                    "- zeige prozesse    (laufende Prozesse anzeigen)\n"
                    "- suche <text>      (Apps, /bin und /home durchsuchen)");
        return;
    }

    if (util::str_eq_ci(trimmed, "dunkel") || util::str_eq_ci(trimmed, "dark") ||
        util::str_eq_ci(trimmed, "dark mode")) {
        Wm::set_dark(true);
        add_message(false, "Dunkles Design (Clean Dark) aktiviert.");
        return;
    }

    if (util::str_eq_ci(trimmed, "hell") || util::str_eq_ci(trimmed, "light") ||
        util::str_eq_ci(trimmed, "light mode")) {
        Wm::set_dark(false);
        add_message(false, "Helles Design (Clean Light) aktiviert.");
        return;
    }

    if (util::str_eq_ci(trimmed, "zeige prozesse") || util::str_eq_ci(trimmed, "prozesse") ||
        util::str_eq_ci(trimmed, "ps")) {
        ttos_proc_info_t procs[32]{};
        size_t n = proc::list(procs, 32);
        char reply[MSG_CAP];
        size_t rp = util::str_copy(reply, sizeof(reply), "Aktive Prozesse (");
        rp = util::str_append_uint(reply, rp, sizeof(reply), n);
        rp = util::str_append(reply, rp, sizeof(reply), "):\n");
        for (size_t i = 0; i < n && rp + 32 < sizeof(reply); ++i) {
            rp = util::str_append(reply, rp, sizeof(reply), "  PID ");
            rp = util::str_append_uint(reply, rp, sizeof(reply), procs[i].pid);
            rp = util::str_append(reply, rp, sizeof(reply), ": ");
            rp = util::str_append(reply, rp, sizeof(reply), procs[i].name);
            rp = util::str_append_char(reply, rp, sizeof(reply), '\n');
        }
        if (rp > 0 && reply[rp - 1] == '\n') reply[rp - 1] = '\0';
        add_message(false, reply);
        return;
    }

    if (util::str_starts_with_ci(trimmed, "oeffne ") || util::str_starts_with_ci(trimmed, "open ")) {
        const char* arg = trimmed + (util::str_starts_with_ci(trimmed, "oeffne ") ? 7 : 5);
        while (*arg != '\0' && util::is_space(*arg)) ++arg;

        const AppInfo* match = nullptr;
        size_t n = app_count();
        for (size_t i = 0; i < n; ++i) {
            const AppInfo* a = app_at(i);
            if (!a) continue;
            if (util::str_eq_ci(a->id, arg) || util::str_eq_ci(a->title, arg) ||
                util::str_contains_ci(a->title, arg)) {
                match = a;
                break;
            }
        }
        if (match) {
            Wm::launch(match->id, nullptr);
            char reply[128];
            size_t rp = util::str_copy(reply, sizeof(reply), "Oeffne ");
            rp = util::str_append(reply, rp, sizeof(reply), match->title);
            util::str_append_char(reply, rp, sizeof(reply), '.');
            add_message(false, reply);
        } else {
            char reply[160];
            size_t rp = util::str_copy(reply, sizeof(reply), "Unbekannte App: '");
            rp = util::str_append(reply, rp, sizeof(reply), arg);
            util::str_append(reply, rp, sizeof(reply), "'. Verfuegbar: term, code, files, sec, ai, monitor, settings.");
            add_message(false, reply);
        }
        return;
    }

    if (util::str_starts_with_ci(trimmed, "starte ") || util::str_starts_with_ci(trimmed, "run ")) {
        const char* arg = trimmed + (util::str_starts_with_ci(trimmed, "starte ") ? 7 : 4);
        while (*arg != '\0' && util::is_space(*arg)) ++arg;

        char prog[Vfs::PATH_MAX];
        size_t pi = 0;
        while (arg[pi] != '\0' && !util::is_space(arg[pi]) && pi + 1 < sizeof(prog)) {
            prog[pi] = arg[pi];
            ++pi;
        }
        prog[pi] = '\0';

        const char* rest_args = arg + pi;
        while (*rest_args != '\0' && util::is_space(*rest_args)) ++rest_args;

        char path[Vfs::PATH_MAX];
        if (util::ends_with_ci(prog, ".py")) {
            if (Vfs::normalize("/home", prog, path, sizeof(path)) != TTOS_OK) {
                util::str_copy(path, sizeof(path), prog);
            }
            VfsStat st{};
            VfsStat py_st{};
            if (Vfs::stat(path, &st) == TTOS_OK && st.file_type != fs::VFS_TYPE_DIR &&
                Vfs::stat("/bin/python.elf", &py_st) == TTOS_OK) {
                char cmd[Vfs::PATH_MAX + 64];
                size_t cp = util::str_copy(cmd, sizeof(cmd), "python ");
                cp = util::str_append(cmd, cp, sizeof(cmd), path);
                if (rest_args[0] != '\0') {
                    cp = util::str_append_char(cmd, cp, sizeof(cmd), ' ');
                    util::str_append(cmd, cp, sizeof(cmd), rest_args);
                }
                util::enqueue_term_command(cmd);
                Wm::launch("term", nullptr);
                char reply[300];
                size_t rp = util::str_copy(reply, sizeof(reply), "Starte ");
                rp = util::str_append(reply, rp, sizeof(reply), path);
                util::str_append(reply, rp, sizeof(reply), " mit Python in TT-Term.");
                add_message(false, reply);
                return;
            }
            char reply[300];
            size_t rp = util::str_copy(reply, sizeof(reply), "Python-Skript oder Runtime nicht gefunden: ");
            util::str_append(reply, rp, sizeof(reply), path);
            add_message(false, reply);
            return;
        }

        if (prog[0] == '/') {
            util::str_copy(path, sizeof(path), prog);
        } else {
            size_t pp = util::str_copy(path, sizeof(path), "/bin/");
            pp = util::str_append(path, pp, sizeof(path), prog);
            if (!util::ends_with_ci(prog, ".elf")) {
                util::str_append(path, pp, sizeof(path), ".elf");
            }
        }
        VfsStat st{};
        if (Vfs::stat(path, &st) == TTOS_OK && st.file_type != fs::VFS_TYPE_DIR) {
            if (rest_args[0] != '\0') {
                char cmd[Vfs::PATH_MAX + 64];
                size_t cp = util::str_copy(cmd, sizeof(cmd), prog);
                cp = util::str_append_char(cmd, cp, sizeof(cmd), ' ');
                util::str_append(cmd, cp, sizeof(cmd), rest_args);
                util::enqueue_term_command(cmd);
                Wm::launch("term", nullptr);
            } else {
                Wm::launch("term", path);
            }
            char reply[300];
            size_t rp = util::str_copy(reply, sizeof(reply), "Starte ");
            rp = util::str_append(reply, rp, sizeof(reply), path);
            util::str_append(reply, rp, sizeof(reply), " in TT-Term.");
            add_message(false, reply);
        } else {
            char reply[300];
            size_t rp = util::str_copy(reply, sizeof(reply), "Programm nicht gefunden: ");
            util::str_append(reply, rp, sizeof(reply), path);
            add_message(false, reply);
        }
        return;
    }

    if (util::str_starts_with_ci(trimmed, "suche ") || util::str_starts_with_ci(trimmed, "find ")) {
        const char* arg = trimmed + (util::str_starts_with_ci(trimmed, "suche ") ? 6 : 5);
        while (*arg != '\0' && util::is_space(*arg)) ++arg;

        LaunchResult results[8]{};
        size_t n = launcher_query(arg, results, 8);
        char reply[MSG_CAP];
        size_t rp = util::str_copy(reply, sizeof(reply), "Suchergebnisse fuer '");
        rp = util::str_append(reply, rp, sizeof(reply), arg);
        rp = util::str_append(reply, rp, sizeof(reply), "':\n");

        size_t shown = 0;
        for (size_t i = 0; i < n && rp + 48 < sizeof(reply); ++i) {
            if (results[i].kind == LaunchKind::ASSISTANT) {
                continue;
            }
            const char* k = "ITEM";
            if (results[i].kind == LaunchKind::APP) k = "APP ";
            else if (results[i].kind == LaunchKind::PROGRAM) k = "PROG";
            else if (results[i].kind == LaunchKind::FILE) k = "FILE";
            rp = util::str_append(reply, rp, sizeof(reply), "  [");
            rp = util::str_append(reply, rp, sizeof(reply), k);
            rp = util::str_append(reply, rp, sizeof(reply), "] ");
            rp = util::str_append(reply, rp, sizeof(reply), results[i].title);
            rp = util::str_append(reply, rp, sizeof(reply), " (");
            rp = util::str_append(reply, rp, sizeof(reply), results[i].target);
            rp = util::str_append(reply, rp, sizeof(reply), ")\n");
            ++shown;
        }
        if (shown == 0) {
            util::str_append(reply, rp, sizeof(reply), "  Keine passenden Eintraege gefunden.");
        } else if (rp > 0 && reply[rp - 1] == '\n') {
            reply[rp - 1] = '\0';
        }
        add_message(false, reply);
        return;
    }

    add_message(false,
                "Das habe ich im Offline-Regelmodus nicht als Befehl erkannt.\n"
                "Ein lokales/Host-LLM folgt in Phase 6. Tippe 'hilfe' fuer Befehle\n"
                "(z.B. 'oeffne code', 'dunkel', 'starte hello', 'zeige prozesse', 'suche scanner').");
}

size_t AiApp::count_wrapped_lines(const char* s, size_t cols) {
    if (!s || s[0] == '\0') {
        return 1;
    }
    if (cols == 0) cols = 1;
    size_t lines = 0;
    size_t pos = 0;
    while (s[pos] != '\0') {
        size_t line_len = 0;
        while (s[pos + line_len] != '\0' && s[pos + line_len] != '\n') {
            ++line_len;
        }
        lines += (line_len == 0) ? 1 : ((line_len + cols - 1) / cols);
        pos += line_len;
        if (s[pos] == '\n') {
            ++pos;
            if (s[pos] == '\0') {
                ++lines;
            }
        }
    }
    return lines == 0 ? 1 : lines;
}

void AiApp::paint(Canvas& c) {
    const ThemePalette& theme = c.theme();
    c.fill_rect(0, 0, c.width(), c.height(), theme.win_bg);

    Rect br = banner_rect();
    c.fill_round_rect(br.x, br.y, br.w, br.h, 8, theme.surface_subtle);
    c.stroke_round_rect(br.x, br.y, br.w, br.h, 8, 1, COLOR_INDIGO_ACCENT);
    ui::draw_badge(c, br.x + 10, br.y + 5, "AI", COLOR_INDIGO_ACCENT);
    ui::draw_label(c, br.x + 52, br.y + 8, "Offline-Regelmodus - LLM folgt in Phase 6", false, true);

    Rect cr = chat_rect();
    ui::draw_panel(c, cr);

    if (st_) {
        int text_w = cr.w - 36;
        size_t cols = (text_w > CHAR_W) ? static_cast<size_t>(text_w / CHAR_W) : 20;
        size_t vis_rows = (cr.h > 16) ? static_cast<size_t>((cr.h - 14) / LINE_H) : 1;

        size_t total_rows = 0;
        for (size_t i = 0; i < msg_count_; ++i) {
            total_rows += 1 + count_wrapped_lines(st_->msgs[i].text, cols) + 1;
        }
        size_t max_scroll = (total_rows > vis_rows) ? (total_rows - vis_rows) : 0;
        if (scroll_from_bottom_ > max_scroll) {
            scroll_from_bottom_ = max_scroll;
        }
        size_t first_row = max_scroll - scroll_from_bottom_;

        c.push_clip(cr.x + 4, cr.y + 4, cr.w - 18, cr.h - 8);
        size_t cur_row = 0;
        int base_y = cr.y + 8;

        for (size_t i = 0; i < msg_count_; ++i) {
            const ChatMsg& m = st_->msgs[i];
            // Sender header row
            if (cur_row >= first_row && cur_row < first_row + vis_rows) {
                int y = base_y + static_cast<int>(cur_row - first_row) * LINE_H;
                c.text(cr.x + 12, y, m.is_user ? "Du:" : "TT-AI:",
                       m.is_user ? theme.accent : COLOR_INDIGO_ACCENT, true);
            }
            ++cur_row;

            // Body lines
            size_t pos = 0;
            while (m.text[pos] != '\0') {
                size_t seg_len = 0;
                while (m.text[pos + seg_len] != '\0' && m.text[pos + seg_len] != '\n') {
                    ++seg_len;
                }
                size_t sub_rows = (seg_len == 0) ? 1 : ((seg_len + cols - 1) / cols);
                for (size_t sr = 0; sr < sub_rows; ++sr) {
                    if (cur_row >= first_row && cur_row < first_row + vis_rows) {
                        int y = base_y + static_cast<int>(cur_row - first_row) * LINE_H;
                        size_t off = sr * cols;
                        size_t take = (seg_len > off) ? ((seg_len - off > cols) ? cols : (seg_len - off)) : 0;
                        if (take > 0) {
                            c.text_n(cr.x + 20, y, m.text + pos + off, take, theme.text_primary, false);
                        }
                    }
                    ++cur_row;
                }
                pos += seg_len;
                if (m.text[pos] == '\n') {
                    ++pos;
                }
            }
            // Spacer row
            ++cur_row;
        }
        c.pop_clip();

        Rect sb{cr.x + cr.w - 12, cr.y + 4, 8, cr.h - 8};
        ui::draw_scrollbar(c, sb, total_rows, vis_rows, first_row);
    }

    bool focused = win_ ? win_->focused() : true;
    ui::draw_line_edit(c, input_rect(), input_, focused, "Befehl oder Frage (z.B. 'hilfe')...", false);
    ui::draw_button(c, send_rect(), "Senden", ButtonKind::PRIMARY, true);
}

void AiApp::on_mouse(const MouseEvent& ev) {
    Rect cr = chat_rect();
    int text_w = cr.w - 36;
    size_t cols = (text_w > CHAR_W) ? static_cast<size_t>(text_w / CHAR_W) : 20;
    size_t vis_rows = (cr.h > 16) ? static_cast<size_t>((cr.h - 14) / LINE_H) : 1;

    if (ev.kind == MouseKind::WHEEL && ui::rect_contains(cr, ev.x, ev.y)) {
        if (ev.wheel > 0) scroll_from_bottom_ += 3;
        else if (ev.wheel < 0) scroll_from_bottom_ = (scroll_from_bottom_ >= 3) ? (scroll_from_bottom_ - 3) : 0;
        if (win_) win_->invalidate();
        return;
    }

    Rect sb{cr.x + cr.w - 14, cr.y + 4, 12, cr.h - 8};
    if (ev.kind == MouseKind::UP && (ev.button & ui::MOUSE_LEFT)) {
        dragging_scroll_ = false;
    }
    if ((ev.kind == MouseKind::DOWN && (ev.button & ui::MOUSE_LEFT) && ui::rect_contains(sb, ev.x, ev.y)) ||
        (ev.kind == MouseKind::MOVE && dragging_scroll_)) {
        if (!st_) return;
        dragging_scroll_ = true;
        size_t total_rows = 0;
        for (size_t i = 0; i < msg_count_; ++i) {
            total_rows += 1 + count_wrapped_lines(st_->msgs[i].text, cols) + 1;
        }
        size_t max_scroll = (total_rows > vis_rows) ? (total_rows - vis_rows) : 0;
        size_t first = ui::scrollbar_first_for(sb, total_rows, vis_rows, ev.y);
        scroll_from_bottom_ = (first <= max_scroll) ? (max_scroll - first) : 0;
        if (win_) win_->invalidate();
        return;
    }

    if (ev.kind != MouseKind::DOWN || !(ev.button & ui::MOUSE_LEFT)) {
        return;
    }

    if (ui::rect_contains(input_rect(), ev.x, ev.y)) {
        ui::line_edit_click(input_, input_rect(), ev.x);
        if (win_) win_->invalidate();
    } else if (ui::rect_contains(send_rect(), ev.x, ev.y)) {
        char q[256];
        util::str_copy(q, sizeof(q), input_.text());
        input_.clear();
        process_query(q);
    }
}

void AiApp::on_key(const KeyEvent& ev) {
    if (!ev.pressed) {
        return;
    }
    if (ev.special == KeySpecial::ENTER) {
        char q[256];
        util::str_copy(q, sizeof(q), input_.text());
        input_.clear();
        process_query(q);
        return;
    }
    if (ev.special == KeySpecial::PAGE_UP) {
        scroll_from_bottom_ += 6;
        if (win_) win_->invalidate();
        return;
    }
    if (ev.special == KeySpecial::PAGE_DOWN) {
        scroll_from_bottom_ = (scroll_from_bottom_ >= 6) ? (scroll_from_bottom_ - 6) : 0;
        if (win_) win_->invalidate();
        return;
    }
    if (input_.handle_key(ev) && win_) {
        win_->invalidate();
    }
}

void AiApp::on_resize(int, int) {
    if (win_) {
        win_->invalidate();
    }
}

} // namespace

App* create_ai_app() {
    return new AiApp();
}

} // namespace ttos::apps
