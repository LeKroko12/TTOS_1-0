#include "apps/app_factories.hpp"
#include "apps/common/util.hpp"
#include "drivers/framebuffer.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/timer.hpp"
#include "fs/vfs.hpp"
#include "gui/ui.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "mm/pmm.hpp"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/net.h"
#include "ttos/abi/types.h"

namespace ttos::apps {

namespace {

using ttos::drivers::Framebuffer;
using ttos::drivers::KeyEvent;
using ttos::drivers::KeyLayout;
using ttos::drivers::KeySpecial;
using ttos::drivers::Keyboard;
using ttos::drivers::Timer;
using ttos::fs::TtfsStats;
using ttos::fs::Vfs;
using ttos::gui::COLOR_STATUS_OK;
using ttos::gui::COLOR_STATUS_STEALTH;
using ttos::gui::COLOR_STATUS_WARN;
using ttos::gui::NotifyLevel;
using ttos::gui::ThemePalette;
using ttos::gui::Wm;
using ttos::mm::Heap;
using ttos::mm::Pmm;
using ttos::ui::App;
using ttos::ui::ButtonKind;
using ttos::ui::Canvas;
using ttos::ui::LineEdit;
using ttos::ui::MouseEvent;
using ttos::ui::MouseKind;
using ttos::ui::PAD;
using ttos::ui::Rect;
using ttos::ui::Window;

const char* const TAB_LABELS[5] = {
    "Darstellung",
    "Tastatur",
    "TTFS",
    "Netzwerk",
    "Ueber",
};

void wipe_line_edit(LineEdit& ed) {
    ed.clear();
    volatile uint8_t* raw = static_cast<volatile uint8_t*>(static_cast<void*>(&ed));
    for (size_t i = 0; i < sizeof(LineEdit); ++i) {
        raw[i] = 0;
    }
    ed.clear();
}

class SettingsApp final : public App {
public:
    SettingsApp();
    ~SettingsApp() override;

    void on_create(Window& win) override;
    void paint(Canvas& c) override;
    void on_mouse(const MouseEvent& ev) override;
    void on_key(const KeyEvent& ev) override;
    void on_tick(uint64_t now_ms) override;
    void on_resize(int content_w, int content_h) override;

private:
    Window*  win_;
    int      active_tab_;
    int      pw_focus_; // 0=old, 1=new1, 2=new2
    LineEdit pw_old_;
    LineEdit pw_new1_;
    LineEdit pw_new2_;
    char     pw_status_[96];
    bool     pw_status_ok_;
    uint64_t last_uptime_sec_;

    Rect     tabs_rect() const;
    Rect     body_rect() const;

    // Tab 0: Appearance
    Rect     btn_light_rect(const Rect& b) const;
    Rect     btn_dark_rect(const Rect& b) const;
    Rect     toggle_dark_rect(const Rect& b) const;

    // Tab 1: Keyboard
    Rect     btn_de_rect(const Rect& b) const;
    Rect     btn_us_rect(const Rect& b) const;

    // Tab 2: TTFS
    Rect     btn_lock_rect(const Rect& b) const;
    Rect     pw_old_rect(const Rect& b) const;
    Rect     pw_new1_rect(const Rect& b) const;
    Rect     pw_new2_rect(const Rect& b) const;
    Rect     btn_pw_change_rect(const Rect& b) const;

    // Tab 3: Netzwerk
    Rect     ks_toggle_rect(const Rect& b) const;

    void     wipe_all_passwords();
    void     submit_password_change();

