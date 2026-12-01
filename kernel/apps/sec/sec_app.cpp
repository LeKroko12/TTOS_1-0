#include "apps/app_factories.hpp"
#include "apps/common/util.hpp"
#include "drivers/rtc.hpp"
#include "fs/vfs.hpp"
#include "gui/ui.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "proc/proc.hpp"
#include "ttos/abi/caps.h"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/net.h"
#include "ttos/abi/proc.h"
#include "ttos/abi/sys.h"
#include "ttos/abi/types.h"

namespace ttos::apps {

namespace {

void format_foreign_owner(uint32_t owner, char* out, size_t cap) {
    char app[32]{};
    if (!ttos::proc::name_of(owner, app, sizeof(app)) || app[0] == '\0') {
        util::str_copy(app, sizeof(app), "proc");
    }
    size_t p = util::str_copy(out, cap, "Belegt von ");
    p = util::str_append(out, p, cap, app);
    p = util::str_append(out, p, cap, " (PID ");
    p = util::str_append_uint(out, p, cap, owner);
    util::str_append_char(out, p, cap, ')');
}

using ttos::drivers::DateTime;
using ttos::drivers::KeyEvent;
using ttos::drivers::KeySpecial;
using ttos::drivers::Rtc;
using ttos::fs::Vfs;
using ttos::fs::VfsStat;
using ttos::gui::COLOR_STATUS_OK;
using ttos::gui::COLOR_STATUS_STEALTH;
using ttos::gui::COLOR_STATUS_WARN;
using ttos::gui::NotifyLevel;
using ttos::gui::ThemePalette;
using ttos::gui::Wm;
using ttos::gui::with_alpha;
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

constexpr uint32_t COLOR_DANGER   = 0xFFFF3B30U;
constexpr int      SIDEBAR_W      = 120;
constexpr int      TBL_ROW_H      = 18;
constexpr size_t   HEX_LINE_BUF   = 96;
constexpr size_t   CRYPTO_LINE_CH = 72;

const char* const SIDEBAR_LABELS[7] = {
    "Sandbox",
    "Verbindungen",
    "Firewall",
    "Scanner",
    "Sniffer",
    "Hex",
    "Crypto",
};

struct SecStorage {
    ttos_proc_info_t    procs[32];
    ttsb_db_entry_t     sb_db[TTSB_DB_ENTRIES_MAX];
    ttos_net_conn_t     conns[TTOS_NET_CONN_MAX];
    ttnet_fw_rule_t     fw_rules[TTNET_FW_RULES_MAX];
    ttnet_fw_event_t    fw_events[TTNET_FW_EVENTS_MAX];
    ttnet_scan_result_t scan_results[TTNET_SCAN_RESULTS_MAX];
    char                scan_report[Vfs::FILE_MAX];
    ttnet_cap_meta_t    cap_list[TTNET_CAP_RING];
    uint8_t             cap_data[TTNET_CAP_SNAPLEN];
    uint8_t             hex_buf[Vfs::FILE_MAX];
    uint8_t             hex_orig[Vfs::FILE_MAX];
    uint8_t             crypto_in[Vfs::FILE_MAX];
    uint8_t             crypto_out[Vfs::FILE_MAX];
    char                crypto_hex[Vfs::FILE_MAX * 2 + 1];
    char                crypto_ascii[Vfs::FILE_MAX + 1];
};

const char* tcp_state_name(uint8_t st) {
    switch (st) {
        case TTOS_TCP_CLOSED:       return "CLOSED";
        case TTOS_TCP_LISTEN:       return "LISTEN";
        case TTOS_TCP_SYN_SENT:     return "SYN_SENT";
        case TTOS_TCP_SYN_RECEIVED: return "SYN_RCVD";
        case TTOS_TCP_ESTABLISHED:  return "ESTAB";
        case TTOS_TCP_FIN_WAIT_1:   return "FIN_W1";
        case TTOS_TCP_FIN_WAIT_2:   return "FIN_W2";
        case TTOS_TCP_CLOSE_WAIT:   return "CLOSE_W";
        case TTOS_TCP_CLOSING:      return "CLOSING";
        case TTOS_TCP_LAST_ACK:     return "LAST_ACK";
        case TTOS_TCP_TIME_WAIT:    return "TIME_W";
        default:                    return "?";
    }
}

const char* fw_proto_name(uint8_t p) {
    switch (p) {
        case TTOS_NET_TCP:    return "tcp";
        case TTOS_NET_UDP:    return "udp";
        case TTOS_NET_ICMP:   return "icmp";
        case TTNET_PROTO_ARP: return "arp";
        case 0:               return "alle";
        default:              return "?";
    }
}

const char* fw_reason_name(uint8_t r) {
    switch (r) {
        case TTNET_REASON_IN_DEFAULT: return "Default-Deny";
        case TTNET_REASON_IN_NOSOCK:  return "Kein Socket";
        case TTNET_REASON_ICMP_IN:    return "ICMP";
        case TTNET_REASON_OUT_RULE:   return "Regel";
        case TTNET_REASON_KILLSWITCH: return "Kill-Switch";
        default:                      return "Unbekannt";
    }
}

int hex_val(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

bool parse_hex_exact(const char* s, uint8_t* out, size_t expected_bytes) {
    if (!s || !out) return false;
    size_t len = util::str_len(s);
    if (len != expected_bytes * 2) return false;
    for (size_t i = 0; i < expected_bytes; ++i) {
        int hi = hex_val(s[i * 2]);
        int lo = hex_val(s[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

bool parse_hex_stream(const char* s, size_t s_len, uint8_t* out, size_t out_cap, size_t* out_len) {
    if (!s || !out || !out_len) return false;
    size_t nibbles = 0;
    uint8_t cur = 0;
    size_t pos = 0;
    for (size_t i = 0; i < s_len; ++i) {
        char ch = s[i];
        if (util::is_space(ch)) continue;
        int v = hex_val(ch);
        if (v < 0) return false;
        if ((nibbles & 1U) == 0) {
            cur = static_cast<uint8_t>(v << 4);
        } else {
            if (pos >= out_cap) return false;
            out[pos++] = static_cast<uint8_t>(cur | static_cast<uint8_t>(v));
        }
        ++nibbles;
    }
    if ((nibbles & 1U) != 0) return false;
    *out_len = pos;
    return true;
}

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
    void on_focus(bool focused) override;
    void on_open_path(const char* abs_path) override;
    bool on_close_request() override;

private:
    Window*     win_;
    SecStorage* st_;
    int         active_tab_;
    uint64_t    last_500ms_;
    uint64_t    last_250ms_;

    // 0: Sandbox
    size_t proc_count_;
    int    sel_proc_;
    size_t proc_scroll_;
    size_t sb_db_count_;

    // 1: Verbindungen
    size_t conn_count_;
    int    sel_conn_;
    size_t conn_scroll_;

    // 2: Firewall
    size_t   rule_count_;
    int      sel_rule_;
    size_t   rule_scroll_;
    size_t   event_count_;
    int      sel_event_;
    size_t   event_scroll_;
    uint8_t  fw_dir_;
    uint8_t  fw_action_;
    uint8_t  fw_proto_;
    bool     fw_persist_;
    int      fw_focus_; // -1 none, 0=port, 1=app, 2=pid
    LineEdit fw_port_;
    LineEdit fw_app_;
    LineEdit fw_pid_;

    // 3: Scanner
    LineEdit            scan_target_;
    LineEdit            scan_ports_;
    LineEdit            scan_timeout_;
    uint8_t             scan_mode_;
    int                 scan_focus_; // -1 none, 0=target, 1=ports, 2=timeout
    ttnet_scan_status_t scan_status_;
    size_t              scan_result_count_;
    int                 sel_scan_;
    size_t              scan_scroll_;
    uint32_t            prev_scan_owner_;

    // 4: Sniffer
    uint8_t  cap_proto_;
    LineEdit cap_ip_;
    LineEdit cap_port_;
    int      cap_focus_; // -1 none, 0=ip, 1=port
    size_t   cap_count_;
    int      sel_cap_;
    size_t   cap_scroll_;
    int32_t  cap_data_len_;
    uint32_t cap_data_seq_;
    size_t   cap_dump_scroll_;

    // 5: Hex Editor
    LineEdit hex_path_;
    char     hex_loaded_path_[Vfs::PATH_MAX];
    size_t   hex_len_;
    size_t   hex_scroll_;
    size_t   hex_cursor_;
    uint8_t  hex_nibble_;
    bool     hex_ascii_col_;
    bool     hex_path_focused_;
    bool     hex_read_only_;
    bool     close_warned_;
    char     hex_err_[96];
    bool     dragging_hex_scroll_;

    // 6: Crypto
    bool     crypto_file_mode_;
    int      crypto_focus_; // 0=input, 1=key, 2=nonce, 3=counter
    LineEdit crypto_input_;
    LineEdit cc_key_;
    LineEdit cc_nonce_;
    LineEdit cc_counter_;
    char     crypto_title_[64];
    char     crypto_err_[96];
    size_t   crypto_hex_len_;
    size_t   crypto_ascii_len_;
    size_t   crypto_scroll_;
    bool     crypto_valid_;

    Rect     sidebar_rect() const;
    Rect     sidebar_item_rect(int idx) const;
    Rect     body_rect() const;

    // 0: Sandbox
    void     refresh_procs();
    Rect     sb_proc_list_rect(const Rect& b) const;
    Rect     sb_cap_panel_rect(const Rect& b) const;
    Rect     sb_revoke_btn_rect(const Rect& p, size_t vis_row) const;
    Rect     sb_perm_btn_rect(const Rect& p) const;

    // 1: Verbindungen
    void     refresh_conns();
    Rect     conn_abort_btn_rect(const Rect& b) const;
    Rect     conn_block_btn_rect(const Rect& b) const;
    Rect     conn_table_rect(const Rect& b) const;

    // 2: Firewall
    void     refresh_fw();
    Rect     fw_ks_toggle_rect(const Rect& b) const;
    Rect     fw_rules_rect(const Rect& b) const;
    Rect     fw_remove_btn_rect(const Rect& b) const;
    Rect     fw_dir_btn_rect(const Rect& b) const;
    Rect     fw_action_btn_rect(const Rect& b) const;
    Rect     fw_proto_btn_rect(const Rect& b) const;
    Rect     fw_port_rect(const Rect& b) const;
    Rect     fw_persist_rect(const Rect& b) const;
    Rect     fw_app_rect(const Rect& b) const;
    Rect     fw_pid_rect(const Rect& b) const;
    Rect     fw_add_btn_rect(const Rect& b) const;
    Rect     fw_events_rect(const Rect& b) const;
    void     submit_fw_rule();

    // 3: Scanner
    void     refresh_scan();
    void     drain_pending_scans();
    Rect     scan_target_rect(const Rect& b) const;
    Rect     scan_ports_rect(const Rect& b) const;
    Rect     scan_mode_rect(const Rect& b) const;
    Rect     scan_timeout_rect(const Rect& b) const;
    Rect     scan_start_rect(const Rect& b) const;
    Rect     scan_stop_rect(const Rect& b) const;
    Rect     scan_export_rect(const Rect& b) const;
    Rect     scan_table_rect(const Rect& b) const;
    void     start_scan();
    void     export_scan();

    // 4: Sniffer
    void     refresh_cap();
    void     load_selected_cap_data();
    Rect     cap_proto_rect(const Rect& b) const;
    Rect     cap_ip_rect(const Rect& b) const;
    Rect     cap_port_rect(const Rect& b) const;
    Rect     cap_start_rect(const Rect& b) const;
    Rect     cap_stop_rect(const Rect& b) const;
    Rect     cap_clear_rect(const Rect& b) const;
    Rect     cap_list_rect(const Rect& b) const;
    Rect     cap_dump_rect(const Rect& b) const;
    void     start_capture();

    // 5: Hex
    Rect     hex_edit_rect(const Rect& b) const;
    Rect     hex_open_rect(const Rect& b) const;
    Rect     hex_save_rect(const Rect& b) const;
    Rect     hex_view_rect(const Rect& b) const;
    size_t   hex_visible_rows(const Rect& hv) const;
    size_t   hex_total_rows() const;
    bool     hex_dirty() const;
    void     hex_ensure_visible();
    void     load_hex_file(const char* path);
    void     save_hex_file();

    // 6: Crypto
    Rect     crypto_text_btn_rect(const Rect& b) const;
    Rect     crypto_file_btn_rect(const Rect& b) const;
    Rect     crypto_sha_btn_rect(const Rect& b) const;
    Rect     crypto_b3_btn_rect(const Rect& b) const;
    Rect     crypto_in_rect(const Rect& b) const;
    Rect     crypto_key_rect(const Rect& b) const;
    Rect     crypto_rand_btn_rect(const Rect& b) const;
    Rect     crypto_nonce_rect(const Rect& b) const;
    Rect     crypto_cnt_rect(const Rect& b) const;
    Rect     crypto_enc_btn_rect(const Rect& b) const;
    Rect     crypto_dec_btn_rect(const Rect& b) const;
    Rect     crypto_out_rect(const Rect& b) const;
    bool     read_crypto_input(size_t* out_len);
    void     run_hash(bool blake3);
    void     run_chacha_random();
    void     run_chacha(bool encrypt);
    size_t   crypto_total_lines() const;

    void     paint_sidebar(Canvas& c);
    void     paint_sandbox(Canvas& c, const Rect& b);
    void     paint_conns(Canvas& c, const Rect& b);
    void     paint_firewall(Canvas& c, const Rect& b);
    void     paint_scanner(Canvas& c, const Rect& b);
    void     paint_sniffer(Canvas& c, const Rect& b);
    void     paint_hex(Canvas& c, const Rect& b);
    void     paint_crypto(Canvas& c, const Rect& b);
};

SecApp::SecApp()
    : win_(nullptr),
      st_(static_cast<SecStorage*>(kzalloc(sizeof(SecStorage)))),
      active_tab_(0),
      last_500ms_(0),
      last_250ms_(0),
      proc_count_(0),
      sel_proc_(0),
      proc_scroll_(0),
      sb_db_count_(0),
      conn_count_(0),
      sel_conn_(-1),
      conn_scroll_(0),
      rule_count_(0),
      sel_rule_(-1),
      rule_scroll_(0),
      event_count_(0),
      sel_event_(-1),
      event_scroll_(0),
      fw_dir_(TTNET_DIR_IN),
      fw_action_(TTNET_FW_ALLOW),
      fw_proto_(TTOS_NET_TCP),
      fw_persist_(false),
      fw_focus_(-1),
      scan_mode_(TTNET_SCAN_TCP),
      scan_focus_(-1),
      scan_result_count_(0),
      sel_scan_(-1),
      scan_scroll_(0),
      prev_scan_owner_(0),
      cap_proto_(0),
      cap_focus_(-1),
      cap_count_(0),
      sel_cap_(-1),
      cap_scroll_(0),
      cap_data_len_(0),
      cap_data_seq_(0),
      cap_dump_scroll_(0),
      hex_len_(0),
      hex_scroll_(0),
      hex_cursor_(0),
      hex_nibble_(0),
      hex_ascii_col_(false),
      hex_path_focused_(false),
      hex_read_only_(true),
      close_warned_(false),
      dragging_hex_scroll_(false),
      crypto_file_mode_(false),
      crypto_focus_(0),
      crypto_hex_len_(0),
      crypto_ascii_len_(0),
      crypto_scroll_(0),
      crypto_valid_(false) {
    util::mem_zero(&scan_status_, sizeof(scan_status_));
    hex_loaded_path_[0] = '\0';
    hex_err_[0] = '\0';
    crypto_title_[0] = '\0';
    crypto_err_[0] = '\0';

    scan_target_.set_text("10.0.2.2");
    scan_ports_.set_text("22,80,443,8080");
    scan_timeout_.set_text("300");
    hex_path_.set_text("/bin/hello.elf");
    crypto_input_.set_text("abc");
    cc_key_.set_text("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
    cc_nonce_.set_text("000000000000004a00000000");
    cc_counter_.set_text("1");
}

SecApp::~SecApp() {
    ttnet_cap_release(TTNET_OWNER_SEC, true);
    ttnet_scan_release(TTNET_OWNER_SEC, true);
    if (st_) {
        util::secure_zero(st_, sizeof(SecStorage));
        kfree(st_);
        st_ = nullptr;
    }
}

Rect SecApp::sidebar_rect() const {
    int h = win_ ? win_->content_height() : 500;
    return Rect{0, 0, SIDEBAR_W, h};
}

Rect SecApp::sidebar_item_rect(int idx) const {
    return Rect{8, 12 + idx * 34, SIDEBAR_W - 16, 30};
}

Rect SecApp::body_rect() const {
    int w = win_ ? win_->content_width() : 780;
    int h = win_ ? win_->content_height() : 500;
    return Rect{SIDEBAR_W + 8, 8, w - SIDEBAR_W - 16, h - 16};
}

Rect SecApp::sb_proc_list_rect(const Rect& b) const { return Rect{b.x, b.y, 210, b.h}; }
Rect SecApp::sb_cap_panel_rect(const Rect& b) const { return Rect{b.x + 220, b.y, b.w - 220, b.h}; }
Rect SecApp::sb_revoke_btn_rect(const Rect& p, size_t vis_row) const {
    int ry = p.y + 42 + static_cast<int>(vis_row) * 34;
    return Rect{p.x + p.w - 114, ry + 3, 100, 22};
}
Rect SecApp::sb_perm_btn_rect(const Rect& p) const {
    return Rect{p.x + p.w - 174, p.y + p.h - 32, 164, 24};
}

Rect SecApp::conn_abort_btn_rect(const Rect& b) const { return Rect{b.x + b.w - 266, b.y + 4, 104, 26}; }
Rect SecApp::conn_block_btn_rect(const Rect& b) const { return Rect{b.x + b.w - 154, b.y + 4, 146, 26}; }
Rect SecApp::conn_table_rect(const Rect& b) const     { return Rect{b.x, b.y + 36, b.w, b.h - 60}; }

Rect SecApp::fw_ks_toggle_rect(const Rect& b) const   { return Rect{b.x + 114, b.y + 8, 44, 24}; }
Rect SecApp::fw_rules_rect(const Rect& b) const       { return Rect{b.x, b.y + 72, b.w, 140}; }
Rect SecApp::fw_remove_btn_rect(const Rect& b) const  { return Rect{b.x + b.w - 98, b.y + 76, 88, 22}; }
Rect SecApp::fw_dir_btn_rect(const Rect& b) const     { return Rect{b.x + 10, b.y + 224, 68, 24}; }
Rect SecApp::fw_action_btn_rect(const Rect& b) const  { return Rect{b.x + 84, b.y + 224, 108, 24}; }
Rect SecApp::fw_proto_btn_rect(const Rect& b) const   { return Rect{b.x + 198, b.y + 224, 80, 24}; }
Rect SecApp::fw_port_rect(const Rect& b) const        { return Rect{b.x + 332, b.y + 224, 72, 24}; }
Rect SecApp::fw_persist_rect(const Rect& b) const     { return Rect{b.x + 418, b.y + 225, 130, 22}; }
Rect SecApp::fw_app_rect(const Rect& b) const         { return Rect{b.x + 48, b.y + 256, 170, 24}; }
Rect SecApp::fw_pid_rect(const Rect& b) const         { return Rect{b.x + 266, b.y + 256, 72, 24}; }
Rect SecApp::fw_add_btn_rect(const Rect& b) const     { return Rect{b.x + b.w - 178, b.y + 256, 168, 24}; }
Rect SecApp::fw_events_rect(const Rect& b) const      { return Rect{b.x, b.y + 294, b.w, b.h - 294}; }

Rect SecApp::scan_target_rect(const Rect& b) const  { return Rect{b.x + 54, b.y + 8, 176, 24}; }
Rect SecApp::scan_ports_rect(const Rect& b) const   { return Rect{b.x + 290, b.y + 8, 220, 24}; }
Rect SecApp::scan_mode_rect(const Rect& b) const    { return Rect{b.x + b.w - 118, b.y + 8, 108, 24}; }
Rect SecApp::scan_timeout_rect(const Rect& b) const { return Rect{b.x + 104, b.y + 40, 72, 24}; }
Rect SecApp::scan_start_rect(const Rect& b) const   { return Rect{b.x + 192, b.y + 40, 86, 24}; }
Rect SecApp::scan_stop_rect(const Rect& b) const    { return Rect{b.x + 286, b.y + 40, 86, 24}; }
Rect SecApp::scan_export_rect(const Rect& b) const  { return Rect{b.x + b.w - 118, b.y + 40, 108, 24}; }
Rect SecApp::scan_table_rect(const Rect& b) const   { return Rect{b.x, b.y + 108, b.w, b.h - 130}; }

Rect SecApp::cap_proto_rect(const Rect& b) const { return Rect{b.x + 58, b.y + 6, 74, 24}; }
Rect SecApp::cap_ip_rect(const Rect& b) const    { return Rect{b.x + 168, b.y + 6, 134, 24}; }
Rect SecApp::cap_port_rect(const Rect& b) const  { return Rect{b.x + 350, b.y + 6, 62, 24}; }
Rect SecApp::cap_start_rect(const Rect& b) const { return Rect{b.x + b.w - 224, b.y + 6, 68, 24}; }
Rect SecApp::cap_stop_rect(const Rect& b) const  { return Rect{b.x + b.w - 150, b.y + 6, 68, 24}; }
Rect SecApp::cap_clear_rect(const Rect& b) const { return Rect{b.x + b.w - 76, b.y + 6, 72, 24}; }
Rect SecApp::cap_list_rect(const Rect& b) const  { return Rect{b.x, b.y + 38, b.w, (b.h - 66) / 2}; }
Rect SecApp::cap_dump_rect(const Rect& b) const  {
    Rect cl = cap_list_rect(b);
    int y = cl.y + cl.h + 6;
    return Rect{b.x, y, b.w, b.y + b.h - 22 - y};
}

Rect SecApp::hex_edit_rect(const Rect& b) const { return Rect{b.x, b.y, b.w - 208, 26}; }
Rect SecApp::hex_open_rect(const Rect& b) const { return Rect{b.x + b.w - 200, b.y, 96, 26}; }
Rect SecApp::hex_save_rect(const Rect& b) const { return Rect{b.x + b.w - 98, b.y, 98, 26}; }
Rect SecApp::hex_view_rect(const Rect& b) const { return Rect{b.x, b.y + 34, b.w, b.h - 34}; }

Rect SecApp::crypto_text_btn_rect(const Rect& b) const { return Rect{b.x + 86, b.y + 8, 76, 24}; }
Rect SecApp::crypto_file_btn_rect(const Rect& b) const { return Rect{b.x + 168, b.y + 8, 76, 24}; }
Rect SecApp::crypto_sha_btn_rect(const Rect& b) const  { return Rect{b.x + b.w - 216, b.y + 8, 98, 24}; }
Rect SecApp::crypto_b3_btn_rect(const Rect& b) const   { return Rect{b.x + b.w - 110, b.y + 8, 98, 24}; }
Rect SecApp::crypto_in_rect(const Rect& b) const       { return Rect{b.x + 12, b.y + 42, b.w - 24, 26}; }
Rect SecApp::crypto_key_rect(const Rect& b) const      { return Rect{b.x + 102, b.y + 126, b.w - 212, 24}; }
Rect SecApp::crypto_rand_btn_rect(const Rect& b) const { return Rect{b.x + b.w - 102, b.y + 126, 90, 24}; }
Rect SecApp::crypto_nonce_rect(const Rect& b) const    { return Rect{b.x + 102, b.y + 158, 224, 24}; }
Rect SecApp::crypto_cnt_rect(const Rect& b) const      { return Rect{b.x + 408, b.y + 158, 86, 24}; }
Rect SecApp::crypto_enc_btn_rect(const Rect& b) const  { return Rect{b.x + 102, b.y + 190, 136, 24}; }
Rect SecApp::crypto_dec_btn_rect(const Rect& b) const  { return Rect{b.x + 246, b.y + 190, 136, 24}; }
Rect SecApp::crypto_out_rect(const Rect& b) const      { return Rect{b.x, b.y + 230, b.w, b.h - 230}; }

void SecApp::refresh_procs() {
    if (!st_) return;
    uint32_t prev_pid = (sel_proc_ >= 0 && static_cast<size_t>(sel_proc_) < proc_count_)
        ? st_->procs[sel_proc_].pid : 0;
    proc_count_ = proc::list(st_->procs, 32);
    sb_db_count_ = ttsb_db_list(st_->sb_db, TTSB_DB_ENTRIES_MAX);
    sel_proc_ = 0;
    for (size_t i = 0; i < proc_count_; ++i) {
        if (st_->procs[i].pid == prev_pid) {
            sel_proc_ = static_cast<int>(i);
            break;
        }
    }
}

void SecApp::refresh_conns() {
    if (!st_) return;
    uint32_t prev_id = (sel_conn_ >= 0 && static_cast<size_t>(sel_conn_) < conn_count_)
        ? st_->conns[sel_conn_].id : 0;
    conn_count_ = ttnet_conn_list(st_->conns, TTOS_NET_CONN_MAX);
    sel_conn_ = -1;
    for (size_t i = 0; i < conn_count_; ++i) {
        if (st_->conns[i].id == prev_id) {
            sel_conn_ = static_cast<int>(i);
            break;
        }
    }
}

void SecApp::refresh_fw() {
    if (!st_) return;
    uint32_t prev_id = (sel_rule_ >= 0 && static_cast<size_t>(sel_rule_) < rule_count_)
        ? st_->fw_rules[sel_rule_].id : 0;
    rule_count_ = ttnet_fw_list(st_->fw_rules, TTNET_FW_RULES_MAX);
    sel_rule_ = -1;
    for (size_t i = 0; i < rule_count_; ++i) {
        if (st_->fw_rules[i].id == prev_id) {
            sel_rule_ = static_cast<int>(i);
            break;
        }
    }
    event_count_ = ttnet_fw_events(st_->fw_events, TTNET_FW_EVENTS_MAX);
    if (sel_event_ >= static_cast<int>(event_count_)) {
        sel_event_ = -1;
    }
}

void SecApp::refresh_scan() {
    if (!st_) return;
    uint32_t owner = ttnet_scan_owner();
    if (owner != 0 && owner != TTNET_OWNER_SEC) {
        util::mem_zero(&scan_status_, sizeof(scan_status_));
        scan_result_count_ = 0;
        sel_scan_ = -1;
        return;
    }
    ttnet_scan_status(&scan_status_);
    scan_result_count_ = ttnet_scan_results(st_->scan_results, 0, TTNET_SCAN_RESULTS_MAX);
    if (sel_scan_ >= static_cast<int>(scan_result_count_)) {
        sel_scan_ = -1;
    }
}

void SecApp::drain_pending_scans() {
    char target[64];
    char ports[128];
    bool changed = false;
    while (util::dequeue_sec_scan(target, sizeof(target), ports, sizeof(ports))) {
        active_tab_ = 3;
        scan_mode_ = TTNET_SCAN_TCP;
        scan_target_.set_text(target);
        if (ports[0] != '\0') {
            scan_ports_.set_text(ports);
        } else {
            scan_ports_.set_text("22,80,443,8080");
        }
        changed = true;
    }
    if (changed) {
        Wm::notify(NotifyLevel::INFO, "Scan vorbereitet - Start im Scanner");
        if (win_) {
            win_->invalidate();
        }
    }
}

void SecApp::refresh_cap() {
    if (!st_) return;
    uint32_t owner = ttnet_cap_owner();
    if (owner != 0 && owner != TTNET_OWNER_SEC) {
        cap_count_ = 0;
        sel_cap_ = -1;
        cap_data_len_ = 0;
        cap_data_seq_ = 0;
        return;
    }
    bool follow_tail = (sel_cap_ < 0);
    uint32_t sel_seq = (sel_cap_ >= 0 && static_cast<size_t>(sel_cap_) < cap_count_)
        ? st_->cap_list[sel_cap_].seq : 0;
    cap_count_ = ttnet_cap_list(st_->cap_list, TTNET_CAP_RING);
    if (!follow_tail) {
        sel_cap_ = -1;
        for (size_t i = 0; i < cap_count_; ++i) {
            if (st_->cap_list[i].seq == sel_seq) {
                sel_cap_ = static_cast<int>(i);
                break;
            }
        }
    }
    if (sel_cap_ < 0) {
        Rect cl = cap_list_rect(body_rect());
        size_t vis = (cl.h > 30) ? static_cast<size_t>((cl.h - 28) / TBL_ROW_H) : 1;
        cap_scroll_ = (cap_count_ > vis) ? (cap_count_ - vis) : 0;
    }
}

void SecApp::load_selected_cap_data() {
    if (!st_ || sel_cap_ < 0 || static_cast<size_t>(sel_cap_) >= cap_count_) {
        cap_data_len_ = 0;
        cap_data_seq_ = 0;
        return;
    }
    uint32_t seq = st_->cap_list[sel_cap_].seq;
    cap_data_seq_ = seq;
    cap_dump_scroll_ = 0;
    cap_data_len_ = ttnet_cap_data(seq, st_->cap_data, sizeof(st_->cap_data));
}

void SecApp::submit_fw_rule() {
    uint64_t port_v = 0;
    if (fw_port_.text()[0] != '\0') {
        if (!util::parse_uint(fw_port_.text(), &port_v) || port_v > 65535ULL) {
            Wm::notify(NotifyLevel::ERROR, Vfs::strerror(TTOS_ERR_INVAL));
            return;
        }
    }
    uint64_t pid_v = 0;
    if (fw_pid_.text()[0] != '\0') {
        if (!util::parse_uint(fw_pid_.text(), &pid_v) || pid_v > UINT32_MAX) {
            Wm::notify(NotifyLevel::ERROR, Vfs::strerror(TTOS_ERR_INVAL));
            return;
        }
    }

    ttnet_fw_rule_t rule{};
    rule.dir    = fw_dir_;
    rule.action = fw_action_;
    rule.proto  = fw_proto_;
    rule.flags  = fw_persist_ ? TTNET_FW_F_PERSIST : 0;
    rule.port   = static_cast<uint16_t>(port_v);
    rule.pid    = static_cast<uint32_t>(pid_v);
    util::str_copy(rule.app, sizeof(rule.app), fw_app_.text());

    int32_t rc = ttnet_fw_add(&rule);
    if (rc < 0) {
        Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
        return;
    }
    Wm::notify(NotifyLevel::OK, "Regel hinzugefuegt");
    refresh_fw();
    if (win_) win_->invalidate();
}

void SecApp::start_scan() {
    ttnet_scan_req_t req{};
    req.mode        = scan_mode_;
    req.parallel    = 8;
    req.grab_banner = 1;

    // Parse target: a.b.c.d or a.b.c.d/p (p in 24..32)
    char tbuf[64];
    util::str_copy(tbuf, sizeof(tbuf), scan_target_.text());
    char* slash = nullptr;
    for (size_t i = 0; tbuf[i] != '\0'; ++i) {
        if (tbuf[i] == '/') {
            slash = tbuf + i;
            break;
        }
    }
    uint64_t prefix = 32;
    if (slash) {
        *slash = '\0';
        if (!util::parse_uint(slash + 1, &prefix) || prefix < 24 || prefix > 32) {
            Wm::notify(NotifyLevel::ERROR, "Ungueltiges Ziel-Prefix (erlaubt /24../32)");
            return;
        }
    }
    uint8_t ip[4]{};
    if (!util::parse_ipv4(tbuf, ip)) {
        Wm::notify(NotifyLevel::ERROR, "Ungueltige Ziel-IPv4");
        return;
    }
    uint32_t host_count = 1U << static_cast<uint32_t>(32U - prefix);
    uint32_t mask = (prefix == 32) ? 0xFFFFFFFFU : (0xFFFFFFFFU << static_cast<uint32_t>(32U - prefix));
    uint32_t ip_u32 = (static_cast<uint32_t>(ip[0]) << 24) |
                      (static_cast<uint32_t>(ip[1]) << 16) |
                      (static_cast<uint32_t>(ip[2]) << 8)  |
                      static_cast<uint32_t>(ip[3]);
    uint32_t first_u32 = ip_u32 & mask;
    req.first_addr[0] = static_cast<uint8_t>((first_u32 >> 24) & 0xFFU);
    req.first_addr[1] = static_cast<uint8_t>((first_u32 >> 16) & 0xFFU);
    req.first_addr[2] = static_cast<uint8_t>((first_u32 >> 8)  & 0xFFU);
    req.first_addr[3] = static_cast<uint8_t>(first_u32 & 0xFFU);
    req.host_count = static_cast<uint16_t>(host_count);

    // Parse timeout (50..5000 ms)
    uint64_t to_v = 300;
    if (scan_timeout_.text()[0] != '\0') {
        if (!util::parse_uint(scan_timeout_.text(), &to_v) || to_v < 50 || to_v > 5000) {
            Wm::notify(NotifyLevel::ERROR, "Ungueltiger Timeout (50..5000 ms)");
            return;
        }
    }
    req.timeout_ms = static_cast<uint16_t>(to_v);

    // Parse ports for TCP mode
    uint64_t total_ports = 0;
    if (scan_mode_ == TTNET_SCAN_TCP) {
        const char* ps = scan_ports_.text();
        uint8_t rc_cnt = 0;
        size_t i = 0;
        while (ps[i] != '\0') {
            while (ps[i] != '\0' && (util::is_space(ps[i]) || ps[i] == ',')) ++i;
            if (ps[i] == '\0') break;
            if (rc_cnt >= 8) {
                Wm::notify(NotifyLevel::ERROR, "Maximal 8 Port-Eintraege erlaubt");
                return;
            }
            char tok[32];
            size_t tp = 0;
            while (ps[i] != '\0' && ps[i] != ',' && tp + 1 < sizeof(tok)) {
                if (!util::is_space(ps[i])) {
                    tok[tp++] = ps[i];
                }
                ++i;
            }
            tok[tp] = '\0';
            if (ps[i] != '\0' && ps[i] != ',') {
                Wm::notify(NotifyLevel::ERROR, "Port-Eintrag zu lang");
                return;
            }

            char* dash = nullptr;
            for (size_t k = 0; tok[k] != '\0'; ++k) {
                if (tok[k] == '-') {
                    dash = tok + k;
                    break;
                }
            }
            uint64_t lo = 0, hi = 0;
            if (dash) {
                *dash = '\0';
                if (!util::parse_uint(tok, &lo) || !util::parse_uint(dash + 1, &hi) ||
                    lo < 1 || hi > 65535 || lo > hi) {
                    Wm::notify(NotifyLevel::ERROR, "Ungueltiger Port-Bereich");
                    return;
                }
            } else {
                if (!util::parse_uint(tok, &lo) || lo < 1 || lo > 65535) {
                    Wm::notify(NotifyLevel::ERROR, "Ungueltiger Port");
                    return;
                }
                hi = lo;
            }
            req.port_lo[rc_cnt] = static_cast<uint16_t>(lo);
            req.port_hi[rc_cnt] = static_cast<uint16_t>(hi);
            ++rc_cnt;
            total_ports += (hi - lo + 1);
        }
        if (rc_cnt == 0) {
            Wm::notify(NotifyLevel::ERROR, "Keine Ports angegeben");
            return;
        }
        req.range_count = rc_cnt;
        if (static_cast<uint64_t>(host_count) * total_ports > TTNET_SCAN_PROBES_MAX) {
            Wm::notify(NotifyLevel::ERROR, "Zu viele Proben (max 16384)");
            return;
        }
    }

    uint32_t owner = ttnet_scan_owner();
    if (owner != 0 && owner != TTNET_OWNER_SEC) {
        char msg[80];
        format_foreign_owner(owner, msg, sizeof(msg));
        Wm::notify(NotifyLevel::WARN, msg);
        return;
    }

    int32_t rc = ttnet_scan_acquire(TTNET_OWNER_SEC, &req);
    if (rc < 0) {
        Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
        return;
    }
    scan_scroll_ = 0;
    sel_scan_ = -1;
    refresh_scan();
    if (win_) win_->invalidate();
}

void SecApp::export_scan() {
    if (!st_) return;
    if (!Vfs::is_unlocked()) {
        Wm::notify(NotifyLevel::WARN, Vfs::strerror(TTOS_ERR_LOCKED));
        return;
    }
    VfsStat dir_st{};
    if (Vfs::stat("/home/security_reports", &dir_st) != TTOS_OK) {
        int mrc = Vfs::mkdir("/home/security_reports");
        if (mrc != TTOS_OK && mrc != TTOS_ERR_EXIST) {
            Wm::notify(NotifyLevel::ERROR, Vfs::strerror(mrc));
            return;
        }
    }

    DateTime dt{};
    char path[128];
    size_t pp = util::str_copy(path, sizeof(path), "/home/security_reports/scan-");
    if (Rtc::now(&dt)) {
        pp = util::str_append_uint_pad(path, pp, sizeof(path), dt.year, 4, '0');
        pp = util::str_append_uint_pad(path, pp, sizeof(path), dt.month, 2, '0');
        pp = util::str_append_uint_pad(path, pp, sizeof(path), dt.day, 2, '0');
        pp = util::str_append_char(path, pp, sizeof(path), '-');
        pp = util::str_append_uint_pad(path, pp, sizeof(path), dt.hour, 2, '0');
        pp = util::str_append_uint_pad(path, pp, sizeof(path), dt.minute, 2, '0');
        pp = util::str_append_uint_pad(path, pp, sizeof(path), dt.second, 2, '0');
    } else {
        pp = util::str_append(path, pp, sizeof(path), "00000000-000000");
    }
    util::str_append(path, pp, sizeof(path), ".txt");

    char* buf = st_->scan_report;
    constexpr size_t cap = sizeof(st_->scan_report);
    size_t p = 0;
    p = util::str_append(buf, p, cap, "TT-Sec Scan-Bericht\nZiel: ");
    p = util::str_append(buf, p, cap, scan_target_.text());
    p = util::str_append(buf, p, cap, "\nModus: ");
    p = util::str_append(buf, p, cap, scan_mode_ == TTNET_SCAN_TCP ? "TCP" : "Ping");
    p = util::str_append(buf, p, cap, "\nProben: ");
    p = util::str_append_uint(buf, p, cap, scan_status_.probes_done);
    p = util::str_append(buf, p, cap, "/");
    p = util::str_append_uint(buf, p, cap, scan_status_.probes_total);
    p = util::str_append(buf, p, cap, " (offen/up: ");
    p = util::str_append_uint(buf, p, cap, scan_status_.open_count);
    p = util::str_append(buf, p, cap, ")\n\nHost            Port   Status  RTT(ms)  Banner\n");

    for (size_t i = 0; i < scan_result_count_ && p + 128 < cap; ++i) {
        const ttnet_scan_result_t& r = st_->scan_results[i];
        char ip_s[20];
        util::format_ipv4(r.addr, ip_s, sizeof(ip_s));
        p = util::str_append(buf, p, cap, ip_s);
        size_t ip_l = util::str_len(ip_s);
        for (size_t sp = ip_l; sp < 16; ++sp) p = util::str_append_char(buf, p, cap, ' ');

        char port_s[12];
        util::str_append_uint(port_s, 0, sizeof(port_s), r.port);
        p = util::str_append(buf, p, cap, port_s);
        for (size_t sp = util::str_len(port_s); sp < 7; ++sp) p = util::str_append_char(buf, p, cap, ' ');

        const char* st_s = (r.state == TTNET_PROBE_UP) ? "up" : "offen";
        p = util::str_append(buf, p, cap, st_s);
        for (size_t sp = util::str_len(st_s); sp < 8; ++sp) p = util::str_append_char(buf, p, cap, ' ');

        char rtt_s[16];
        util::str_append_uint(rtt_s, 0, sizeof(rtt_s), r.rtt_ms);
        p = util::str_append(buf, p, cap, rtt_s);
        for (size_t sp = util::str_len(rtt_s); sp < 9; ++sp) p = util::str_append_char(buf, p, cap, ' ');

        uint8_t blen = (r.banner_len > 64) ? 64 : r.banner_len;
        for (uint8_t bi = 0; bi < blen; ++bi) {
            char ch = r.banner[bi];
            if (static_cast<uint8_t>(ch) < 0x20 || static_cast<uint8_t>(ch) > 0x7E) ch = '.';
            p = util::str_append_char(buf, p, cap, ch);
        }
        p = util::str_append_char(buf, p, cap, '\n');
    }

    int rc = Vfs::write_all(path, buf, p);
    if (rc != TTOS_OK) {
        Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
        return;
    }
    Wm::notify(NotifyLevel::OK, path);
}

void SecApp::start_capture() {
    uint32_t owner = ttnet_cap_owner();
    if (owner != 0 && owner != TTNET_OWNER_SEC) {
        char msg[80];
        format_foreign_owner(owner, msg, sizeof(msg));
        Wm::notify(NotifyLevel::WARN, msg);
        return;
    }
    ttnet_cap_filter_t f{};
    f.proto = cap_proto_;
    if (cap_ip_.text()[0] != '\0') {
        if (!util::parse_ipv4(cap_ip_.text(), f.addr)) {
            Wm::notify(NotifyLevel::ERROR, "Ungueltige Filter-IP");
            return;
        }
        f.has_addr = 1;
    }
    if (cap_port_.text()[0] != '\0') {
        uint64_t pv = 0;
        if (!util::parse_uint(cap_port_.text(), &pv) || pv < 1 || pv > 65535) {
            Wm::notify(NotifyLevel::ERROR, "Ungueltiger Filter-Port");
            return;
        }
        f.port = static_cast<uint16_t>(pv);
    }
    int32_t rc = ttnet_cap_acquire(TTNET_OWNER_SEC, &f);
    if (rc < 0) {
        Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
        return;
    }
    sel_cap_ = -1;
    cap_data_len_ = 0;
    cap_data_seq_ = 0;
    refresh_cap();
    if (win_) win_->invalidate();
}

size_t SecApp::hex_visible_rows(const Rect& hv) const {
    int avail = hv.h - 38;
    if (avail <= TBL_ROW_H) return 1;
    return static_cast<size_t>(avail / TBL_ROW_H);
}

size_t SecApp::hex_total_rows() const {
    return (hex_len_ + 15) / 16;
}

bool SecApp::hex_dirty() const {
    if (!st_) return false;
    for (size_t i = 0; i < hex_len_; ++i) {
        if (st_->hex_buf[i] != st_->hex_orig[i]) {
            return true;
        }
    }
    return false;
}

void SecApp::hex_ensure_visible() {
    if (hex_len_ == 0) {
        hex_scroll_ = 0;
        return;
    }
    Rect hv = hex_view_rect(body_rect());
    size_t vis = hex_visible_rows(hv);
    size_t row = hex_cursor_ / 16;
    if (row < hex_scroll_) {
        hex_scroll_ = row;
    } else if (row >= hex_scroll_ + vis) {
        hex_scroll_ = row - vis + 1;
    }
}

void SecApp::load_hex_file(const char* path) {
    hex_len_ = 0;
    hex_scroll_ = 0;
    hex_cursor_ = 0;
    hex_nibble_ = 0;
    hex_read_only_ = true;
    close_warned_ = false;
    hex_err_[0] = '\0';
    if (!st_) {
        util::str_copy(hex_err_, sizeof(hex_err_), "Kein Hex-Puffer");
        return;
    }
    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize("/home", path, norm, sizeof(norm));
    if (rc != TTOS_OK) {
        util::str_copy(hex_err_, sizeof(hex_err_), Vfs::strerror(rc));
        Wm::notify(NotifyLevel::ERROR, hex_err_);
        if (win_) win_->invalidate();
        return;
    }
    VfsStat fst{};
    rc = Vfs::stat(norm, &fst);
    if (rc != TTOS_OK) {
        util::str_copy(hex_err_, sizeof(hex_err_), Vfs::strerror(rc));
        Wm::notify(NotifyLevel::ERROR, hex_err_);
        if (win_) win_->invalidate();
        return;
    }
    if (fst.file_type == fs::VFS_TYPE_DIR) {
        util::str_copy(hex_err_, sizeof(hex_err_), "Pfad ist ein Verzeichnis");
        Wm::notify(NotifyLevel::ERROR, hex_err_);
        if (win_) win_->invalidate();
        return;
    }
    if (fst.size_bytes > Vfs::FILE_MAX) {
        util::str_copy(hex_err_, sizeof(hex_err_), "Datei > 48 KiB");
        Wm::notify(NotifyLevel::ERROR, hex_err_);
        if (win_) win_->invalidate();
        return;
    }
    int64_t n = Vfs::read_all(norm, reinterpret_cast<char*>(st_->hex_buf), Vfs::FILE_MAX);
    if (n < 0) {
        util::str_copy(hex_err_, sizeof(hex_err_), Vfs::strerror(static_cast<int>(n)));
        Wm::notify(NotifyLevel::ERROR, hex_err_);
        if (win_) win_->invalidate();
        return;
    }
    hex_len_ = static_cast<size_t>(n);
    util::mem_copy(st_->hex_orig, st_->hex_buf, hex_len_);
    hex_read_only_ = fst.read_only || fst.in_initrd;
    util::str_copy(hex_loaded_path_, sizeof(hex_loaded_path_), norm);
    hex_path_.set_text(norm);
    hex_path_focused_ = false;
    if (win_) win_->invalidate();
}

void SecApp::save_hex_file() {
    if (!st_ || hex_loaded_path_[0] == '\0' || hex_err_[0] != '\0') {
        Wm::notify(NotifyLevel::WARN, "Keine Datei geladen");
        return;
    }
    int rc = Vfs::write_all(hex_loaded_path_, reinterpret_cast<const char*>(st_->hex_buf), hex_len_);
    if (rc != TTOS_OK) {
        Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
        return;
    }
    util::mem_copy(st_->hex_orig, st_->hex_buf, hex_len_);
    close_warned_ = false;
    Wm::notify(NotifyLevel::OK, "Gespeichert");
    if (win_) win_->invalidate();
}

bool SecApp::read_crypto_input(size_t* out_len) {
    if (!st_ || !out_len) return false;
    crypto_err_[0] = '\0';
    if (!crypto_file_mode_) {
        const char* txt = crypto_input_.text();
        size_t len = util::str_len(txt);
        if (len > Vfs::FILE_MAX) len = Vfs::FILE_MAX;
        util::mem_copy(st_->crypto_in, txt, len);
        *out_len = len;
        return true;
    }
    char norm[Vfs::PATH_MAX];
    int rc = Vfs::normalize("/home", crypto_input_.text(), norm, sizeof(norm));
    if (rc != TTOS_OK) {
        util::str_copy(crypto_err_, sizeof(crypto_err_), Vfs::strerror(rc));
        return false;
    }
    int64_t n = Vfs::read_all(norm, reinterpret_cast<char*>(st_->crypto_in), Vfs::FILE_MAX);
    if (n < 0) {
        util::str_copy(crypto_err_, sizeof(crypto_err_), Vfs::strerror(static_cast<int>(n)));
        return false;
    }
    *out_len = static_cast<size_t>(n);
    return true;
}

void SecApp::run_hash(bool blake3) {
    if (!st_) return;
    crypto_valid_ = false;
    crypto_ascii_len_ = 0;
    crypto_scroll_ = 0;

    size_t in_len = 0;
    if (!read_crypto_input(&in_len)) {
        Wm::notify(NotifyLevel::ERROR, crypto_err_);
        if (win_) win_->invalidate();
        return;
    }
    uint8_t digest[32]{};
    if (blake3) {
        ttcrypto_blake3(st_->crypto_in, in_len, digest);
    } else {
        ttcrypto_sha256(st_->crypto_in, in_len, digest);
    }
    util::bytes_to_hex(digest, 32, st_->crypto_hex, sizeof(st_->crypto_hex), false);
    crypto_hex_len_ = 64;
    size_t tp = util::str_copy(crypto_title_, sizeof(crypto_title_), blake3 ? "BLAKE3 (" : "SHA-256 (");
    tp = util::str_append_uint(crypto_title_, tp, sizeof(crypto_title_), in_len);
    util::str_append(crypto_title_, tp, sizeof(crypto_title_), " B):");
    crypto_valid_ = true;
    if (win_) win_->invalidate();
}

void SecApp::run_chacha_random() {
    uint8_t key[32]{};
    uint8_t nonce[12]{};
    ttcrypto_random(key, sizeof(key));
    ttcrypto_random(nonce, sizeof(nonce));
    char khex[65], nhex[25];
    util::bytes_to_hex(key, sizeof(key), khex, sizeof(khex), false);
    util::bytes_to_hex(nonce, sizeof(nonce), nhex, sizeof(nhex), false);
    cc_key_.set_text(khex);
    cc_nonce_.set_text(nhex);
    if (win_) win_->invalidate();
}

void SecApp::run_chacha(bool encrypt) {
    if (!st_) return;
    crypto_valid_ = false;
    crypto_err_[0] = '\0';
    crypto_hex_len_ = 0;
    crypto_ascii_len_ = 0;
    crypto_scroll_ = 0;

    uint8_t key[32]{};
    if (!parse_hex_exact(cc_key_.text(), key, 32)) {
        Wm::notify(NotifyLevel::ERROR, "Schluessel muss 64 Hex-Zeichen haben");
        return;
    }
    uint8_t nonce[12]{};
    if (!parse_hex_exact(cc_nonce_.text(), nonce, 12)) {
        Wm::notify(NotifyLevel::ERROR, "Nonce muss 24 Hex-Zeichen haben");
        return;
    }
    uint64_t cnt_v = 1;
    if (cc_counter_.text()[0] != '\0') {
        if (!util::parse_uint(cc_counter_.text(), &cnt_v) || cnt_v > UINT32_MAX) {
            Wm::notify(NotifyLevel::ERROR, "Ungueltiger Zaehler");
            return;
        }
    }

    size_t raw_len = 0;
    if (!read_crypto_input(&raw_len)) {
        Wm::notify(NotifyLevel::ERROR, crypto_err_);
        if (win_) win_->invalidate();
        return;
    }

    size_t proc_len = 0;
    if (encrypt) {
        proc_len = raw_len;
        int32_t rc = ttcrypto_chacha20(key, nonce, static_cast<uint32_t>(cnt_v),
                                       st_->crypto_in, st_->crypto_out, proc_len);
        if (rc < 0) {
            Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
            return;
        }
        util::bytes_to_hex(st_->crypto_out, proc_len, st_->crypto_hex, sizeof(st_->crypto_hex), false);
        crypto_hex_len_ = proc_len * 2;
        size_t tp = util::str_copy(crypto_title_, sizeof(crypto_title_), "ChaCha20 Chiffre (");
        tp = util::str_append_uint(crypto_title_, tp, sizeof(crypto_title_), proc_len);
        util::str_append(crypto_title_, tp, sizeof(crypto_title_), " B):");
        crypto_valid_ = true;
    } else {
        if (!parse_hex_stream(reinterpret_cast<const char*>(st_->crypto_in), raw_len,
                              st_->crypto_out, sizeof(st_->crypto_out), &proc_len)) {
            Wm::notify(NotifyLevel::ERROR, "Ungueltiges Hex in Eingabe");
            return;
        }
        int32_t rc = ttcrypto_chacha20(key, nonce, static_cast<uint32_t>(cnt_v),
                                       st_->crypto_out, st_->crypto_out, proc_len);
        if (rc < 0) {
            Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
            return;
        }
        for (size_t i = 0; i < proc_len; ++i) {
            uint8_t b = st_->crypto_out[i];
            st_->crypto_ascii[i] = (b >= 0x20U && b <= 0x7EU) ? static_cast<char>(b) : '.';
        }
        st_->crypto_ascii[proc_len] = '\0';
        crypto_ascii_len_ = proc_len;
        util::bytes_to_hex(st_->crypto_out, proc_len, st_->crypto_hex, sizeof(st_->crypto_hex), false);
        crypto_hex_len_ = proc_len * 2;
        size_t tp = util::str_copy(crypto_title_, sizeof(crypto_title_), "ChaCha20 Klartext (");
        tp = util::str_append_uint(crypto_title_, tp, sizeof(crypto_title_), proc_len);
        util::str_append(crypto_title_, tp, sizeof(crypto_title_), " B):");
        crypto_valid_ = true;
    }

    if (win_) win_->invalidate();
}

size_t SecApp::crypto_total_lines() const {
    if (!crypto_valid_) return 0;
    size_t lines = 0;
    if (crypto_ascii_len_ > 0) {
        lines += 1 + (crypto_ascii_len_ + CRYPTO_LINE_CH - 1) / CRYPTO_LINE_CH;
    }
    if (crypto_hex_len_ > 0) {
        lines += 1 + (crypto_hex_len_ + CRYPTO_LINE_CH - 1) / CRYPTO_LINE_CH;
    }
    return lines == 0 ? 1 : lines;
}

void SecApp::on_create(Window& win) {
    win_ = &win;
    refresh_procs();
    load_hex_file("/bin/hello.elf");
    run_hash(false);
    drain_pending_scans();
    win_->invalidate();
}

void SecApp::on_focus(bool focused) {
    if (focused) {
        drain_pending_scans();
    }
    if (win_) win_->invalidate();
}

void SecApp::on_open_path(const char* abs_path) {
    if (abs_path && abs_path[0] != '\0') {
        active_tab_ = 5;
        load_hex_file(abs_path);
    }
}

bool SecApp::on_close_request() {
    if (hex_dirty() && !close_warned_) {
        close_warned_ = true;
        Wm::notify(NotifyLevel::WARN, "Ungespeicherte Aenderungen - erneut schliessen zum Verwerfen");
        return false;
    }
    ttnet_cap_release(TTNET_OWNER_SEC, true);
    ttnet_scan_release(TTNET_OWNER_SEC, true);
    return true;
}

void SecApp::paint_sidebar(Canvas& c) {
    const ThemePalette& theme = c.theme();
    Rect sr = sidebar_rect();
    c.fill_rect(sr.x, sr.y, sr.w, sr.h, theme.surface_subtle);
    c.vline(sr.w - 1, 0, sr.h, theme.surface_border);

    for (int i = 0; i < 7; ++i) {
        Rect r = sidebar_item_rect(i);
        bool active = (i == active_tab_);
        if (active) {
            c.fill_round_rect(r.x, r.y, r.w, r.h, 6, theme.accent);
            c.text(r.x + 10, r.y + 7, SIDEBAR_LABELS[i], 0xFFFFFFFFU, true);
        } else {
            c.text(r.x + 10, r.y + 7, SIDEBAR_LABELS[i], theme.text_primary, false);
        }
    }
}

void SecApp::paint(Canvas& c) {
    const ThemePalette& theme = c.theme();
    c.fill_rect(0, 0, c.width(), c.height(), theme.win_bg);

    paint_sidebar(c);
    Rect b = body_rect();

    switch (active_tab_) {
        case 0: paint_sandbox(c, b); break;
        case 1: paint_conns(c, b); break;
        case 2: paint_firewall(c, b); break;
        case 3: paint_scanner(c, b); break;
        case 4: paint_sniffer(c, b); break;
        case 5: paint_hex(c, b); break;
        case 6: paint_crypto(c, b); break;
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

    if (!st_) return;
    size_t max_rows = (pl.h > 44) ? static_cast<size_t>((pl.h - 44) / TBL_ROW_H) : 1;
    if (proc_scroll_ > proc_count_) proc_scroll_ = 0;

    for (size_t i = 0; i < max_rows && (proc_scroll_ + i) < proc_count_; ++i) {
        size_t idx = proc_scroll_ + i;
        Rect r{pl.x + 6, pl.y + 38 + static_cast<int>(i) * TBL_ROW_H, pl.w - 20, TBL_ROW_H};
        char left[48];
        size_t lp = util::str_append_uint(left, 0, sizeof(left), st_->procs[idx].pid);
        lp = util::str_append(left, lp, sizeof(left), " ");
        util::str_append(left, lp, sizeof(left), st_->procs[idx].name);

        const char* st_str = (st_->procs[idx].state == TTOS_PS_RUNNABLE)
            ? "RUN" : (st_->procs[idx].state == TTOS_PS_SLEEPING ? "SLP" : "ZMB");
        ui::draw_list_row(c, r, left, st_str, static_cast<int>(idx) == sel_proc_, 0);
    }
    ui::draw_scrollbar(c, Rect{pl.x + pl.w - 12, pl.y + 38, 8, pl.h - 44}, proc_count_, max_rows, proc_scroll_);

    if (sel_proc_ < 0 || static_cast<size_t>(sel_proc_) >= proc_count_) {
        ui::draw_label(c, cp.x + 14, cp.y + 14, "Kein Prozess ausgewaehlt.", true, false);
        return;
    }

    const ttos_proc_info_t& p = st_->procs[sel_proc_];
    char hdr[80];
    size_t hp = util::str_copy(hdr, sizeof(hdr), "Capabilities: ");
    hp = util::str_append(hdr, hp, sizeof(hdr), p.name);
    hp = util::str_append(hdr, hp, sizeof(hdr), " (PID ");
    hp = util::str_append_uint(hdr, hp, sizeof(hdr), p.pid);
    util::str_append_char(hdr, hp, sizeof(hdr), ')');
    ui::draw_label(c, cp.x + 14, cp.y + 10, hdr, false, true);
    ui::draw_separator(c, cp.x + 6, cp.y + 32, cp.w - 12);

    if (p.pid == 0) {
        ui::draw_label(c, cp.x + 14, cp.y + 46, "PID 0 (Kernel): Ring 0, voller Systemzugriff.", true, false);
        return;
    }

    uint64_t decl = ttsb_declared(p.pid);
    uint64_t gran = ttsb_granted(p.pid);

    size_t vis_row = 0;
    for (unsigned bit = 0; bit < 13; ++bit) {
        uint64_t cap = 1ULL << bit;
        if (!(decl & cap) && !(gran & cap)) continue;
        int ry = cp.y + 42 + static_cast<int>(vis_row) * 34;
        if (ry + 30 > cp.y + cp.h - 40) break;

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

    // Persistent rights footer for the selected process (match by path /bin/<name>.elf or app)
    ui::draw_separator(c, cp.x + 6, cp.y + cp.h - 40, cp.w - 12);
    char cand_path[64];
    size_t cpp = util::str_copy(cand_path, sizeof(cand_path), "/bin/");
    cpp = util::str_append(cand_path, cpp, sizeof(cand_path), p.name);
    util::str_append(cand_path, cpp, sizeof(cand_path), ".elf");

    const ttsb_db_entry_t* db_match = nullptr;
    for (size_t i = 0; i < sb_db_count_; ++i) {
        if (util::str_eq(st_->sb_db[i].path, cand_path)) {
            db_match = &st_->sb_db[i];
            break;
        }
    }
    if (!db_match) {
        for (size_t i = 0; i < sb_db_count_; ++i) {
            const char* base = util::basename_ptr(st_->sb_db[i].path);
            char stem[32];
            util::str_copy(stem, sizeof(stem), base);
            size_t sl = util::str_len(stem);
            if (sl > 4 && util::ends_with_ci(stem, ".elf")) {
                stem[sl - 4] = '\0';
            }
            if (util::str_eq(stem, p.name) || util::str_eq(st_->sb_db[i].app, p.name)) {
                db_match = &st_->sb_db[i];
                break;
            }
        }
    }

    auto append_kw_list = [](char* out, size_t pos, size_t cap, uint64_t mask) -> size_t {
        if (mask == 0) {
            return util::str_append(out, pos, cap, "-");
        }
        bool first = true;
        for (unsigned bit = 0; bit < 13; ++bit) {
            uint64_t b = 1ULL << bit;
            if (!(mask & b)) continue;
            uint8_t kw[24]{};
            size_t kwlen = ttsb_cap_keyword(b, kw, sizeof(kw) - 1);
            kw[kwlen] = '\0';
            if (!first) pos = util::str_append_char(out, pos, cap, ',');
            pos = util::str_append(out, pos, cap, reinterpret_cast<const char*>(kw));
            first = false;
        }
        return first ? util::str_append(out, pos, cap, "-") : pos;
    };

    char perm_line[160];
    size_t plp = util::str_copy(perm_line, sizeof(perm_line), "Dauerhaft erlaubt: ");
    plp = append_kw_list(perm_line, plp, sizeof(perm_line), db_match ? db_match->allow : 0);
    plp = util::str_append(perm_line, plp, sizeof(perm_line), "  abgelehnt: ");
    append_kw_list(perm_line, plp, sizeof(perm_line), db_match ? db_match->deny : 0);

    c.push_clip(cp.x + 12, cp.y + cp.h - 34, cp.w - 196, 26);
    ui::draw_label(c, cp.x + 12, cp.y + cp.h - 28, perm_line, true, false);
    c.pop_clip();
    ui::draw_button(c, sb_perm_btn_rect(cp), "Dauerhafte Rechte", ButtonKind::SECONDARY, true);
}

void SecApp::paint_conns(Canvas& c, const Rect& b) {
    const ThemePalette& theme = c.theme();
    ui::draw_label(c, b.x + 4, b.y + 9, "Verbindungen", false, true);

    bool can_act = (st_ && sel_conn_ >= 0 && static_cast<size_t>(sel_conn_) < conn_count_ &&
                    st_->conns[sel_conn_].pid != 0);
    ui::draw_button(c, conn_abort_btn_rect(b), "Trennen", ButtonKind::SECONDARY, can_act);
    ui::draw_button(c, conn_block_btn_rect(b), "App blockieren", ButtonKind::DANGER, can_act);

    Rect tr = conn_table_rect(b);
    ui::draw_panel(c, tr);

    int col_pid   = tr.x + 8;
    int col_app   = tr.x + 48;
    int col_proto = tr.x + 152;
    int col_loc   = tr.x + 200;
    int col_rem   = tr.x + 256;
    int col_stat  = tr.x + 402;
    int col_tx    = tr.x + 488;
    int col_rx    = tr.x + 560;

    int hy = tr.y + 6;
    ui::draw_label(c, col_pid,   hy, "PID",       true, true);
    ui::draw_label(c, col_app,   hy, "App",       true, true);
    ui::draw_label(c, col_proto, hy, "Proto",     true, true);
    ui::draw_label(c, col_loc,   hy, "Lokal",     true, true);
    ui::draw_label(c, col_rem,   hy, "Entfernt",  true, true);
    ui::draw_label(c, col_stat,  hy, "Status",    true, true);
    ui::draw_label(c, col_tx,    hy, "Gesendet",  true, true);
    ui::draw_label(c, col_rx,    hy, "Empfangen", true, true);
    ui::draw_separator(c, tr.x + 6, tr.y + 24, tr.w - 12);

    int list_y = tr.y + 28;
    size_t vis = (tr.h > 34) ? static_cast<size_t>((tr.h - 34) / TBL_ROW_H) : 1;
    if (conn_scroll_ > conn_count_) conn_scroll_ = 0;

    if (st_) {
        for (size_t i = 0; i < vis && (conn_scroll_ + i) < conn_count_; ++i) {
            size_t idx = conn_scroll_ + i;
            const ttos_net_conn_t& cn = st_->conns[idx];
            int ry = list_y + static_cast<int>(i) * TBL_ROW_H;
            bool sel = (static_cast<int>(idx) == sel_conn_);
            if (sel) {
                c.fill_rect(tr.x + 4, ry, tr.w - 18, TBL_ROW_H, with_alpha(theme.accent, 0x38U));
            }

            char pid_s[16], loc_s[12], rem_s[32], tx_s[20], rx_s[20];
            util::str_append_uint(pid_s, 0, sizeof(pid_s), cn.pid);
            util::str_append_uint(loc_s, 0, sizeof(loc_s), cn.local_port);

            bool has_rem = (cn.remote_addr[0] || cn.remote_addr[1] || cn.remote_addr[2] ||
                            cn.remote_addr[3] || cn.remote_port != 0);
            if (has_rem) {
                size_t rp = util::format_ipv4(cn.remote_addr, rem_s, sizeof(rem_s));
                rp = util::str_append_char(rem_s, rp, sizeof(rem_s), ':');
                util::str_append_uint(rem_s, rp, sizeof(rem_s), cn.remote_port);
            } else {
                util::str_copy(rem_s, sizeof(rem_s), "-");
            }

            util::format_bytes(tx_s, sizeof(tx_s), cn.tx_bytes);
            util::format_bytes(rx_s, sizeof(rx_s), cn.rx_bytes);

            const char* pr_s = (cn.proto == TTOS_NET_TCP) ? "TCP" : "UDP";
            const char* st_s = (cn.proto == TTOS_NET_TCP) ? tcp_state_name(cn.state) : "-";

            c.text(col_pid, ry + 1, pid_s, theme.text_primary, sel);
            c.push_clip(col_app, ry, 100, TBL_ROW_H);
            c.text(col_app, ry + 1, cn.app[0] ? cn.app : "-", theme.text_primary, sel);
            c.pop_clip();
            c.text(col_proto, ry + 1, pr_s, theme.text_secondary, false);
            c.text(col_loc,   ry + 1, loc_s, theme.text_primary, false);
            c.push_clip(col_rem, ry, 142, TBL_ROW_H);
            c.text(col_rem, ry + 1, rem_s, theme.text_primary, false);
            c.pop_clip();
            c.text(col_stat, ry + 1, st_s, theme.text_secondary, false);
            c.text(col_tx,   ry + 1, tx_s, theme.text_secondary, false);
            c.text(col_rx,   ry + 1, rx_s, theme.text_secondary, false);
        }
    }
    ui::draw_scrollbar(c, Rect{tr.x + tr.w - 12, list_y, 8, tr.h - 32}, conn_count_, vis, conn_scroll_);

    char foot[96];
    size_t fp = util::str_append_uint(foot, 0, sizeof(foot), conn_count_);
    fp = util::str_append(foot, fp, sizeof(foot), " Verbindungen, Kill-Switch: ");
    util::str_append(foot, fp, sizeof(foot), ttnet_killswitch() ? "AN" : "AUS");
    ui::draw_label(c, b.x + 4, b.y + b.h - 18, foot, !ttnet_killswitch(), ttnet_killswitch());
}

void SecApp::paint_firewall(Canvas& c, const Rect& b) {
    const ThemePalette& theme = c.theme();

    // Header
    Rect hdr{b.x, b.y, b.w, 68};
    ui::draw_panel(c, hdr);
    bool ks = ttnet_killswitch();
    ui::draw_label(c, b.x + 12, b.y + 12, "Kill-Switch:", false, true);
    ui::draw_toggle(c, fw_ks_toggle_rect(b), ks);
    c.text(b.x + 166, b.y + 12, ks ? "AN (gesperrt)" : "AUS", ks ? COLOR_DANGER : theme.text_primary, true);
    ui::draw_label(c, b.x + 12, b.y + 34, "Eingehend: alles blockiert ausser Regeln (Default-Deny)", true, false);
    ui::draw_label(c, b.x + 12, b.y + 50, "Ausgehend: Apps mit Netz-Berechtigung, ausser Block-Regeln", true, false);

    // Rules table
    Rect rr = fw_rules_rect(b);
    ui::draw_panel(c, rr);
    bool can_rm = (sel_rule_ >= 0 && static_cast<size_t>(sel_rule_) < rule_count_);
    ui::draw_button(c, fw_remove_btn_rect(b), "Entfernen", ButtonKind::DANGER, can_rm);

    int col_nr  = rr.x + 8;
    int col_dir = rr.x + 38;
    int col_act = rr.x + 84;
    int col_pro = rr.x + 156;
    int col_prt = rr.x + 204;
    int col_app = rr.x + 254;
    int col_pid = rr.x + 360;
    int col_hit = rr.x + 404;
    int col_per = rr.x + 458;

    int rhy = rr.y + 6;
    ui::draw_label(c, col_nr,  rhy, "Nr",        true, true);
    ui::draw_label(c, col_dir, rhy, "Richt.",    true, true);
    ui::draw_label(c, col_act, rhy, "Aktion",    true, true);
    ui::draw_label(c, col_pro, rhy, "Proto",     true, true);
    ui::draw_label(c, col_prt, rhy, "Port",      true, true);
    ui::draw_label(c, col_app, rhy, "App",       true, true);
    ui::draw_label(c, col_pid, rhy, "PID",       true, true);
    ui::draw_label(c, col_hit, rhy, "Treffer",   true, true);
    ui::draw_label(c, col_per, rhy, "Dauerhaft", true, true);
    ui::draw_separator(c, rr.x + 6, rr.y + 26, rr.w - 12);

    int rlist_y = rr.y + 30;
    size_t rvis = (rr.h > 36) ? static_cast<size_t>((rr.h - 36) / TBL_ROW_H) : 1;
    if (rule_scroll_ > rule_count_) rule_scroll_ = 0;

    if (st_) {
        for (size_t i = 0; i < rvis && (rule_scroll_ + i) < rule_count_; ++i) {
            size_t idx = rule_scroll_ + i;
            const ttnet_fw_rule_t& rl = st_->fw_rules[idx];
            int y = rlist_y + static_cast<int>(i) * TBL_ROW_H;
            bool sel = (static_cast<int>(idx) == sel_rule_);
            if (sel) {
                c.fill_rect(rr.x + 4, y, rr.w - 18, TBL_ROW_H, with_alpha(theme.accent, 0x38U));
            }

            char id_s[16], prt_s[12], pid_s[16], hit_s[24];
            util::str_append_uint(id_s, 0, sizeof(id_s), rl.id);
            if (rl.port == 0) util::str_copy(prt_s, sizeof(prt_s), "alle");
            else util::str_append_uint(prt_s, 0, sizeof(prt_s), rl.port);
            if (rl.pid == 0) util::str_copy(pid_s, sizeof(pid_s), "alle");
            else util::str_append_uint(pid_s, 0, sizeof(pid_s), rl.pid);
            util::str_append_uint(hit_s, 0, sizeof(hit_s), rl.hits);

            c.text(col_nr,  y + 1, id_s, theme.text_primary, sel);
            c.text(col_dir, y + 1, rl.dir == TTNET_DIR_IN ? "ein" : "aus", theme.text_primary, false);
            c.text(col_act, y + 1, rl.action == TTNET_FW_ALLOW ? "erlauben" : "block",
                   rl.action == TTNET_FW_ALLOW ? COLOR_STATUS_OK : COLOR_DANGER, false);
            c.text(col_pro, y + 1, fw_proto_name(rl.proto), theme.text_secondary, false);
            c.text(col_prt, y + 1, prt_s, theme.text_primary, false);
            c.push_clip(col_app, y, 100, TBL_ROW_H);
            c.text(col_app, y + 1, rl.app[0] ? rl.app : "*", theme.text_primary, false);
            c.pop_clip();
            c.text(col_pid, y + 1, pid_s, theme.text_secondary, false);
            c.text(col_hit, y + 1, hit_s, theme.text_secondary, false);
            c.text(col_per, y + 1, (rl.flags & TTNET_FW_F_PERSIST) ? "ja" : "nein",
                   (rl.flags & TTNET_FW_F_PERSIST) ? COLOR_STATUS_OK : theme.text_secondary, false);
        }
    }
    ui::draw_scrollbar(c, Rect{rr.x + rr.w - 12, rlist_y, 8, rr.h - 34}, rule_count_, rvis, rule_scroll_);

    // Add-rule form
    Rect fr{b.x, b.y + 218, b.w, 70};
    ui::draw_panel(c, fr);
    bool focused = win_ ? win_->focused() : true;
    ui::draw_button(c, fw_dir_btn_rect(b), fw_dir_ == TTNET_DIR_IN ? "ein" : "aus", ButtonKind::SECONDARY, true);
    ui::draw_button(c, fw_action_btn_rect(b), fw_action_ == TTNET_FW_ALLOW ? "erlauben" : "blockieren",
                    ButtonKind::SECONDARY, true);
    ui::draw_button(c, fw_proto_btn_rect(b), fw_proto_name(fw_proto_), ButtonKind::SECONDARY, true);
    ui::draw_label(c, b.x + 286, b.y + 228, "Port:", true, false);
    ui::draw_line_edit(c, fw_port_rect(b), fw_port_, focused && fw_focus_ == 0, "0", false);
    ui::draw_checkbox(c, b.x + 418, b.y + 227, fw_persist_, "dauerhaft");

    ui::draw_label(c, b.x + 10, b.y + 260, "App:", true, false);
    ui::draw_line_edit(c, fw_app_rect(b), fw_app_, focused && fw_focus_ == 1, "z.B. python", false);
    ui::draw_label(c, b.x + 228, b.y + 260, "PID:", true, false);
    ui::draw_line_edit(c, fw_pid_rect(b), fw_pid_, focused && fw_focus_ == 2, "0", false);
    ui::draw_button(c, fw_add_btn_rect(b), "Regel hinzufuegen", ButtonKind::PRIMARY, true);

    // Events list
    Rect er = fw_events_rect(b);
    ui::draw_panel(c, er);
    ui::draw_label(c, er.x + 10, er.y + 6, "Ereignisse (neueste zuerst)", false, true);
    ui::draw_separator(c, er.x + 6, er.y + 24, er.w - 12);

    int elist_y = er.y + 28;
    size_t evis = (er.h > 32) ? static_cast<size_t>((er.h - 32) / TBL_ROW_H) : 1;
    if (event_scroll_ > event_count_) event_scroll_ = 0;

    if (st_) {
        for (size_t i = 0; i < evis && (event_scroll_ + i) < event_count_; ++i) {
            size_t idx = event_scroll_ + i;
            const ttnet_fw_event_t& ev = st_->fw_events[idx];
            int y = elist_y + static_cast<int>(i) * TBL_ROW_H;
            bool sel = (static_cast<int>(idx) == sel_event_);
            if (sel) {
                c.fill_rect(er.x + 4, y, er.w - 18, TBL_ROW_H, with_alpha(theme.accent, 0x38U));
            }

            char line[160];
            uint64_t sec = ev.time_ms / 1000ULL;
            uint64_t tenth = (ev.time_ms % 1000ULL) / 100ULL;
            size_t lp = util::str_copy(line, sizeof(line), "T+");
            lp = util::str_append_uint(line, lp, sizeof(line), sec);
            lp = util::str_append_char(line, lp, sizeof(line), '.');
            lp = util::str_append_uint(line, lp, sizeof(line), tenth);
            lp = util::str_append(line, lp, sizeof(line), "s ");
            lp = util::str_append(line, lp, sizeof(line), ev.dir == TTNET_DIR_IN ? "ein " : "aus ");
            lp = util::str_append(line, lp, sizeof(line), fw_proto_name(ev.proto));
            lp = util::str_append_char(line, lp, sizeof(line), ' ');
            lp = util::format_ipv4(ev.remote_addr, line + lp, sizeof(line) - lp);
            lp = util::str_append_char(line, lp, sizeof(line), ':');
            lp = util::str_append_uint(line, lp, sizeof(line), ev.remote_port);
            lp = util::str_append(line, lp, sizeof(line), " -> :");
            lp = util::str_append_uint(line, lp, sizeof(line), ev.local_port);
            lp = util::str_append_char(line, lp, sizeof(line), ' ');
            lp = util::str_append(line, lp, sizeof(line), fw_reason_name(ev.reason));
            if (ev.app[0] != '\0') {
                lp = util::str_append(line, lp, sizeof(line), " [");
                lp = util::str_append(line, lp, sizeof(line), ev.app);
                util::str_append_char(line, lp, sizeof(line), ']');
            }
            c.push_clip(er.x + 8, y, er.w - 24, TBL_ROW_H);
            c.text(er.x + 8, y + 1, line, theme.text_primary, false);
            c.pop_clip();
        }
    }
    ui::draw_scrollbar(c, Rect{er.x + er.w - 12, elist_y, 8, er.h - 32}, event_count_, evis, event_scroll_);
}

void SecApp::paint_scanner(Canvas& c, const Rect& b) {
    const ThemePalette& theme = c.theme();
    Rect top{b.x, b.y, b.w, 102};
    ui::draw_panel(c, top);
    bool focused = win_ ? win_->focused() : true;

    ui::draw_label(c, b.x + 10, b.y + 12, "Ziel:", true, false);
    ui::draw_line_edit(c, scan_target_rect(b), scan_target_, focused && scan_focus_ == 0, "10.0.2.2", false);
    ui::draw_label(c, b.x + 240, b.y + 12, "Ports:", true, false);
    ui::draw_line_edit(c, scan_ports_rect(b), scan_ports_, focused && scan_focus_ == 1, "22,80,443", false);
    ui::draw_button(c, scan_mode_rect(b), scan_mode_ == TTNET_SCAN_TCP ? "Modus: TCP" : "Modus: Ping",
                    ButtonKind::SECONDARY, true);

    ui::draw_label(c, b.x + 10, b.y + 44, "Timeout ms:", true, false);
    ui::draw_line_edit(c, scan_timeout_rect(b), scan_timeout_, focused && scan_focus_ == 2, "300", false);

    uint32_t scan_owner = ttnet_scan_owner();
    bool foreign = (scan_owner != 0 && scan_owner != TTNET_OWNER_SEC);
    bool running = !foreign && (scan_status_.running != 0);
    ui::draw_button(c, scan_start_rect(b), "Start", ButtonKind::PRIMARY, !running && !foreign);
    ui::draw_button(c, scan_stop_rect(b), "Stopp", ButtonKind::DANGER, running && !foreign);
    ui::draw_button(c, scan_export_rect(b), "Export", ButtonKind::SECONDARY, !foreign && scan_result_count_ > 0);

    if (foreign) {
        char owner_msg[80];
        format_foreign_owner(scan_owner, owner_msg, sizeof(owner_msg));
        c.text(b.x + 10, b.y + 75, owner_msg, COLOR_STATUS_WARN, true);
    } else {
        ui::draw_progress(c, Rect{b.x + 10, b.y + 76, 390, 14},
                          scan_status_.probes_done,
                          scan_status_.probes_total > 0 ? scan_status_.probes_total : 1,
                          theme.accent);
        char prog_s[64];
        size_t pp = util::str_append_uint(prog_s, 0, sizeof(prog_s), scan_status_.probes_done);
        pp = util::str_append(prog_s, pp, sizeof(prog_s), "/");
        pp = util::str_append_uint(prog_s, pp, sizeof(prog_s), scan_status_.probes_total);
        pp = util::str_append(prog_s, pp, sizeof(prog_s), " (");
        pp = util::str_append_uint(prog_s, pp, sizeof(prog_s), scan_status_.open_count);
        util::str_append(prog_s, pp, sizeof(prog_s), " offen)");
        ui::draw_label(c, b.x + 412, b.y + 75, prog_s, true, false);
    }

    // Results table
    Rect tr = scan_table_rect(b);
    ui::draw_panel(c, tr);
    int col_host = tr.x + 8;
    int col_port = tr.x + 144;
    int col_stat = tr.x + 204;
    int col_rtt  = tr.x + 276;
    int col_ban  = tr.x + 346;

    int hy = tr.y + 6;
    ui::draw_label(c, col_host, hy, "Host",   true, true);
    ui::draw_label(c, col_port, hy, "Port",   true, true);
    ui::draw_label(c, col_stat, hy, "Status", true, true);
    ui::draw_label(c, col_rtt,  hy, "RTT",    true, true);
    ui::draw_label(c, col_ban,  hy, "Banner", true, true);
    ui::draw_separator(c, tr.x + 6, tr.y + 24, tr.w - 12);

    int list_y = tr.y + 28;
    size_t vis = (tr.h > 34) ? static_cast<size_t>((tr.h - 34) / TBL_ROW_H) : 1;
    if (scan_scroll_ > scan_result_count_) scan_scroll_ = 0;

    if (st_) {
        for (size_t i = 0; i < vis && (scan_scroll_ + i) < scan_result_count_; ++i) {
            size_t idx = scan_scroll_ + i;
            const ttnet_scan_result_t& r = st_->scan_results[idx];
            int y = list_y + static_cast<int>(i) * TBL_ROW_H;
            bool sel = (static_cast<int>(idx) == sel_scan_);
            if (sel) {
                c.fill_rect(tr.x + 4, y, tr.w - 18, TBL_ROW_H, with_alpha(theme.accent, 0x38U));
            }

            char host_s[20], port_s[12], rtt_s[20], ban_s[68];
            util::format_ipv4(r.addr, host_s, sizeof(host_s));
            if (r.port == 0) util::str_copy(port_s, sizeof(port_s), "-");
            else util::str_append_uint(port_s, 0, sizeof(port_s), r.port);
            size_t rp = util::str_append_uint(rtt_s, 0, sizeof(rtt_s), r.rtt_ms);
            util::str_append(rtt_s, rp, sizeof(rtt_s), " ms");

            uint8_t blen = (r.banner_len > 64) ? 64 : r.banner_len;
            for (uint8_t bi = 0; bi < blen; ++bi) {
                uint8_t ch = static_cast<uint8_t>(r.banner[bi]);
                ban_s[bi] = (ch >= 0x20U && ch <= 0x7EU) ? static_cast<char>(ch) : '.';
            }
            ban_s[blen] = '\0';

            const char* st_s = (r.state == TTNET_PROBE_UP) ? "up" : "offen";
            c.text(col_host, y + 1, host_s, theme.text_primary, sel);
            c.text(col_port, y + 1, port_s, theme.text_primary, false);
            c.text(col_stat, y + 1, st_s,   COLOR_STATUS_OK, false);
            c.text(col_rtt,  y + 1, rtt_s,  theme.text_secondary, false);
            c.push_clip(col_ban, y, tr.x + tr.w - 18 - col_ban, TBL_ROW_H);
            c.text(col_ban,  y + 1, ban_s,  theme.text_primary, false);
            c.pop_clip();
        }
    }
    ui::draw_scrollbar(c, Rect{tr.x + tr.w - 12, list_y, 8, tr.h - 32}, scan_result_count_, vis, scan_scroll_);

    ui::draw_label(c, b.x + 4, b.y + b.h - 18, "Nur eigene oder freigegebene Netze scannen.", true, false);
}

void SecApp::paint_sniffer(Canvas& c, const Rect& b) {
    const ThemePalette& theme = c.theme();
    bool focused = win_ ? win_->focused() : true;
    uint32_t cap_owner = ttnet_cap_owner();
    bool foreign = (cap_owner != 0 && cap_owner != TTNET_OWNER_SEC);
    bool running = !foreign && ttnet_cap_running();

    ui::draw_label(c, b.x + 4, b.y + 10, "Proto:", true, false);
    ui::draw_button(c, cap_proto_rect(b), fw_proto_name(cap_proto_), ButtonKind::SECONDARY, true);
    ui::draw_label(c, b.x + 140, b.y + 10, "IP:", true, false);
    ui::draw_line_edit(c, cap_ip_rect(b), cap_ip_, focused && cap_focus_ == 0, "alle", false);
    ui::draw_label(c, b.x + 310, b.y + 10, "Port:", true, false);
    ui::draw_line_edit(c, cap_port_rect(b), cap_port_, focused && cap_focus_ == 1, "0", false);
    ui::draw_button(c, cap_start_rect(b), "Start", ButtonKind::PRIMARY, !running && !foreign);
    ui::draw_button(c, cap_stop_rect(b),  "Stopp", ButtonKind::DANGER, running && !foreign);
    ui::draw_button(c, cap_clear_rect(b), "Leeren", ButtonKind::SECONDARY, !foreign);

    // Upper packet list
    Rect cl = cap_list_rect(b);
    ui::draw_panel(c, cl);
    int col_nr   = cl.x + 6;
    int col_zeit = cl.x + 44;
    int col_dir  = cl.x + 124;
    int col_pro  = cl.x + 162;
    int col_src  = cl.x + 206;
    int col_dst  = cl.x + 356;
    int col_len  = cl.x + 506;
    int col_vrd  = cl.x + 556;

    int hy = cl.y + 5;
    ui::draw_label(c, col_nr,   hy, "Nr",      true, true);
    ui::draw_label(c, col_zeit, hy, "Zeit",    true, true);
    ui::draw_label(c, col_dir,  hy, "Richt.",  true, true);
    ui::draw_label(c, col_pro,  hy, "Proto",   true, true);
    ui::draw_label(c, col_src,  hy, "Quelle",  true, true);
    ui::draw_label(c, col_dst,  hy, "Ziel",    true, true);
    ui::draw_label(c, col_len,  hy, "Len",     true, true);
    ui::draw_label(c, col_vrd,  hy, "Verdikt", true, true);
    ui::draw_separator(c, cl.x + 6, cl.y + 23, cl.w - 12);

    int list_y = cl.y + 26;
    size_t vis = (cl.h > 30) ? static_cast<size_t>((cl.h - 30) / TBL_ROW_H) : 1;
    if (cap_scroll_ > cap_count_) cap_scroll_ = 0;

    if (foreign) {
        char owner_msg[80];
        format_foreign_owner(cap_owner, owner_msg, sizeof(owner_msg));
        c.text(cl.x + 12, list_y + 6, owner_msg, COLOR_STATUS_WARN, true);
    } else if (st_) {
        for (size_t i = 0; i < vis && (cap_scroll_ + i) < cap_count_; ++i) {
            size_t idx = cap_scroll_ + i;
            const ttnet_cap_meta_t& m = st_->cap_list[idx];
            int y = list_y + static_cast<int>(i) * TBL_ROW_H;
            bool sel = (static_cast<int>(idx) == sel_cap_);
            if (sel) {
                c.fill_rect(cl.x + 4, y, cl.w - 18, TBL_ROW_H, with_alpha(theme.accent, 0x38U));
            }

            char nr_s[12], tm_s[20], src_s[28], dst_s[28], len_s[12];
            util::str_append_uint(nr_s, 0, sizeof(nr_s), m.seq);
            size_t tp = util::str_copy(tm_s, sizeof(tm_s), "T+");
            tp = util::str_append_uint(tm_s, tp, sizeof(tm_s), m.time_ms / 1000ULL);
            tp = util::str_append_char(tm_s, tp, sizeof(tm_s), '.');
            util::str_append_uint_pad(tm_s, tp, sizeof(tm_s), m.time_ms % 1000ULL, 3, '0');

            size_t sp = util::format_ipv4(m.src_addr, src_s, sizeof(src_s));
            if (m.src_port != 0) {
                sp = util::str_append_char(src_s, sp, sizeof(src_s), ':');
                util::str_append_uint(src_s, sp, sizeof(src_s), m.src_port);
            }
            size_t dp = util::format_ipv4(m.dst_addr, dst_s, sizeof(dst_s));
            if (m.dst_port != 0) {
                dp = util::str_append_char(dst_s, dp, sizeof(dst_s), ':');
                util::str_append_uint(dst_s, dp, sizeof(dst_s), m.dst_port);
            }
            util::str_append_uint(len_s, 0, sizeof(len_s), m.len);

            const char* pr_s = fw_proto_name(m.proto);
            if (m.proto == TTOS_NET_TCP) pr_s = "TCP";
            else if (m.proto == TTOS_NET_UDP) pr_s = "UDP";
            else if (m.proto == TTOS_NET_ICMP) pr_s = "ICMP";
            else if (m.proto == TTNET_PROTO_ARP) pr_s = "ARP";

            c.text(col_nr,   y + 1, nr_s, theme.text_primary, sel);
            c.text(col_zeit, y + 1, tm_s, theme.text_secondary, false);
            c.text(col_dir,  y + 1, m.dir == TTNET_DIR_IN ? "ein" : "aus", theme.text_primary, false);
            c.text(col_pro,  y + 1, pr_s, theme.text_secondary, false);
            c.push_clip(col_src, y, 146, TBL_ROW_H);
            c.text(col_src,  y + 1, src_s, theme.text_primary, false);
            c.pop_clip();
            c.push_clip(col_dst, y, 146, TBL_ROW_H);
            c.text(col_dst,  y + 1, dst_s, theme.text_primary, false);
            c.pop_clip();
            c.text(col_len,  y + 1, len_s, theme.text_secondary, false);
            c.text(col_vrd,  y + 1, m.verdict == 0 ? "ok" : "verworfen",
                   m.verdict == 0 ? COLOR_STATUS_OK : COLOR_DANGER, false);
        }
    }
    ui::draw_scrollbar(c, Rect{cl.x + cl.w - 12, list_y, 8, cl.h - 30}, cap_count_, vis, cap_scroll_);

    // Lower hex dump
    Rect dr = cap_dump_rect(b);
    ui::draw_panel(c, dr);
    char dhdr[64];
    if (sel_cap_ >= 0 && cap_data_len_ > 0) {
        size_t dp = util::str_copy(dhdr, sizeof(dhdr), "Hex-Dump Paket #");
        dp = util::str_append_uint(dhdr, dp, sizeof(dhdr), cap_data_seq_);
        dp = util::str_append(dhdr, dp, sizeof(dhdr), " (");
        dp = util::str_append_uint(dhdr, dp, sizeof(dhdr), static_cast<uint64_t>(cap_data_len_));
        util::str_append(dhdr, dp, sizeof(dhdr), " B)");
    } else if (sel_cap_ >= 0 && cap_data_len_ < 0) {
        util::str_copy(dhdr, sizeof(dhdr), "Paket nicht mehr im Ringpuffer.");
    } else {
        util::str_copy(dhdr, sizeof(dhdr), "Paket auswaehlen fuer Hex-Dump");
    }
    ui::draw_label(c, dr.x + 8, dr.y + 5, dhdr, sel_cap_ < 0, true);
    ui::draw_separator(c, dr.x + 6, dr.y + 23, dr.w - 12);

    if (st_ && cap_data_len_ > 0) {
        size_t dlen = static_cast<size_t>(cap_data_len_);
        size_t drows = (dlen + 15) / 16;
        int dlist_y = dr.y + 26;
        size_t dvis = (dr.h > 30) ? static_cast<size_t>((dr.h - 30) / TBL_ROW_H) : 1;
        if (cap_dump_scroll_ > drows) cap_dump_scroll_ = 0;

        const char* hdig = "0123456789abcdef";
        for (size_t r = 0; r < dvis && (cap_dump_scroll_ + r) < drows; ++r) {
            size_t off = (cap_dump_scroll_ + r) * 16;
            int y = dlist_y + static_cast<int>(r) * TBL_ROW_H;
            char line[80];
            for (size_t k = 0; k < 74; ++k) line[k] = ' ';
            line[0] = hdig[(off >> 12) & 0xFU];
            line[1] = hdig[(off >> 8) & 0xFU];
            line[2] = hdig[(off >> 4) & 0xFU];
            line[3] = hdig[off & 0xFU];
            size_t ascii_pos = 56;
            line[ascii_pos - 1] = '|';
            for (size_t bi = 0; bi < 16; ++bi) {
                size_t idx = off + bi;
                size_t hp = 6 + bi * 3;
                if (idx < dlen) {
                    uint8_t v = st_->cap_data[idx];
                    line[hp]     = hdig[(v >> 4) & 0xFU];
                    line[hp + 1] = hdig[v & 0xFU];
                    line[ascii_pos + bi] = (v >= 0x20U && v <= 0x7EU) ? static_cast<char>(v) : '.';
                }
            }
            line[ascii_pos + 16] = '|';
            line[ascii_pos + 17] = '\0';
            c.push_clip(dr.x + 8, y, dr.w - 22, TBL_ROW_H);
            c.text(dr.x + 8, y + 1, line, theme.text_primary, false);
            c.pop_clip();
        }
        ui::draw_scrollbar(c, Rect{dr.x + dr.w - 12, dlist_y, 8, dr.h - 30}, drows, dvis, cap_dump_scroll_);
    }

    ui::draw_label(c, b.x + 4, b.y + b.h - 18, "Nur Pakete dieses Rechners (kein Promiscuous-Modus)", true, false);
}

void SecApp::paint_hex(Canvas& c, const Rect& b) {
    const ThemePalette& theme = c.theme();
    bool focused = win_ ? win_->focused() : true;
    ui::draw_line_edit(c, hex_edit_rect(b), hex_path_, focused && hex_path_focused_, "/bin/hello.elf", false);
    ui::draw_button(c, hex_open_rect(b), "Oeffnen", ButtonKind::SECONDARY, true);
    ui::draw_button(c, hex_save_rect(b), "Speichern", ButtonKind::PRIMARY, hex_err_[0] == '\0' && hex_loaded_path_[0] != '\0');

    Rect hv = hex_view_rect(b);
    ui::draw_panel(c, hv);

    if (hex_err_[0] != '\0' || !st_) {
        ui::draw_label(c, hv.x + 14, hv.y + 14, hex_err_[0] ? hex_err_ : "Kein Puffer", false, true);
        return;
    }

    bool is_elf = (hex_len_ >= 4 && st_->hex_buf[0] == 0x7F && st_->hex_buf[1] == 'E' &&
                   st_->hex_buf[2] == 'L' && st_->hex_buf[3] == 'F');
    bool is_ttfs = (hex_len_ >= 4 && st_->hex_buf[0] == 'T' && st_->hex_buf[1] == 'T' &&
                    st_->hex_buf[2] == 'F' && st_->hex_buf[3] == 'S');
    bool dirty = hex_dirty();

    char info[96];
    size_t ip = util::str_copy(info, sizeof(info), hex_read_only_ ? "Nur lesend | " : "Editor | ");
    ip = util::str_append_uint(info, ip, sizeof(info), hex_len_);
    ip = util::str_append(info, ip, sizeof(info), " B");
    if (dirty) {
        ip = util::str_append(info, ip, sizeof(info), " [geaendert]");
    }
    ip = util::str_append(info, ip, sizeof(info), hex_ascii_col_ ? " | Spalte: ASCII" : " | Spalte: HEX");
    ui::draw_label(c, hv.x + 12, hv.y + 7, info, !dirty, dirty);

    if (is_elf) {
        ui::draw_badge(c, hv.x + hv.w - 86, hv.y + 4, "ELF64", COLOR_STATUS_WARN);
    } else if (is_ttfs) {
        ui::draw_badge(c, hv.x + hv.w - 86, hv.y + 4, "TTFS", COLOR_STATUS_WARN);
    }

    size_t total = hex_total_rows();
    size_t vis = hex_visible_rows(hv);
    if (hex_scroll_ > total) hex_scroll_ = 0;

    c.push_clip(hv.x + 4, hv.y + 28, hv.w - 18, hv.h - 32);

    const char* hex_digits = "0123456789ABCDEF";
    for (size_t r = 0; r < vis && (hex_scroll_ + r) < total; ++r) {
        size_t off = (hex_scroll_ + r) * 16;
        int y = hv.y + 32 + static_cast<int>(r) * TBL_ROW_H;

        char line[HEX_LINE_BUF];
        uint32_t colors[HEX_LINE_BUF];
        for (size_t k = 0; k < HEX_LINE_BUF; ++k) {
            line[k] = ' ';
            colors[k] = theme.text_primary;
        }

        for (int d = 7; d >= 0; --d) {
            line[7 - d] = hex_digits[(off >> (d * 4)) & 0x0FU];
            colors[7 - d] = theme.text_secondary;
        }
        line[8] = ':';
        colors[8] = theme.text_secondary;

        size_t ascii_start = 60;
        line[ascii_start - 1] = '|';
        colors[ascii_start - 1] = theme.text_secondary;

        for (size_t b_i = 0; b_i < 16; ++b_i) {
            size_t idx = off + b_i;
            size_t hpos = 10 + b_i * 3 + (b_i >= 8 ? 1 : 0);
            if (idx < hex_len_) {
                uint8_t v = st_->hex_buf[idx];
                line[hpos]     = hex_digits[(v >> 4) & 0x0FU];
                line[hpos + 1] = hex_digits[v & 0x0FU];
                char ac = (v >= 0x20 && v <= 0x7E) ? static_cast<char>(v) : '.';
                line[ascii_start + b_i] = ac;

                uint32_t byte_col = theme.text_primary;
                if (v != st_->hex_orig[idx]) {
                    byte_col = theme.accent;
                } else if (is_elf && idx < 16) {
                    byte_col = COLOR_STATUS_WARN;
                } else if (v == 0) {
                    byte_col = theme.text_secondary;
                }
                colors[hpos] = byte_col;
                colors[hpos + 1] = byte_col;
                colors[ascii_start + b_i] = byte_col;

                if (idx == hex_cursor_) {
                    int hx = hv.x + 12 + static_cast<int>(hpos) * CHAR_W;
                    int ax = hv.x + 12 + static_cast<int>(ascii_start + b_i) * CHAR_W;
                    if (!hex_ascii_col_) {
                        c.fill_rect(hx - 1, y, CHAR_W * 2 + 2, LINE_H + 1, with_alpha(theme.accent, 0x3AU));
                        int nib_x = hx + static_cast<int>(hex_nibble_) * CHAR_W;
                        c.hline(nib_x, y + LINE_H, CHAR_W, theme.accent);
                        c.stroke_rect(ax - 1, y, CHAR_W + 2, LINE_H + 1, 1, theme.surface_border);
                    } else {
                        c.fill_rect(ax - 1, y, CHAR_W + 2, LINE_H + 1, with_alpha(theme.accent, 0x3AU));
                        c.hline(ax, y + LINE_H, CHAR_W, theme.accent);
                        c.stroke_rect(hx - 1, y, CHAR_W * 2 + 2, LINE_H + 1, 1, theme.surface_border);
                    }
                }
            }
        }
        line[ascii_start + 16] = '|';
        colors[ascii_start + 16] = theme.text_secondary;
        size_t line_len = ascii_start + 17;

        c.text_colored(hv.x + 12, y + 1, line, line_len, colors);
    }

    c.pop_clip();

    Rect sb{hv.x + hv.w - 12, hv.y + 28, 8, hv.h - 32};
    ui::draw_scrollbar(c, sb, total, vis, hex_scroll_);
}

void SecApp::paint_crypto(Canvas& c, const Rect& b) {
    const ThemePalette& theme = c.theme();
    bool focused = win_ ? win_->focused() : true;

    Rect top{b.x, b.y, b.w, 106};
    ui::draw_panel(c, top);
    ui::draw_label(c, b.x + 12, b.y + 12, "Eingabe:", false, true);
    ui::draw_button(c, crypto_text_btn_rect(b), "Text",
                    crypto_file_mode_ ? ButtonKind::SECONDARY : ButtonKind::PRIMARY, true);
    ui::draw_button(c, crypto_file_btn_rect(b), "Datei",
                    crypto_file_mode_ ? ButtonKind::PRIMARY : ButtonKind::SECONDARY, true);
    ui::draw_button(c, crypto_sha_btn_rect(b), "SHA-256", ButtonKind::PRIMARY, true);
    ui::draw_button(c, crypto_b3_btn_rect(b),  "BLAKE3",  ButtonKind::PRIMARY, true);

    ui::draw_line_edit(c, crypto_in_rect(b), crypto_input_, focused && crypto_focus_ == 0,
                       crypto_file_mode_ ? "/home/datei.txt" : "Text (max 255 B) oder Hex zum Entschluesseln", false);
    ui::draw_label(c, b.x + 12, b.y + 78,
                   "SHA-256 / BLAKE3 / ChaCha20 (Entschluesseln liest Eingabe als Hex)", true, false);

    Rect cc{b.x, b.y + 114, b.w, 110};
    ui::draw_panel(c, cc);
    ui::draw_label(c, b.x + 12, b.y + 130, "Schluessel:", true, false);
    ui::draw_line_edit(c, crypto_key_rect(b), cc_key_, focused && crypto_focus_ == 1, "64 Hex-Zeichen", false);
    ui::draw_button(c, crypto_rand_btn_rect(b), "Zufall", ButtonKind::SECONDARY, true);

    ui::draw_label(c, b.x + 12, b.y + 162, "Nonce:", true, false);
    ui::draw_line_edit(c, crypto_nonce_rect(b), cc_nonce_, focused && crypto_focus_ == 2, "24 Hex-Zeichen", false);
    ui::draw_label(c, b.x + 338, b.y + 162, "Zaehler:", true, false);
    ui::draw_line_edit(c, crypto_cnt_rect(b), cc_counter_, focused && crypto_focus_ == 3, "1", false);

    ui::draw_button(c, crypto_enc_btn_rect(b), "Verschluesseln", ButtonKind::PRIMARY, true);
    ui::draw_button(c, crypto_dec_btn_rect(b), "Entschluesseln", ButtonKind::SECONDARY, true);

    Rect out = crypto_out_rect(b);
    ui::draw_panel(c, out);
    if (crypto_err_[0] != '\0') {
        c.text(out.x + 12, out.y + 14, crypto_err_, COLOR_DANGER, true);
        return;
    }
    if (!crypto_valid_ || !st_) {
        ui::draw_label(c, out.x + 12, out.y + 14, "Noch keine Ausgabe.", true, false);
        return;
    }

    ui::draw_label(c, out.x + 12, out.y + 8, crypto_title_, false, true);
    ui::draw_separator(c, out.x + 8, out.y + 26, out.w - 16);

    int list_y = out.y + 30;
    size_t vis = (out.h > 36) ? static_cast<size_t>((out.h - 36) / TBL_ROW_H) : 1;
    size_t total = crypto_total_lines();
    if (crypto_scroll_ > total) crypto_scroll_ = 0;

    c.push_clip(out.x + 8, list_y, out.w - 22, out.h - 34);
    size_t cur_line = 0;
    auto draw_chunked = [&](const char* label, const char* data, size_t len, uint32_t col) {
        if (len == 0) return;
        if (cur_line >= crypto_scroll_ && cur_line < crypto_scroll_ + vis) {
            int y = list_y + static_cast<int>(cur_line - crypto_scroll_) * TBL_ROW_H;
            c.text(out.x + 12, y + 1, label, theme.text_secondary, true);
        }
        ++cur_line;
        size_t rows = (len + CRYPTO_LINE_CH - 1) / CRYPTO_LINE_CH;
        for (size_t r = 0; r < rows; ++r) {
            if (cur_line >= crypto_scroll_ && cur_line < crypto_scroll_ + vis) {
                int y = list_y + static_cast<int>(cur_line - crypto_scroll_) * TBL_ROW_H;
                size_t off = r * CRYPTO_LINE_CH;
                size_t seg = (len - off > CRYPTO_LINE_CH) ? CRYPTO_LINE_CH : (len - off);
                c.text_n(out.x + 12, y + 1, data + off, seg, col, false);
            }
            ++cur_line;
        }
    };

    if (crypto_ascii_len_ > 0) {
        draw_chunked("ASCII:", st_->crypto_ascii, crypto_ascii_len_, COLOR_STATUS_OK);
    }
    draw_chunked("Hex:", st_->crypto_hex, crypto_hex_len_, theme.accent);
    c.pop_clip();

    ui::draw_scrollbar(c, Rect{out.x + out.w - 12, list_y, 8, out.h - 34}, total, vis, crypto_scroll_);
}

void SecApp::on_mouse(const MouseEvent& ev) {
    Rect b = body_rect();

    // Mouse wheel scrolling per active tab
    if (ev.kind == MouseKind::WHEEL) {
        auto scroll_val = [&](size_t& sc, size_t total, size_t vis) {
            if (ev.wheel > 0) sc = (sc >= 3) ? (sc - 3) : 0;
            else if (ev.wheel < 0 && total > vis) {
                size_t max_sc = total - vis;
                sc = (sc + 3 <= max_sc) ? (sc + 3) : max_sc;
            }
        };
        if (active_tab_ == 0) {
            Rect pl = sb_proc_list_rect(b);
            size_t vis = (pl.h > 44) ? static_cast<size_t>((pl.h - 44) / TBL_ROW_H) : 1;
            scroll_val(proc_scroll_, proc_count_, vis);
        } else if (active_tab_ == 1) {
            Rect tr = conn_table_rect(b);
            size_t vis = (tr.h > 34) ? static_cast<size_t>((tr.h - 34) / TBL_ROW_H) : 1;
            scroll_val(conn_scroll_, conn_count_, vis);
        } else if (active_tab_ == 2) {
            Rect rr = fw_rules_rect(b);
            Rect er = fw_events_rect(b);
            if (ui::rect_contains(rr, ev.x, ev.y)) {
                size_t vis = (rr.h > 36) ? static_cast<size_t>((rr.h - 36) / TBL_ROW_H) : 1;
                scroll_val(rule_scroll_, rule_count_, vis);
            } else if (ui::rect_contains(er, ev.x, ev.y)) {
                size_t vis = (er.h > 32) ? static_cast<size_t>((er.h - 32) / TBL_ROW_H) : 1;
                scroll_val(event_scroll_, event_count_, vis);
            }
        } else if (active_tab_ == 3) {
            Rect tr = scan_table_rect(b);
            size_t vis = (tr.h > 34) ? static_cast<size_t>((tr.h - 34) / TBL_ROW_H) : 1;
            scroll_val(scan_scroll_, scan_result_count_, vis);
        } else if (active_tab_ == 4) {
            Rect cl = cap_list_rect(b);
            Rect dr = cap_dump_rect(b);
            if (ui::rect_contains(cl, ev.x, ev.y)) {
                size_t vis = (cl.h > 30) ? static_cast<size_t>((cl.h - 30) / TBL_ROW_H) : 1;
                scroll_val(cap_scroll_, cap_count_, vis);
            } else if (ui::rect_contains(dr, ev.x, ev.y) && cap_data_len_ > 0) {
                size_t drows = (static_cast<size_t>(cap_data_len_) + 15) / 16;
                size_t dvis = (dr.h > 30) ? static_cast<size_t>((dr.h - 30) / TBL_ROW_H) : 1;
                scroll_val(cap_dump_scroll_, drows, dvis);
            }
        } else if (active_tab_ == 5 && hex_err_[0] == '\0') {
            Rect hv = hex_view_rect(b);
            size_t vis = hex_visible_rows(hv);
            scroll_val(hex_scroll_, hex_total_rows(), vis);
        } else if (active_tab_ == 6) {
            Rect out = crypto_out_rect(b);
            size_t vis = (out.h > 36) ? static_cast<size_t>((out.h - 36) / TBL_ROW_H) : 1;
            scroll_val(crypto_scroll_, crypto_total_lines(), vis);
        }
        if (win_) win_->invalidate();
        return;
    }

    if (active_tab_ == 5 && hex_err_[0] == '\0') {
        Rect hv = hex_view_rect(b);
        Rect sb{hv.x + hv.w - 14, hv.y + 28, 12, hv.h - 32};
        if (ev.kind == MouseKind::UP && (ev.button & ui::MOUSE_LEFT)) {
            dragging_hex_scroll_ = false;
        }
        if ((ev.kind == MouseKind::DOWN && (ev.button & ui::MOUSE_LEFT) && ui::rect_contains(sb, ev.x, ev.y)) ||
            (ev.kind == MouseKind::MOVE && dragging_hex_scroll_)) {
            dragging_hex_scroll_ = true;
            hex_scroll_ = ui::scrollbar_first_for(sb, hex_total_rows(), hex_visible_rows(hv), ev.y);
            if (win_) win_->invalidate();
            return;
        }
    }

    if (ev.kind != MouseKind::DOWN || !(ev.button & ui::MOUSE_LEFT)) {
        return;
    }

    // Sidebar click
    if (ui::rect_contains(sidebar_rect(), ev.x, ev.y)) {
        for (int i = 0; i < 7; ++i) {
            if (ui::rect_contains(sidebar_item_rect(i), ev.x, ev.y)) {
                active_tab_ = i;
                if (i == 0) refresh_procs();
                else if (i == 1) refresh_conns();
                else if (i == 2) refresh_fw();
                else if (i == 3) refresh_scan();
                else if (i == 4) refresh_cap();
                if (win_) win_->invalidate();
                return;
            }
        }
        return;
    }

    if (active_tab_ == 0 && st_) {
        Rect pl = sb_proc_list_rect(b);
        if (ui::rect_contains(pl, ev.x, ev.y) && ev.y >= pl.y + 38) {
            size_t row = static_cast<size_t>((ev.y - (pl.y + 38)) / TBL_ROW_H);
            size_t idx = proc_scroll_ + row;
            if (idx < proc_count_) {
                sel_proc_ = static_cast<int>(idx);
                if (win_) win_->invalidate();
            }
            return;
        }
        if (sel_proc_ >= 0 && static_cast<size_t>(sel_proc_) < proc_count_) {
            Rect cp = sb_cap_panel_rect(b);
            if (ui::rect_contains(sb_perm_btn_rect(cp), ev.x, ev.y)) {
                static ttos_desk_handoff_t s_settings_handoff;
                util::mem_zero(&s_settings_handoff, sizeof(s_settings_handoff));
                util::str_copy(s_settings_handoff.app_id, sizeof(s_settings_handoff.app_id), "settings");
                s_settings_handoff.kind = TTOS_HANDOFF_SETTINGS_TAB;
                const char* tab_name = "Sicherheit";
                size_t tlen = util::str_len(tab_name);
                s_settings_handoff.text_len = static_cast<uint32_t>(tlen);
                util::mem_copy(s_settings_handoff.text, tab_name, tlen);
                Wm::handoff(0, s_settings_handoff);
                util::secure_zero(&s_settings_handoff, sizeof(s_settings_handoff));
                return;
            }
            if (st_->procs[sel_proc_].pid != 0) {
                uint32_t pid = st_->procs[sel_proc_].pid;
                uint64_t decl = ttsb_declared(pid);
                uint64_t gran = ttsb_granted(pid);
                size_t vis_row = 0;
                for (unsigned bit = 0; bit < 13; ++bit) {
                    uint64_t cap = 1ULL << bit;
                    if (!(decl & cap) && !(gran & cap)) continue;
                    int ry = cp.y + 42 + static_cast<int>(vis_row) * 34;
                    if (ry + 30 > cp.y + cp.h - 40) break;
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
        }
    } else if (active_tab_ == 1 && st_) {
        if (ui::rect_contains(conn_abort_btn_rect(b), ev.x, ev.y)) {
            if (sel_conn_ >= 0 && static_cast<size_t>(sel_conn_) < conn_count_ && st_->conns[sel_conn_].pid != 0) {
                int32_t rc = ttnet_conn_abort(st_->conns[sel_conn_].id);
                if (rc < 0) Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
                else Wm::notify(NotifyLevel::INFO, "Verbindung getrennt");
                refresh_conns();
                if (win_) win_->invalidate();
            }
            return;
        }
        if (ui::rect_contains(conn_block_btn_rect(b), ev.x, ev.y)) {
            if (sel_conn_ >= 0 && static_cast<size_t>(sel_conn_) < conn_count_ && st_->conns[sel_conn_].pid != 0) {
                char app_name[32];
                util::str_copy(app_name, sizeof(app_name), st_->conns[sel_conn_].app);
                ttnet_fw_rule_t rule{};
                rule.dir    = TTNET_DIR_OUT;
                rule.action = TTNET_FW_BLOCK;
                rule.proto  = 0;
                rule.port   = 0;
                rule.pid    = 0;
                util::str_copy(rule.app, sizeof(rule.app), app_name);
                int32_t rc = ttnet_fw_add(&rule);
                if (rc < 0 && rc != TTOS_ERR_EXIST) {
                    Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
                    return;
                }
                for (size_t i = 0; i < conn_count_; ++i) {
                    if (st_->conns[i].pid != 0 && util::str_eq(st_->conns[i].app, app_name)) {
                        ttnet_conn_abort(st_->conns[i].id);
                    }
                }
                Wm::notify(NotifyLevel::WARN, "App blockiert");
                refresh_conns();
                if (win_) win_->invalidate();
            }
            return;
        }
        Rect tr = conn_table_rect(b);
        int list_y = tr.y + 28;
        if (ui::rect_contains(tr, ev.x, ev.y) && ev.y >= list_y) {
            size_t row = static_cast<size_t>((ev.y - list_y) / TBL_ROW_H);
            size_t idx = conn_scroll_ + row;
            if (idx < conn_count_) {
                sel_conn_ = static_cast<int>(idx);
                if (win_) win_->invalidate();
            }
        }
    } else if (active_tab_ == 2 && st_) {
        fw_focus_ = -1;
        if (ui::rect_contains(fw_ks_toggle_rect(b), ev.x, ev.y)) {
            bool next_ks = !ttnet_killswitch();
            ttnet_set_killswitch(next_ks, 0);
            Wm::notify(next_ks ? NotifyLevel::WARN : NotifyLevel::OK,
                       next_ks ? "Netzwerk gekappt (Kill-Switch)" : "Netzwerk wieder freigegeben");
            refresh_fw();
            if (win_) win_->invalidate();
            return;
        }
        if (ui::rect_contains(fw_remove_btn_rect(b), ev.x, ev.y)) {
            if (sel_rule_ >= 0 && static_cast<size_t>(sel_rule_) < rule_count_) {
                int32_t rc = ttnet_fw_remove(st_->fw_rules[sel_rule_].id);
                if (rc < 0) Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
                else Wm::notify(NotifyLevel::INFO, "Regel entfernt");
                refresh_fw();
                if (win_) win_->invalidate();
            }
            return;
        }
        Rect rr = fw_rules_rect(b);
        int rlist_y = rr.y + 30;
        if (ui::rect_contains(rr, ev.x, ev.y) && ev.y >= rlist_y) {
            size_t row = static_cast<size_t>((ev.y - rlist_y) / TBL_ROW_H);
            size_t idx = rule_scroll_ + row;
            if (idx < rule_count_) {
                sel_rule_ = static_cast<int>(idx);
                if (win_) win_->invalidate();
            }
            return;
        }
        if (ui::rect_contains(fw_dir_btn_rect(b), ev.x, ev.y)) {
            fw_dir_ = (fw_dir_ == TTNET_DIR_IN) ? TTNET_DIR_OUT : TTNET_DIR_IN;
        } else if (ui::rect_contains(fw_action_btn_rect(b), ev.x, ev.y)) {
            fw_action_ = (fw_action_ == TTNET_FW_ALLOW) ? TTNET_FW_BLOCK : TTNET_FW_ALLOW;
        } else if (ui::rect_contains(fw_proto_btn_rect(b), ev.x, ev.y)) {
            if (fw_proto_ == TTOS_NET_TCP) fw_proto_ = TTOS_NET_UDP;
            else if (fw_proto_ == TTOS_NET_UDP) fw_proto_ = TTOS_NET_ICMP;
            else if (fw_proto_ == TTOS_NET_ICMP) fw_proto_ = 0;
            else fw_proto_ = TTOS_NET_TCP;
        } else if (ui::rect_contains(fw_port_rect(b), ev.x, ev.y)) {
            fw_focus_ = 0;
            ui::line_edit_click(fw_port_, fw_port_rect(b), ev.x);
        } else if (ui::rect_contains(fw_persist_rect(b), ev.x, ev.y)) {
            fw_persist_ = !fw_persist_;
        } else if (ui::rect_contains(fw_app_rect(b), ev.x, ev.y)) {
            fw_focus_ = 1;
            ui::line_edit_click(fw_app_, fw_app_rect(b), ev.x);
        } else if (ui::rect_contains(fw_pid_rect(b), ev.x, ev.y)) {
            fw_focus_ = 2;
            ui::line_edit_click(fw_pid_, fw_pid_rect(b), ev.x);
        } else if (ui::rect_contains(fw_add_btn_rect(b), ev.x, ev.y)) {
            submit_fw_rule();
            return;
        } else {
            Rect er = fw_events_rect(b);
            int elist_y = er.y + 28;
            if (ui::rect_contains(er, ev.x, ev.y) && ev.y >= elist_y) {
                size_t row = static_cast<size_t>((ev.y - elist_y) / TBL_ROW_H);
                size_t idx = event_scroll_ + row;
                if (idx < event_count_) sel_event_ = static_cast<int>(idx);
            }
        }
        if (win_) win_->invalidate();
    } else if (active_tab_ == 3) {
        uint32_t scan_owner = ttnet_scan_owner();
        bool scan_foreign = (scan_owner != 0 && scan_owner != TTNET_OWNER_SEC);
        scan_focus_ = -1;
        if (ui::rect_contains(scan_target_rect(b), ev.x, ev.y)) {
            scan_focus_ = 0;
            ui::line_edit_click(scan_target_, scan_target_rect(b), ev.x);
        } else if (ui::rect_contains(scan_ports_rect(b), ev.x, ev.y)) {
            scan_focus_ = 1;
            ui::line_edit_click(scan_ports_, scan_ports_rect(b), ev.x);
        } else if (ui::rect_contains(scan_timeout_rect(b), ev.x, ev.y)) {
            scan_focus_ = 2;
            ui::line_edit_click(scan_timeout_, scan_timeout_rect(b), ev.x);
        } else if (ui::rect_contains(scan_mode_rect(b), ev.x, ev.y)) {
            scan_mode_ = (scan_mode_ == TTNET_SCAN_TCP) ? TTNET_SCAN_PING : TTNET_SCAN_TCP;
        } else if (ui::rect_contains(scan_start_rect(b), ev.x, ev.y) && !scan_status_.running && !scan_foreign) {
            start_scan();
            return;
        } else if (ui::rect_contains(scan_stop_rect(b), ev.x, ev.y) && scan_status_.running && !scan_foreign) {
            ttnet_scan_release(TTNET_OWNER_SEC, false);
            refresh_scan();
        } else if (ui::rect_contains(scan_export_rect(b), ev.x, ev.y) && !scan_foreign && scan_result_count_ > 0) {
            export_scan();
        } else {
            Rect tr = scan_table_rect(b);
            int list_y = tr.y + 28;
            if (ui::rect_contains(tr, ev.x, ev.y) && ev.y >= list_y) {
                size_t row = static_cast<size_t>((ev.y - list_y) / TBL_ROW_H);
                size_t idx = scan_scroll_ + row;
                if (idx < scan_result_count_) sel_scan_ = static_cast<int>(idx);
            }
        }
        if (win_) win_->invalidate();
    } else if (active_tab_ == 4) {
        uint32_t cap_owner = ttnet_cap_owner();
        bool cap_foreign = (cap_owner != 0 && cap_owner != TTNET_OWNER_SEC);
        bool cap_running = !cap_foreign && ttnet_cap_running();
        cap_focus_ = -1;
        if (ui::rect_contains(cap_proto_rect(b), ev.x, ev.y)) {
            if (cap_proto_ == 0) cap_proto_ = TTOS_NET_TCP;
            else if (cap_proto_ == TTOS_NET_TCP) cap_proto_ = TTOS_NET_UDP;
            else if (cap_proto_ == TTOS_NET_UDP) cap_proto_ = TTOS_NET_ICMP;
            else if (cap_proto_ == TTOS_NET_ICMP) cap_proto_ = TTNET_PROTO_ARP;
            else cap_proto_ = 0;
        } else if (ui::rect_contains(cap_ip_rect(b), ev.x, ev.y)) {
            cap_focus_ = 0;
            ui::line_edit_click(cap_ip_, cap_ip_rect(b), ev.x);
        } else if (ui::rect_contains(cap_port_rect(b), ev.x, ev.y)) {
            cap_focus_ = 1;
            ui::line_edit_click(cap_port_, cap_port_rect(b), ev.x);
        } else if (ui::rect_contains(cap_start_rect(b), ev.x, ev.y) && !cap_running && !cap_foreign) {
            start_capture();
            return;
        } else if (ui::rect_contains(cap_stop_rect(b), ev.x, ev.y) && cap_running && !cap_foreign) {
            ttnet_cap_release(TTNET_OWNER_SEC, false);
        } else if (ui::rect_contains(cap_clear_rect(b), ev.x, ev.y) && !cap_foreign) {
            if (cap_running) {
                ttnet_cap_clear();
            } else {
                ttnet_cap_release(TTNET_OWNER_SEC, true);
            }
            cap_count_ = 0;
            sel_cap_ = -1;
            cap_data_len_ = 0;
            cap_data_seq_ = 0;
        } else {
            Rect cl = cap_list_rect(b);
            int list_y = cl.y + 26;
            if (ui::rect_contains(cl, ev.x, ev.y) && ev.y >= list_y) {
                size_t row = static_cast<size_t>((ev.y - list_y) / TBL_ROW_H);
                size_t idx = cap_scroll_ + row;
                if (idx < cap_count_) {
                    sel_cap_ = static_cast<int>(idx);
                    load_selected_cap_data();
                } else {
                    sel_cap_ = -1;
                    cap_data_len_ = 0;
                }
            }
        }
        if (win_) win_->invalidate();
    } else if (active_tab_ == 5) {
        if (ui::rect_contains(hex_edit_rect(b), ev.x, ev.y)) {
            hex_path_focused_ = true;
            ui::line_edit_click(hex_path_, hex_edit_rect(b), ev.x);
            if (win_) win_->invalidate();
        } else if (ui::rect_contains(hex_open_rect(b), ev.x, ev.y)) {
            load_hex_file(hex_path_.text());
        } else if (ui::rect_contains(hex_save_rect(b), ev.x, ev.y)) {
            save_hex_file();
        } else if (hex_err_[0] == '\0' && hex_len_ > 0) {
            Rect hv = hex_view_rect(b);
            if (ui::rect_contains(hv, ev.x, ev.y) && ev.y >= hv.y + 32) {
                hex_path_focused_ = false;
                size_t row = hex_scroll_ + static_cast<size_t>((ev.y - (hv.y + 32)) / TBL_ROW_H);
                size_t off = row * 16;
                int char_col = (ev.x - (hv.x + 12)) / CHAR_W;
                size_t byte_in_row = 0;
                bool clicked_byte = false;
                if (char_col >= 10 && char_col < 59) {
                    int rel = char_col - 10;
                    if (rel >= 24) --rel;
                    if (rel >= 0 && (rel % 3) < 2) {
                        byte_in_row = static_cast<size_t>(rel / 3);
                        if (byte_in_row < 16) {
                            hex_ascii_col_ = false;
                            clicked_byte = true;
                        }
                    }
                } else if (char_col >= 60 && char_col < 76) {
                    byte_in_row = static_cast<size_t>(char_col - 60);
                    hex_ascii_col_ = true;
                    clicked_byte = true;
                }
                if (clicked_byte && (off + byte_in_row) < hex_len_) {
                    hex_cursor_ = off + byte_in_row;
                    hex_nibble_ = 0;
                }
                if (win_) win_->invalidate();
            }
        }
    } else if (active_tab_ == 6) {
        if (ui::rect_contains(crypto_text_btn_rect(b), ev.x, ev.y)) {
            crypto_file_mode_ = false;
        } else if (ui::rect_contains(crypto_file_btn_rect(b), ev.x, ev.y)) {
            crypto_file_mode_ = true;
            if (util::str_eq(crypto_input_.text(), "abc")) {
                crypto_input_.set_text("/bin/hello.elf");
            }
        } else if (ui::rect_contains(crypto_sha_btn_rect(b), ev.x, ev.y)) {
            run_hash(false);
            return;
        } else if (ui::rect_contains(crypto_b3_btn_rect(b), ev.x, ev.y)) {
            run_hash(true);
            return;
        } else if (ui::rect_contains(crypto_in_rect(b), ev.x, ev.y)) {
            crypto_focus_ = 0;
            ui::line_edit_click(crypto_input_, crypto_in_rect(b), ev.x);
        } else if (ui::rect_contains(crypto_key_rect(b), ev.x, ev.y)) {
            crypto_focus_ = 1;
            ui::line_edit_click(cc_key_, crypto_key_rect(b), ev.x);
        } else if (ui::rect_contains(crypto_rand_btn_rect(b), ev.x, ev.y)) {
            run_chacha_random();
            return;
        } else if (ui::rect_contains(crypto_nonce_rect(b), ev.x, ev.y)) {
            crypto_focus_ = 2;
            ui::line_edit_click(cc_nonce_, crypto_nonce_rect(b), ev.x);
        } else if (ui::rect_contains(crypto_cnt_rect(b), ev.x, ev.y)) {
            crypto_focus_ = 3;
            ui::line_edit_click(cc_counter_, crypto_cnt_rect(b), ev.x);
        } else if (ui::rect_contains(crypto_enc_btn_rect(b), ev.x, ev.y)) {
            run_chacha(true);
            return;
        } else if (ui::rect_contains(crypto_dec_btn_rect(b), ev.x, ev.y)) {
            run_chacha(false);
            return;
        }
        if (win_) win_->invalidate();
    }
}

void SecApp::on_key(const KeyEvent& ev) {
    if (!ev.pressed) return;
    Rect b = body_rect();

    auto move_table_sel = [&](int& sel, size_t& scroll, size_t count, size_t vis) -> bool {
        if (count == 0) return false;
        if (ev.special == KeySpecial::UP) {
            if (sel < 0) sel = 0;
            else if (sel > 0) --sel;
            if (static_cast<size_t>(sel) < scroll) scroll = static_cast<size_t>(sel);
            return true;
        }
        if (ev.special == KeySpecial::DOWN) {
            if (sel < 0) sel = 0;
            else if (static_cast<size_t>(sel + 1) < count) ++sel;
            if (static_cast<size_t>(sel) >= scroll + vis) scroll = static_cast<size_t>(sel) - vis + 1;
            return true;
        }
        return false;
    };

    if (active_tab_ == 0) {
        Rect pl = sb_proc_list_rect(b);
        size_t vis = (pl.h > 44) ? static_cast<size_t>((pl.h - 44) / TBL_ROW_H) : 1;
        if (move_table_sel(sel_proc_, proc_scroll_, proc_count_, vis) && win_) win_->invalidate();
    } else if (active_tab_ == 1) {
        Rect tr = conn_table_rect(b);
        size_t vis = (tr.h > 34) ? static_cast<size_t>((tr.h - 34) / TBL_ROW_H) : 1;
        if (move_table_sel(sel_conn_, conn_scroll_, conn_count_, vis) && win_) win_->invalidate();
    } else if (active_tab_ == 2) {
        if (ev.special == KeySpecial::TAB) {
            fw_focus_ = (fw_focus_ < 0) ? 0 : ((fw_focus_ + 1) % 3);
            if (win_) win_->invalidate();
            return;
        }
        if (fw_focus_ >= 0) {
            if (ev.special == KeySpecial::ENTER) {
                submit_fw_rule();
                return;
            }
            LineEdit* ed = (fw_focus_ == 0) ? &fw_port_ : ((fw_focus_ == 1) ? &fw_app_ : &fw_pid_);
            if (ed->handle_key(ev) && win_) win_->invalidate();
            return;
        }
        Rect rr = fw_rules_rect(b);
        size_t vis = (rr.h > 36) ? static_cast<size_t>((rr.h - 36) / TBL_ROW_H) : 1;
        if (move_table_sel(sel_rule_, rule_scroll_, rule_count_, vis) && win_) win_->invalidate();
    } else if (active_tab_ == 3) {
        if (ev.special == KeySpecial::TAB) {
            scan_focus_ = (scan_focus_ < 0) ? 0 : ((scan_focus_ + 1) % 3);
            if (win_) win_->invalidate();
            return;
        }
        if (scan_focus_ >= 0) {
            if (ev.special == KeySpecial::ENTER) {
                uint32_t owner = ttnet_scan_owner();
                bool foreign = (owner != 0 && owner != TTNET_OWNER_SEC);
                if (!scan_status_.running && !foreign) start_scan();
                return;
            }
            LineEdit* ed = (scan_focus_ == 0) ? &scan_target_ : ((scan_focus_ == 1) ? &scan_ports_ : &scan_timeout_);
            if (ed->handle_key(ev) && win_) win_->invalidate();
            return;
        }
        Rect tr = scan_table_rect(b);
        size_t vis = (tr.h > 34) ? static_cast<size_t>((tr.h - 34) / TBL_ROW_H) : 1;
        if (move_table_sel(sel_scan_, scan_scroll_, scan_result_count_, vis) && win_) win_->invalidate();
    } else if (active_tab_ == 4) {
        if (ev.special == KeySpecial::TAB) {
            cap_focus_ = (cap_focus_ < 0) ? 0 : ((cap_focus_ + 1) % 2);
            if (win_) win_->invalidate();
            return;
        }
        if (cap_focus_ >= 0) {
            if (ev.special == KeySpecial::ENTER) {
                uint32_t owner = ttnet_cap_owner();
                bool foreign = (owner != 0 && owner != TTNET_OWNER_SEC);
                if (!foreign && !ttnet_cap_running()) start_capture();
                return;
            }
            LineEdit* ed = (cap_focus_ == 0) ? &cap_ip_ : &cap_port_;
            if (ed->handle_key(ev) && win_) win_->invalidate();
            return;
        }
        Rect cl = cap_list_rect(b);
        size_t vis = (cl.h > 30) ? static_cast<size_t>((cl.h - 30) / TBL_ROW_H) : 1;
        if (move_table_sel(sel_cap_, cap_scroll_, cap_count_, vis)) {
            load_selected_cap_data();
            if (win_) win_->invalidate();
        }
    } else if (active_tab_ == 5) {
        if (ev.ctrl && (ev.ch == 's' || ev.ch == 'S')) {
            save_hex_file();
            return;
        }
        if (hex_path_focused_) {
            if (ev.special == KeySpecial::ENTER) {
                load_hex_file(hex_path_.text());
            } else if (ev.special == KeySpecial::TAB) {
                hex_path_focused_ = false;
                if (win_) win_->invalidate();
            } else if (hex_path_.handle_key(ev) && win_) {
                win_->invalidate();
            }
            return;
        }
        if (ev.special == KeySpecial::TAB) {
            hex_ascii_col_ = !hex_ascii_col_;
            hex_nibble_ = 0;
            if (win_) win_->invalidate();
            return;
        }
        if (hex_err_[0] != '\0' || hex_len_ == 0 || !st_) return;

        Rect hv = hex_view_rect(b);
        size_t vis = hex_visible_rows(hv);
        bool moved = false;
        if (ev.special == KeySpecial::LEFT) {
            if (hex_cursor_ > 0) --hex_cursor_;
            hex_nibble_ = 0;
            moved = true;
        } else if (ev.special == KeySpecial::RIGHT) {
            if (hex_cursor_ + 1 < hex_len_) ++hex_cursor_;
            hex_nibble_ = 0;
            moved = true;
        } else if (ev.special == KeySpecial::UP) {
            if (hex_cursor_ >= 16) hex_cursor_ -= 16;
            hex_nibble_ = 0;
            moved = true;
        } else if (ev.special == KeySpecial::DOWN) {
            if (hex_cursor_ + 16 < hex_len_) hex_cursor_ += 16;
            hex_nibble_ = 0;
            moved = true;
        } else if (ev.special == KeySpecial::PAGE_UP) {
            size_t step = vis * 16;
            hex_cursor_ = (hex_cursor_ > step) ? (hex_cursor_ - step) : (hex_cursor_ % 16);
            hex_nibble_ = 0;
            moved = true;
        } else if (ev.special == KeySpecial::PAGE_DOWN) {
            size_t step = vis * 16;
            if (hex_cursor_ + step < hex_len_) hex_cursor_ += step;
            else hex_cursor_ = hex_len_ - 1;
            hex_nibble_ = 0;
            moved = true;
        } else if (ev.special == KeySpecial::HOME) {
            hex_cursor_ = ev.ctrl ? 0 : ((hex_cursor_ / 16) * 16);
            hex_nibble_ = 0;
            moved = true;
        } else if (ev.special == KeySpecial::END) {
            if (ev.ctrl) {
                hex_cursor_ = hex_len_ - 1;
            } else {
                size_t row_end = (hex_cursor_ / 16) * 16 + 15;
                hex_cursor_ = (row_end < hex_len_) ? row_end : (hex_len_ - 1);
            }
            hex_nibble_ = 0;
            moved = true;
        } else if (!ev.ctrl && !ev.alt && (ev.cp != 0 || ev.ch != '\0')) {
            uint32_t cp = ev.cp ? ev.cp : static_cast<uint8_t>(ev.ch);
            if (!hex_ascii_col_) {
                int hv_n = (cp < 0x80U) ? hex_val(static_cast<char>(cp)) : -1;
                if (hv_n >= 0) {
                    uint8_t cur = st_->hex_buf[hex_cursor_];
                    if (hex_nibble_ == 0) {
                        st_->hex_buf[hex_cursor_] = static_cast<uint8_t>((hv_n << 4) | (cur & 0x0FU));
                        hex_nibble_ = 1;
                    } else {
                        st_->hex_buf[hex_cursor_] = static_cast<uint8_t>((cur & 0xF0U) | hv_n);
                        hex_nibble_ = 0;
                        if (hex_cursor_ + 1 < hex_len_) ++hex_cursor_;
                    }
                    close_warned_ = false;
                    moved = true;
                }
            } else if (cp >= 0x20U && cp <= 0x7EU) {
                st_->hex_buf[hex_cursor_] = static_cast<uint8_t>(cp);
                if (hex_cursor_ + 1 < hex_len_) ++hex_cursor_;
                close_warned_ = false;
                moved = true;
            }
        }
        if (moved) {
            hex_ensure_visible();
            if (win_) win_->invalidate();
        }
    } else if (active_tab_ == 6) {
        if (ev.special == KeySpecial::TAB) {
            crypto_focus_ = (crypto_focus_ + 1) % 4;
            if (win_) win_->invalidate();
            return;
        }
        if (ev.special == KeySpecial::ENTER && crypto_focus_ == 0) {
            run_hash(false);
            return;
        }
        LineEdit* ed = (crypto_focus_ == 0) ? &crypto_input_
                     : ((crypto_focus_ == 1) ? &cc_key_
                     : ((crypto_focus_ == 2) ? &cc_nonce_ : &cc_counter_));
        if (ed->handle_key(ev) && win_) win_->invalidate();
    }
}

void SecApp::on_tick(uint64_t now_ms) {
    drain_pending_scans();

    if (now_ms - last_250ms_ >= 250ULL) {
        last_250ms_ = now_ms;
        if (active_tab_ == 3) {
            bool was_running = (scan_status_.running != 0);
            refresh_scan();
            uint32_t scan_owner = ttnet_scan_owner();
            bool foreign = (scan_owner != 0 && scan_owner != TTNET_OWNER_SEC);
            if (was_running || scan_status_.running || foreign || scan_owner != prev_scan_owner_) {
                prev_scan_owner_ = scan_owner;
                if (win_) win_->invalidate();
            }
        } else if (active_tab_ == 4) {
            refresh_cap();
            if (win_) win_->invalidate();
        }
    }

    if (now_ms - last_500ms_ >= 500ULL) {
        last_500ms_ = now_ms;
        if (active_tab_ == 0) {
            refresh_procs();
            if (win_) win_->invalidate();
        } else if (active_tab_ == 1) {
            refresh_conns();
            if (win_) win_->invalidate();
        } else if (active_tab_ == 2) {
            refresh_fw();
            if (win_) win_->invalidate();
        }
    }
}

void SecApp::on_resize(int, int) {
    if (win_) win_->invalidate();
}

} // namespace

App* create_sec_app() {
    return new SecApp();
}

} // namespace ttos::apps
