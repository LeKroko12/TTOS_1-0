#include "apps/app_factories.hpp"
#include "apps/common/util.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/rtc.hpp"
#include "drivers/timer.hpp"
#include "fs/vfs.hpp"
#include "gui/ui.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "mm/pmm.hpp"
#include "power/power.hpp"
#include "proc/proc.hpp"
#include "ttos/abi/ai.h"
#include "ttos/abi/caps.h"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/net.h"
#include "ttos/abi/proc.h"
#include "ttos/abi/types.h"

namespace ttos::apps {

namespace {

using ttos::drivers::DateTime;
using ttos::drivers::KeyEvent;
using ttos::drivers::KeySpecial;
using ttos::drivers::Rtc;
using ttos::drivers::Timer;
using ttos::fs::TtfsStats;
using ttos::fs::Vfs;
using ttos::fs::VfsDirEntry;
using ttos::fs::VfsStat;
using ttos::gui::COLOR_STATUS_OK;
using ttos::gui::COLOR_STATUS_WARN;
using ttos::gui::NotifyLevel;
using ttos::gui::ThemePalette;
using ttos::gui::Wm;
using ttos::mm::Heap;
using ttos::mm::Pmm;
using ttos::ui::App;
using ttos::ui::CHAR_W;
using ttos::ui::Canvas;
using ttos::ui::LINE_H;
using ttos::ui::LineEdit;
using ttos::ui::MouseEvent;
using ttos::ui::MouseKind;
using ttos::ui::PAD;
using ttos::ui::Rect;
using ttos::ui::Window;

constexpr size_t MAX_SCROLLBACK = 500;
constexpr size_t LINE_CAP       = 256;
constexpr size_t HIST_MAX       = 64;
constexpr size_t DIR_CAP        = 64;

constexpr uint32_t TERM_COL_DEFAULT = 0xFFF5F5F7U;
constexpr uint32_t TERM_COL_PROMPT  = 0xFF34D058U;
constexpr uint32_t TERM_COL_INFO    = 0xFF79C0FFU;
constexpr uint32_t TERM_COL_WARN    = 0xFFFF9F0AU;
constexpr uint32_t TERM_COL_ERR     = 0xFFFF6B6BU;
constexpr uint32_t TERM_COL_MUTED   = 0xFF8B949EU;

const char* const BUILTIN_CMDS[] = {
    "help", "clear", "echo", "history", "clip",
    "pwd", "cd", "ls", "mkdir", "rm", "mv", "cp", "touch",
    "cat", "stat",
    "ps", "kill", "run",
    "open", "files", "monitor", "theme",
    "net", "netcfg", "ping", "ai",
    "sysinfo", "date", "lock", "vault", "sha256", "caps",
    "shutdown", "reboot", "exit",
};
constexpr size_t BUILTIN_CMD_COUNT = sizeof(BUILTIN_CMDS) / sizeof(BUILTIN_CMDS[0]);

struct TermLine {
    uint32_t color;
    char     text[LINE_CAP];
};

struct TermStorage {
    TermLine    lines[MAX_SCROLLBACK];
    char        history[HIST_MAX][256];
    char        script_buf[Vfs::FILE_MAX + 1];
    char        file_scratch[Vfs::FILE_MAX + 1];
    VfsDirEntry dir_entries[DIR_CAP];
};

class TermApp final : public App {
public:
    TermApp();
    ~TermApp() override;

    void on_create(Window& win) override;
    void paint(Canvas& c) override;
    void on_mouse(const MouseEvent& ev) override;
    void on_key(const KeyEvent& ev) override;
    void on_tick(uint64_t now_ms) override;
    void on_resize(int content_w, int content_h) override;
    void on_focus(bool focused) override;
    void on_open_path(const char* abs_path) override;
    uint32_t foreground_pid() const override;

private:
    Window*          win_;
    TermStorage*     st_;
    LineEdit         input_;
    char             cwd_[Vfs::PATH_MAX];
    char             draft_input_[256];

    size_t           line_head_;
    size_t           line_count_;
    bool             open_line_; // true if last line has not received '\n' yet
    size_t           scroll_from_bottom_;

    size_t           hist_count_;
    size_t           hist_pos_;

    uint32_t         fg_pid_;
    proc::Console*   fg_console_;

    bool             script_active_;
    size_t           script_pos_;
    size_t           script_len_;

    enum class PingPhase : uint8_t {
        IDLE = 0,
        RESOLVING,
        PINGING,
        WAIT_NEXT,
    };
    PingPhase        ping_phase_;
    char             ping_host_[256];
    uint8_t          ping_addr_[4];
    uint32_t         ping_count_;
    uint32_t         ping_sent_;
    uint32_t         ping_recv_;
    uint64_t         ping_step_start_ms_;
    uint64_t         ping_last_send_ms_;

    int32_t          ai_req_id_;
    size_t           ai_read_off_;

    bool             blink_on_;
    uint64_t         last_blink_ms_;
    bool             dragging_scroll_;

    Rect             term_rect() const;
    Rect             scroll_track_rect(const Rect& tr) const;

    void             append_line(const char* text, uint32_t color);
    void             append_stream(const char* data, size_t len, uint32_t color);
    void             finish_open_line();
    void             clear_scrollback();
    void             format_prompt(char* out, size_t cap) const;

    void             push_history(const char* cmd);
    void             drain_console();
    void             poll_foreground();
    void             drain_pending_commands();
    void             drain_pending_handoffs();
    void             step_script();
    void             start_script(const char* abs_path);
    void             spawn_fg(const char* abs_path, const char* args);
    void             spawn_with_script(const char* runtime_elf, const char* script_path, const char* rest);
    void             normalize_runtime_args(const char* runtime_elf, const char* args, char* out, size_t cap) const;

    void             exec_line(const char* raw_line);
    void             handle_tab_complete();

    // Built-in command implementations
    void             cmd_help();
    void             cmd_echo(const char* rest);
    void             cmd_cd(const char* arg);
    void             cmd_ls(const char* rest);
    void             cmd_mkdir(const char* arg);
    void             cmd_rm(const char* arg);
    void             cmd_mv(const char* rest);
    void             cmd_cp(const char* rest);
    void             cmd_touch(const char* arg);
    void             cmd_cat(const char* arg);
    void             cmd_stat(const char* arg);
    void             cmd_ps();
    void             cmd_kill(const char* arg);
    void             cmd_run(const char* rest);
    void             cmd_open(const char* arg);
    void             cmd_theme(const char* arg);
    void             cmd_net();
    void             cmd_netcfg(const char* rest);
    void             cmd_ping(const char* rest);
    void             poll_ping(uint64_t now_ms);
    void             send_next_ping(uint64_t now_ms);
    void             finish_ping();
    void             cmd_ai(const char* rest);
    void             poll_ai();
    void             cmd_sysinfo();
    void             cmd_date();
    void             cmd_lock();
    void             cmd_vault(const char* rest);
    void             cmd_clip(const char* rest);
    void             cmd_sha256(const char* rest);
    void             cmd_caps(const char* arg);

