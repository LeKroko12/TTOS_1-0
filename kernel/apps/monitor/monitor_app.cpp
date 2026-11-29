#include "apps/app_factories.hpp"
#include "apps/common/util.hpp"
#include "drivers/timer.hpp"
#include "fs/vfs.hpp"
#include "gui/ui.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "mm/pmm.hpp"
#include "proc/proc.hpp"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/net.h"
#include "ttos/abi/proc.h"
#include "ttos/abi/types.h"

namespace ttos::apps {

namespace {

using ttos::drivers::KeyEvent;
using ttos::drivers::Timer;
using ttos::fs::Vfs;
using ttos::gui::COLOR_STATUS_OK;
using ttos::gui::COLOR_STATUS_WARN;
using ttos::gui::NotifyLevel;
using ttos::gui::ThemePalette;
using ttos::gui::WinListEntry;
using ttos::gui::Wm;
using ttos::mm::Heap;
using ttos::mm::Pmm;
using ttos::ui::App;
using ttos::ui::ButtonKind;
using ttos::ui::Canvas;
using ttos::ui::MouseEvent;
using ttos::ui::MouseKind;
using ttos::ui::PAD;
using ttos::ui::Rect;
using ttos::ui::ROW_H;
using ttos::ui::Window;

constexpr size_t CPU_HISTORY_LEN = 60;

class MonitorApp final : public App {
public:
    MonitorApp();
    ~MonitorApp() override = default;

    void on_create(Window& win) override;
    void paint(Canvas& c) override;
    void on_mouse(const MouseEvent& ev) override;
    void on_tick(uint64_t now_ms) override;
    void on_resize(int content_w, int content_h) override;

private:
    Window*          win_;
    uint8_t          cpu_samples_[CPU_HISTORY_LEN];
    size_t           sample_count_;
    uint8_t          last_cpu_pct_;
    uint64_t         prev_total_ticks_;
    uint64_t         prev_idle_ticks_;
    uint64_t         last_sample_ms_;

    ttos_proc_info_t procs_[32];
    size_t           proc_count_;
    int              sel_proc_idx_;
    size_t           proc_scroll_;

    WinListEntry     wins_[Wm::MAX_WINDOWS];
    size_t           win_count_;
    int              sel_win_idx_;
    size_t           win_scroll_;
    ttos_net_info_t  net_info_;

    Rect             cpu_panel_rect() const;
    Rect             mem_panel_rect() const;
    Rect             net_bar_rect() const;
    Rect             proc_panel_rect() const;
    Rect             win_panel_rect() const;
    Rect             kill_btn_rect(const Rect& pr) const;
    Rect             close_win_btn_rect(const Rect& wr) const;

