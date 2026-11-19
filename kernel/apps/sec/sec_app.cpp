#include "apps/app_factories.hpp"
#include "apps/common/util.hpp"
#include "fs/vfs.hpp"
#include "gui/ui.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "proc/proc.hpp"
#include "ttos/abi/caps.h"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/proc.h"
#include "ttos/abi/types.h"

namespace ttos::apps {

namespace {

using ttos::drivers::KeyEvent;
using ttos::drivers::KeySpecial;
using ttos::fs::Vfs;
using ttos::fs::VfsStat;
using ttos::gui::COLOR_STATUS_OK;
using ttos::gui::COLOR_STATUS_STEALTH;
using ttos::gui::COLOR_STATUS_WARN;
using ttos::gui::NotifyLevel;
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
using ttos::ui::ROW_H;
using ttos::ui::Window;

const char* const TAB_LABELS[4] = {
    "Sandbox",
    "Hash",
    "Hex",
    "Firewall",
};

constexpr size_t HEX_LINE_BUF = 96;

class SecApp final : public App {
public:
    SecApp();
    ~SecApp() override;

    void on_create(Window& win) override;
    void paint(Canvas& c) override;
    void on_mouse(const MouseEvent& ev) override;
    void on_key(const KeyEvent& ev) override;
    void on_tick(uint64_t now_ms) override;
    void on_resize(int content_w, int content_h) override;
    void on_open_path(const char* abs_path) override;

private:
    Window*          win_;
    int              active_tab_;

    // Sandbox tab
    ttos_proc_info_t procs_[32];
    size_t           proc_count_;
    int              sel_proc_idx_;
    uint64_t         last_refresh_ms_;

    // Hash tab
    bool             hash_file_mode_;
    LineEdit         hash_input_;
    bool             hash_valid_;
    char             hash_hex_[65];
    char             hash_err_[96];
    size_t           hash_bytes_;

    // Hex tab
    LineEdit         hex_path_;
    uint8_t*         hex_buf_;
    size_t           hex_len_;
    size_t           hex_scroll_;
    char             hex_err_[96];
    bool             dragging_hex_scroll_;

    Rect             tabs_rect() const;
    Rect             body_rect() const;

    // Sandbox helpers
    void             refresh_procs();
    Rect             sb_proc_list_rect(const Rect& b) const;
    Rect             sb_cap_panel_rect(const Rect& b) const;
    Rect             sb_revoke_btn_rect(const Rect& p, size_t vis_row) const;

    // Hash helpers
    Rect             hash_mode_text_rect(const Rect& b) const;
    Rect             hash_mode_file_rect(const Rect& b) const;
    Rect             hash_edit_rect(const Rect& b) const;
    Rect             hash_go_rect(const Rect& b) const;
    void             compute_hash();

    // Hex helpers
    Rect             hex_edit_rect(const Rect& b) const;
    Rect             hex_load_rect(const Rect& b) const;
    Rect             hex_view_rect(const Rect& b) const;
    size_t           hex_visible_rows(const Rect& hv) const;
    size_t           hex_total_rows() const;
    void             load_hex_file(const char* path);