    void     paint_appearance(Canvas& c, const Rect& b);
    void     paint_keyboard(Canvas& c, const Rect& b);
    void     paint_ttfs(Canvas& c, const Rect& b);
    void     paint_network(Canvas& c, const Rect& b);
    void     paint_about(Canvas& c, const Rect& b);
};

SettingsApp::SettingsApp()
    : win_(nullptr),
      active_tab_(0),
      pw_focus_(0),
      pw_status_ok_(false),
      last_uptime_sec_(0) {
    pw_status_[0] = '\0';
}

SettingsApp::~SettingsApp() {
    wipe_all_passwords();
}

void SettingsApp::wipe_all_passwords() {
    wipe_line_edit(pw_old_);
    wipe_line_edit(pw_new1_);
    wipe_line_edit(pw_new2_);
}

Rect SettingsApp::tabs_rect() const {
    int w = win_ ? win_->content_width() : 640;
    return Rect{PAD, PAD, w - PAD * 2, 28};
}

Rect SettingsApp::body_rect() const {
    int w = win_ ? win_->content_width() : 640;
    int h = win_ ? win_->content_height() : 460;
    return Rect{PAD, PAD + 36, w - PAD * 2, h - PAD * 2 - 36};
}

Rect SettingsApp::btn_light_rect(const Rect& b) const  { return Rect{b.x + 18,  b.y + 84,  150, 30}; }
Rect SettingsApp::btn_dark_rect(const Rect& b) const   { return Rect{b.x + 180, b.y + 84,  150, 30}; }
Rect SettingsApp::toggle_dark_rect(const Rect& b) const { return Rect{b.x + 220, b.y + 136, 44, 24}; }

Rect SettingsApp::btn_de_rect(const Rect& b) const { return Rect{b.x + 18,  b.y + 84, 170, 30}; }
Rect SettingsApp::btn_us_rect(const Rect& b) const { return Rect{b.x + 200, b.y + 84, 170, 30}; }

Rect SettingsApp::btn_lock_rect(const Rect& b) const      { return Rect{b.x + b.w - 168, b.y + 16, 150, 28}; }
Rect SettingsApp::pw_old_rect(const Rect& b) const        { return Rect{b.x + 210, b.y + 168, b.w - 230, 26}; }
Rect SettingsApp::pw_new1_rect(const Rect& b) const       { return Rect{b.x + 210, b.y + 204, b.w - 230, 26}; }
Rect SettingsApp::pw_new2_rect(const Rect& b) const       { return Rect{b.x + 210, b.y + 240, b.w - 230, 26}; }
Rect SettingsApp::btn_pw_change_rect(const Rect& b) const { return Rect{b.x + 210, b.y + 278, 170, 28}; }
Rect SettingsApp::ks_toggle_rect(const Rect& b) const     { return Rect{b.x + 180, b.y + 292, 44, 24}; }

void SettingsApp::on_create(Window& win) {
    win_ = &win;
    last_uptime_sec_ = Timer::uptime_seconds();
    win_->invalidate();
}

void SettingsApp::submit_password_change() {
    TtfsStats fst = Vfs::stats();
    if (fst.stealth_mode) {
        util::str_copy(pw_status_, sizeof(pw_status_), "Im Stealth-Modus nicht moeglich.");
        pw_status_ok_ = false;
        wipe_all_passwords();
        if (win_) win_->invalidate();
        return;
    }
    if (!fst.unlocked) {
        util::str_copy(pw_status_, sizeof(pw_status_), "TTFS muss zuerst entsperrt werden.");
        pw_status_ok_ = false;
        wipe_all_passwords();
        if (win_) win_->invalidate();
        return;
    }

    char old_buf[LineEdit::CAPACITY + 1];
    char new1_buf[LineEdit::CAPACITY + 1];
    char new2_buf[LineEdit::CAPACITY + 1];
    util::str_copy(old_buf, sizeof(old_buf), pw_old_.text());
    util::str_copy(new1_buf, sizeof(new1_buf), pw_new1_.text());
    util::str_copy(new2_buf, sizeof(new2_buf), pw_new2_.text());

    // Clear UI password fields immediately before/after VFS call
    wipe_all_passwords();

    bool valid = true;
    if (new1_buf[0] == '\0') {
        util::str_copy(pw_status_, sizeof(pw_status_), "Neues Passwort darf nicht leer sein.");
        pw_status_ok_ = false;
        valid = false;
    } else if (!util::str_eq(new1_buf, new2_buf)) {
        util::str_copy(pw_status_, sizeof(pw_status_), "Neue Passwoerter stimmen nicht ueberein.");
        pw_status_ok_ = false;
        valid = false;
    }

    if (valid) {
        int rc = Vfs::change_password(old_buf, new1_buf);
        if (rc == TTOS_OK) {
            util::str_copy(pw_status_, sizeof(pw_status_), "Passwort erfolgreich geaendert.");
            pw_status_ok_ = true;
            Wm::notify(NotifyLevel::OK, "TTFS-Passwort geaendert");
        } else {
            util::str_copy(pw_status_, sizeof(pw_status_), Vfs::strerror(rc));
            pw_status_ok_ = false;
            Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
        }
    }

    util::secure_zero(old_buf, sizeof(old_buf));
    util::secure_zero(new1_buf, sizeof(new1_buf));
    util::secure_zero(new2_buf, sizeof(new2_buf));

    if (win_) {
        win_->invalidate();
    }
}

void SettingsApp::paint(Canvas& c) {
    const ThemePalette& theme = c.theme();
    c.fill_rect(0, 0, c.width(), c.height(), theme.win_bg);

    ui::draw_tabs(c, tabs_rect(), TAB_LABELS, 5, active_tab_);
    Rect b = body_rect();

    switch (active_tab_) {
        case 0: paint_appearance(c, b); break;
        case 1: paint_keyboard(c, b); break;
        case 2: paint_ttfs(c, b); break;
        case 3: paint_network(c, b); break;
        case 4: paint_about(c, b); break;
        default: break;
    }
}

void SettingsApp::paint_appearance(Canvas& c, const Rect& b) {
    ui::draw_panel(c, b);
    ui::draw_label(c, b.x + 18, b.y + 18, "Darstellung & Farbschema", false, true);
    ui::draw_separator(c, b.x + 14, b.y + 44, b.w - 28);

    bool dark = Wm::is_dark();
    ui::draw_label(c, b.x + 18, b.y + 58,
                   dark ? "Aktives Design: Clean Dark" : "Aktives Design: Clean Light", true, false);

    ui::draw_button(c, btn_light_rect(b), "Hell (Light)", dark ? ButtonKind::SECONDARY : ButtonKind::PRIMARY, true);
    ui::draw_button(c, btn_dark_rect(b),  "Dunkel (Dark)", dark ? ButtonKind::PRIMARY : ButtonKind::SECONDARY, true);

    ui::draw_label(c, b.x + 18, b.y + 140, "Dunkler Modus:", false, false);
    ui::draw_toggle(c, toggle_dark_rect(b), dark);

    ui::draw_label(c, b.x + 18, b.y + 188, "Tastenkuerzel: [F2] wechselt jederzeit zwischen Hell und Dunkel.", true, false);
}

void SettingsApp::paint_keyboard(Canvas& c, const Rect& b) {
    ui::draw_panel(c, b);
    ui::draw_label(c, b.x + 18, b.y + 18, "Tastaturlayout", false, true);
    ui::draw_separator(c, b.x + 14, b.y + 44, b.w - 28);

    bool is_de = (Keyboard::layout() == KeyLayout::DE_QWERTZ);
    char cur[64];
    size_t cp = util::str_copy(cur, sizeof(cur), "Aktives Layout: ");
    util::str_append(cur, cp, sizeof(cur), Keyboard::layout_name());
    ui::draw_label(c, b.x + 18, b.y + 58, cur, true, false);

    ui::draw_button(c, btn_de_rect(b), "DE (QWERTZ)", is_de ? ButtonKind::PRIMARY : ButtonKind::SECONDARY, true);
    ui::draw_button(c, btn_us_rect(b), "US (QWERTY)", !is_de ? ButtonKind::PRIMARY : ButtonKind::SECONDARY, true);

    ui::draw_label(c, b.x + 18, b.y + 142, "DE-Sonderzeichen via AltGr:", false, true);
    ui::draw_label(c, b.x + 18, b.y + 168, "AltGr+Q=@   AltGr+7={   AltGr+8=[   AltGr+9=]", true, false);
    ui::draw_label(c, b.x + 18, b.y + 190, "AltGr+0=}   AltGr+sz=\\  AltGr++=~   AltGr+<=|", true, false);
}

void SettingsApp::paint_ttfs(Canvas& c, const Rect& b) {
    ui::draw_panel(c, b);
    TtfsStats fst = Vfs::stats();

    ui::draw_label(c, b.x + 18, b.y + 18, "TTFS Verschluesselung (ChaCha20-Poly1305)", false, true);
    if (fst.stealth_mode) {
        ui::draw_button(c, btn_lock_rect(b), "Stealth RAM", ButtonKind::SECONDARY, false);
    } else if (fst.unlocked) {
        ui::draw_button(c, btn_lock_rect(b), "Sperren", ButtonKind::DANGER, true);
    } else {
        ui::draw_button(c, btn_lock_rect(b), "Entsperren", ButtonKind::PRIMARY, true);
    }
    ui::draw_separator(c, b.x + 14, b.y + 52, b.w - 28);

    const char* st_txt = fst.stealth_mode
        ? "Stealth (RAM-Only, ephemer)"
        : (fst.unlocked ? "Entsperrt (Persistent)" : "Gesperrt");
    ui::draw_badge(c, b.x + 18, b.y + 62, st_txt,
                   fst.stealth_mode ? COLOR_STATUS_STEALTH : (fst.unlocked ? COLOR_STATUS_OK : COLOR_STATUS_WARN));

    char sline[96];
    size_t sp = util::str_copy(sline, sizeof(sline), "Bloecke: ");
    sp = util::str_append_uint(sline, sp, sizeof(sline), fst.used_blocks);
    sp = util::str_append(sline, sp, sizeof(sline), "/");
    sp = util::str_append_uint(sline, sp, sizeof(sline), fst.total_blocks);
    sp = util::str_append(sline, sp, sizeof(sline), "  |  Inodes: ");
    sp = util::str_append_uint(sline, sp, sizeof(sline), fst.used_inodes);
    sp = util::str_append(sline, sp, sizeof(sline), "/");
    util::str_append_uint(sline, sp, sizeof(sline), fst.inode_count);
    ui::draw_label(c, b.x + 18, b.y + 92, sline, true, false);

    sp = util::str_copy(sline, sizeof(sline), "AEAD Reads: ");
    sp = util::str_append_uint(sline, sp, sizeof(sline), fst.verified_reads);
    sp = util::str_append(sline, sp, sizeof(sline), "  |  AEAD Writes: ");
    util::str_append_uint(sline, sp, sizeof(sline), fst.encrypted_writes);
    ui::draw_label(c, b.x + 18, b.y + 114, sline, true, false);

    ui::draw_separator(c, b.x + 14, b.y + 140, b.w - 28);
    ui::draw_label(c, b.x + 18, b.y + 146, "Passwort aendern (PBKDF2-HMAC-SHA256)", false, true);

    bool focused = win_ ? win_->focused() : true;
    ui::draw_label(c, b.x + 18, b.y + 173, "Altes Passwort:", true, false);
    ui::draw_line_edit(c, pw_old_rect(b), pw_old_, focused && pw_focus_ == 0, "Aktuelles Passwort", true);

    ui::draw_label(c, b.x + 18, b.y + 209, "Neues Passwort:", true, false);
    ui::draw_line_edit(c, pw_new1_rect(b), pw_new1_, focused && pw_focus_ == 1, "Neues Passwort", true);

    ui::draw_label(c, b.x + 18, b.y + 245, "Bestaetigen:", true, false);
    ui::draw_line_edit(c, pw_new2_rect(b), pw_new2_, focused && pw_focus_ == 2, "Wiederholen", true);

    bool can_pw = !fst.stealth_mode && fst.unlocked;
    ui::draw_button(c, btn_pw_change_rect(b), "Passwort aendern", ButtonKind::PRIMARY, can_pw);

    if (pw_status_[0] != '\0') {
        c.text(b.x + 18, b.y + 320, pw_status_,
               pw_status_ok_ ? COLOR_STATUS_OK : COLOR_STATUS_WARN, true);
    }
}

void SettingsApp::paint_about(Canvas& c, const Rect& b) {
    ui::draw_panel(c, b);
    ui::draw_label(c, b.x + 18, b.y + 18, "Ueber TTOS", false, true);
    ui::draw_separator(c, b.x + 14, b.y + 44, b.w - 28);

    TtfsStats fst = Vfs::stats();
    char val[96], b1[24], b2[24];

    int y = b.y + 62;
    auto draw_kv = [&](const char* k, const char* v) {
        ui::draw_label(c, b.x + 18, y, k, true, true);
        ui::draw_label(c, b.x + 180, y, v, false, false);
        y += 28;
    };

    draw_kv("Version:", TTOS_VERSION_STRING);
    draw_kv("Boot-Modus:", fst.stealth_mode ? "Stealth (RAM-Only)" : "Normal (Persistent TTFS)");

    util::format_bytes(b1, sizeof(b1), Pmm::used_bytes());
    util::format_bytes(b2, sizeof(b2), Pmm::total_bytes());
    size_t vp = util::str_copy(val, sizeof(val), b1);
    vp = util::str_append(val, vp, sizeof(val), " / ");
    util::str_append(val, vp, sizeof(val), b2);
    draw_kv("RAM (PMM):", val);

    util::format_bytes(b1, sizeof(b1), Heap::used_bytes());
    util::format_bytes(b2, sizeof(b2), Heap::total_bytes());
    vp = util::str_copy(val, sizeof(val), b1);
    vp = util::str_append(val, vp, sizeof(val), " / ");
    util::str_append(val, vp, sizeof(val), b2);
    draw_kv("Kernel-Heap:", val);

    util::format_uptime(val, sizeof(val), Timer::uptime_seconds());
    draw_kv("Uptime:", val);

    vp = util::str_append_uint(val, 0, sizeof(val), static_cast<uint64_t>(Framebuffer::width()));
    vp = util::str_append(val, vp, sizeof(val), " x ");
    vp = util::str_append_uint(val, vp, sizeof(val), static_cast<uint64_t>(Framebuffer::height()));
    vp = util::str_append(val, vp, sizeof(val), " @ ");
    vp = util::str_append_uint(val, vp, sizeof(val), Framebuffer::bpp());
    util::str_append(val, vp, sizeof(val), " bpp");
    draw_kv("Bildschirm:", val);
    draw_kv("Python:", "MicroPython 1.24.1");
    draw_kv("JavaScript:", "QuickJS 2025-04-26 (TS-Subset)");
    draw_kv("Netz:", "smoltcp 0.12.0, E1000");
    draw_kv("TT-AI Host-Bridge:", "COM2, Protokoll 1");
}

void SettingsApp::paint_network(Canvas& c, const Rect& b) {
    ui::draw_panel(c, b);
    ui::draw_label(c, b.x + 18, b.y + 18, "Netzwerk & KI-Bridge", false, true);
    ui::draw_separator(c, b.x + 14, b.y + 44, b.w - 28);

    ttos_net_info_t info{};
    ttnet_get_info(&info);

    int y = b.y + 60;
    auto draw_kv = [&](const char* k, const char* v, uint32_t col = 0) {
        ui::draw_label(c, b.x + 18, y, k, true, true);
        if (col != 0) {
            c.text(b.x + 180, y, v, col, true);
        } else {
            ui::draw_label(c, b.x + 180, y, v, false, false);
        }
        y += 28;
    };

    char val[128], ip_s[20], gw_s[20], dns_s[20], mac_s[24];
    util::format_mac(info.mac, mac_s, sizeof(mac_s));
    util::format_ipv4(info.ip, ip_s, sizeof(ip_s));
    util::format_ipv4(info.gateway, gw_s, sizeof(gw_s));
    util::format_ipv4(info.dns, dns_s, sizeof(dns_s));

    draw_kv("MAC-Adresse:", info.present ? mac_s : "keine Karte");

    if (info.configured) {
        size_t vp = util::str_copy(val, sizeof(val), ip_s);
        vp = util::str_append_char(val, vp, sizeof(val), '/');
        util::str_append_uint(val, vp, sizeof(val), info.prefix_len);
    } else {
        util::str_copy(val, sizeof(val), "nicht konfiguriert");
    }
    draw_kv("IP / Prefix:", val);
    draw_kv("Gateway:", gw_s);
    draw_kv("DNS:", dns_s);

    const char* dhcp_s = "Aus";
    if (info.dhcp_state == TTOS_NET_DHCP_RUNNING) dhcp_s = "Laeuft...";
    else if (info.dhcp_state == TTOS_NET_DHCP_BOUND) dhcp_s = "Gebunden";
    draw_kv("DHCP-Zustand:", dhcp_s);

    size_t cp = util::str_copy(val, sizeof(val), "RX ");
    cp = util::str_append_uint(val, cp, sizeof(val), info.rx_packets);
    cp = util::str_append(val, cp, sizeof(val), " Pkt (");
    cp = util::str_append_uint(val, cp, sizeof(val), info.rx_bytes);
    cp = util::str_append(val, cp, sizeof(val), " B) | TX ");
    cp = util::str_append_uint(val, cp, sizeof(val), info.tx_packets);
    cp = util::str_append(val, cp, sizeof(val), " Pkt (");
    cp = util::str_append_uint(val, cp, sizeof(val), info.tx_bytes);
    util::str_append(val, cp, sizeof(val), " B)");
    draw_kv("Zaehler:", val);

    cp = util::str_copy(val, sizeof(val), "Ein: ");
    cp = util::str_append_uint(val, cp, sizeof(val), info.in_blocked);
    cp = util::str_append(val, cp, sizeof(val), " | Aus: ");
    cp = util::str_append_uint(val, cp, sizeof(val), info.out_blocked);
    cp = util::str_append(val, cp, sizeof(val), " | Verbindungen: ");
    util::str_append_uint(val, cp, sizeof(val), info.active_conns);
    draw_kv("Firewall / Conns:", val);

    int32_t ai_st = ttai_state();
    uint32_t ai_col = 0;
    if (ai_st == TTAI_STATE_CONNECTED) {
        uint8_t model[49]{};
        size_t mlen = ttai_model(model, sizeof(model) - 1);
        if (mlen >= sizeof(model)) mlen = sizeof(model) - 1;
        model[mlen] = '\0';
        size_t ap = util::str_copy(val, sizeof(val), "Host-KI: ");
        util::str_append(val, ap, sizeof(val), reinterpret_cast<const char*>(model));
        ai_col = COLOR_STATUS_OK;
    } else if (ai_st == TTAI_STATE_WAITING) {
        util::str_copy(val, sizeof(val), "wartet");
    } else if (ai_st == TTAI_STATE_BLOCKED) {
        util::str_copy(val, sizeof(val), "gesperrt");
        ai_col = 0xFFFF3B30U;
    } else {
        util::str_copy(val, sizeof(val), "kein COM2");
    }
    draw_kv("KI-Bridge:", val, ai_col);

    // Kill-Switch toggle at y = b.y + 292 (matches ks_toggle_rect)
    bool ks = (info.killswitch != 0);
    ui::draw_label(c, b.x + 18, b.y + 296, "Kill-Switch:", true, true);
    ui::draw_toggle(c, ks_toggle_rect(b), ks);
    c.text(b.x + 234, b.y + 296, ks ? "AN (Netzwerk gekappt)" : "AUS",
           ks ? 0xFFFF3B30U : COLOR_STATUS_OK, true);
}

void SettingsApp::on_mouse(const MouseEvent& ev) {
    if (ev.kind != MouseKind::DOWN || !(ev.button & ui::MOUSE_LEFT)) {
        return;
    }

    int hit = ui::tabs_hit(tabs_rect(), 5, ev.x, ev.y);
    if (hit >= 0 && hit < 5) {
        active_tab_ = hit;
        if (win_) win_->invalidate();
        return;
    }

    Rect b = body_rect();
    if (active_tab_ == 0) {
        if (ui::rect_contains(btn_light_rect(b), ev.x, ev.y)) {
            Wm::set_dark(false);
        } else if (ui::rect_contains(btn_dark_rect(b), ev.x, ev.y)) {
            Wm::set_dark(true);
        } else if (ui::rect_contains(toggle_dark_rect(b), ev.x, ev.y)) {
            Wm::set_dark(!Wm::is_dark());
        }
    } else if (active_tab_ == 1) {
        if (ui::rect_contains(btn_de_rect(b), ev.x, ev.y)) {
            Keyboard::set_layout(KeyLayout::DE_QWERTZ);
            if (win_) win_->invalidate();
        } else if (ui::rect_contains(btn_us_rect(b), ev.x, ev.y)) {
            Keyboard::set_layout(KeyLayout::US_QWERTY);
            if (win_) win_->invalidate();
        }
    } else if (active_tab_ == 2) {
        TtfsStats fst = Vfs::stats();
        if (!fst.stealth_mode && ui::rect_contains(btn_lock_rect(b), ev.x, ev.y)) {
            if (fst.unlocked) {
                Vfs::lock();
                Wm::show_unlock_dialog();
            } else {
                Wm::show_unlock_dialog();
            }
            if (win_) win_->invalidate();
            return;
        }
        if (ui::rect_contains(pw_old_rect(b), ev.x, ev.y)) {
            pw_focus_ = 0;
            ui::line_edit_click(pw_old_, pw_old_rect(b), ev.x);
            if (win_) win_->invalidate();
        } else if (ui::rect_contains(pw_new1_rect(b), ev.x, ev.y)) {
            pw_focus_ = 1;
            ui::line_edit_click(pw_new1_, pw_new1_rect(b), ev.x);
            if (win_) win_->invalidate();
        } else if (ui::rect_contains(pw_new2_rect(b), ev.x, ev.y)) {
            pw_focus_ = 2;
            ui::line_edit_click(pw_new2_, pw_new2_rect(b), ev.x);
            if (win_) win_->invalidate();
        } else if (!fst.stealth_mode && fst.unlocked && ui::rect_contains(btn_pw_change_rect(b), ev.x, ev.y)) {
            submit_password_change();
        }
    } else if (active_tab_ == 3) {
        if (ui::rect_contains(ks_toggle_rect(b), ev.x, ev.y)) {
            bool next_ks = !ttnet_killswitch();
            ttnet_set_killswitch(next_ks, 0);
            Wm::notify(next_ks ? NotifyLevel::WARN : NotifyLevel::OK,
                       next_ks ? "Netzwerk gekappt (Kill-Switch)" : "Netzwerk wieder freigegeben");
            if (win_) win_->invalidate();
        }
    }
}

void SettingsApp::on_key(const KeyEvent& ev) {
    if (!ev.pressed || active_tab_ != 2) {
        return;
    }
    if (ev.special == KeySpecial::TAB) {
        pw_focus_ = (pw_focus_ + 1) % 3;
        if (win_) win_->invalidate();
        return;
    }
    if (ev.special == KeySpecial::ENTER) {
        if (pw_focus_ < 2) {
            ++pw_focus_;
            if (win_) win_->invalidate();
        } else {
            submit_password_change();
        }
        return;
    }
    LineEdit& cur = (pw_focus_ == 0) ? pw_old_ : ((pw_focus_ == 1) ? pw_new1_ : pw_new2_);
    if (cur.handle_key(ev) && win_) {
        win_->invalidate();
    }
}

void SettingsApp::on_tick(uint64_t) {
    if (active_tab_ == 3 || active_tab_ == 4) {
        uint64_t sec = Timer::uptime_seconds();
        if (sec != last_uptime_sec_) {
            last_uptime_sec_ = sec;
            if (win_) win_->invalidate();
        }
    }
}

void SettingsApp::on_resize(int, int) {
    if (win_) {
        win_->invalidate();
    }
}

} // namespace

App* create_settings_app() {
    return new SettingsApp();
}

} // namespace ttos::apps