    void             refresh_lists();
    void             sample_cpu(uint64_t now_ms);
    void             format_caps(uint32_t pid, uint64_t mask, char* out, size_t cap) const;
};

MonitorApp::MonitorApp()
    : win_(nullptr),
      sample_count_(1),
      last_cpu_pct_(0),
      prev_total_ticks_(0),
      prev_idle_ticks_(0),
      last_sample_ms_(0),
      proc_count_(0),
      sel_proc_idx_(0),
      proc_scroll_(0),
      win_count_(0),
      sel_win_idx_(-1),
      win_scroll_(0) {
    util::mem_zero(cpu_samples_, sizeof(cpu_samples_));
    util::mem_zero(procs_, sizeof(procs_));
    util::mem_zero(wins_, sizeof(wins_));
    util::mem_zero(&net_info_, sizeof(net_info_));
}

Rect MonitorApp::cpu_panel_rect() const {
    int w = win_ ? win_->content_width() : 760;
    int half = (w - PAD * 3) / 2;
    return Rect{PAD, PAD, half, 92};
}

Rect MonitorApp::mem_panel_rect() const {
    int w = win_ ? win_->content_width() : 760;
    int half = (w - PAD * 3) / 2;
    return Rect{PAD * 2 + half, PAD, w - (PAD * 3 + half), 92};
}

Rect MonitorApp::net_bar_rect() const {
    int w = win_ ? win_->content_width() : 760;
    return Rect{PAD, PAD * 2 + 92, w - PAD * 2, 26};
}

Rect MonitorApp::proc_panel_rect() const {
    int w = win_ ? win_->content_width() : 760;
    int h = win_ ? win_->content_height() : 480;
    int top = PAD * 3 + 92 + 26;
    int rem = h - top - PAD * 2;
    int ph = (rem * 58) / 100;
    if (ph < 110) ph = 110;
    return Rect{PAD, top, w - PAD * 2, ph};
}

Rect MonitorApp::win_panel_rect() const {
    int w = win_ ? win_->content_width() : 760;
    int h = win_ ? win_->content_height() : 480;
    Rect pr = proc_panel_rect();
    int wy = pr.y + pr.h + PAD;
    int wh = h - wy - PAD;
    if (wh < 80) wh = 80;
    return Rect{PAD, wy, w - PAD * 2, wh};
}

Rect MonitorApp::kill_btn_rect(const Rect& pr) const {
    return Rect{pr.x + pr.w - 110, pr.y + 6, 98, 24};
}

Rect MonitorApp::close_win_btn_rect(const Rect& wr) const {
    return Rect{wr.x + wr.w - 122, wr.y + 6, 110, 24};
}

void MonitorApp::on_create(Window& win) {
    win_ = &win;
    prev_total_ticks_ = proc::total_ticks();
    prev_idle_ticks_ = proc::idle_ticks();
    last_sample_ms_ = Timer::uptime_ms();
    refresh_lists();
    win_->invalidate();
}

void MonitorApp::refresh_lists() {
    uint32_t prev_pid = (sel_proc_idx_ >= 0 && static_cast<size_t>(sel_proc_idx_) < proc_count_)
        ? procs_[sel_proc_idx_].pid : 0;
    proc_count_ = proc::list(procs_, 32);
    sel_proc_idx_ = 0;
    for (size_t i = 0; i < proc_count_; ++i) {
        if (procs_[i].pid == prev_pid) {
            sel_proc_idx_ = static_cast<int>(i);
            break;
        }
    }

    uint32_t prev_wid = (sel_win_idx_ >= 0 && static_cast<size_t>(sel_win_idx_) < win_count_)
        ? wins_[sel_win_idx_].id : 0;
    win_count_ = Wm::list_windows(wins_, Wm::MAX_WINDOWS);
    sel_win_idx_ = -1;
    for (size_t i = 0; i < win_count_; ++i) {
        if (wins_[i].id == prev_wid) {
            sel_win_idx_ = static_cast<int>(i);
            break;
        }
    }
    ttnet_get_info(&net_info_);
}

void MonitorApp::sample_cpu(uint64_t now_ms) {
    uint64_t cur_total = proc::total_ticks();
    uint64_t cur_idle  = proc::idle_ticks();
    uint64_t dt = (cur_total >= prev_total_ticks_) ? (cur_total - prev_total_ticks_) : 0;
    uint64_t di = (cur_idle  >= prev_idle_ticks_)  ? (cur_idle  - prev_idle_ticks_)  : 0;
    prev_total_ticks_ = cur_total;
    prev_idle_ticks_  = cur_idle;
    last_sample_ms_   = now_ms;

    uint8_t pct = 0;
    if (dt > 0 && dt > di) {
        uint64_t busy = dt - di;
        uint64_t val = (busy * 100ULL) / dt;
        pct = static_cast<uint8_t>(val > 100ULL ? 100ULL : val);
    }
    last_cpu_pct_ = pct;

    if (sample_count_ < CPU_HISTORY_LEN) {
        cpu_samples_[sample_count_++] = pct;
    } else {
        for (size_t i = 1; i < CPU_HISTORY_LEN; ++i) {
            cpu_samples_[i - 1] = cpu_samples_[i];
        }
        cpu_samples_[CPU_HISTORY_LEN - 1] = pct;
    }
}

void MonitorApp::on_tick(uint64_t now_ms) {
    bool changed = false;
    if (now_ms - last_sample_ms_ >= 1000ULL) {
        sample_cpu(now_ms);
        refresh_lists();
        changed = true;
    }
    if (changed && win_) {
        win_->invalidate();
    }
}

void MonitorApp::format_caps(uint32_t pid, uint64_t mask, char* out, size_t cap) const {
    if (pid == 0) {
        util::str_copy(out, cap, "ring0");
        return;
    }
    if (mask == 0) {
        util::str_copy(out, cap, "-");
        return;
    }
    size_t p = 0;
    out[0] = '\0';
    for (unsigned bit = 0; bit < 9; ++bit) {
        uint64_t b = 1ULL << bit;
        if (!(mask & b)) continue;
        uint8_t kw[24]{};
        size_t kwlen = ttsb_cap_keyword(b, kw, sizeof(kw) - 1);
        kw[kwlen] = '\0';
        if (p > 0) {
            p = util::str_append_char(out, p, cap, ' ');
        }
        p = util::str_append(out, p, cap, reinterpret_cast<const char*>(kw));
    }
}

void MonitorApp::paint(Canvas& c) {
    const ThemePalette& theme = c.theme();
    c.fill_rect(0, 0, c.width(), c.height(), theme.win_bg);

    // CPU Sparkline Panel
    Rect cp = cpu_panel_rect();
    ui::draw_panel(c, cp);
    char cpu_hdr[48];
    size_t chp = util::str_copy(cpu_hdr, sizeof(cpu_hdr), "CPU-Last: ");
    chp = util::str_append_uint(cpu_hdr, chp, sizeof(cpu_hdr), last_cpu_pct_);
    util::str_append(cpu_hdr, chp, sizeof(cpu_hdr), "% (60s)");
    ui::draw_label(c, cp.x + 12, cp.y + 8, cpu_hdr, false, true);

    Rect spark{cp.x + 12, cp.y + 30, cp.w - 24, cp.h - 40};
    ui::draw_sparkline(c, spark, cpu_samples_, sample_count_, theme.accent);

    // Memory Panel (PMM + Kernel Heap)
    Rect mp = mem_panel_rect();
    ui::draw_panel(c, mp);
    char m1[64], b1[20], b2[20];
    util::format_bytes(b1, sizeof(b1), Pmm::used_bytes());
    util::format_bytes(b2, sizeof(b2), Pmm::total_bytes());
    size_t mp1 = util::str_copy(m1, sizeof(m1), "RAM: ");
    mp1 = util::str_append(m1, mp1, sizeof(m1), b1);
    mp1 = util::str_append(m1, mp1, sizeof(m1), " / ");
    util::str_append(m1, mp1, sizeof(m1), b2);
    ui::draw_label(c, mp.x + 12, mp.y + 8, m1, false, true);
    ui::draw_progress(c, Rect{mp.x + 12, mp.y + 28, mp.w - 24, 10}, Pmm::used_bytes(), Pmm::total_bytes(), theme.accent);

    util::format_bytes(b1, sizeof(b1), Heap::used_bytes());
    util::format_bytes(b2, sizeof(b2), Heap::total_bytes());
    mp1 = util::str_copy(m1, sizeof(m1), "Heap: ");
    mp1 = util::str_append(m1, mp1, sizeof(m1), b1);
    mp1 = util::str_append(m1, mp1, sizeof(m1), " / ");
    util::str_append(m1, mp1, sizeof(m1), b2);
    ui::draw_label(c, mp.x + 12, mp.y + 46, m1, false, true);
    ui::draw_progress(c, Rect{mp.x + 12, mp.y + 66, mp.w - 24, 10}, Heap::used_bytes(), Heap::total_bytes(), COLOR_STATUS_OK);

    // Network status line
    Rect nb = net_bar_rect();
    ui::draw_panel(c, nb);
    char nline[128], ip_s[24], tx_s[16], rx_s[16];
    if (net_info_.present && net_info_.link_up && !net_info_.killswitch && net_info_.configured) {
        util::format_ipv4(net_info_.ip, ip_s, sizeof(ip_s));
    } else {
        util::str_copy(ip_s, sizeof(ip_s), "offline");
    }
    util::format_rate(tx_s, sizeof(tx_s), net_info_.tx_rate);
    util::format_rate(rx_s, sizeof(rx_s), net_info_.rx_rate);
    size_t np = util::str_copy(nline, sizeof(nline), "Netz: ");
    np = util::str_append(nline, np, sizeof(nline), ip_s);
    np = util::str_append(nline, np, sizeof(nline), "  ^");
    np = util::str_append(nline, np, sizeof(nline), tx_s);
    np = util::str_append(nline, np, sizeof(nline), "/s v");
    np = util::str_append(nline, np, sizeof(nline), rx_s);
    np = util::str_append(nline, np, sizeof(nline), "/s  Verbindungen: ");
    util::str_append_uint(nline, np, sizeof(nline), net_info_.active_conns);
    ui::draw_label(c, nb.x + 12, nb.y + 5, nline, false, true);

    // Process Table Panel
    Rect pr = proc_panel_rect();
    ui::draw_panel(c, pr);
    ui::draw_label(c, pr.x + 12, pr.y + 10, "Prozesse", false, true);
    bool can_kill = (sel_proc_idx_ >= 0 && static_cast<size_t>(sel_proc_idx_) < proc_count_ &&
                     procs_[sel_proc_idx_].pid != 0);
    ui::draw_button(c, kill_btn_rect(pr), "Beenden", ButtonKind::DANGER, can_kill);

    int col_pid   = pr.x + 14;
    int col_name  = pr.x + 62;
    int col_state = pr.x + 200;
    int col_ticks = pr.x + 276;
    int col_mem   = pr.x + 362;
    int col_caps  = pr.x + 452;

    int hdr_y = pr.y + 36;
    ui::draw_label(c, col_pid,   hdr_y, "PID", true, true);
    ui::draw_label(c, col_name,  hdr_y, "Name", true, true);
    ui::draw_label(c, col_state, hdr_y, "Zustand", true, true);
    ui::draw_label(c, col_ticks, hdr_y, "Ticks", true, true);
    ui::draw_label(c, col_mem,   hdr_y, "Speicher", true, true);
    ui::draw_label(c, col_caps,  hdr_y, "Caps", true, true);
    ui::draw_separator(c, pr.x + 8, pr.y + 56, pr.w - 16);

    int list_y = pr.y + 60;
    size_t vis_p = (pr.h > 64) ? static_cast<size_t>((pr.h - 64) / ROW_H) : 1;
    if (proc_scroll_ > proc_count_) proc_scroll_ = 0;

    for (size_t i = 0; i < vis_p && (proc_scroll_ + i) < proc_count_; ++i) {
        size_t idx = proc_scroll_ + i;
        const ttos_proc_info_t& pi = procs_[idx];
        int ry = list_y + static_cast<int>(i) * ROW_H;
        Rect rr{pr.x + 6, ry, pr.w - 22, ROW_H};
        bool sel = (static_cast<int>(idx) == sel_proc_idx_);
        ui::draw_list_row(c, rr, "", nullptr, sel, 0);

        char pid_s[16], ticks_s[24], mem_s[24], caps_s[48];
        util::str_append_uint(pid_s, 0, sizeof(pid_s), pi.pid);
        util::str_append_uint(ticks_s, 0, sizeof(ticks_s), pi.cpu_ticks);
        util::format_bytes(mem_s, sizeof(mem_s), pi.mem_bytes);
        format_caps(pi.pid, pi.caps_granted, caps_s, sizeof(caps_s));

        const char* st_s = (pi.state == TTOS_PS_RUNNABLE)
            ? "RUN" : (pi.state == TTOS_PS_SLEEPING ? "SLEEP" : "ZOMB");

        c.text(col_pid,   ry + 4, pid_s,   theme.text_primary, sel);
        c.text(col_name,  ry + 4, pi.name, theme.text_primary, sel);
        c.text(col_state, ry + 4, st_s,    pi.state == TTOS_PS_ZOMBIE ? COLOR_STATUS_WARN : theme.text_secondary, false);
        c.text(col_ticks, ry + 4, ticks_s, theme.text_secondary, false);
        c.text(col_mem,   ry + 4, mem_s,   theme.text_secondary, false);
        c.push_clip(col_caps, ry, pr.x + pr.w - 20 - col_caps, ROW_H);
        c.text(col_caps,  ry + 4, caps_s,  theme.accent, false);
        c.pop_clip();
    }
    ui::draw_scrollbar(c, Rect{pr.x + pr.w - 12, list_y, 8, pr.h - 64}, proc_count_, vis_p, proc_scroll_);

    // Window List Panel
    Rect wr = win_panel_rect();
    ui::draw_panel(c, wr);
    ui::draw_label(c, wr.x + 12, wr.y + 10, "Fenster", false, true);
    bool can_close_win = (sel_win_idx_ >= 0 && static_cast<size_t>(sel_win_idx_) < win_count_);
    ui::draw_button(c, close_win_btn_rect(wr), "Schliessen", ButtonKind::SECONDARY, can_close_win);
    ui::draw_separator(c, wr.x + 8, wr.y + 34, wr.w - 16);

    int wlist_y = wr.y + 38;
    size_t vis_w = (wr.h > 42) ? static_cast<size_t>((wr.h - 42) / ROW_H) : 1;
    if (win_scroll_ > win_count_) win_scroll_ = 0;

    for (size_t i = 0; i < vis_w && (win_scroll_ + i) < win_count_; ++i) {
        size_t idx = win_scroll_ + i;
        const WinListEntry& we = wins_[idx];
        int ry = wlist_y + static_cast<int>(i) * ROW_H;
        Rect rr{wr.x + 6, ry, wr.w - 22, ROW_H};
        bool sel = (static_cast<int>(idx) == sel_win_idx_);

        char left[96];
        size_t lp = util::str_copy(left, sizeof(left), "#");
        lp = util::str_append_uint(left, lp, sizeof(left), we.id);
        lp = util::str_append(left, lp, sizeof(left), "  ");
        lp = util::str_append(left, lp, sizeof(left), we.title);
        lp = util::str_append(left, lp, sizeof(left), "  (pid ");
        lp = util::str_append_uint(left, lp, sizeof(left), we.owner_pid);
        util::str_append_char(left, lp, sizeof(left), ')');

        const char* right = we.focused ? "Fokus" : (we.minimized ? "Minimiert" : we.app_id);
        ui::draw_list_row(c, rr, left, right, sel, we.owner_pid == 0 ? theme.accent : COLOR_STATUS_OK);
    }
    ui::draw_scrollbar(c, Rect{wr.x + wr.w - 12, wlist_y, 8, wr.h - 42}, win_count_, vis_w, win_scroll_);
}

void MonitorApp::on_mouse(const MouseEvent& ev) {
    Rect pr = proc_panel_rect();
    Rect wr = win_panel_rect();

    if (ev.kind == MouseKind::WHEEL) {
        if (ui::rect_contains(pr, ev.x, ev.y)) {
            size_t vis_p = (pr.h > 64) ? static_cast<size_t>((pr.h - 64) / ROW_H) : 1;
            if (ev.wheel > 0 && proc_scroll_ > 0) --proc_scroll_;
            else if (ev.wheel < 0 && proc_count_ > vis_p && proc_scroll_ + vis_p < proc_count_) ++proc_scroll_;
            if (win_) win_->invalidate();
        } else if (ui::rect_contains(wr, ev.x, ev.y)) {
            size_t vis_w = (wr.h > 42) ? static_cast<size_t>((wr.h - 42) / ROW_H) : 1;
            if (ev.wheel > 0 && win_scroll_ > 0) --win_scroll_;
            else if (ev.wheel < 0 && win_count_ > vis_w && win_scroll_ + vis_w < win_count_) ++win_scroll_;
            if (win_) win_->invalidate();
        }
        return;
    }

    if (ev.kind != MouseKind::DOWN || !(ev.button & ui::MOUSE_LEFT)) {
        return;
    }

    if (ui::rect_contains(kill_btn_rect(pr), ev.x, ev.y)) {
        if (sel_proc_idx_ >= 0 && static_cast<size_t>(sel_proc_idx_) < proc_count_ &&
            procs_[sel_proc_idx_].pid != 0) {
            int64_t rc = proc::kill(procs_[sel_proc_idx_].pid);
            if (rc < 0) {
                Wm::notify(NotifyLevel::ERROR, Vfs::strerror(static_cast<int>(rc)));
            } else {
                Wm::notify(NotifyLevel::INFO, "Prozess beendet");
            }
            refresh_lists();
            if (win_) win_->invalidate();
        }
        return;
    }

    if (ui::rect_contains(close_win_btn_rect(wr), ev.x, ev.y)) {
        if (sel_win_idx_ >= 0 && static_cast<size_t>(sel_win_idx_) < win_count_) {
            Wm::close_window(wins_[sel_win_idx_].id);
            refresh_lists();
            if (win_) win_->invalidate();
        }
        return;
    }

    if (ui::rect_contains(pr, ev.x, ev.y) && ev.y >= pr.y + 60) {
        size_t row = static_cast<size_t>((ev.y - (pr.y + 60)) / ROW_H);
        size_t idx = proc_scroll_ + row;
        if (idx < proc_count_) {
            sel_proc_idx_ = static_cast<int>(idx);
            if (win_) win_->invalidate();
        }
        return;
    }

    if (ui::rect_contains(wr, ev.x, ev.y) && ev.y >= wr.y + 38) {
        size_t row = static_cast<size_t>((ev.y - (wr.y + 38)) / ROW_H);
        size_t idx = win_scroll_ + row;
        if (idx < win_count_) {
            sel_win_idx_ = static_cast<int>(idx);
            if (win_) win_->invalidate();
        }
    }
}

void MonitorApp::on_resize(int, int) {
    if (win_) {
        win_->invalidate();
    }
}

} // namespace

App* create_monitor_app() {
    return new MonitorApp();
}

} // namespace ttos::apps