    static size_t    next_token(const char* s, size_t& pos, char* out, size_t cap);
    static size_t    visual_rows_for(const char* s, size_t cols, bool include_empty);
};

TermApp::TermApp()
    : win_(nullptr),
      st_(static_cast<TermStorage*>(kzalloc(sizeof(TermStorage)))),
      line_head_(0),
      line_count_(0),
      open_line_(false),
      scroll_from_bottom_(0),
      hist_count_(0),
      hist_pos_(0),
      fg_pid_(0),
      fg_console_(nullptr),
      script_active_(false),
      script_pos_(0),
      script_len_(0),
      ping_phase_(PingPhase::IDLE),
      ping_count_(0),
      ping_sent_(0),
      ping_recv_(0),
      ping_step_start_ms_(0),
      ping_last_send_ms_(0),
      ai_req_id_(0),
      ai_read_off_(0),
      blink_on_(true),
      last_blink_ms_(0),
      dragging_scroll_(false) {
    util::str_copy(cwd_, sizeof(cwd_), "/home");
    draft_input_[0] = '\0';
    ping_host_[0] = '\0';
    util::mem_zero(ping_addr_, sizeof(ping_addr_));
}

TermApp::~TermApp() {
    if (ai_req_id_ > 0) {
        ttai_cancel(ai_req_id_);
        ai_req_id_ = 0;
    }
    if (ping_phase_ != PingPhase::IDLE) {
        ttnet_cancel(TTNET_OWNER_TERM);
        ping_phase_ = PingPhase::IDLE;
    }
    if (fg_console_) {
        proc::console_release(fg_console_);
        fg_console_ = nullptr;
    }
    if (st_) {
        kfree(st_);
        st_ = nullptr;
    }
}

uint32_t TermApp::foreground_pid() const {
    return fg_pid_;
}

void TermApp::on_create(Window& win) {
    win_ = &win;
    last_blink_ms_ = Timer::uptime_ms();
    append_line("TT-Shell (TTOS 1.0) - Gib 'help' fuer Befehle ein.", TERM_COL_INFO);
    drain_pending_handoffs();
    drain_pending_commands();
    win_->invalidate();
}

Rect TermApp::term_rect() const {
    int w = win_ ? win_->content_width() : 720;
    int h = win_ ? win_->content_height() : 440;
    return Rect{PAD, 36, w - PAD * 2, h - 36 - PAD};
}

Rect TermApp::scroll_track_rect(const Rect& tr) const {
    return Rect{tr.x + tr.w - 10, tr.y + 4, 6, tr.h - 8};
}

void TermApp::finish_open_line() {
    open_line_ = false;
}

void TermApp::append_line(const char* text, uint32_t color) {
    if (!st_) {
        return;
    }
    open_line_ = false;
    size_t idx = (line_head_ + line_count_) % MAX_SCROLLBACK;
    if (line_count_ == MAX_SCROLLBACK) {
        line_head_ = (line_head_ + 1) % MAX_SCROLLBACK;
    } else {
        ++line_count_;
    }
    st_->lines[idx].color = color;
    util::str_copy(st_->lines[idx].text, LINE_CAP, text ? text : "");
    scroll_from_bottom_ = 0;
}

void TermApp::append_stream(const char* data, size_t len, uint32_t color) {
    if (!st_ || !data || len == 0) {
        return;
    }
    for (size_t i = 0; i < len; ++i) {
        char ch = data[i];
        if (ch == '\r') {
            continue;
        }
        if (ch == '\n') {
            if (!open_line_) {
                append_line("", color);
            }
            open_line_ = false;
            continue;
        }
        if (ch == '\t') {
            for (int sp = 0; sp < 4; ++sp) {
                char space = ' ';
                append_stream(&space, 1, color);
            }
            continue;
        }
        if (ch == '\b') {
            if (open_line_ && line_count_ > 0) {
                size_t last = (line_head_ + line_count_ - 1) % MAX_SCROLLBACK;
                size_t l = util::str_len(st_->lines[last].text);
                if (l > 0) {
                    while (l > 1 && (static_cast<uint8_t>(st_->lines[last].text[l - 1]) & 0xC0U) == 0x80U) {
                        --l;
                    }
                    st_->lines[last].text[l - 1] = '\0';
                }
            }
            continue;
        }
        uint8_t ub = static_cast<uint8_t>(ch);
        if (ub < 0x20U || ub == 0x7FU) {
            ch = '.';
            ub = '.';
        }
        if (!open_line_ || line_count_ == 0) {
            append_line("", color);
            open_line_ = true;
        }
        size_t last = (line_head_ + line_count_ - 1) % MAX_SCROLLBACK;
        size_t l = util::str_len(st_->lines[last].text);
        size_t need = 1;
        if (ub >= 0xC0U) {
            if ((ub & 0xE0U) == 0xC0U) need = 2;
            else if ((ub & 0xF0U) == 0xE0U) need = 3;
            else if ((ub & 0xF8U) == 0xF0U) need = 4;
        }
        if (l + need >= LINE_CAP) {
            append_line("", color);
            open_line_ = true;
            last = (line_head_ + line_count_ - 1) % MAX_SCROLLBACK;
            l = 0;
        }
        st_->lines[last].text[l] = ch;
        st_->lines[last].text[l + 1] = '\0';
        st_->lines[last].color = color;
    }
    scroll_from_bottom_ = 0;
}

void TermApp::clear_scrollback() {
    line_head_ = 0;
    line_count_ = 0;
    open_line_ = false;
    scroll_from_bottom_ = 0;
}

void TermApp::format_prompt(char* out, size_t cap) const {
    size_t p = util::str_copy(out, cap, "ttos:");
    p = util::str_append(out, p, cap, cwd_);
    util::str_append(out, p, cap, "$ ");
}

size_t TermApp::visual_rows_for(const char* s, size_t cols, bool include_empty) {
    size_t byte_len = util::str_len(s);
    size_t cp_len = util::utf8_count_cols(s, byte_len);
    if (cp_len == 0) {
        return include_empty ? 1 : 0;
    }
    if (cols == 0) {
        cols = 1;
    }
    return (cp_len + cols - 1) / cols;
}

void TermApp::paint(Canvas& c) {
    const ThemePalette& theme = c.theme();
    int cw = c.width();
    int ch = c.height();

    c.fill_rect(0, 0, cw, ch, theme.win_bg);

    // Header status bar
    char hdr[320];
    size_t hp = util::str_copy(hdr, sizeof(hdr), "CWD: ");
    util::str_append(hdr, hp, sizeof(hdr), cwd_);
    ui::draw_label(c, PAD, 10, hdr, false, true);

    if (fg_pid_ != 0) {
        char pbadge[48];
        char pname[32];
        if (!proc::name_of(fg_pid_, pname, sizeof(pname))) {
            util::str_copy(pname, sizeof(pname), "proc");
        }
        size_t bp = util::str_copy(pbadge, sizeof(pbadge), "PID ");
        bp = util::str_append_uint(pbadge, bp, sizeof(pbadge), fg_pid_);
        bp = util::str_append(pbadge, bp, sizeof(pbadge), " (");
        bp = util::str_append(pbadge, bp, sizeof(pbadge), pname);
        util::str_append(pbadge, bp, sizeof(pbadge), ")");
        ui::draw_badge(c, cw - PAD - 220, 8, pbadge, COLOR_STATUS_WARN);
    } else if (ping_phase_ != PingPhase::IDLE) {
        ui::draw_badge(c, cw - PAD - 120, 8, "PING", COLOR_STATUS_WARN);
    } else {
        ui::draw_label(c, cw - PAD - 240, 10, "Ctrl+L Clear | Tab Complete", true, false);
    }

    Rect tr = term_rect();
    uint32_t term_bg = c.dark() ? 0xFF12151EU : 0xFF1A1E29U;
    c.fill_round_rect(tr.x, tr.y, tr.w, tr.h, 8, term_bg);
    c.stroke_round_rect(tr.x, tr.y, tr.w, tr.h, 8, 1, theme.surface_border);

    if (!st_) {
        c.text(tr.x + 12, tr.y + 12, "Speicherfehler", TERM_COL_ERR, true);
        return;
    }

    int text_x = tr.x + 10;
    int text_w = tr.w - 26;
    size_t cols = (text_w > CHAR_W) ? static_cast<size_t>(text_w / CHAR_W) : 10;
    size_t vis_rows = (tr.h > 16) ? static_cast<size_t>((tr.h - 14) / LINE_H) : 1;

    // Build active input line text
    char prompt_buf[300];
    if (fg_pid_ == 0) {
        format_prompt(prompt_buf, sizeof(prompt_buf));
    } else {
        util::str_copy(prompt_buf, sizeof(prompt_buf), "> ");
    }
    size_t prompt_len = util::str_len(prompt_buf);

    char active_line[560];
    size_t ap = util::str_copy(active_line, sizeof(active_line), prompt_buf);
    util::str_append(active_line, ap, sizeof(active_line), input_.text());
    size_t prompt_cols = util::utf8_count_cols(prompt_buf, prompt_len);
    size_t cursor_col_idx = prompt_cols + util::utf8_count_cols(input_.text(), input_.cursor());

    size_t total_rows = 0;
    for (size_t i = 0; i < line_count_; ++i) {
        size_t idx = (line_head_ + i) % MAX_SCROLLBACK;
        total_rows += visual_rows_for(st_->lines[idx].text, cols, true);
    }
    size_t active_rows = visual_rows_for(active_line, cols, true);
    total_rows += active_rows;

    size_t max_scroll = (total_rows > vis_rows) ? (total_rows - vis_rows) : 0;
    if (scroll_from_bottom_ > max_scroll) {
        scroll_from_bottom_ = max_scroll;
    }
    size_t first_vis_row = max_scroll - scroll_from_bottom_;

    c.push_clip(tr.x + 4, tr.y + 4, tr.w - 18, tr.h - 8);

    size_t cur_row = 0;
    int base_y = tr.y + 8;

    for (size_t i = 0; i < line_count_; ++i) {
        size_t idx = (line_head_ + i) % MAX_SCROLLBACK;
        const char* txt = st_->lines[idx].text;
        uint32_t col = st_->lines[idx].color;
        size_t len = util::str_len(txt);
        size_t rows = visual_rows_for(txt, cols, true);

        size_t off = 0;
        for (size_t r = 0; r < rows; ++r) {
            size_t seg = (off < len) ? util::utf8_advance_cols(txt + off, len - off, cols) : 0;
            if (cur_row >= first_vis_row && cur_row < first_vis_row + vis_rows) {
                int y = base_y + static_cast<int>(cur_row - first_vis_row) * LINE_H;
                if (seg > 0) {
                    c.text_n(text_x, y, txt + off, seg, col, false);
                }
            }
            off += seg;
            ++cur_row;
        }
    }

    // Active prompt/input line
    size_t act_len = util::str_len(active_line);
    size_t act_cp_len = util::utf8_count_cols(active_line, act_len);
    size_t act_off = 0;
    for (size_t r = 0; r < active_rows; ++r) {
        size_t seg = (act_off < act_len) ? util::utf8_advance_cols(active_line + act_off, act_len - act_off, cols) : 0;
        if (cur_row >= first_vis_row && cur_row < first_vis_row + vis_rows) {
            int y = base_y + static_cast<int>(cur_row - first_vis_row) * LINE_H;
            if (seg > 0) {
                if (act_off < prompt_len) {
                    size_t p_seg = (prompt_len - act_off < seg) ? (prompt_len - act_off) : seg;
                    c.text_n(text_x, y, active_line + act_off, p_seg, TERM_COL_PROMPT, true);
                    if (seg > p_seg) {
                        size_t p_cols = util::utf8_count_cols(active_line + act_off, p_seg);
                        int px = text_x + static_cast<int>(p_cols) * CHAR_W;
                        c.text_n(px, y, active_line + act_off + p_seg, seg - p_seg, TERM_COL_DEFAULT, false);
                    }
                } else {
                    c.text_n(text_x, y, active_line + act_off, seg, TERM_COL_DEFAULT, false);
                }
            }

            // Draw caret if cursor falls on this visual row
            size_t row_cp_start = r * cols;
            size_t row_cp_end = row_cp_start + cols;
            if (win_ && win_->focused() && blink_on_ &&
                cursor_col_idx >= row_cp_start &&
                (cursor_col_idx < row_cp_end || (r + 1 == active_rows && cursor_col_idx == act_cp_len))) {
                size_t col_in_row = cursor_col_idx - row_cp_start;
                int cx = text_x + static_cast<int>(col_in_row) * CHAR_W;
                c.fill_rect(cx, y + 1, 2, LINE_H - 2, TERM_COL_PROMPT);
            }
        }
        act_off += seg;
        ++cur_row;
    }

    c.pop_clip();

    Rect sb = scroll_track_rect(tr);
    ui::draw_scrollbar(c, sb, total_rows, vis_rows, first_vis_row);
}

void TermApp::on_mouse(const MouseEvent& ev) {
    Rect tr = term_rect();
    Rect sb = scroll_track_rect(tr);

    if (ev.kind == MouseKind::WHEEL) {
        if (ev.wheel > 0) {
            scroll_from_bottom_ += 3;
        } else if (ev.wheel < 0) {
            scroll_from_bottom_ = (scroll_from_bottom_ >= 3) ? (scroll_from_bottom_ - 3) : 0;
        }
        if (win_) {
            win_->invalidate();
        }
        return;
    }

    int text_w = tr.w - 26;
    size_t cols = (text_w > CHAR_W) ? static_cast<size_t>(text_w / CHAR_W) : 10;
    size_t vis_rows = (tr.h > 16) ? static_cast<size_t>((tr.h - 14) / LINE_H) : 1;

    if (ev.kind == MouseKind::UP && (ev.button & ui::MOUSE_LEFT)) {
        dragging_scroll_ = false;
        return;
    }

    if ((ev.kind == MouseKind::DOWN && (ev.button & ui::MOUSE_LEFT) && ui::rect_contains(sb, ev.x, ev.y)) ||
        (ev.kind == MouseKind::MOVE && dragging_scroll_)) {
        if (!st_) {
            return;
        }
        dragging_scroll_ = true;
        size_t total_rows = 1;
        for (size_t i = 0; i < line_count_; ++i) {
            size_t idx = (line_head_ + i) % MAX_SCROLLBACK;
            total_rows += visual_rows_for(st_->lines[idx].text, cols, true);
        }
        size_t max_scroll = (total_rows > vis_rows) ? (total_rows - vis_rows) : 0;
        size_t first = ui::scrollbar_first_for(sb, total_rows, vis_rows, ev.y);
        scroll_from_bottom_ = (first <= max_scroll) ? (max_scroll - first) : 0;
        if (win_) {
            win_->invalidate();
        }
    }
}

void TermApp::push_history(const char* cmd) {
    if (!st_ || !cmd || cmd[0] == '\0') {
        return;
    }
    if (hist_count_ > 0 && util::str_eq(st_->history[hist_count_ - 1], cmd)) {
        hist_pos_ = hist_count_;
        return;
    }
    if (hist_count_ == HIST_MAX) {
        for (size_t i = 1; i < HIST_MAX; ++i) {
            util::str_copy(st_->history[i - 1], 256, st_->history[i]);
        }
        --hist_count_;
    }
    util::str_copy(st_->history[hist_count_++], 256, cmd);
    hist_pos_ = hist_count_;
}

void TermApp::drain_console() {
    if (!fg_console_) {
        return;
    }
    char buf[256];
    for (;;) {
        size_t n = proc::console_read_out(fg_console_, buf, sizeof(buf));
        if (n == 0) {
            break;
        }
        append_stream(buf, n, TERM_COL_DEFAULT);
        if (win_) {
            win_->invalidate();
        }
    }
}

void TermApp::poll_foreground() {
    if (fg_pid_ == 0) {
        return;
    }
    drain_console();

    int64_t code = 0;
    if (proc::poll_exit(fg_pid_, &code)) {
        drain_console();
        finish_open_line();
        if (code != 0) {
            char msg[64];
            size_t p = util::str_copy(msg, sizeof(msg), "[Prozess beendet mit Code ");
            p = util::str_append_int(msg, p, sizeof(msg), code);
            util::str_append(msg, p, sizeof(msg), "]");
            append_line(msg, code == -9 ? TERM_COL_WARN : TERM_COL_ERR);
        }
        if (fg_console_) {
            proc::console_release(fg_console_);
            fg_console_ = nullptr;
        }
        fg_pid_ = 0;
        if (win_) {
            win_->invalidate();
        }
        step_script();
        if (fg_pid_ == 0) {
            drain_pending_commands();
        }
    }
}

void TermApp::drain_pending_commands() {
    if (fg_pid_ != 0 || script_active_ || ping_phase_ != PingPhase::IDLE || ai_req_id_ > 0) {
        return;
    }
    char cmd[256];
    while (fg_pid_ == 0 && !script_active_ && ping_phase_ == PingPhase::IDLE && ai_req_id_ <= 0 &&
           util::dequeue_term_command(cmd, sizeof(cmd))) {
        char pbuf[560];
        format_prompt(pbuf, sizeof(pbuf));
        util::str_append(pbuf, util::str_len(pbuf), sizeof(pbuf), cmd);
        append_line(pbuf, TERM_COL_PROMPT);
        push_history(cmd);
        exec_line(cmd);
    }
    if (win_) {
        win_->invalidate();
    }
}

void TermApp::drain_pending_handoffs() {
    char line[256];
    char sender[32];
    bool changed = false;
    while (util::dequeue_term_handoff(line, sizeof(line), sender, sizeof(sender))) {
        input_.set_text(line);
        draft_input_[0] = '\0';
        hist_pos_ = hist_count_;
        char info[96];
        size_t ip = util::str_copy(info, sizeof(info), "Uebergeben von ");
        ip = util::str_append(info, ip, sizeof(info), sender);
        util::str_append(info, ip, sizeof(info), ": Enter startet");
        append_line(info, TERM_COL_INFO);
        changed = true;
    }
    if (changed && win_) {
        win_->invalidate();
    }
}

void TermApp::on_tick(uint64_t now_ms) {
    poll_foreground();
    poll_ping(now_ms);
    poll_ai();
    drain_pending_handoffs();
    if (fg_pid_ == 0 && !script_active_ && ping_phase_ == PingPhase::IDLE && ai_req_id_ <= 0) {
        drain_pending_commands();
    }
    if (now_ms - last_blink_ms_ >= 500ULL) {
        last_blink_ms_ = now_ms;
        blink_on_ = !blink_on_;
        if (win_ && win_->focused()) {
            win_->invalidate();
        }
    }
}

void TermApp::on_resize(int, int) {
    if (win_) {
        win_->invalidate();
    }
}

void TermApp::on_focus(bool focused) {
    if (focused) {
        blink_on_ = true;
        last_blink_ms_ = Timer::uptime_ms();
        drain_pending_handoffs();
        drain_pending_commands();
    }
    if (win_) {
        win_->invalidate();
    }
}

void TermApp::on_open_path(const char* abs_path) {
    if (!abs_path || abs_path[0] == '\0') {
        return;
    }
    VfsStat st{};
    int rc = Vfs::stat(abs_path, &st);
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        if (win_) win_->invalidate();
        return;
    }
    if (st.file_type == fs::VFS_TYPE_DIR) {
        util::str_copy(cwd_, sizeof(cwd_), abs_path);
        char msg[300];
        size_t p = util::str_copy(msg, sizeof(msg), "cd ");
        util::str_append(msg, p, sizeof(msg), cwd_);
        append_line(msg, TERM_COL_INFO);
    } else if (util::ends_with_ci(abs_path, ".elf")) {
        spawn_fg(abs_path, nullptr);
    } else if (util::ends_with_ci(abs_path, ".ttsh")) {
        start_script(abs_path);
    } else if (util::ends_with_ci(abs_path, ".py")) {
        spawn_fg("/bin/python.elf", abs_path);
    } else if (util::ends_with_ci(abs_path, ".js") ||
               util::ends_with_ci(abs_path, ".mjs") ||
               util::ends_with_ci(abs_path, ".ts")) {
        spawn_fg("/bin/qjs.elf", abs_path);
    } else {
        char msg[300];
        size_t p = util::str_copy(msg, sizeof(msg), "Pfad: ");
        util::str_append(msg, p, sizeof(msg), abs_path);
        append_line(msg, TERM_COL_INFO);
    }
    if (win_) {
        win_->invalidate();
    }
}

void TermApp::on_key(const KeyEvent& ev) {
    if (!ev.pressed) {
        return;
    }

    blink_on_ = true;
    last_blink_ms_ = Timer::uptime_ms();

    if (ev.ctrl && (ev.ch == 'l' || ev.ch == 'L')) {
        clear_scrollback();
        if (win_) win_->invalidate();
        return;
    }

    if (ev.ctrl && ev.shift && (ev.ch == 'c' || ev.ch == 'C')) {
        const char* txt = input_.text();
        Wm::clipboard_set(txt, util::str_len(txt), 0);
        return;
    }

    if (ev.ctrl && ev.shift && (ev.ch == 'v' || ev.ch == 'V')) {
        char clip[LineEdit::CAPACITY + 1];
        size_t n = Wm::clipboard_get(clip, sizeof(clip) - 1);
        if (n >= sizeof(clip)) {
            n = sizeof(clip) - 1;
        }
        size_t w = 0;
        for (size_t i = 0; i < n; ++i) {
            uint8_t b = static_cast<uint8_t>(clip[i]);
            if (b == '\n' || b == '\r') {
                break;
            }
            if (b < 0x20U || b == 0x7FU) {
                continue;
            }
            clip[w++] = static_cast<char>(b);
        }
        while (w > 0 && (static_cast<uint8_t>(clip[w - 1]) & 0xC0U) == 0x80U) {
            // Only drop trailing incomplete continuation bytes if cut mid-codepoint at buffer cap
            if (n < sizeof(clip) - 1) {
                break;
            }
            --w;
        }
        if (w > 0 && n == sizeof(clip) - 1 && (static_cast<uint8_t>(clip[w - 1]) & 0xC0U) == 0xC0U) {
            --w;
        }
        clip[w] = '\0';
        if (w > 0 && input_.insert(clip)) {
            scroll_from_bottom_ = 0;
            if (win_) win_->invalidate();
        }
        return;
    }

    if (ping_phase_ != PingPhase::IDLE) {
        if (ev.ctrl && (ev.ch == 'c' || ev.ch == 'C')) {
            script_active_ = false;
            ttnet_cancel(TTNET_OWNER_TERM);
            append_line("^C", TERM_COL_WARN);
            finish_ping();
            if (win_) win_->invalidate();
        }
        return;
    }

    if (fg_pid_ != 0) {
        if (ev.ctrl && (ev.ch == 'c' || ev.ch == 'C')) {
            script_active_ = false;
            append_stream("^C\n", 3, TERM_COL_WARN);
            proc::kill(fg_pid_);
            poll_foreground();
            if (win_) win_->invalidate();
            return;
        }
        if (ev.ctrl && (ev.ch == 'd' || ev.ch == 'D')) {
            if (fg_console_) {
                proc::console_close_in(fg_console_);
            }
            append_stream("^D\n", 3, TERM_COL_INFO);
            poll_foreground();
            if (win_) win_->invalidate();
            return;
        }
        if (ev.ctrl && (ev.ch == 'v' || ev.ch == 'V' || ev.ch == 'x' || ev.ch == 'X')) {
            return;
        }
        if (ev.special == KeySpecial::ENTER) {
            char line[260];
            size_t len = util::str_copy(line, sizeof(line) - 1, input_.text());
            line[len] = '\n';
            line[len + 1] = '\0';
            append_line(input_.text(), TERM_COL_DEFAULT);
            if (fg_console_) {
                proc::console_write_in(fg_console_, line, len + 1);
            }
            input_.clear();
            poll_foreground();
            if (win_) win_->invalidate();
            return;
        }
        if (input_.handle_key(ev)) {
            poll_foreground();
            if (win_) win_->invalidate();
        }
        return;
    }

    // Shell prompt key handling
    if (ev.ctrl && (ev.ch == 'c' || ev.ch == 'C')) {
        if (ai_req_id_ > 0) {
            ttai_cancel(ai_req_id_);
            ai_req_id_ = 0;
            script_active_ = false;
            finish_open_line();
            append_line("^C", TERM_COL_WARN);
            if (win_) win_->invalidate();
            return;
        }
        char pbuf[560];
        format_prompt(pbuf, sizeof(pbuf));
        size_t pp = util::str_len(pbuf);
        pp = util::str_append(pbuf, pp, sizeof(pbuf), input_.text());
        util::str_append(pbuf, pp, sizeof(pbuf), "^C");
        append_line(pbuf, TERM_COL_WARN);
        input_.clear();
        draft_input_[0] = '\0';
        if (win_) win_->invalidate();
        return;
    }
    if (ev.ctrl && (ev.ch == 'v' || ev.ch == 'V' || ev.ch == 'x' || ev.ch == 'X')) {
        return;
    }
    if (ev.special == KeySpecial::PAGE_UP) {
        scroll_from_bottom_ += 8;
        if (win_) win_->invalidate();
        return;
    }
    if (ev.special == KeySpecial::PAGE_DOWN) {
        scroll_from_bottom_ = (scroll_from_bottom_ >= 8) ? (scroll_from_bottom_ - 8) : 0;
        if (win_) win_->invalidate();
        return;
    }
    if (ev.special == KeySpecial::UP && st_) {
        if (hist_count_ > 0 && hist_pos_ > 0) {
            if (hist_pos_ == hist_count_) {
                util::str_copy(draft_input_, sizeof(draft_input_), input_.text());
            }
            --hist_pos_;
            input_.set_text(st_->history[hist_pos_]);
            if (win_) win_->invalidate();
        }
        return;
    }
    if (ev.special == KeySpecial::DOWN && st_) {
        if (hist_pos_ < hist_count_) {
            ++hist_pos_;
            if (hist_pos_ == hist_count_) {
                input_.set_text(draft_input_);
            } else {
                input_.set_text(st_->history[hist_pos_]);
            }
            if (win_) win_->invalidate();
        }
        return;
    }
    if (ev.special == KeySpecial::TAB) {
        handle_tab_complete();
        if (win_) win_->invalidate();
        return;
    }
    if (ev.special == KeySpecial::ENTER) {
        char cmd[256];
        util::str_copy(cmd, sizeof(cmd), input_.text());

        char pbuf[560];
        format_prompt(pbuf, sizeof(pbuf));
        util::str_append(pbuf, util::str_len(pbuf), sizeof(pbuf), cmd);
        append_line(pbuf, TERM_COL_PROMPT);

        input_.clear();
        draft_input_[0] = '\0';
        push_history(cmd);
        exec_line(cmd);
        poll_foreground();
        if (win_) win_->invalidate();
        return;
    }

    if (input_.handle_key(ev)) {
        scroll_from_bottom_ = 0;
        if (win_) win_->invalidate();
    }
}

void TermApp::handle_tab_complete() {
    if (!st_) {
        return;
    }
    const char* txt = input_.text();
    size_t cur = input_.cursor();

    size_t word_start = cur;
    while (word_start > 0 && !util::is_space(txt[word_start - 1])) {
        --word_start;
    }
    size_t tok_len = cur - word_start;
    char tok[256];
    if (tok_len >= sizeof(tok)) {
        tok_len = sizeof(tok) - 1;
    }
    for (size_t i = 0; i < tok_len; ++i) {
        tok[i] = txt[word_start + i];
    }
    tok[tok_len] = '\0';

    bool first_word = true;
    for (size_t i = 0; i < word_start; ++i) {
        if (!util::is_space(txt[i])) {
            first_word = false;
            break;
        }
    }

    bool has_slash = false;
    for (size_t i = 0; i < tok_len; ++i) {
        if (tok[i] == '/') {
            has_slash = true;
            break;
        }
    }

    char matches[48][64];
    bool match_is_dir[48]{};
    size_t match_count = 0;
    size_t prefix_offset = 0; // offset inside `tok` where match name starts

    if (first_word && !has_slash) {
        for (size_t i = 0; i < BUILTIN_CMD_COUNT && match_count < 48; ++i) {
            if (util::str_starts_with(BUILTIN_CMDS[i], tok)) {
                util::str_copy(matches[match_count++], 64, BUILTIN_CMDS[i]);
            }
        }
        size_t cnt = 0;
        if (Vfs::list("/bin", st_->dir_entries, DIR_CAP, &cnt) == TTOS_OK) {
            for (size_t i = 0; i < cnt && match_count < 48; ++i) {
                if (util::ends_with_ci(st_->dir_entries[i].name, ".elf")) {
                    char stem[64];
                    util::str_copy(stem, sizeof(stem), st_->dir_entries[i].name);
                    size_t sl = util::str_len(stem);
                    if (sl > 4) stem[sl - 4] = '\0';
                    if (util::str_starts_with(stem, tok)) {
                        util::str_copy(matches[match_count++], 64, stem);
                    }
                }
            }
        }
    } else {
        char dir_part[256];
        const char* name_prefix = tok;
        size_t last_slash = tok_len;
        for (size_t i = tok_len; i > 0; --i) {
            if (tok[i - 1] == '/') {
                last_slash = i - 1;
                break;
            }
        }
        if (last_slash < tok_len) {
            prefix_offset = last_slash + 1;
            name_prefix = tok + prefix_offset;
            if (last_slash == 0) {
                util::str_copy(dir_part, sizeof(dir_part), "/");
            } else {
                size_t dlen = (last_slash < sizeof(dir_part) - 1) ? last_slash : (sizeof(dir_part) - 1);
                for (size_t i = 0; i < dlen; ++i) dir_part[i] = tok[i];
                dir_part[dlen] = '\0';
            }
        } else {
            util::str_copy(dir_part, sizeof(dir_part), ".");
        }

        char norm_dir[Vfs::PATH_MAX];
        if (Vfs::normalize(cwd_, dir_part, norm_dir, sizeof(norm_dir)) == TTOS_OK) {
            size_t cnt = 0;
            if (Vfs::list(norm_dir, st_->dir_entries, DIR_CAP, &cnt) == TTOS_OK) {
                for (size_t i = 0; i < cnt && match_count < 48; ++i) {
                    if (util::str_starts_with(st_->dir_entries[i].name, name_prefix)) {
                        match_is_dir[match_count] = (st_->dir_entries[i].file_type == fs::VFS_TYPE_DIR);
                        util::str_copy(matches[match_count++], 64, st_->dir_entries[i].name);
                    }
                }
            }
        }
    }

    if (match_count == 0) {
        return;
    }

    // Compute longest common prefix
    size_t lcp = util::str_len(matches[0]);
    for (size_t i = 1; i < match_count; ++i) {
        size_t j = 0;
        while (j < lcp && matches[0][j] == matches[i][j]) {
            ++j;
        }
        lcp = j;
    }

    const char* name_prefix = tok + prefix_offset;
    size_t np_len = util::str_len(name_prefix);

    if (match_count == 1 || lcp > np_len) {
        char replacement[256];
        size_t rp = 0;
        for (size_t i = 0; i < prefix_offset && rp + 1 < sizeof(replacement); ++i) {
            replacement[rp++] = tok[i];
        }
        for (size_t i = 0; i < lcp && rp + 1 < sizeof(replacement); ++i) {
            replacement[rp++] = matches[0][i];
        }
        if (match_count == 1) {
            if (match_is_dir[0]) {
                rp = util::str_append_char(replacement, rp, sizeof(replacement), '/');
            } else if (txt[cur] == '\0') {
                rp = util::str_append_char(replacement, rp, sizeof(replacement), ' ');
            }
        }
        replacement[rp] = '\0';

        char updated[256];
        size_t up = 0;
        for (size_t i = 0; i < word_start && up + 1 < sizeof(updated); ++i) {
            updated[up++] = txt[i];
        }
        up = util::str_append(updated, up, sizeof(updated), replacement);
        size_t new_cursor = up;
        util::str_append(updated, up, sizeof(updated), txt + cur);
        input_.set_text(updated);
        input_.set_cursor(new_cursor);
    }

    if (match_count > 1 && lcp == np_len) {
        char list_line[256];
        size_t lp = 0;
        list_line[0] = '\0';
        for (size_t i = 0; i < match_count; ++i) {
            if (i > 0) {
                lp = util::str_append(list_line, lp, sizeof(list_line), "  ");
            }
            if (lp + util::str_len(matches[i]) + 4 >= sizeof(list_line)) {
                append_line(list_line, TERM_COL_INFO);
                lp = 0;
                list_line[0] = '\0';
            }
            lp = util::str_append(list_line, lp, sizeof(list_line), matches[i]);
            if (match_is_dir[i]) {
                lp = util::str_append_char(list_line, lp, sizeof(list_line), '/');
            }
        }
        if (lp > 0) {
            append_line(list_line, TERM_COL_INFO);
        }
    }
}

size_t TermApp::next_token(const char* s, size_t& pos, char* out, size_t cap) {
    if (!s || !out || cap == 0) {
        return 0;
    }
    while (s[pos] != '\0' && util::is_space(s[pos])) {
        ++pos;
    }
    if (s[pos] == '\0') {
        out[0] = '\0';
        return 0;
    }
    size_t n = 0;
    bool in_quote = false;
    while (s[pos] != '\0') {
        char c = s[pos];
        if (c == '"') {
            in_quote = !in_quote;
            ++pos;
            continue;
        }
        if (!in_quote && util::is_space(c)) {
            break;
        }
        if (n + 1 < cap) {
            out[n++] = c;
        }
        ++pos;
    }
    out[n] = '\0';
    return n;
}

void TermApp::spawn_fg(const char* abs_path, const char* args) {
    if (fg_pid_ != 0) {
        append_line("Es laeuft bereits ein Vordergrundprozess.", TERM_COL_WARN);
        return;
    }
    proc::Console* con = proc::console_create();
    if (!con) {
        append_line("Konnte Konsole nicht anlegen.", TERM_COL_ERR);
        return;
    }
    int64_t pid = proc::spawn(abs_path, (args && args[0] != '\0') ? args : nullptr, con, 0);
    if (pid < 0) {
        proc::console_release(con);
        append_line(Vfs::strerror(static_cast<int>(pid)), TERM_COL_ERR);
        return;
    }
    fg_pid_ = static_cast<uint32_t>(pid);
    fg_console_ = con;
}

void TermApp::spawn_with_script(const char* runtime_elf, const char* script_path, const char* rest) {
    char spawn_args[Vfs::PATH_MAX + 256];
    size_t ap = util::str_copy(spawn_args, sizeof(spawn_args), script_path);
    if (rest && rest[0] != '\0') {
        ap = util::str_append_char(spawn_args, ap, sizeof(spawn_args), ' ');
        util::str_append(spawn_args, ap, sizeof(spawn_args), rest);
    }
    spawn_fg(runtime_elf, spawn_args);
}

void TermApp::normalize_runtime_args(const char* runtime_elf, const char* args, char* out, size_t cap) const {
    if (!out || cap == 0) {
        return;
    }
    out[0] = '\0';
    if (!args || args[0] == '\0') {
        return;
    }

    size_t pos = 0;
    char tok1[Vfs::PATH_MAX];
    if (next_token(args, pos, tok1, sizeof(tok1)) == 0) {
        return;
    }

    size_t op = 0;
    if (tok1[0] == '-') {
        if (util::str_eq(runtime_elf, "/bin/qjs.elf") &&
            (util::str_eq(tok1, "--strip") || util::str_eq(tok1, "--strip-check"))) {
            op = util::str_copy(out, cap, tok1);
            int path_cnt = util::str_eq(tok1, "--strip-check") ? 2 : 1;
            for (int i = 0; i < path_cnt; ++i) {
                char path_tok[Vfs::PATH_MAX];
                if (next_token(args, pos, path_tok, sizeof(path_tok)) == 0) {
                    break;
                }
                char norm[Vfs::PATH_MAX];
                if (Vfs::normalize(cwd_, path_tok, norm, sizeof(norm)) != TTOS_OK) {
                    util::str_copy(norm, sizeof(norm), path_tok);
                }
                op = util::str_append_char(out, op, cap, ' ');
                op = util::str_append(out, op, cap, norm);
            }
            while (args[pos] != '\0' && util::is_space(args[pos])) {
                ++pos;
            }
            if (args[pos] != '\0') {
                op = util::str_append_char(out, op, cap, ' ');
                util::str_append(out, op, cap, args + pos);
            }
            return;
        }
        util::str_copy(out, cap, args);
        return;
    }

    char norm1[Vfs::PATH_MAX];
    if (Vfs::normalize(cwd_, tok1, norm1, sizeof(norm1)) != TTOS_OK) {
        util::str_copy(norm1, sizeof(norm1), tok1);
    }
    op = util::str_copy(out, cap, norm1);
    while (args[pos] != '\0' && util::is_space(args[pos])) {
        ++pos;
    }
    if (args[pos] != '\0') {
        op = util::str_append_char(out, op, cap, ' ');
        util::str_append(out, op, cap, args + pos);
    }
}

void TermApp::start_script(const char* abs_path) {
    if (!st_) {
        return;
    }
    int64_t n = Vfs::read_all(abs_path, st_->script_buf, sizeof(st_->script_buf));
    if (n < 0) {
        append_line(Vfs::strerror(static_cast<int>(n)), TERM_COL_ERR);
        return;
    }
    script_len_ = static_cast<size_t>(n);
    st_->script_buf[script_len_] = '\0';
    script_pos_ = 0;
    script_active_ = true;
    step_script();
}

void TermApp::step_script() {
    if (!st_) {
        script_active_ = false;
        return;
    }
    while (script_active_ && fg_pid_ == 0 && ping_phase_ == PingPhase::IDLE && ai_req_id_ <= 0) {
        if (script_pos_ >= script_len_) {
            script_active_ = false;
            break;
        }
        char line[256];
        size_t lp = 0;
        while (script_pos_ < script_len_ && st_->script_buf[script_pos_] != '\n') {
            char c = st_->script_buf[script_pos_++];
            if (c != '\r' && lp + 1 < sizeof(line)) {
                line[lp++] = c;
            }
        }
        if (script_pos_ < script_len_ && st_->script_buf[script_pos_] == '\n') {
            ++script_pos_;
        }
        line[lp] = '\0';

        const char* p = line;
        while (*p != '\0' && util::is_space(*p)) {
            ++p;
        }
        if (*p == '\0' || *p == '#') {
            continue;
        }
        exec_line(p);
        if (win_ && !script_active_) {
            break;
        }
    }
}

void TermApp::exec_line(const char* raw_line) {
    if (!raw_line) {
        return;
    }
    const char* s = raw_line;
    while (*s != '\0' && util::is_space(*s)) {
        ++s;
    }
    if (*s == '\0' || *s == '#') {
        return;
    }

    size_t pos = 0;
    char cmd[Vfs::PATH_MAX];
    if (next_token(s, pos, cmd, sizeof(cmd)) == 0) {
        return;
    }

    const char* raw_after_cmd = (s[pos] == ' ') ? (s + pos + 1) : (s + pos);
    const char* rest = s + pos;
    while (*rest != '\0' && util::is_space(*rest)) {
        ++rest;
    }

    if (util::str_eq(cmd, "help")) {
        cmd_help();
    } else if (util::str_eq(cmd, "clear")) {
        clear_scrollback();
    } else if (util::str_eq(cmd, "echo")) {
        cmd_echo(rest);
    } else if (util::str_eq(cmd, "clip")) {
        cmd_clip(raw_after_cmd);
    } else if (util::str_eq(cmd, "history")) {
        if (st_) {
            for (size_t i = 0; i < hist_count_; ++i) {
                char line[280];
                size_t lp = util::str_append_uint_pad(line, 0, sizeof(line), i + 1, 3, ' ');
                lp = util::str_append(line, lp, sizeof(line), "  ");
                util::str_append(line, lp, sizeof(line), st_->history[i]);
                append_line(line, TERM_COL_DEFAULT);
            }
        }
    } else if (util::str_eq(cmd, "pwd")) {
        append_line(cwd_, TERM_COL_DEFAULT);
    } else if (util::str_eq(cmd, "cd")) {
        cmd_cd(rest);
    } else if (util::str_eq(cmd, "ls")) {
        cmd_ls(rest);
    } else if (util::str_eq(cmd, "mkdir")) {
        cmd_mkdir(rest);
    } else if (util::str_eq(cmd, "rm")) {
        cmd_rm(rest);
    } else if (util::str_eq(cmd, "mv")) {
        cmd_mv(rest);
    } else if (util::str_eq(cmd, "cp")) {
        cmd_cp(rest);
    } else if (util::str_eq(cmd, "touch")) {
        cmd_touch(rest);
    } else if (util::str_eq(cmd, "cat")) {
        cmd_cat(rest);
    } else if (util::str_eq(cmd, "stat")) {
        cmd_stat(rest);
    } else if (util::str_eq(cmd, "ps")) {
        cmd_ps();
    } else if (util::str_eq(cmd, "kill")) {
        cmd_kill(rest);
    } else if (util::str_eq(cmd, "run")) {
        cmd_run(rest);
    } else if (util::str_eq(cmd, "open")) {
        cmd_open(rest);
    } else if (util::str_eq(cmd, "files")) {
        char target[Vfs::PATH_MAX];
        size_t tpos = 0;
        if (rest && next_token(rest, tpos, target, sizeof(target)) > 0) {
            char norm[Vfs::PATH_MAX];
            int rc = Vfs::normalize(cwd_, target, norm, sizeof(norm));
            if (rc != TTOS_OK) {
                append_line(Vfs::strerror(rc), TERM_COL_ERR);
            } else if (!Wm::launch("files", norm)) {
                append_line("Konnte TT-Files nicht starten.", TERM_COL_ERR);
            }
        } else {
            if (!Wm::launch("files", nullptr)) {
                append_line("Konnte TT-Files nicht starten.", TERM_COL_ERR);
            }
        }
    } else if (util::str_eq(cmd, "monitor")) {
        if (!Wm::launch("monitor", nullptr)) {
            append_line("Konnte TT-Monitor nicht starten.", TERM_COL_ERR);
        }
    } else if (util::str_eq(cmd, "theme")) {
        cmd_theme(rest);
    } else if (util::str_eq(cmd, "net")) {
        cmd_net();
    } else if (util::str_eq(cmd, "netcfg")) {
        cmd_netcfg(rest);
    } else if (util::str_eq(cmd, "ping")) {
        cmd_ping(rest);
    } else if (util::str_eq(cmd, "ai")) {
        cmd_ai(rest);
    } else if (util::str_eq(cmd, "sysinfo")) {
        cmd_sysinfo();
    } else if (util::str_eq(cmd, "date")) {
        cmd_date();
    } else if (util::str_eq(cmd, "lock")) {
        cmd_lock();
    } else if (util::str_eq(cmd, "vault")) {
        cmd_vault(rest);
    } else if (util::str_eq(cmd, "sha256")) {
        cmd_sha256(rest);
    } else if (util::str_eq(cmd, "caps")) {
        cmd_caps(rest);
    } else if (util::str_eq(cmd, "shutdown")) {
        ttos::power::request(ttos::power::Action::POWEROFF, ttos::power::Reason::USER);
    } else if (util::str_eq(cmd, "reboot")) {
        ttos::power::request(ttos::power::Action::REBOOT, ttos::power::Reason::USER);
    } else if (util::str_eq(cmd, "exit")) {
        script_active_ = false;
        if (win_) {
            win_->close();
        }
    } else {
        // Implicit script (.ttsh / .py / .js / .mjs / .ts) or /bin/<word>.elf
        char bin_path[Vfs::PATH_MAX];
        if (util::ends_with_ci(cmd, ".ttsh")) {
            if (Vfs::normalize(cwd_, cmd, bin_path, sizeof(bin_path)) == TTOS_OK) {
                VfsStat st{};
                if (Vfs::stat(bin_path, &st) == TTOS_OK && st.file_type != fs::VFS_TYPE_DIR) {
                    start_script(bin_path);
                    return;
                }
            }
        }
        bool is_py = util::ends_with_ci(cmd, ".py");
        bool is_js = util::ends_with_ci(cmd, ".js") ||
                     util::ends_with_ci(cmd, ".mjs") ||
                     util::ends_with_ci(cmd, ".ts");
        if (is_py || is_js) {
            if (Vfs::normalize(cwd_, cmd, bin_path, sizeof(bin_path)) == TTOS_OK) {
                VfsStat st{};
                if (Vfs::stat(bin_path, &st) == TTOS_OK && st.file_type != fs::VFS_TYPE_DIR) {
                    spawn_with_script(is_py ? "/bin/python.elf" : "/bin/qjs.elf", bin_path, rest);
                    return;
                }
            }
        }

        if (util::ends_with_ci(cmd, ".elf")) {
            size_t bp = util::str_copy(bin_path, sizeof(bin_path), "/bin/");
            util::str_append(bin_path, bp, sizeof(bin_path), cmd);
        } else {
            size_t bp = util::str_copy(bin_path, sizeof(bin_path), "/bin/");
            bp = util::str_append(bin_path, bp, sizeof(bin_path), cmd);
            util::str_append(bin_path, bp, sizeof(bin_path), ".elf");
        }

        VfsStat st{};
        if (Vfs::stat(bin_path, &st) == TTOS_OK && st.file_type != fs::VFS_TYPE_DIR) {
            if (util::str_eq(bin_path, "/bin/tt_monitor.elf")) {
                Wm::launch("monitor", nullptr);
            } else if (util::str_eq(bin_path, "/bin/tt_files.elf")) {
                Wm::launch("files", nullptr);
            } else if (util::str_eq(bin_path, "/bin/python.elf") || util::str_eq(bin_path, "/bin/qjs.elf")) {
                char norm_args[Vfs::PATH_MAX + 256];
                normalize_runtime_args(bin_path, rest, norm_args, sizeof(norm_args));
                spawn_fg(bin_path, norm_args);
            } else {
                spawn_fg(bin_path, rest);
            }
            return;
        }

        char err[160];
        size_t ep = util::str_copy(err, sizeof(err), "Unbekannter Befehl: ");
        ep = util::str_append(err, ep, sizeof(err), cmd);
        util::str_append(err, ep, sizeof(err), " (Tippe 'help')");
        append_line(err, TERM_COL_ERR);
    }
}

void TermApp::cmd_help() {
    append_line("Eingebaute Befehle:", TERM_COL_INFO);
    append_line("  Allgemein : help, clear, echo <txt> [>|>> f], history, exit", TERM_COL_DEFAULT);
    append_line("  Ablage    : clip [text|-c]  (Ctrl+Shift+C/V fuer Eingabe)", TERM_COL_DEFAULT);
    append_line("  Dateien   : pwd, cd <p>, ls [-l] [p], mkdir <p>, rm <p>", TERM_COL_DEFAULT);
    append_line("              mv <a> <b>, cp <a> <b>, touch <p>, cat <p>, stat <p>", TERM_COL_DEFAULT);
    append_line("  Prozesse  : ps, kill <pid>, run <prog|pfad> [args], caps <pid>", TERM_COL_DEFAULT);
    append_line("  Python    : python [datei.py [args]] (REPL ohne Argumente)", TERM_COL_DEFAULT);
    append_line("  JavaScript: qjs [datei.js|datei.ts [args]] (REPL ohne Argumente)", TERM_COL_DEFAULT);
    append_line("  Netzwerk  : net, netcfg [dhcp [--save] | static <ip>/<p> [gw] [dns] [--save]]", TERM_COL_DEFAULT);
    append_line("              ping <ip|name> [anzahl]", TERM_COL_DEFAULT);
    append_line("  KI        : ai [<text>|route [local|host [--save]]|stop]", TERM_COL_DEFAULT);
    append_line("  System    : open <p>, files [p], monitor, theme [hell|dunkel], sysinfo", TERM_COL_DEFAULT);
    append_line("              date, lock, vault [lock], shutdown, reboot", TERM_COL_DEFAULT);
    append_line("  Krypto    : sha256 <datei|-t text>", TERM_COL_DEFAULT);
    append_line("  Hinweise  : /bin/<name>.elf, *.py, *.js und *.ts lassen sich direkt starten.", TERM_COL_MUTED);
}

void TermApp::cmd_echo(const char* rest) {
    if (!rest) {
        append_line("", TERM_COL_DEFAULT);
        return;
    }

    // Scan for '>' or '>>' outside double quotes
    bool in_quote = false;
    const char* redir = nullptr;
    bool is_append = false;
    for (const char* p = rest; *p != '\0'; ++p) {
        if (*p == '"') {
            in_quote = !in_quote;
        } else if (!in_quote && *p == '>') {
            redir = p;
            is_append = (p[1] == '>');
            break;
        }
    }

    char text[256];
    if (redir) {
        size_t tlen = static_cast<size_t>(redir - rest);
        while (tlen > 0 && util::is_space(rest[tlen - 1])) {
            --tlen;
        }
        if (tlen >= sizeof(text)) tlen = sizeof(text) - 1;
        for (size_t i = 0; i < tlen; ++i) text[i] = rest[i];
        text[tlen] = '\0';
    } else {
        util::str_copy(text, sizeof(text), rest);
    }

    // Strip matching outer double quotes if present
    size_t tl = util::str_len(text);
    if (tl >= 2 && text[0] == '"' && text[tl - 1] == '"') {
        for (size_t i = 0; i + 2 < tl; ++i) {
            text[i] = text[i + 1];
        }
        text[tl - 2] = '\0';
        tl -= 2;
    }

    if (!redir) {
        append_line(text, TERM_COL_DEFAULT);
        return;
    }

    const char* target_ptr = redir + (is_append ? 2 : 1);
    size_t pos = 0;
    char target[Vfs::PATH_MAX];
    if (next_token(target_ptr, pos, target, sizeof(target)) == 0) {
        append_line("echo: Zieldatei fehlt", TERM_COL_ERR);
        return;
    }

    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize(cwd_, target, norm, sizeof(norm));
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        return;
    }