    void             paint_sandbox(Canvas& c, const Rect& b);
    void             paint_hash(Canvas& c, const Rect& b);
    void             paint_hex(Canvas& c, const Rect& b);
    void             paint_firewall(Canvas& c, const Rect& b);
};

SecApp::SecApp()
    : win_(nullptr),
      active_tab_(0),
      proc_count_(0),
      sel_proc_idx_(0),
      last_refresh_ms_(0),
      hash_file_mode_(false),
      hash_valid_(false),
      hash_bytes_(0),
      hex_buf_(static_cast<uint8_t*>(kmalloc(Vfs::FILE_MAX))),
      hex_len_(0),
      hex_scroll_(0),
      dragging_hex_scroll_(false) {
    util::mem_zero(procs_, sizeof(procs_));
    hash_hex_[0] = '\0';
    hash_err_[0] = '\0';
    hex_err_[0] = '\0';
    hash_input_.set_text("abc");
    hex_path_.set_text("/bin/hello.elf");
}

SecApp::~SecApp() {
    if (hex_buf_) {
        util::secure_zero(hex_buf_, Vfs::FILE_MAX);
        kfree(hex_buf_);
        hex_buf_ = nullptr;
    }
}

Rect SecApp::tabs_rect() const {
    int w = win_ ? win_->content_width() : 780;
    return Rect{PAD, PAD, w - PAD * 2, 28};
}

Rect SecApp::body_rect() const {
    int w = win_ ? win_->content_width() : 780;
    int h = win_ ? win_->content_height() : 500;
    return Rect{PAD, PAD + 36, w - PAD * 2, h - PAD * 2 - 36};
}

Rect SecApp::sb_proc_list_rect(const Rect& b) const { return Rect{b.x, b.y, 230, b.h}; }
Rect SecApp::sb_cap_panel_rect(const Rect& b) const { return Rect{b.x + 240, b.y, b.w - 240, b.h}; }
Rect SecApp::sb_revoke_btn_rect(const Rect& p, size_t vis_row) const {
    int ry = p.y + 42 + static_cast<int>(vis_row) * 34;
    return Rect{p.x + p.w - 114, ry + 3, 100, 22};
}

Rect SecApp::hash_mode_text_rect(const Rect& b) const { return Rect{b.x + 14, b.y + 44, 100, 26}; }
Rect SecApp::hash_mode_file_rect(const Rect& b) const { return Rect{b.x + 122, b.y + 44, 100, 26}; }
Rect SecApp::hash_edit_rect(const Rect& b) const      { return Rect{b.x + 14, b.y + 82, b.w - 168, 28}; }
Rect SecApp::hash_go_rect(const Rect& b) const        { return Rect{b.x + b.w - 144, b.y + 82, 130, 28}; }

Rect SecApp::hex_edit_rect(const Rect& b) const { return Rect{b.x, b.y, b.w - 104, 26}; }
Rect SecApp::hex_load_rect(const Rect& b) const { return Rect{b.x + b.w - 96, b.y, 96, 26}; }
Rect SecApp::hex_view_rect(const Rect& b) const { return Rect{b.x, b.y + 34, b.w, b.h - 34}; }

size_t SecApp::hex_visible_rows(const Rect& hv) const {
    int avail = hv.h - 38;
    if (avail <= LINE_H) return 1;
    return static_cast<size_t>(avail / (LINE_H + 2));
}

size_t SecApp::hex_total_rows() const {
    return (hex_len_ + 15) / 16;
}

void SecApp::refresh_procs() {
    uint32_t prev_pid = (sel_proc_idx_ >= 0 && static_cast<size_t>(sel_proc_idx_) < proc_count_)
        ? procs_[sel_proc_idx_].pid
        : 0;
    proc_count_ = proc::list(procs_, 32);
    sel_proc_idx_ = 0;
    for (size_t i = 0; i < proc_count_; ++i) {
        if (procs_[i].pid == prev_pid) {
            sel_proc_idx_ = static_cast<int>(i);
            break;
        }
    }
}

void SecApp::compute_hash() {
    hash_valid_ = false;
    hash_err_[0] = '\0';
    uint8_t digest[32]{};

    if (!hash_file_mode_) {
        const char* txt = hash_input_.text();
        size_t len = util::str_len(txt);
        ttcrypto_sha256(reinterpret_cast<const uint8_t*>(txt), len, digest);
        util::bytes_to_hex(digest, 32, hash_hex_, sizeof(hash_hex_), false);
        hash_bytes_ = len;
        hash_valid_ = true;
    } else {
        char norm[Vfs::PATH_MAX];
        int rc = Vfs::normalize("/home", hash_input_.text(), norm, sizeof(norm));
        if (rc != TTOS_OK) {
            util::str_copy(hash_err_, sizeof(hash_err_), Vfs::strerror(rc));
            if (win_) win_->invalidate();
            return;
        }
        char* buf = static_cast<char*>(kmalloc(Vfs::FILE_MAX));
        if (!buf) {
            util::str_copy(hash_err_, sizeof(hash_err_), "Kein Speicher");
            if (win_) win_->invalidate();
            return;
        }
        int64_t n = Vfs::read_all(norm, buf, Vfs::FILE_MAX);
        if (n < 0) {
            kfree(buf);
            util::str_copy(hash_err_, sizeof(hash_err_), Vfs::strerror(static_cast<int>(n)));
            if (win_) win_->invalidate();
            return;
        }
        ttcrypto_sha256(reinterpret_cast<const uint8_t*>(buf), static_cast<size_t>(n), digest);
        kfree(buf);
        util::bytes_to_hex(digest, 32, hash_hex_, sizeof(hash_hex_), false);
        hash_bytes_ = static_cast<size_t>(n);
        hash_valid_ = true;
    }

    if (win_) {
        win_->invalidate();
    }
}

void SecApp::load_hex_file(const char* path) {
    hex_len_ = 0;
    hex_scroll_ = 0;
    hex_err_[0] = '\0';
    if (!hex_buf_) {
        util::str_copy(hex_err_, sizeof(hex_err_), "Kein Hex-Puffer");
        return;
    }
    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize("/home", path, norm, sizeof(norm));
    if (rc != TTOS_OK) {
        util::str_copy(hex_err_, sizeof(hex_err_), Vfs::strerror(rc));
        if (win_) win_->invalidate();
        return;
    }
    VfsStat st{};
    rc = Vfs::stat(norm, &st);
    if (rc != TTOS_OK) {
        util::str_copy(hex_err_, sizeof(hex_err_), Vfs::strerror(rc));
        if (win_) win_->invalidate();
        return;
    }
    if (st.file_type == fs::VFS_TYPE_DIR) {
        util::str_copy(hex_err_, sizeof(hex_err_), "Pfad ist ein Verzeichnis");
        if (win_) win_->invalidate();
        return;
    }
    if (st.size_bytes > Vfs::FILE_MAX) {
        util::str_copy(hex_err_, sizeof(hex_err_), "Datei > 48 KiB");
        if (win_) win_->invalidate();
        return;
    }
    int64_t n = Vfs::read_all(norm, reinterpret_cast<char*>(hex_buf_), Vfs::FILE_MAX);
    if (n < 0) {
        util::str_copy(hex_err_, sizeof(hex_err_), Vfs::strerror(static_cast<int>(n)));
        if (win_) win_->invalidate();
        return;
    }
    hex_len_ = static_cast<size_t>(n);
    hex_path_.set_text(norm);
    if (win_) {
        win_->invalidate();
    }
}

void SecApp::on_create(Window& win) {
    win_ = &win;
    refresh_procs();
    compute_hash();
    load_hex_file("/bin/hello.elf");
    win_->invalidate();
}

void SecApp::on_open_path(const char* abs_path) {
    if (abs_path && abs_path[0] != '\0') {
        active_tab_ = 2;
        load_hex_file(abs_path);
    }
}

void SecApp::paint(Canvas& c) {
    const ThemePalette& theme = c.theme();
    c.fill_rect(0, 0, c.width(), c.height(), theme.win_bg);

    ui::draw_tabs(c, tabs_rect(), TAB_LABELS, 4, active_tab_);
    Rect b = body_rect();

    switch (active_tab_) {
        case 0: paint_sandbox(c, b); break;
        case 1: paint_hash(c, b); break;
        case 2: paint_hex(c, b); break;
        case 3: paint_firewall(c, b); break;
        default: break;
    }
}

void SecApp::paint_sandbox(Canvas& c, const Rect& b) {
    Rect pl = sb_proc_list_rect(b);
    Rect cp = sb_cap_panel_rect(b);
    ui::draw_panel(c, pl);
    ui::draw_panel(c, cp);

    ui::draw_label(c, pl.x + 12, pl.y + 10, "Prozesse", false, true);
    ui::draw_separator(c, pl.x + 6, pl.y + 32, pl.w - 12);

    size_t max_rows = (pl.h > 44) ? static_cast<size_t>((pl.h - 44) / ROW_H) : 1;
    for (size_t i = 0; i < proc_count_ && i < max_rows; ++i) {
        Rect r{pl.x + 6, pl.y + 38 + static_cast<int>(i) * ROW_H, pl.w - 12, ROW_H};
        char left[48];
        size_t lp = util::str_append_uint(left, 0, sizeof(left), procs_[i].pid);
        lp = util::str_append(left, lp, sizeof(left), " ");
        util::str_append(left, lp, sizeof(left), procs_[i].name);

        const char* st_str = (procs_[i].state == TTOS_PS_RUNNABLE)
            ? "RUN" : (procs_[i].state == TTOS_PS_SLEEPING ? "SLP" : "ZMB");
        ui::draw_list_row(c, r, left, st_str, static_cast<int>(i) == sel_proc_idx_, 0);
    }

    if (sel_proc_idx_ < 0 || static_cast<size_t>(sel_proc_idx_) >= proc_count_) {
        ui::draw_label(c, cp.x + 14, cp.y + 14, "Kein Prozess ausgewaehlt.", true, false);
        return;
    }

    const ttos_proc_info_t& proc = procs_[sel_proc_idx_];
    char hdr[80];
    size_t hp = util::str_copy(hdr, sizeof(hdr), "Capabilities: ");
    hp = util::str_append(hdr, hp, sizeof(hdr), proc.name);
    hp = util::str_append(hdr, hp, sizeof(hdr), " (PID ");
    hp = util::str_append_uint(hdr, hp, sizeof(hdr), proc.pid);
    util::str_append_char(hdr, hp, sizeof(hdr), ')');
    ui::draw_label(c, cp.x + 14, cp.y + 10, hdr, false, true);
    ui::draw_separator(c, cp.x + 6, cp.y + 32, cp.w - 12);

    if (proc.pid == 0) {
        ui::draw_label(c, cp.x + 14, cp.y + 46, "PID 0 (Kernel): Ring 0, voller Systemzugriff.", true, false);
        return;
    }

    uint64_t decl = ttsb_declared(proc.pid);
    uint64_t gran = ttsb_granted(proc.pid);

    size_t vis_row = 0;
    for (unsigned bit = 0; bit < 9; ++bit) {
        uint64_t cap = 1ULL << bit;
        if (!(decl & cap) && !(gran & cap)) {
            continue;
        }
        int ry = cp.y + 42 + static_cast<int>(vis_row) * 34;
        if (ry + 30 > cp.y + cp.h) {
            break;
        }

        uint8_t kw[24]{};
        size_t kwlen = ttsb_cap_keyword(cap, kw, sizeof(kw) - 1);
        kw[kwlen] = '\0';

        uint8_t desc[64]{};
        size_t dlen = ttsb_cap_describe(cap, desc, sizeof(desc) - 1);
        desc[dlen] = '\0';

        bool is_granted = (gran & cap) != 0;
        ui::draw_badge(c, cp.x + 14, ry + 4, reinterpret_cast<const char*>(kw),
                       is_granted ? COLOR_STATUS_OK : COLOR_STATUS_WARN);
        ui::draw_label(c, cp.x + 108, ry + 6, reinterpret_cast<const char*>(desc), true, false);

        if (is_granted) {
            ui::draw_button(c, sb_revoke_btn_rect(cp, vis_row), "Widerrufen", ButtonKind::DANGER, true);
        }
        ++vis_row;
    }

    if (vis_row == 0) {
        ui::draw_label(c, cp.x + 14, cp.y + 46, "Keine Capabilities deklariert.", true, false);
    }
}

void SecApp::paint_hash(Canvas& c, const Rect& b) {
    const ThemePalette& theme = c.theme();
    ui::draw_panel(c, b);

    ui::draw_label(c, b.x + 14, b.y + 14, "SHA-256 Hash-Rechner (ttcrypto_sha256)", false, true);
    ui::draw_button(c, hash_mode_text_rect(b), "Text",
                    hash_file_mode_ ? ButtonKind::SECONDARY : ButtonKind::PRIMARY, true);
    ui::draw_button(c, hash_mode_file_rect(b), "Datei",
                    hash_file_mode_ ? ButtonKind::PRIMARY : ButtonKind::SECONDARY, true);

    bool focused = win_ ? win_->focused() : true;
    ui::draw_line_edit(c, hash_edit_rect(b), hash_input_, focused,
                       hash_file_mode_ ? "/bin/hello.elf" : "Eingabetext...", false);
    ui::draw_button(c, hash_go_rect(b), "SHA-256", ButtonKind::PRIMARY, true);

    Rect res{b.x + 14, b.y + 126, b.w - 28, 120};
    c.fill_round_rect(res.x, res.y, res.w, res.h, 8, theme.win_bg);
    c.stroke_round_rect(res.x, res.y, res.w, res.h, 8, 1, theme.surface_border);

    if (hash_err_[0] != '\0') {
        ui::draw_label(c, res.x + 14, res.y + 18, hash_err_, false, true);
    } else if (hash_valid_) {
        char info[64];
        size_t ip = util::str_copy(info, sizeof(info), "Digest (");
        ip = util::str_append_uint(info, ip, sizeof(info), hash_bytes_);
        util::str_append(info, ip, sizeof(info), " Bytes):");
        ui::draw_label(c, res.x + 14, res.y + 16, info, true, true);
        c.text(res.x + 14, res.y + 46, hash_hex_, theme.accent, true);
    }
    ui::draw_label(c, b.x + 14, b.y + 264, "Beispiel: SHA-256(\"abc\") = ba7816bf...15ad", true, false);
}

void SecApp::paint_hex(Canvas& c, const Rect& b) {
    const ThemePalette& theme = c.theme();
    bool focused = win_ ? win_->focused() : true;
    ui::draw_line_edit(c, hex_edit_rect(b), hex_path_, focused, "/bin/hello.elf", false);
    ui::draw_button(c, hex_load_rect(b), "Laden", ButtonKind::PRIMARY, true);

    Rect hv = hex_view_rect(b);
    ui::draw_panel(c, hv);

    if (hex_err_[0] != '\0') {
        ui::draw_label(c, hv.x + 14, hv.y + 14, hex_err_, false, true);
        return;
    }

    // Header + magic badge
    bool is_elf = (hex_len_ >= 4 && hex_buf_[0] == 0x7F && hex_buf_[1] == 'E' &&
                   hex_buf_[2] == 'L' && hex_buf_[3] == 'F');
    bool is_ttfs = (hex_len_ >= 4 && hex_buf_[0] == 'T' && hex_buf_[1] == 'T' &&
                    hex_buf_[2] == 'F' && hex_buf_[3] == 'S');

    char info[64];
    size_t ip = util::str_copy(info, sizeof(info), "Nur lesend | ");
    ip = util::str_append_uint(info, ip, sizeof(info), hex_len_);
    util::str_append(info, ip, sizeof(info), " Bytes (max 48 KiB)");
    ui::draw_label(c, hv.x + 12, hv.y + 8, info, true, false);
    if (is_elf) {
        ui::draw_badge(c, hv.x + hv.w - 94, hv.y + 5, "ELF64", COLOR_STATUS_OK);
    } else if (is_ttfs) {
        ui::draw_badge(c, hv.x + hv.w - 94, hv.y + 5, "TTFS", COLOR_STATUS_WARN);
    }

    size_t total = hex_total_rows();
    size_t vis = hex_visible_rows(hv);
    if (hex_scroll_ > total) hex_scroll_ = 0;

    c.push_clip(hv.x + 4, hv.y + 30, hv.w - 18, hv.h - 34);

    const char* hex_digits = "0123456789ABCDEF";
    for (size_t r = 0; r < vis && (hex_scroll_ + r) < total; ++r) {
        size_t off = (hex_scroll_ + r) * 16;
        int y = hv.y + 34 + static_cast<int>(r) * (LINE_H + 2);

        char line[HEX_LINE_BUF];
        uint32_t colors[HEX_LINE_BUF];
        for (size_t k = 0; k < HEX_LINE_BUF; ++k) {
            line[k] = ' ';
            colors[k] = theme.text_primary;
        }

        // Offset (8 hex chars + ": ")
        for (int d = 7; d >= 0; --d) {
            line[7 - d] = hex_digits[(off >> (d * 4)) & 0x0FU];
            colors[7 - d] = theme.text_secondary;
        }
        line[8] = ':';
        colors[8] = theme.text_secondary;

        // Hex bytes (16 bytes starting at pos 10)
        // 8 bytes * 3 chars = 24, + 1 extra space = 25 -> second 8 bytes start at 35
        size_t ascii_start = 60;
        line[ascii_start - 1] = '|';
        colors[ascii_start - 1] = theme.text_secondary;

        for (size_t b_i = 0; b_i < 16; ++b_i) {
            size_t idx = off + b_i;
            size_t hpos = 10 + b_i * 3 + (b_i >= 8 ? 1 : 0);
            if (idx < hex_len_) {
                uint8_t v = hex_buf_[idx];
                line[hpos]     = hex_digits[(v >> 4) & 0x0FU];
                line[hpos + 1] = hex_digits[v & 0x0FU];
                char ac = (v >= 0x20 && v <= 0x7E) ? static_cast<char>(v) : '.';
                line[ascii_start + b_i] = ac;

                uint32_t byte_col = theme.text_primary;
                if (is_elf && idx < 4) {
                    byte_col = COLOR_STATUS_OK;
                } else if (is_ttfs && idx < 8) {
                    byte_col = COLOR_STATUS_WARN;
                } else if (v == 0) {
                    byte_col = theme.text_secondary;
                }
                colors[hpos] = byte_col;
                colors[hpos + 1] = byte_col;
                colors[ascii_start + b_i] = byte_col;
            }
        }
        line[ascii_start + 16] = '|';
        colors[ascii_start + 16] = theme.text_secondary;
        size_t line_len = ascii_start + 17;

        c.text_colored(hv.x + 12, y, line, line_len, colors);
    }

    c.pop_clip();

    Rect sb{hv.x + hv.w - 12, hv.y + 30, 8, hv.h - 34};
    ui::draw_scrollbar(c, sb, total, vis, hex_scroll_);
}

void SecApp::paint_firewall(Canvas& c, const Rect& b) {
    ui::draw_panel(c, b);
    ui::draw_label(c, b.x + 18, b.y + 18, "Firewall & Netzwerk-Schutz", false, true);
    ui::draw_badge(c, b.x + b.w - 126, b.y + 14, "Phase 6", COLOR_STATUS_STEALTH);
    ui::draw_separator(c, b.x + 14, b.y + 46, b.w - 28);

    ui::draw_label(c, b.x + 18, b.y + 64, "Netzwerk-Stack folgt in Phase 6", false, true);
    ui::draw_label(c, b.x + 18, b.y + 92,
                   "In M5a sind alle Netzwerk-Capabilities (net) fuer Ring 3 blockiert.", true, false);

    ui::draw_label(c, b.x + 18, b.y + 136, "Default-Deny Eingehend:", true, false);
    ui::draw_toggle(c, Rect{b.x + 220, b.y + 132, 44, 24}, false);

    ui::draw_button(c, Rect{b.x + 18, b.y + 174, 150, 28}, "Regel hinzufuegen", ButtonKind::SECONDARY, false);
    ui::draw_button(c, Rect{b.x + 178, b.y + 174, 150, 28}, "Kill-Switch", ButtonKind::DANGER, false);
}

void SecApp::on_mouse(const MouseEvent& ev) {
    Rect b = body_rect();

    if (active_tab_ == 2 && hex_err_[0] == '\0') {
        Rect hv = hex_view_rect(b);
        size_t vis = hex_visible_rows(hv);
        size_t total = hex_total_rows();
        if (ev.kind == MouseKind::WHEEL && ui::rect_contains(hv, ev.x, ev.y)) {
            if (ev.wheel > 0) {
                hex_scroll_ = (hex_scroll_ >= 3) ? (hex_scroll_ - 3) : 0;
            } else if (ev.wheel < 0 && total > vis) {
                hex_scroll_ = (hex_scroll_ + 3 <= total - vis) ? (hex_scroll_ + 3) : (total - vis);
            }
            if (win_) win_->invalidate();
            return;
        }
        Rect sb{hv.x + hv.w - 14, hv.y + 30, 12, hv.h - 34};
        if (ev.kind == MouseKind::UP && (ev.button & ui::MOUSE_LEFT)) {
            dragging_hex_scroll_ = false;
        }
        if ((ev.kind == MouseKind::DOWN && (ev.button & ui::MOUSE_LEFT) && ui::rect_contains(sb, ev.x, ev.y)) ||
            (ev.kind == MouseKind::MOVE && dragging_hex_scroll_)) {
            dragging_hex_scroll_ = true;
            hex_scroll_ = ui::scrollbar_first_for(sb, total, vis, ev.y);
            if (win_) win_->invalidate();
            return;
        }
    }

    if (ev.kind != MouseKind::DOWN || !(ev.button & ui::MOUSE_LEFT)) {
        return;
    }

    int hit_tab = ui::tabs_hit(tabs_rect(), 4, ev.x, ev.y);
    if (hit_tab >= 0 && hit_tab < 4) {
        active_tab_ = hit_tab;
        if (active_tab_ == 0) {
            refresh_procs();
        }
        if (win_) win_->invalidate();
        return;
    }

    if (active_tab_ == 0) {
        Rect pl = sb_proc_list_rect(b);
        if (ui::rect_contains(pl, ev.x, ev.y) && ev.y >= pl.y + 38) {
            size_t row = static_cast<size_t>((ev.y - (pl.y + 38)) / ROW_H);
            if (row < proc_count_) {
                sel_proc_idx_ = static_cast<int>(row);
                if (win_) win_->invalidate();
            }
            return;
        }
        if (sel_proc_idx_ >= 0 && static_cast<size_t>(sel_proc_idx_) < proc_count_ && procs_[sel_proc_idx_].pid != 0) {
            Rect cp = sb_cap_panel_rect(b);
            uint32_t pid = procs_[sel_proc_idx_].pid;
            uint64_t decl = ttsb_declared(pid);
            uint64_t gran = ttsb_granted(pid);
            size_t vis_row = 0;
            for (unsigned bit = 0; bit < 9; ++bit) {
                uint64_t cap = 1ULL << bit;
                if (!(decl & cap) && !(gran & cap)) continue;
                if ((gran & cap) && ui::rect_contains(sb_revoke_btn_rect(cp, vis_row), ev.x, ev.y)) {
                    ttsb_resolve(pid, cap, false);
                    refresh_procs();
                    Wm::notify(NotifyLevel::INFO, "Capability widerrufen");
                    if (win_) win_->invalidate();
                    return;
                }
                ++vis_row;
            }
        }
    } else if (active_tab_ == 1) {
        if (ui::rect_contains(hash_mode_text_rect(b), ev.x, ev.y)) {
            hash_file_mode_ = false;
            compute_hash();
        } else if (ui::rect_contains(hash_mode_file_rect(b), ev.x, ev.y)) {
            hash_file_mode_ = true;
            if (util::str_eq(hash_input_.text(), "abc")) {
                hash_input_.set_text("/bin/hello.elf");
            }
            compute_hash();
        } else if (ui::rect_contains(hash_edit_rect(b), ev.x, ev.y)) {
            ui::line_edit_click(hash_input_, hash_edit_rect(b), ev.x);
            if (win_) win_->invalidate();
        } else if (ui::rect_contains(hash_go_rect(b), ev.x, ev.y)) {
            compute_hash();
        }
    } else if (active_tab_ == 2) {
        if (ui::rect_contains(hex_edit_rect(b), ev.x, ev.y)) {
            ui::line_edit_click(hex_path_, hex_edit_rect(b), ev.x);
            if (win_) win_->invalidate();
        } else if (ui::rect_contains(hex_load_rect(b), ev.x, ev.y)) {
            load_hex_file(hex_path_.text());
        }
    }
}

void SecApp::on_key(const KeyEvent& ev) {
    if (!ev.pressed) {
        return;
    }
    if (active_tab_ == 1) {
        if (ev.special == KeySpecial::ENTER) {
            compute_hash();
        } else if (hash_input_.handle_key(ev)) {
            if (!hash_file_mode_) {
                compute_hash();
            } else if (win_) {
                win_->invalidate();
            }
        }
    } else if (active_tab_ == 2) {
        Rect hv = hex_view_rect(body_rect());
        size_t vis = hex_visible_rows(hv);
        size_t total = hex_total_rows();
        size_t max_sc = (total > vis) ? (total - vis) : 0;

        if (ev.special == KeySpecial::ENTER) {
            load_hex_file(hex_path_.text());
        } else if (ev.special == KeySpecial::UP) {
            if (hex_scroll_ > 0) --hex_scroll_;
            if (win_) win_->invalidate();
        } else if (ev.special == KeySpecial::DOWN) {
            if (hex_scroll_ < max_sc) ++hex_scroll_;
            if (win_) win_->invalidate();
        } else if (ev.special == KeySpecial::PAGE_UP) {
            hex_scroll_ = (hex_scroll_ > vis) ? (hex_scroll_ - vis) : 0;
            if (win_) win_->invalidate();
        } else if (ev.special == KeySpecial::PAGE_DOWN) {
            hex_scroll_ = (hex_scroll_ + vis <= max_sc) ? (hex_scroll_ + vis) : max_sc;
            if (win_) win_->invalidate();
        } else if (hex_path_.handle_key(ev) && win_) {
            win_->invalidate();
        }
    }
}

void SecApp::on_tick(uint64_t now_ms) {
    if (active_tab_ == 0 && (now_ms - last_refresh_ms_ >= 500ULL)) {
        last_refresh_ms_ = now_ms;
        refresh_procs();
        if (win_) win_->invalidate();
    }
}

void SecApp::on_resize(int, int) {
    if (win_) {
        win_->invalidate();
    }
}

} // namespace

App* create_sec_app() {
    return new SecApp();
}

} // namespace ttos::apps