    char payload[260];
    size_t plen = util::str_copy(payload, sizeof(payload) - 1, text);
    payload[plen++] = '\n';
    payload[plen] = '\0';

    rc = is_append ? Vfs::append(norm, payload, plen) : Vfs::write_all(norm, payload, plen);
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
    }
}

void TermApp::cmd_cd(const char* arg) {
    char target[Vfs::PATH_MAX];
    size_t pos = 0;
    if (!arg || next_token(arg, pos, target, sizeof(target)) == 0) {
        util::str_copy(target, sizeof(target), "/home");
    }
    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize(cwd_, target, norm, sizeof(norm));
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        return;
    }
    VfsStat st{};
    rc = Vfs::stat(norm, &st);
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        return;
    }
    if (st.file_type != fs::VFS_TYPE_DIR) {
        append_line(Vfs::strerror(TTOS_ERR_NOTDIR), TERM_COL_ERR);
        return;
    }
    util::str_copy(cwd_, sizeof(cwd_), norm);
}

void TermApp::cmd_ls(const char* rest) {
    if (!st_) {
        return;
    }
    bool long_fmt = false;
    char path_arg[Vfs::PATH_MAX];
    path_arg[0] = '\0';

    size_t pos = 0;
    char tok[Vfs::PATH_MAX];
    while (rest && next_token(rest, pos, tok, sizeof(tok)) > 0) {
        if (util::str_eq(tok, "-l")) {
            long_fmt = true;
        } else if (path_arg[0] == '\0') {
            util::str_copy(path_arg, sizeof(path_arg), tok);
        }
    }

    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize(cwd_, path_arg[0] ? path_arg : ".", norm, sizeof(norm));
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        return;
    }

    VfsStat st{};
    rc = Vfs::stat(norm, &st);
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        return;
    }
    if (st.file_type != fs::VFS_TYPE_DIR) {
        char line[160];
        if (long_fmt) {
            size_t lp = util::str_copy(line, sizeof(line), st.read_only ? "-ro  " : "-rw  ");
            lp = util::str_append_uint_pad(line, lp, sizeof(line), st.size_bytes, 7, ' ');
            lp = util::str_append(line, lp, sizeof(line), "  ");
            util::str_append(line, lp, sizeof(line), util::basename_ptr(norm));
        } else {
            util::str_copy(line, sizeof(line), util::basename_ptr(norm));
        }
        append_line(line, TERM_COL_DEFAULT);
        return;
    }

    size_t count = 0;
    rc = Vfs::list(norm, st_->dir_entries, DIR_CAP, &count);
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        return;
    }
    if (count == 0) {
        append_line("(leer)", TERM_COL_MUTED);
        return;
    }

    for (size_t i = 0; i < count; ++i) {
        const VfsDirEntry& ent = st_->dir_entries[i];
        bool is_dir = (ent.file_type == fs::VFS_TYPE_DIR);
        bool is_ro = (ent.inode_id == 0) || !(ent.permissions & fs::VFS_PERM_USER_WRITE);
        uint32_t col = is_dir ? TERM_COL_INFO
                              : (util::ends_with_ci(ent.name, ".elf") ? TERM_COL_PROMPT : TERM_COL_DEFAULT);

        char line[160];
        if (long_fmt) {
            const char* kind = is_dir ? "d" : (ent.file_type == fs::VFS_TYPE_APP ? "a" : "-");
            size_t lp = util::str_copy(line, sizeof(line), kind);
            lp = util::str_append(line, lp, sizeof(line), (ent.permissions & fs::VFS_PERM_SYSTEM_ONLY) ? "sys" : (is_ro ? "r- " : "rw "));
            lp = util::str_append(line, lp, sizeof(line), (ent.permissions & fs::VFS_PERM_VAULT_ENC) ? "V " : "  ");
            lp = util::str_append_uint_pad(line, lp, sizeof(line), ent.size_bytes, 7, ' ');
            lp = util::str_append(line, lp, sizeof(line), "  ");
            lp = util::str_append(line, lp, sizeof(line), ent.name);
            if (is_dir) {
                util::str_append_char(line, lp, sizeof(line), '/');
            }
        } else {
            size_t lp = util::str_copy(line, sizeof(line), ent.name);
            if (is_dir) {
                util::str_append_char(line, lp, sizeof(line), '/');
            }
        }
        append_line(line, col);
    }
}

void TermApp::cmd_mkdir(const char* arg) {
    size_t pos = 0;
    char target[Vfs::PATH_MAX];
    if (!arg || next_token(arg, pos, target, sizeof(target)) == 0) {
        append_line("Verwendung: mkdir <pfad>", TERM_COL_WARN);
        return;
    }
    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize(cwd_, target, norm, sizeof(norm));
    if (rc == TTOS_OK) rc = Vfs::mkdir(norm);
    if (rc != TTOS_OK) append_line(Vfs::strerror(rc), TERM_COL_ERR);
}

void TermApp::cmd_rm(const char* arg) {
    size_t pos = 0;
    char target[Vfs::PATH_MAX];
    if (!arg || next_token(arg, pos, target, sizeof(target)) == 0) {
        append_line("Verwendung: rm <pfad>", TERM_COL_WARN);
        return;
    }
    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize(cwd_, target, norm, sizeof(norm));
    if (rc == TTOS_OK) rc = Vfs::remove(norm);
    if (rc != TTOS_OK) append_line(Vfs::strerror(rc), TERM_COL_ERR);
}

void TermApp::cmd_mv(const char* rest) {
    size_t pos = 0;
    char a[Vfs::PATH_MAX], b[Vfs::PATH_MAX];
    if (!rest || next_token(rest, pos, a, sizeof(a)) == 0 ||
        next_token(rest, pos, b, sizeof(b)) == 0) {
        append_line("Verwendung: mv <quelle> <ziel>", TERM_COL_WARN);
        return;
    }
    char na[Vfs::PATH_MAX], nb[Vfs::PATH_MAX];
    int rc = Vfs::normalize(cwd_, a, na, sizeof(na));
    if (rc == TTOS_OK) rc = Vfs::normalize(cwd_, b, nb, sizeof(nb));
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        return;
    }
    VfsStat dst_st{};
    if (Vfs::stat(nb, &dst_st) == TTOS_OK && dst_st.file_type == fs::VFS_TYPE_DIR) {
        char joined[Vfs::PATH_MAX];
        util::join_path(nb, util::basename_ptr(na), joined, sizeof(joined));
        util::str_copy(nb, sizeof(nb), joined);
    }
    rc = Vfs::rename(na, nb);
    if (rc != TTOS_OK) append_line(Vfs::strerror(rc), TERM_COL_ERR);
}

void TermApp::cmd_cp(const char* rest) {
    size_t pos = 0;
    char a[Vfs::PATH_MAX], b[Vfs::PATH_MAX];
    if (!rest || next_token(rest, pos, a, sizeof(a)) == 0 ||
        next_token(rest, pos, b, sizeof(b)) == 0) {
        append_line("Verwendung: cp <quelle> <ziel>", TERM_COL_WARN);
        return;
    }
    char na[Vfs::PATH_MAX], nb[Vfs::PATH_MAX];
    int rc = Vfs::normalize(cwd_, a, na, sizeof(na));
    if (rc == TTOS_OK) rc = Vfs::normalize(cwd_, b, nb, sizeof(nb));
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        return;
    }
    VfsStat dst_st{};
    if (Vfs::stat(nb, &dst_st) == TTOS_OK && dst_st.file_type == fs::VFS_TYPE_DIR) {
        char joined[Vfs::PATH_MAX];
        util::join_path(nb, util::basename_ptr(na), joined, sizeof(joined));
        util::str_copy(nb, sizeof(nb), joined);
    }
    rc = Vfs::copy(na, nb);
    if (rc != TTOS_OK) append_line(Vfs::strerror(rc), TERM_COL_ERR);
}

void TermApp::cmd_touch(const char* arg) {
    size_t pos = 0;
    char target[Vfs::PATH_MAX];
    if (!arg || next_token(arg, pos, target, sizeof(target)) == 0) {
        append_line("Verwendung: touch <pfad>", TERM_COL_WARN);
        return;
    }
    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize(cwd_, target, norm, sizeof(norm));
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        return;
    }
    VfsStat st{};
    if (Vfs::stat(norm, &st) == TTOS_OK) {
        return;
    }
    rc = Vfs::write_all(norm, "", 0);
    if (rc != TTOS_OK) append_line(Vfs::strerror(rc), TERM_COL_ERR);
}

void TermApp::cmd_cat(const char* arg) {
    if (!st_) {
        return;
    }
    size_t pos = 0;
    char target[Vfs::PATH_MAX];
    if (!arg || next_token(arg, pos, target, sizeof(target)) == 0) {
        append_line("Verwendung: cat <pfad>", TERM_COL_WARN);
        return;
    }
    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize(cwd_, target, norm, sizeof(norm));
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        return;
    }
    int64_t n = Vfs::read_all(norm, st_->file_scratch, sizeof(st_->file_scratch));
    if (n < 0) {
        append_line(Vfs::strerror(static_cast<int>(n)), TERM_COL_ERR);
        return;
    }
    append_stream(st_->file_scratch, static_cast<size_t>(n), TERM_COL_DEFAULT);
    if (open_line_) {
        finish_open_line();
    }
}

void TermApp::cmd_stat(const char* arg) {
    size_t pos = 0;
    char target[Vfs::PATH_MAX];
    if (!arg || next_token(arg, pos, target, sizeof(target)) == 0) {
        append_line("Verwendung: stat <pfad>", TERM_COL_WARN);
        return;
    }
    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize(cwd_, target, norm, sizeof(norm));
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        return;
    }
    VfsStat st{};
    rc = Vfs::stat(norm, &st);
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        return;
    }

    const char* tname = "OTHER";
    switch (st.file_type) {
        case fs::VFS_TYPE_FILE: tname = "FILE"; break;
        case fs::VFS_TYPE_DIR:  tname = "DIR";  break;
        case fs::VFS_TYPE_LINK: tname = "LINK"; break;
        case fs::VFS_TYPE_APP:  tname = "APP";  break;
        default: break;
    }

    char line[160];
    size_t lp = util::str_copy(line, sizeof(line), "Pfad: ");
    util::str_append(line, lp, sizeof(line), norm);
    append_line(line, TERM_COL_INFO);

    lp = util::str_copy(line, sizeof(line), "Typ: ");
    lp = util::str_append(line, lp, sizeof(line), tname);
    lp = util::str_append(line, lp, sizeof(line), " | Inode: ");
    lp = util::str_append_uint(line, lp, sizeof(line), st.inode_id);
    lp = util::str_append(line, lp, sizeof(line), " | Groesse: ");
    lp = util::str_append_uint(line, lp, sizeof(line), st.size_bytes);
    util::str_append(line, lp, sizeof(line), " B");
    append_line(line, TERM_COL_DEFAULT);

    lp = util::str_copy(line, sizeof(line), "Flags: ");
    if (st.in_initrd) util::str_append(line, lp, sizeof(line), "INITRD "), lp = util::str_len(line);
    if (st.read_only) util::str_append(line, lp, sizeof(line), "RO "), lp = util::str_len(line);
    if (st.permissions & fs::VFS_PERM_SYSTEM_ONLY) util::str_append(line, lp, sizeof(line), "SYS "), lp = util::str_len(line);
    if (st.permissions & fs::VFS_PERM_USER_READ) util::str_append(line, lp, sizeof(line), "R"), lp = util::str_len(line);
    if (st.permissions & fs::VFS_PERM_USER_WRITE) util::str_append(line, lp, sizeof(line), "W"), lp = util::str_len(line);
    if (st.permissions & fs::VFS_PERM_VAULT_ENC) util::str_append(line, lp, sizeof(line), " VAULT"), lp = util::str_len(line);
    append_line(line, TERM_COL_MUTED);
}

void TermApp::cmd_ps() {
    ttos_proc_info_t procs[32]{};
    size_t n = proc::list(procs, 32);
    append_line("PID   PPID  STATE   TICKS     MEM(KiB)  NAME", TERM_COL_INFO);
    for (size_t i = 0; i < n; ++i) {
        const char* state = "?";
        if (procs[i].state == TTOS_PS_RUNNABLE) state = "RUN  ";
        else if (procs[i].state == TTOS_PS_SLEEPING) state = "SLEEP";
        else if (procs[i].state == TTOS_PS_ZOMBIE) state = "ZOMB ";

        char line[128];
        size_t lp = util::str_append_uint_pad(line, 0, sizeof(line), procs[i].pid, 4, ' ');
        lp = util::str_append(line, lp, sizeof(line), "  ");
        lp = util::str_append_uint_pad(line, lp, sizeof(line), procs[i].parent_pid, 4, ' ');
        lp = util::str_append(line, lp, sizeof(line), "  ");
        lp = util::str_append(line, lp, sizeof(line), state);
        lp = util::str_append(line, lp, sizeof(line), "   ");
        lp = util::str_append_uint_pad(line, lp, sizeof(line), procs[i].cpu_ticks, 8, ' ');
        lp = util::str_append(line, lp, sizeof(line), "  ");
        lp = util::str_append_uint_pad(line, lp, sizeof(line), procs[i].mem_bytes / 1024ULL, 8, ' ');
        lp = util::str_append(line, lp, sizeof(line), "  ");
        util::str_append(line, lp, sizeof(line), procs[i].name);
        append_line(line, TERM_COL_DEFAULT);
    }
}

void TermApp::cmd_kill(const char* arg) {
    size_t pos = 0;
    char pid_str[32];
    if (!arg || next_token(arg, pos, pid_str, sizeof(pid_str)) == 0) {
        append_line("Verwendung: kill <pid>", TERM_COL_WARN);
        return;
    }
    uint64_t pid = 0;
    if (!util::parse_uint(pid_str, &pid) || pid > UINT32_MAX) {
        append_line("Ungueltige PID.", TERM_COL_ERR);
        return;
    }
    int64_t rc = proc::kill(static_cast<uint32_t>(pid));
    if (rc < 0) {
        append_line(Vfs::strerror(static_cast<int>(rc)), TERM_COL_ERR);
    } else {
        append_line("Prozess beendet.", TERM_COL_INFO);
    }
}

void TermApp::cmd_run(const char* rest) {
    size_t pos = 0;
    char prog[Vfs::PATH_MAX];
    if (!rest || next_token(rest, pos, prog, sizeof(prog)) == 0) {
        append_line("Verwendung: run <prog|pfad> [args]", TERM_COL_WARN);
        return;
    }
    const char* args = rest + pos;
    while (*args != '\0' && util::is_space(*args)) {
        ++args;
    }

    char resolved[Vfs::PATH_MAX];
    bool has_slash = false;
    for (size_t i = 0; prog[i] != '\0'; ++i) {
        if (prog[i] == '/') {
            has_slash = true;
            break;
        }
    }

    if (has_slash) {
        int rc = Vfs::normalize(cwd_, prog, resolved, sizeof(resolved));
        if (rc != TTOS_OK) {
            append_line(Vfs::strerror(rc), TERM_COL_ERR);
            return;
        }
    } else {
        char cand[Vfs::PATH_MAX];
        VfsStat st{};
        if (Vfs::normalize(cwd_, prog, cand, sizeof(cand)) == TTOS_OK &&
            Vfs::stat(cand, &st) == TTOS_OK && st.file_type != fs::VFS_TYPE_DIR) {
            util::str_copy(resolved, sizeof(resolved), cand);
        } else {
            size_t p = util::str_copy(resolved, sizeof(resolved), "/bin/");
            p = util::str_append(resolved, p, sizeof(resolved), prog);
            if (!util::ends_with_ci(prog, ".elf")) {
                util::str_append(resolved, p, sizeof(resolved), ".elf");
            }
        }
    }

    if (util::str_eq(resolved, "/bin/tt_monitor.elf")) {
        Wm::launch("monitor", nullptr);
    } else if (util::str_eq(resolved, "/bin/tt_files.elf")) {
        Wm::launch("files", nullptr);
    } else if (util::ends_with_ci(resolved, ".ttsh")) {
        start_script(resolved);
    } else if (util::ends_with_ci(resolved, ".py")) {
        spawn_with_script("/bin/python.elf", resolved, args);
    } else if (util::ends_with_ci(resolved, ".js") ||
               util::ends_with_ci(resolved, ".mjs") ||
               util::ends_with_ci(resolved, ".ts")) {
        spawn_with_script("/bin/qjs.elf", resolved, args);
    } else if (util::str_eq(resolved, "/bin/python.elf") || util::str_eq(resolved, "/bin/qjs.elf")) {
        char norm_args[Vfs::PATH_MAX + 256];
        normalize_runtime_args(resolved, args, norm_args, sizeof(norm_args));
        spawn_fg(resolved, norm_args);
    } else {
        spawn_fg(resolved, args);
    }
}

void TermApp::cmd_open(const char* arg) {
    size_t pos = 0;
    char target[Vfs::PATH_MAX];
    if (!arg || next_token(arg, pos, target, sizeof(target)) == 0) {
        append_line("Verwendung: open <pfad>", TERM_COL_WARN);
        return;
    }
    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize(cwd_, target, norm, sizeof(norm));
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        return;
    }
    if (!Wm::open_path(norm)) {
        append_line("Konnte Pfad nicht oeffnen.", TERM_COL_ERR);
    }
}

void TermApp::cmd_theme(const char* arg) {
    size_t pos = 0;
    char mode[32];
    if (!arg || next_token(arg, pos, mode, sizeof(mode)) == 0) {
        Wm::set_dark(!Wm::is_dark());
    } else if (util::str_eq_ci(mode, "dunkel") || util::str_eq_ci(mode, "dark")) {
        Wm::set_dark(true);
    } else if (util::str_eq_ci(mode, "hell") || util::str_eq_ci(mode, "light")) {
        Wm::set_dark(false);
    } else {
        append_line("Verwendung: theme [hell|dunkel]", TERM_COL_WARN);
        return;
    }
    append_line(Wm::is_dark() ? "Theme: Clean Dark" : "Theme: Clean Light", TERM_COL_INFO);
}

void TermApp::cmd_net() {
    ttos_net_info_t info{};
    ttnet_get_info(&info);
    if (!info.present) {
        append_line("Keine Netzwerkkarte", TERM_COL_WARN);
        return;
    }

    char line[160], mac_s[24], ip_s[20], gw_s[20], dns_s[20];
    util::format_mac(info.mac, mac_s, sizeof(mac_s));
    util::format_ipv4(info.ip, ip_s, sizeof(ip_s));
    util::format_ipv4(info.gateway, gw_s, sizeof(gw_s));
    util::format_ipv4(info.dns, dns_s, sizeof(dns_s));

    size_t p = util::str_copy(line, sizeof(line), "Karte      : ");
    p = util::str_append(line, p, sizeof(line), info.nic[0] ? info.nic : "e1000");
    util::str_append(line, p, sizeof(line), info.link_up ? " (Link aktiv)" : " (kein Link)");
    append_line(line, TERM_COL_INFO);

    p = util::str_copy(line, sizeof(line), "MAC        : ");
    util::str_append(line, p, sizeof(line), mac_s);
    append_line(line, TERM_COL_DEFAULT);

    p = util::str_copy(line, sizeof(line), "IP         : ");
    if (info.configured) {
        p = util::str_append(line, p, sizeof(line), ip_s);
        p = util::str_append_char(line, p, sizeof(line), '/');
        util::str_append_uint(line, p, sizeof(line), info.prefix_len);
    } else {
        util::str_append(line, p, sizeof(line), "nicht konfiguriert");
    }
    append_line(line, TERM_COL_DEFAULT);

    p = util::str_copy(line, sizeof(line), "Gateway    : ");
    util::str_append(line, p, sizeof(line), gw_s);
    append_line(line, TERM_COL_DEFAULT);

    p = util::str_copy(line, sizeof(line), "DNS        : ");
    util::str_append(line, p, sizeof(line), dns_s);
    append_line(line, TERM_COL_DEFAULT);

    const char* dhcp_s = "aus";
    if (info.dhcp_state == TTOS_NET_DHCP_RUNNING) dhcp_s = "laeuft";
    else if (info.dhcp_state == TTOS_NET_DHCP_BOUND) dhcp_s = "gebunden";
    else if (info.dhcp_state == TTOS_NET_DHCP_STATIC) dhcp_s = "statisch";
    p = util::str_copy(line, sizeof(line), "DHCP       : ");
    util::str_append(line, p, sizeof(line), dhcp_s);
    append_line(line, TERM_COL_DEFAULT);

    p = util::str_copy(line, sizeof(line), "Kill-Switch: ");
    util::str_append(line, p, sizeof(line), info.killswitch ? "AN" : "AUS");
    append_line(line, info.killswitch ? TERM_COL_ERR : TERM_COL_DEFAULT);

    p = util::str_copy(line, sizeof(line), "RX/TX      : RX ");
    p = util::str_append_uint(line, p, sizeof(line), info.rx_packets);
    p = util::str_append(line, p, sizeof(line), " Pkt (");
    p = util::str_append_uint(line, p, sizeof(line), info.rx_bytes);
    p = util::str_append(line, p, sizeof(line), " B) | TX ");
    p = util::str_append_uint(line, p, sizeof(line), info.tx_packets);
    p = util::str_append(line, p, sizeof(line), " Pkt (");
    p = util::str_append_uint(line, p, sizeof(line), info.tx_bytes);
    util::str_append(line, p, sizeof(line), " B)");
    append_line(line, TERM_COL_DEFAULT);

    p = util::str_copy(line, sizeof(line), "Blockiert  : ein=");
    p = util::str_append_uint(line, p, sizeof(line), info.in_blocked);
    p = util::str_append(line, p, sizeof(line), " aus=");
    util::str_append_uint(line, p, sizeof(line), info.out_blocked);
    append_line(line, TERM_COL_DEFAULT);
}

void TermApp::cmd_netcfg(const char* rest) {
    if (!rest || rest[0] == '\0') {
        ttnet_ipcfg_t cfg{};
        ttnet_get_ipcfg(&cfg);
        char line[160], ip_s[20], gw_s[20], dns_s[20];
        util::format_ipv4(cfg.ip, ip_s, sizeof(ip_s));
        util::format_ipv4(cfg.gateway, gw_s, sizeof(gw_s));
        util::format_ipv4(cfg.dns, dns_s, sizeof(dns_s));

        const char* src_s = "Benutzer";
        if (cfg.source == TTNET_IPCFG_SRC_CMDLINE) src_s = "Kernel-Cmdline";
        else if (cfg.source == TTNET_IPCFG_SRC_DB) src_s = "gespeichert";

        size_t p = util::str_copy(line, sizeof(line), "Modus  : ");
        p = util::str_append(line, p, sizeof(line), cfg.mode == TTNET_IPCFG_STATIC ? "statisch" : "DHCP");
        p = util::str_append(line, p, sizeof(line), " (Quelle: ");
        p = util::str_append(line, p, sizeof(line), src_s);
        if (cfg.persist) {
            p = util::str_append(line, p, sizeof(line), ", dauerhaft");
        }
        util::str_append_char(line, p, sizeof(line), ')');
        append_line(line, TERM_COL_INFO);

        p = util::str_copy(line, sizeof(line), "IP     : ");
        if (cfg.ip[0] || cfg.ip[1] || cfg.ip[2] || cfg.ip[3]) {
            p = util::str_append(line, p, sizeof(line), ip_s);
            p = util::str_append_char(line, p, sizeof(line), '/');
            util::str_append_uint(line, p, sizeof(line), cfg.prefix_len);
        } else {
            util::str_append(line, p, sizeof(line), "0.0.0.0/0");
        }
        append_line(line, TERM_COL_DEFAULT);

        p = util::str_copy(line, sizeof(line), "Gateway: ");
        util::str_append(line, p, sizeof(line), gw_s);
        append_line(line, TERM_COL_DEFAULT);

        p = util::str_copy(line, sizeof(line), "DNS    : ");
        util::str_append(line, p, sizeof(line), dns_s);
        append_line(line, TERM_COL_DEFAULT);
        return;
    }

    size_t pos = 0;
    char sub[32];
    if (next_token(rest, pos, sub, sizeof(sub)) == 0) {
        return;
    }

    ttnet_ipcfg_t cfg{};
    cfg.source = TTNET_IPCFG_SRC_USER;

    if (util::str_eq(sub, "dhcp")) {
        cfg.mode = TTNET_IPCFG_DHCP;
        char tok[32];
        while (next_token(rest, pos, tok, sizeof(tok)) > 0) {
            if (util::str_eq(tok, "--save")) {
                cfg.persist = 1;
            } else {
                char err[128];
                size_t ep = util::str_copy(err, sizeof(err), "netcfg: ");
                util::str_append(err, ep, sizeof(err), Vfs::strerror(TTOS_ERR_INVAL));
                append_line(err, TERM_COL_ERR);
                return;
            }
        }
    } else if (util::str_eq(sub, "static")) {
        cfg.mode = TTNET_IPCFG_STATIC;
        char ip_tok[64];
        if (next_token(rest, pos, ip_tok, sizeof(ip_tok)) == 0) {
            char err[128];
            size_t ep = util::str_copy(err, sizeof(err), "netcfg: ");
            util::str_append(err, ep, sizeof(err), Vfs::strerror(TTOS_ERR_INVAL));
            append_line(err, TERM_COL_ERR);
            return;
        }
        char* slash = nullptr;
        for (size_t i = 0; ip_tok[i] != '\0'; ++i) {
            if (ip_tok[i] == '/') {
                slash = ip_tok + i;
                break;
            }
        }
        uint64_t pfx = 0;
        if (!slash) {
            char err[128];
            size_t ep = util::str_copy(err, sizeof(err), "netcfg: ");
            util::str_append(err, ep, sizeof(err), Vfs::strerror(TTOS_ERR_INVAL));
            append_line(err, TERM_COL_ERR);
            return;
        }
        *slash = '\0';
        if (!util::parse_ipv4(ip_tok, cfg.ip) || !util::parse_uint(slash + 1, &pfx) || pfx < 1 || pfx > 30) {
            char err[128];
            size_t ep = util::str_copy(err, sizeof(err), "netcfg: ");
            util::str_append(err, ep, sizeof(err), Vfs::strerror(TTOS_ERR_INVAL));
            append_line(err, TERM_COL_ERR);
            return;
        }
        cfg.prefix_len = static_cast<uint8_t>(pfx);

        int ip_arg_idx = 0;
        char tok[64];
        while (next_token(rest, pos, tok, sizeof(tok)) > 0) {
            if (util::str_eq(tok, "--save")) {
                cfg.persist = 1;
                continue;
            }
            if (ip_arg_idx == 0) {
                if (!util::parse_ipv4(tok, cfg.gateway)) {
                    char err[128];
                    size_t ep = util::str_copy(err, sizeof(err), "netcfg: ");
                    util::str_append(err, ep, sizeof(err), Vfs::strerror(TTOS_ERR_INVAL));
                    append_line(err, TERM_COL_ERR);
                    return;
                }
            } else if (ip_arg_idx == 1) {
                if (!util::parse_ipv4(tok, cfg.dns)) {
                    char err[128];
                    size_t ep = util::str_copy(err, sizeof(err), "netcfg: ");
                    util::str_append(err, ep, sizeof(err), Vfs::strerror(TTOS_ERR_INVAL));
                    append_line(err, TERM_COL_ERR);
                    return;
                }
            } else {
                char err[128];
                size_t ep = util::str_copy(err, sizeof(err), "netcfg: ");
                util::str_append(err, ep, sizeof(err), Vfs::strerror(TTOS_ERR_INVAL));
                append_line(err, TERM_COL_ERR);
                return;
            }
            ++ip_arg_idx;
        }
    } else {
        append_line("Verwendung: netcfg [dhcp [--save] | static <ip>/<p> [gw] [dns] [--save]]", TERM_COL_WARN);
        return;
    }

    int32_t rc = ttnet_set_ipcfg(&cfg);
    if (rc != TTOS_OK) {
        char err[128];
        size_t ep = util::str_copy(err, sizeof(err), "netcfg: ");
        util::str_append(err, ep, sizeof(err), Vfs::strerror(rc));
        append_line(err, TERM_COL_ERR);
        return;
    }
    append_line(cfg.mode == TTNET_IPCFG_STATIC ? "netcfg: Statische IP gesetzt." : "netcfg: DHCP aktiviert.", TERM_COL_INFO);
}

void TermApp::finish_ping() {
    char sum[96];
    size_t p = util::str_append_uint(sum, 0, sizeof(sum), ping_sent_);
    p = util::str_append(sum, p, sizeof(sum), " gesendet, ");
    p = util::str_append_uint(sum, p, sizeof(sum), ping_recv_);
    util::str_append(sum, p, sizeof(sum), " empfangen");
    append_line(sum, TERM_COL_INFO);
    ping_phase_ = PingPhase::IDLE;
    step_script();
    if (fg_pid_ == 0 && ping_phase_ == PingPhase::IDLE) {
        drain_pending_commands();
    }
}

void TermApp::send_next_ping(uint64_t now_ms) {
    ++ping_sent_;
    ping_last_send_ms_ = now_ms;
    ping_step_start_ms_ = now_ms;
    int32_t rc = ttnet_ping(TTNET_OWNER_TERM, ping_addr_, true);
    if (rc >= 0) {
        ++ping_recv_;
        char ip_s[20], msg[96];
        util::format_ipv4(ping_addr_, ip_s, sizeof(ip_s));
        size_t p = util::str_copy(msg, sizeof(msg), "Antwort von ");
        p = util::str_append(msg, p, sizeof(msg), ip_s);
        p = util::str_append(msg, p, sizeof(msg), ": Zeit=");
        p = util::str_append_uint(msg, p, sizeof(msg), static_cast<uint64_t>(rc));
        util::str_append(msg, p, sizeof(msg), " ms");
        append_line(msg, TERM_COL_DEFAULT);
        if (ping_sent_ >= ping_count_) {
            finish_ping();
        } else {
            ping_phase_ = PingPhase::WAIT_NEXT;
        }
    } else if (rc == TTOS_ERR_AGAIN) {
        ping_phase_ = PingPhase::PINGING;
    } else {
        char msg[128];
        size_t p = util::str_copy(msg, sizeof(msg), "ping: ");
        util::str_append(msg, p, sizeof(msg), Vfs::strerror(rc));
        append_line(msg, TERM_COL_ERR);
        finish_ping();
    }
}

void TermApp::cmd_ping(const char* rest) {
    if (ping_phase_ != PingPhase::IDLE) {
        append_line("ping laeuft bereits.", TERM_COL_WARN);
        return;
    }
    size_t pos = 0;
    char host[256];
    if (!rest || next_token(rest, pos, host, sizeof(host)) == 0) {
        append_line("Verwendung: ping <ip|name> [anzahl]", TERM_COL_WARN);
        return;
    }
    uint32_t count = 4;
    char cnt_tok[32];
    if (next_token(rest, pos, cnt_tok, sizeof(cnt_tok)) > 0) {
        uint64_t cv = 0;
        if (!util::parse_uint(cnt_tok, &cv) || cv < 1 || cv > 20) {
            append_line("ping: Anzahl muss 1..20 sein", TERM_COL_ERR);
            return;
        }
        count = static_cast<uint32_t>(cv);
    }

    util::str_copy(ping_host_, sizeof(ping_host_), host);
    ping_count_ = count;
    ping_sent_ = 0;
    ping_recv_ = 0;

    uint64_t now_ms = Timer::uptime_ms();
    size_t hlen = util::str_len(ping_host_);
    int32_t rrc = ttnet_resolve(TTNET_OWNER_TERM,
                                reinterpret_cast<const uint8_t*>(ping_host_),
                                hlen, true, ping_addr_);
    if (rrc == TTOS_OK) {
        send_next_ping(now_ms);
    } else if (rrc == TTOS_ERR_AGAIN) {
        ping_step_start_ms_ = now_ms;
        ping_phase_ = PingPhase::RESOLVING;
    } else {
        char msg[128];
        size_t p = util::str_copy(msg, sizeof(msg), "ping: ");
        util::str_append(msg, p, sizeof(msg), Vfs::strerror(rrc));
        append_line(msg, TERM_COL_ERR);
    }
}

void TermApp::poll_ping(uint64_t now_ms) {
    if (ping_phase_ == PingPhase::IDLE) {
        return;
    }
    if (ping_phase_ == PingPhase::RESOLVING) {
        size_t hlen = util::str_len(ping_host_);
        int32_t rrc = ttnet_resolve(TTNET_OWNER_TERM,
                                    reinterpret_cast<const uint8_t*>(ping_host_),
                                    hlen, false, ping_addr_);
        if (rrc == TTOS_OK) {
            send_next_ping(now_ms);
            if (win_) win_->invalidate();
        } else if (rrc == TTOS_ERR_AGAIN) {
            if (now_ms - ping_step_start_ms_ >= 5000ULL) {
                ttnet_cancel(TTNET_OWNER_TERM);
                append_line("ping: Zeitueberschreitung", TERM_COL_ERR);
                ping_phase_ = PingPhase::IDLE;
                step_script();
                if (win_) win_->invalidate();
            }
        } else {
            char msg[128];
            size_t p = util::str_copy(msg, sizeof(msg), "ping: ");
            util::str_append(msg, p, sizeof(msg), Vfs::strerror(rrc));
            append_line(msg, TERM_COL_ERR);
            ping_phase_ = PingPhase::IDLE;
            step_script();
            if (win_) win_->invalidate();
        }
        return;
    }

    if (ping_phase_ == PingPhase::PINGING) {
        int32_t rc = ttnet_ping(TTNET_OWNER_TERM, ping_addr_, false);
        if (rc >= 0) {
            ++ping_recv_;
            char ip_s[20], msg[96];
            util::format_ipv4(ping_addr_, ip_s, sizeof(ip_s));
            size_t p = util::str_copy(msg, sizeof(msg), "Antwort von ");
            p = util::str_append(msg, p, sizeof(msg), ip_s);
            p = util::str_append(msg, p, sizeof(msg), ": Zeit=");
            p = util::str_append_uint(msg, p, sizeof(msg), static_cast<uint64_t>(rc));
            util::str_append(msg, p, sizeof(msg), " ms");
            append_line(msg, TERM_COL_DEFAULT);
            if (ping_sent_ >= ping_count_) {
                finish_ping();
            } else {
                ping_phase_ = PingPhase::WAIT_NEXT;
            }
            if (win_) win_->invalidate();
        } else if (rc == TTOS_ERR_AGAIN) {
            if (now_ms - ping_step_start_ms_ >= 2000ULL) {
                ttnet_cancel(TTNET_OWNER_TERM);
                append_line("Zeitueberschreitung", TERM_COL_WARN);
                if (ping_sent_ >= ping_count_) {
                    finish_ping();
                } else {
                    ping_phase_ = PingPhase::WAIT_NEXT;
                }
                if (win_) win_->invalidate();
            }
        } else {
            char msg[128];
            size_t p = util::str_copy(msg, sizeof(msg), "ping: ");
            util::str_append(msg, p, sizeof(msg), Vfs::strerror(rc));
            append_line(msg, TERM_COL_ERR);
            finish_ping();
            if (win_) win_->invalidate();
        }
        return;
    }

    if (ping_phase_ == PingPhase::WAIT_NEXT) {
        if (now_ms - ping_last_send_ms_ >= 1000ULL) {
            send_next_ping(now_ms);
            if (win_) win_->invalidate();
        }
    }
}

void TermApp::cmd_ai(const char* rest) {
    auto format_route_line = [](const ttos_ai_info_t& info, char* out, size_t cap) {
        const char* r = (info.route == TTOS_AI_ROUTE_HOST) ? "Host" : "lokal";
        const char* s = "Standard";
        if (info.route_source == TTOS_AI_SRC_USER) s = "Benutzer";
        else if (info.route_source == TTOS_AI_SRC_DB) s = "gespeichert";
        size_t p = util::str_copy(out, cap, "KI-Route: ");
        p = util::str_append(out, p, cap, r);
        p = util::str_append(out, p, cap, " (");
        p = util::str_append(out, p, cap, s);
        util::str_append_char(out, p, cap, ')');
    };

    if (!rest || rest[0] == '\0') {
        ttos_ai_info_t info{};
        ttai_get_info(&info);
        char line[160];
        format_route_line(info, line, sizeof(line));
        append_line(line, TERM_COL_INFO);

        const char* eng_s = "nicht verfuegbar";
        if (info.local_state == TTOS_AI_LOCAL_IDLE) eng_s = "bereit";
        else if (info.local_state == TTOS_AI_LOCAL_STARTING) eng_s = "startet...";
        else if (info.local_state == TTOS_AI_LOCAL_READY) eng_s = "bereit";
        else if (info.local_state == TTOS_AI_LOCAL_BUSY) eng_s = "rechnet...";
        size_t p = util::str_copy(line, sizeof(line), "Lokale Engine: ");
        p = util::str_append(line, p, sizeof(line), eng_s);
        if (info.local_model[0] != '\0') {
            p = util::str_append_char(line, p, sizeof(line), ' ');
            util::str_append(line, p, sizeof(line), info.local_model);
        }
        append_line(line, TERM_COL_DEFAULT);

        const char* host_s = "kein COM2";
        if (info.host_state == TTAI_STATE_CONNECTED) host_s = "verbunden";
        else if (info.host_state == TTAI_STATE_WAITING) host_s = "wartet";
        else if (info.host_state == TTAI_STATE_BLOCKED) host_s = "gesperrt";
        p = util::str_copy(line, sizeof(line), "Host-Bridge: ");
        p = util::str_append(line, p, sizeof(line), host_s);
        if (info.host_state == TTAI_STATE_CONNECTED && info.host_model[0] != '\0') {
            p = util::str_append_char(line, p, sizeof(line), ' ');
            util::str_append(line, p, sizeof(line), info.host_model);
        }
        append_line(line, TERM_COL_DEFAULT);
        return;
    }

    if (util::str_eq(rest, "stop")) {
        if (ai_req_id_ > 0) {
            ttai_cancel(ai_req_id_);
            ai_req_id_ = 0;
            finish_open_line();
            append_line("ai: abgebrochen", TERM_COL_WARN);
            step_script();
            if (fg_pid_ == 0 && ping_phase_ == PingPhase::IDLE && ai_req_id_ <= 0) {
                drain_pending_commands();
            }
        } else {
            append_line("ai: keine laufende Anfrage", TERM_COL_MUTED);
        }
        return;
    }

    if (util::str_eq(rest, "route") || util::str_starts_with(rest, "route ") || util::str_starts_with(rest, "route\t")) {
        size_t pos = 0;
        char sub[32];
        next_token(rest, pos, sub, sizeof(sub)); // "route"
        char tok1[32];
        if (next_token(rest, pos, tok1, sizeof(tok1)) == 0) {
            ttos_ai_info_t info{};
            ttai_get_info(&info);
            char line[160];
            format_route_line(info, line, sizeof(line));
            append_line(line, TERM_COL_INFO);
            return;
        }
        uint32_t route = 0;
        if (util::str_eq(tok1, "local")) {
            route = TTOS_AI_ROUTE_LOCAL;
        } else if (util::str_eq(tok1, "host")) {
            route = TTOS_AI_ROUTE_HOST;
        } else {
            append_line("Verwendung: ai route [local|host [--save]]", TERM_COL_WARN);
            return;
        }
        bool save = false;
        char tok2[32];
        if (next_token(rest, pos, tok2, sizeof(tok2)) > 0) {
            if (!util::str_eq(tok2, "--save") || next_token(rest, pos, tok2, sizeof(tok2)) > 0) {
                append_line("Verwendung: ai route [local|host [--save]]", TERM_COL_WARN);
                return;
            }
            save = true;
        }
        int32_t rc = ttai_set_route(route, save);
        if (rc != TTOS_OK) {
            char err[128];
            size_t ep = util::str_copy(err, sizeof(err), "ai: ");
            util::str_append(err, ep, sizeof(err), Vfs::strerror(rc));
            append_line(err, TERM_COL_ERR);
            return;
        }
        char line[96];
        size_t lp = util::str_copy(line, sizeof(line),
                                   route == TTOS_AI_ROUTE_LOCAL ? "KI-Route: lokal" : "KI-Route: Host");
        if (save) {
            util::str_append(line, lp, sizeof(line), " (gespeichert)");
        }
        append_line(line, TERM_COL_INFO);
        return;
    }

    if (ai_req_id_ > 0) {
        append_line("ai: KI belegt", TERM_COL_WARN);
        return;
    }

    ttos_ai_params_t params{};
    params.route             = TTOS_AI_ROUTE_DEFAULT;
    params.max_tokens        = 0;
    params.temperature_milli = TTOS_AI_TEMP_DEFAULT;
    params.top_p_milli       = 0;
    params.seed              = 0;
    params.model[0]          = '\0';

    int32_t id = ttai_submit_ex(0, &params, reinterpret_cast<const uint8_t*>(rest), util::str_len(rest));
    if (id < 0) {
        if (id == TTOS_ERR_AGAIN) {
            append_line("ai: KI belegt", TERM_COL_ERR);
        } else if (id == TTOS_ERR_NOENT) {
            append_line("ai: lokale Engine nicht verfuegbar", TERM_COL_ERR);
        } else if (id == TTOS_ERR_NETDOWN) {
            append_line("ai: Host-Bridge nicht verbunden", TERM_COL_ERR);
        } else if (id == TTOS_ERR_PERM) {
            append_line("ai: Host-Route gesperrt", TERM_COL_ERR);
        } else {
            char err[128];
            size_t ep = util::str_copy(err, sizeof(err), "ai: ");
            util::str_append(err, ep, sizeof(err), Vfs::strerror(id));
            append_line(err, TERM_COL_ERR);
        }
        return;
    }

    ai_req_id_ = id;
    ai_read_off_ = 0;
    poll_ai();
}

void TermApp::poll_ai() {
    if (ai_req_id_ <= 0) {
        return;
    }
    for (;;) {
        uint8_t chunk[512];
        int32_t status = TTAI_REQ_RUNNING;
        int64_t n = ttai_read(ai_req_id_, ai_read_off_, chunk, sizeof(chunk), &status);
        if (n < 0) {
            finish_open_line();
            char err[128];
            size_t ep = util::str_copy(err, sizeof(err), "ai: ");
            util::str_append(err, ep, sizeof(err), Vfs::strerror(static_cast<int>(n)));
            append_line(err, TERM_COL_ERR);
            ai_req_id_ = 0;
            step_script();
            if (fg_pid_ == 0 && ping_phase_ == PingPhase::IDLE && ai_req_id_ <= 0) {
                drain_pending_commands();
            }
            if (win_) win_->invalidate();
            return;
        }
        if (n > 0) {
            size_t un = static_cast<size_t>(n);
            size_t complete = (status == TTAI_REQ_RUNNING)
                ? util::utf8_complete_prefix_len(chunk, un)
                : un;
            if (complete > 0) {
                append_stream(reinterpret_cast<const char*>(chunk), complete, TERM_COL_DEFAULT);
                ai_read_off_ += complete;
                if (win_) win_->invalidate();
            }
            if (complete == 0 && status == TTAI_REQ_RUNNING) {
                break;
            }
        }
        if (status == TTAI_REQ_DONE && n == 0) {
            finish_open_line();
            ai_req_id_ = 0;
            if (win_) win_->invalidate();
            step_script();
            if (fg_pid_ == 0 && ping_phase_ == PingPhase::IDLE && ai_req_id_ <= 0) {
                drain_pending_commands();
            }
            return;
        }
        if (status == TTAI_REQ_ERROR) {
            uint8_t err_buf[200];
            int32_t st2 = TTAI_REQ_ERROR;
            int64_t en = ttai_read(ai_req_id_, 0, err_buf, sizeof(err_buf) - 1, &st2);
            finish_open_line();
            char err[224];
            size_t ep = util::str_copy(err, sizeof(err), "ai: ");
            if (en > 0) {
                err_buf[en] = '\0';
                util::str_append(err, ep, sizeof(err), reinterpret_cast<const char*>(err_buf));
            } else {
                util::str_append(err, ep, sizeof(err), "Fehler");
            }
            append_line(err, TERM_COL_ERR);
            ai_req_id_ = 0;
            if (win_) win_->invalidate();
            step_script();
            if (fg_pid_ == 0 && ping_phase_ == PingPhase::IDLE && ai_req_id_ <= 0) {
                drain_pending_commands();
            }
            return;
        }
        if (n == 0) {
            break;
        }
    }
}

void TermApp::cmd_sysinfo() {
    TtfsStats fst = Vfs::stats();
    ttos_proc_info_t procs[32]{};
    size_t pcnt = proc::list(procs, 32);

    char line[160];
    char b1[32], b2[32];

    size_t lp = util::str_copy(line, sizeof(line), TTOS_VERSION_STRING);
    lp = util::str_append(line, lp, sizeof(line), " | Modus: ");
    util::str_append(line, lp, sizeof(line), fst.stealth_mode ? "Stealth (RAM-Only)" : "Normal (TTFS)");
    append_line(line, TERM_COL_INFO);

    util::format_uptime(b1, sizeof(b1), Timer::uptime_seconds());
    lp = util::str_copy(line, sizeof(line), "Uptime: ");
    lp = util::str_append(line, lp, sizeof(line), b1);
    lp = util::str_append(line, lp, sizeof(line), " | Prozesse: ");
    lp = util::str_append_uint(line, lp, sizeof(line), pcnt);
    lp = util::str_append(line, lp, sizeof(line), " | Ticks: ");
    util::str_append_uint(line, lp, sizeof(line), proc::total_ticks());
    append_line(line, TERM_COL_DEFAULT);

    util::format_bytes(b1, sizeof(b1), Pmm::used_bytes());
    util::format_bytes(b2, sizeof(b2), Pmm::total_bytes());
    lp = util::str_copy(line, sizeof(line), "RAM: ");
    lp = util::str_append(line, lp, sizeof(line), b1);
    lp = util::str_append(line, lp, sizeof(line), " / ");
    util::str_append(line, lp, sizeof(line), b2);
    append_line(line, TERM_COL_DEFAULT);

    util::format_bytes(b1, sizeof(b1), Heap::used_bytes());
    util::format_bytes(b2, sizeof(b2), Heap::total_bytes());
    lp = util::str_copy(line, sizeof(line), "Heap: ");
    lp = util::str_append(line, lp, sizeof(line), b1);
    lp = util::str_append(line, lp, sizeof(line), " / ");
    util::str_append(line, lp, sizeof(line), b2);
    append_line(line, TERM_COL_DEFAULT);

    lp = util::str_copy(line, sizeof(line), "TTFS: ");
    lp = util::str_append(line, lp, sizeof(line), fst.unlocked ? "offen" : "gesperrt");
    lp = util::str_append(line, lp, sizeof(line), " | Bloecke: ");
    lp = util::str_append_uint(line, lp, sizeof(line), fst.used_blocks);
    lp = util::str_append(line, lp, sizeof(line), "/");
    util::str_append_uint(line, lp, sizeof(line), fst.total_blocks);
    append_line(line, TERM_COL_DEFAULT);
}

void TermApp::cmd_date() {
    DateTime dt{};
    if (Rtc::now(&dt)) {
        char buf[64];
        size_t p = util::str_append_uint_pad(buf, 0, sizeof(buf), dt.year, 4, '0');
        p = util::str_append_char(buf, p, sizeof(buf), '-');
        p = util::str_append_uint_pad(buf, p, sizeof(buf), dt.month, 2, '0');
        p = util::str_append_char(buf, p, sizeof(buf), '-');
        p = util::str_append_uint_pad(buf, p, sizeof(buf), dt.day, 2, '0');
        p = util::str_append_char(buf, p, sizeof(buf), ' ');
        p = util::str_append_uint_pad(buf, p, sizeof(buf), dt.hour, 2, '0');
        p = util::str_append_char(buf, p, sizeof(buf), ':');
        p = util::str_append_uint_pad(buf, p, sizeof(buf), dt.minute, 2, '0');
        p = util::str_append_char(buf, p, sizeof(buf), ':');
        util::str_append_uint_pad(buf, p, sizeof(buf), dt.second, 2, '0');
        append_line(buf, TERM_COL_DEFAULT);
    } else {
        char buf[64];
        char up[24];
        util::format_uptime(up, sizeof(up), Timer::uptime_seconds());
        size_t p = util::str_copy(buf, sizeof(buf), "RTC nicht verfuegbar (Uptime ");
        p = util::str_append(buf, p, sizeof(buf), up);
        util::str_append_char(buf, p, sizeof(buf), ')');
        append_line(buf, TERM_COL_WARN);
    }
}

void TermApp::cmd_lock() {
    TtfsStats fst = Vfs::stats();
    if (fst.stealth_mode) {
        append_line("Stealth-Modus nutzt ephemeren RAM-Schluessel (Sperren deaktiviert).", TERM_COL_WARN);
        return;
    }
    Vfs::lock();
    Wm::show_unlock_dialog();
    append_line("TTFS gesperrt.", TERM_COL_INFO);
}

void TermApp::cmd_vault(const char* rest) {
    if (!rest || rest[0] == '\0') {
        if (!Vfs::is_unlocked()) {
            append_line("Tresor: gesperrt (TTFS gesperrt)", TERM_COL_WARN);
            return;
        }
        int vst = Vfs::vault_state();
        if (vst == Vfs::VAULT_NONE) {
            append_line("Tresor: nicht eingerichtet", TERM_COL_INFO);
        } else if (vst == Vfs::VAULT_LOCKED) {
            append_line("Tresor: gesperrt", TERM_COL_WARN);
        } else if (vst == Vfs::VAULT_UNLOCKED) {
            append_line("Tresor: entsperrt", TERM_COL_PROMPT);
        } else {
            append_line(Vfs::strerror(vst), TERM_COL_ERR);
        }
        return;
    }
    if (util::str_eq(rest, "lock")) {
        Vfs::vault_lock();
        append_line("Tresor gesperrt.", TERM_COL_INFO);
        return;
    }
    append_line("Verwendung: vault [lock]", TERM_COL_WARN);
}

void TermApp::cmd_clip(const char* rest) {
    if (!rest || rest[0] == '\0') {
        if (!st_) {
            return;
        }
        size_t sz = Wm::clipboard_size();
        if (sz == 0) {
            append_line("(leer)", TERM_COL_MUTED);
            return;
        }
        size_t n = Wm::clipboard_get(st_->file_scratch, sizeof(st_->file_scratch) - 1);
        if (n >= sizeof(st_->file_scratch)) {
            n = sizeof(st_->file_scratch) - 1;
        }
        st_->file_scratch[n] = '\0';
        size_t pos = 0;
        while (pos < n) {
            size_t end = pos;
            while (end < n && st_->file_scratch[end] != '\n') {
                ++end;
            }
            char line[LINE_CAP];
            size_t w = 0;
            for (size_t i = pos; i < end && w + 1 < sizeof(line); ++i) {
                char c = st_->file_scratch[i];
                if (c != '\r') {
                    line[w++] = c;
                }
            }
            line[w] = '\0';
            append_line(line, TERM_COL_DEFAULT);
            pos = (end < n) ? (end + 1) : n;
        }
        return;
    }
    if (util::str_eq(rest, "-c")) {
        Wm::clipboard_clear();
        return;
    }
    int32_t rc = Wm::clipboard_set(rest, util::str_len(rest), 0);
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
    }
}

void TermApp::cmd_sha256(const char* rest) {
    if (!st_ || !rest || rest[0] == '\0') {
        append_line("Verwendung: sha256 <datei> | sha256 -t <text>", TERM_COL_WARN);
        return;
    }

    uint8_t digest[32]{};
    char hex[65];

    if (util::str_starts_with(rest, "-t")) {
        if (rest[2] == '\0') {
            ttcrypto_sha256(nullptr, 0, digest);
            util::bytes_to_hex(digest, 32, hex, sizeof(hex), false);
            append_line(hex, TERM_COL_PROMPT);
            return;
        }
        if (util::is_space(rest[2])) {
            const char* text = rest + 3;
            while (*text != '\0' && util::is_space(*text)) {
                ++text;
            }
            size_t len = util::str_len(text);
            char tmp[256];
            if (len >= 2 && text[0] == '"' && text[len - 1] == '"') {
                size_t inner = (len - 2 < sizeof(tmp) - 1) ? (len - 2) : (sizeof(tmp) - 1);
                for (size_t i = 0; i < inner; ++i) tmp[i] = text[i + 1];
                tmp[inner] = '\0';
                ttcrypto_sha256(reinterpret_cast<const uint8_t*>(tmp), inner, digest);
            } else {
                ttcrypto_sha256(reinterpret_cast<const uint8_t*>(text), len, digest);
            }
            util::bytes_to_hex(digest, 32, hex, sizeof(hex), false);
            append_line(hex, TERM_COL_PROMPT);
            return;
        }
    }

    size_t pos = 0;
    char target[Vfs::PATH_MAX];
    if (next_token(rest, pos, target, sizeof(target)) == 0) {
        append_line("Verwendung: sha256 <datei> | sha256 -t <text>", TERM_COL_WARN);
        return;
    }
    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize(cwd_, target, norm, sizeof(norm));
    if (rc != TTOS_OK) {
        append_line(Vfs::strerror(rc), TERM_COL_ERR);
        return;
    }
    int64_t n = Vfs::read_all(norm, st_->file_scratch, sizeof(st_->file_scratch));
    if (n < 0) {
        append_line(Vfs::strerror(static_cast<int>(n)), TERM_COL_ERR);
        return;
    }
    ttcrypto_sha256(reinterpret_cast<const uint8_t*>(st_->file_scratch), static_cast<size_t>(n), digest);
    util::bytes_to_hex(digest, 32, hex, sizeof(hex), false);

    char line[340];
    size_t lp = util::str_copy(line, sizeof(line), hex);
    lp = util::str_append(line, lp, sizeof(line), "  ");
    util::str_append(line, lp, sizeof(line), norm);
    append_line(line, TERM_COL_PROMPT);
}

void TermApp::cmd_caps(const char* arg) {
    size_t pos = 0;
    char pid_str[32];
    if (!arg || next_token(arg, pos, pid_str, sizeof(pid_str)) == 0) {
        append_line("Verwendung: caps <pid>", TERM_COL_WARN);
        return;
    }
    uint64_t pid = 0;
    if (!util::parse_uint(pid_str, &pid) || pid > UINT32_MAX) {
        append_line("Ungueltige PID.", TERM_COL_ERR);
        return;
    }
    uint32_t upid = static_cast<uint32_t>(pid);
    if (upid != 0 && !proc::is_alive(upid)) {
        append_line("Prozess nicht gefunden.", TERM_COL_ERR);
        return;
    }
    if (upid == 0) {
        append_line("PID 0 (kernel): alle Kernel-Rechte (Ring 0)", TERM_COL_INFO);
        return;
    }

    uint64_t decl = ttsb_declared(upid);
    uint64_t gran = ttsb_granted(upid);

    char line[160];
    size_t lp = util::str_copy(line, sizeof(line), "PID ");
    lp = util::str_append_uint(line, lp, sizeof(line), upid);
    util::str_append(line, lp, sizeof(line), " Capabilities:");
    append_line(line, TERM_COL_INFO);

    for (unsigned bit = 0; bit < 13; ++bit) {
        uint64_t cap = 1ULL << bit;
        if (!(decl & cap) && !(gran & cap)) {
            continue;
        }
        uint8_t kw[32]{};
        size_t kwlen = ttsb_cap_keyword(cap, kw, sizeof(kw) - 1);
        kw[kwlen] = '\0';

        lp = util::str_copy(line, sizeof(line), "  ");
        lp = util::str_append(line, lp, sizeof(line), reinterpret_cast<const char*>(kw));
        lp = util::str_append(line, lp, sizeof(line), ": ");
        util::str_append(line, lp, sizeof(line), (gran & cap) ? "GRANTED" : "DECLARED (ASK/DENIED)");
        append_line(line, (gran & cap) ? TERM_COL_PROMPT : TERM_COL_WARN);
    }
}

} // namespace

App* create_term_app() {
    return new TermApp();
}

} // namespace ttos::apps
