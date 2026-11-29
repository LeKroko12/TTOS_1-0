#include "apps/app_factories.hpp"
#include "apps/common/util.hpp"
#include "apps/registry.hpp"
#include "fs/vfs.hpp"
#include "gui/ui.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "proc/proc.hpp"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/net.h"
#include "ttos/abi/proc.h"
#include "ttos/abi/types.h"

namespace ttos::apps {

namespace {

using ttos::drivers::KeyEvent;
using ttos::drivers::KeySpecial;
using ttos::fs::Vfs;
using ttos::fs::VfsStat;
using ttos::gui::COLOR_INDIGO_ACCENT;
using ttos::gui::COLOR_STATUS_OK;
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
using ttos::ui::Window;

constexpr uint32_t COLOR_DANGER = 0xFFFF3B30U;
constexpr size_t   MAX_MSGS     = 32;
constexpr size_t   MSG_CAP      = 4096;

struct ChatMsg {
    bool is_user;
    char text[MSG_CAP];
};

struct AiStorage {
    ChatMsg msgs[MAX_MSGS];
    char    raw_answer[TTOS_AI_ANSWER_MAX + 1];
    char    snippet_code[TTOS_AI_ANSWER_MAX + 1];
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
    bool on_close_request() override;

private:
    Window*    win_;
    AiStorage* st_;
    size_t     msg_count_;
    size_t     scroll_from_bottom_;
    bool       dragging_scroll_;
    LineEdit   input_;

    int32_t    active_req_id_;
    size_t     active_read_off_;
    size_t     raw_answer_len_;
    size_t     active_msg_idx_;

    bool       has_snippet_;
    char       snippet_ext_[8];
    size_t     snippet_len_;

    int32_t    last_ai_state_;

    Rect       status_rect() const;
    Rect       chat_rect() const;
    Rect       snippet_btn_rect() const;
    Rect       input_rect() const;
    Rect       send_rect() const;

    size_t     add_message(bool is_user, const char* text);
    void       process_query(const char* raw);
    void       drain_pending_queries();
    void       poll_bridge_stream();
    void       cancel_active_request();
    void       extract_first_code_block();
    void       open_snippet_in_code();

    static size_t count_wrapped_lines(const char* s, size_t cols);
};

AiApp::AiApp()
    : win_(nullptr),
      st_(static_cast<AiStorage*>(kzalloc(sizeof(AiStorage)))),
      msg_count_(0),
      scroll_from_bottom_(0),
      dragging_scroll_(false),
      active_req_id_(0),
      active_read_off_(0),
      raw_answer_len_(0),
      active_msg_idx_(0),
      has_snippet_(false),
      snippet_len_(0),
      last_ai_state_(-1) {
    snippet_ext_[0] = '\0';
}

AiApp::~AiApp() {
    if (active_req_id_ > 0) {
        ttai_cancel(active_req_id_);
        active_req_id_ = 0;
    }
    if (st_) {
        kfree(st_);
        st_ = nullptr;
    }
}

Rect AiApp::status_rect() const {
    int w = win_ ? win_->content_width() : 600;
    return Rect{PAD, PAD, w - PAD * 2, 32};
}

Rect AiApp::chat_rect() const {
    int w = win_ ? win_->content_width() : 600;
    int h = win_ ? win_->content_height() : 460;
    int bottom_extra = has_snippet_ ? 34 : 0;
    return Rect{PAD, PAD + 40, w - PAD * 2, h - PAD * 2 - 40 - 38 - bottom_extra};
}

Rect AiApp::snippet_btn_rect() const {
    int h = win_ ? win_->content_height() : 460;
    return Rect{PAD, h - PAD - 62, 196, 26};
}

Rect AiApp::input_rect() const {
    int w = win_ ? win_->content_width() : 600;
    int h = win_ ? win_->content_height() : 460;
    return Rect{PAD, h - PAD - 28, w - PAD * 2 - 104, 28};
}

Rect AiApp::send_rect() const {
    int w = win_ ? win_->content_width() : 600;
    int h = win_ ? win_->content_height() : 460;
    return Rect{w - PAD - 96, h - PAD - 28, 96, 28};
}

void AiApp::on_create(Window& win) {
    win_ = &win;
    last_ai_state_ = ttai_state();
    add_message(false,
                "Willkommen bei TT-AI! Systemregeln laufen lokal.\n"
                "Tippe 'hilfe' fuer Befehle oder stelle eine Frage.");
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

bool AiApp::on_close_request() {
    if (active_req_id_ > 0) {
        ttai_cancel(active_req_id_);
        active_req_id_ = 0;
    }
    return true;
}

void AiApp::on_tick(uint64_t) {
    poll_bridge_stream();
    if (active_req_id_ <= 0) {
        drain_pending_queries();
    }
    int32_t st_now = ttai_state();
    if (st_now != last_ai_state_) {
        last_ai_state_ = st_now;
        if (win_) win_->invalidate();
    }
}

void AiApp::drain_pending_queries() {
    char q[256];
    while (active_req_id_ <= 0 && util::dequeue_ai_query(q, sizeof(q))) {
        const char* p = q;
        while (*p != '\0' && util::is_space(*p)) {
            ++p;
        }
        if (*p != '\0') {
            process_query(p);
        }
    }
}

size_t AiApp::add_message(bool is_user, const char* text) {
    if (!st_ || !text) {
        return 0;
    }
    if (msg_count_ == MAX_MSGS) {
        for (size_t i = 1; i < MAX_MSGS; ++i) {
            st_->msgs[i - 1] = st_->msgs[i];
        }
        --msg_count_;
        if (active_msg_idx_ > 0) {
            --active_msg_idx_;
        }
    }
    size_t idx = msg_count_;
    st_->msgs[idx].is_user = is_user;
    util::str_copy(st_->msgs[idx].text, MSG_CAP, text);
    ++msg_count_;
    scroll_from_bottom_ = 0;
    if (win_) {
        win_->invalidate();
    }
    return idx;
}

void AiApp::extract_first_code_block() {
    has_snippet_ = false;
    snippet_ext_[0] = '\0';
    snippet_len_ = 0;
    if (!st_ || raw_answer_len_ == 0) {
        return;
    }
    const char* s = st_->raw_answer;
    size_t len = raw_answer_len_;
    size_t i = 0;
    while (i + 3 <= len) {
        if (s[i] == '`' && s[i + 1] == '`' && s[i + 2] == '`') {
            size_t lang_start = i + 3;
            size_t lang_end = lang_start;
            while (lang_end < len && s[lang_end] != '\n' && s[lang_end] != '\r') {
                ++lang_end;
            }
            if (lang_end >= len) {
                return;
            }
            char lang[16];
            size_t lp = 0;
            for (size_t k = lang_start; k < lang_end && lp + 1 < sizeof(lang); ++k) {
                if (!util::is_space(s[k])) {
                    lang[lp++] = s[k];
                }
            }
            lang[lp] = '\0';

            size_t code_start = lang_end;
            if (code_start < len && s[code_start] == '\r') ++code_start;
            if (code_start < len && s[code_start] == '\n') ++code_start;

            size_t close_pos = code_start;
            bool found_close = false;
            while (close_pos + 3 <= len) {
                if (s[close_pos] == '`' && s[close_pos + 1] == '`' && s[close_pos + 2] == '`') {
                    found_close = true;
                    break;
                }
                ++close_pos;
            }
            if (!found_close) {
                return;
            }

            if (util::str_eq_ci(lang, "python") || util::str_eq_ci(lang, "py")) {
                util::str_copy(snippet_ext_, sizeof(snippet_ext_), "py");
            } else if (util::str_eq_ci(lang, "js") || util::str_eq_ci(lang, "javascript")) {
                util::str_copy(snippet_ext_, sizeof(snippet_ext_), "js");
            } else if (util::str_eq_ci(lang, "ts") || util::str_eq_ci(lang, "typescript")) {
                util::str_copy(snippet_ext_, sizeof(snippet_ext_), "ts");
            } else {
                util::str_copy(snippet_ext_, sizeof(snippet_ext_), "txt");
            }

            size_t clen = close_pos - code_start;
            if (clen > TTOS_AI_ANSWER_MAX) {
                clen = TTOS_AI_ANSWER_MAX;
            }
            util::mem_copy(st_->snippet_code, s + code_start, clen);
            st_->snippet_code[clen] = '\0';
            snippet_len_ = clen;
            has_snippet_ = true;
            return;
        }
        ++i;
    }
}

void AiApp::open_snippet_in_code() {
    if (!st_ || !has_snippet_) {
        return;
    }
    if (!Vfs::is_unlocked()) {
        Wm::notify(NotifyLevel::WARN, Vfs::strerror(TTOS_ERR_LOCKED));
        return;
    }
    char path[64];
    size_t pp = util::str_copy(path, sizeof(path), "/tmp/ai_snippet.");
    util::str_append(path, pp, sizeof(path), snippet_ext_[0] ? snippet_ext_ : "txt");
    int rc = Vfs::write_all(path, st_->snippet_code, snippet_len_);
    if (rc != TTOS_OK) {
        Wm::notify(NotifyLevel::ERROR, Vfs::strerror(rc));
        return;
    }
    Wm::launch("code", path);
}

void AiApp::poll_bridge_stream() {
    if (active_req_id_ <= 0 || !st_) {
        return;
    }
    uint8_t chunk[1024];
    int32_t status = TTAI_REQ_RUNNING;
    int64_t n = ttai_read(active_req_id_, active_read_off_, chunk, sizeof(chunk), &status);
    if (n < 0) {
        if (active_msg_idx_ < msg_count_ && st_->msgs[active_msg_idx_].text[0] == '\0') {
            util::str_copy(st_->msgs[active_msg_idx_].text, MSG_CAP, Vfs::strerror(static_cast<int>(n)));
        }
        active_req_id_ = 0;
        if (win_) win_->invalidate();
        return;
    }
    if (n > 0) {
        size_t take = static_cast<size_t>(n);
        if (raw_answer_len_ + take > TTOS_AI_ANSWER_MAX) {
            take = TTOS_AI_ANSWER_MAX - raw_answer_len_;
        }
        if (take > 0) {
            util::mem_copy(st_->raw_answer + raw_answer_len_, chunk, take);
            raw_answer_len_ += take;
            st_->raw_answer[raw_answer_len_] = '\0';
        }
        active_read_off_ += static_cast<size_t>(n);

        if (active_msg_idx_ < msg_count_) {
            util::utf8_to_ascii(st_->raw_answer, raw_answer_len_, st_->msgs[active_msg_idx_].text, MSG_CAP);
        }
        scroll_from_bottom_ = 0;
        if (win_) win_->invalidate();
    }
    if (status == TTAI_REQ_DONE) {
        active_req_id_ = 0;
        extract_first_code_block();
        if (win_) win_->invalidate();
    } else if (status == TTAI_REQ_ERROR) {
        if (active_msg_idx_ < msg_count_ && st_->msgs[active_msg_idx_].text[0] == '\0') {
            util::str_copy(st_->msgs[active_msg_idx_].text, MSG_CAP, "Fehler bei Host-Bridge.");
        }
        active_req_id_ = 0;
        if (win_) win_->invalidate();
    }
}

void AiApp::cancel_active_request() {
    if (active_req_id_ <= 0) {
        return;
    }
    ttai_cancel(active_req_id_);
    active_req_id_ = 0;
    if (st_ && active_msg_idx_ < msg_count_) {
        size_t p = util::str_len(st_->msgs[active_msg_idx_].text);
        if (p == 0) {
            util::str_copy(st_->msgs[active_msg_idx_].text, MSG_CAP, "abgebrochen");
        } else {
            util::str_append(st_->msgs[active_msg_idx_].text, p, MSG_CAP, "\n[abgebrochen]");
        }
    }
    if (win_) win_->invalidate();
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

    // 1. Local deterministic system rules first
    if (util::str_eq_ci(trimmed, "hilfe") || util::str_eq_ci(trimmed, "help") || util::str_eq_ci(trimmed, "?")) {
        add_message(false,
                    "Lokale Systemregeln:\n"
                    "- oeffne <app>               (z.B. oeffne term, code, sec)\n"
                    "- dunkel / hell              (Farbschema wechseln)\n"
                    "- starte <prog>              (z.B. starte hello, python, qjs)\n"
                    "- zeige prozesse             (laufende Prozesse anzeigen)\n"
                    "- suche <text>               (Apps, /bin und /home durchsuchen)\n"
                    "- scanne <ip>[/<p>] [ports]  (Port-Scan in TT-Sec starten)\n"
                    "- ping <ip>                  (Ping in TT-Term ausfuehren)\n"
                    "- netz status / ip           (Netzwerkstatus anzeigen)\n"
                    "- netz aus / offline         (Kill-Switch aktivieren)");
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

    if (util::str_eq_ci(trimmed, "netz aus") || util::str_eq_ci(trimmed, "kill-switch") ||
        util::str_eq_ci(trimmed, "offline")) {
        ttnet_set_killswitch(true, 0);
        add_message(false, "Kill-Switch aktiv.");
        return;
    }

    if (util::str_eq_ci(trimmed, "netz an")) {
        add_message(false,
                    "Den Kill-Switch kann nur der Nutzer abschalten: Top-Bar, TT-Sec oder TT-Settings.");
        return;
    }

    if (util::str_eq_ci(trimmed, "netz status") || util::str_eq_ci(trimmed, "ip")) {
        ttos_net_info_t info{};
        ttnet_get_info(&info);
        if (!info.present) {
            add_message(false, "Keine Netzwerkkarte erkannt.");
            return;
        }
        char reply[256], ip_s[20], gw_s[20], dns_s[20];
        util::format_ipv4(info.ip, ip_s, sizeof(ip_s));
        util::format_ipv4(info.gateway, gw_s, sizeof(gw_s));
        util::format_ipv4(info.dns, dns_s, sizeof(dns_s));
        size_t rp = util::str_copy(reply, sizeof(reply), "Netz: ");
        rp = util::str_append(reply, rp, sizeof(reply), info.nic[0] ? info.nic : "e1000");
        rp = util::str_append(reply, rp, sizeof(reply), info.killswitch ? " | Kill-Switch AN" : " | Kill-Switch AUS");
        rp = util::str_append(reply, rp, sizeof(reply), "\nIP: ");
        if (info.configured) {
            rp = util::str_append(reply, rp, sizeof(reply), ip_s);
            rp = util::str_append_char(reply, rp, sizeof(reply), '/');
            rp = util::str_append_uint(reply, rp, sizeof(reply), info.prefix_len);
        } else {
            rp = util::str_append(reply, rp, sizeof(reply), "nicht konfiguriert");
        }
        rp = util::str_append(reply, rp, sizeof(reply), " | GW: ");
        rp = util::str_append(reply, rp, sizeof(reply), gw_s);
        rp = util::str_append(reply, rp, sizeof(reply), " | DNS: ");
        rp = util::str_append(reply, rp, sizeof(reply), dns_s);
        rp = util::str_append(reply, rp, sizeof(reply), "\nVerbindungen: ");
        util::str_append_uint(reply, rp, sizeof(reply), info.active_conns);
        add_message(false, reply);
        return;
    }

    if (util::str_starts_with_ci(trimmed, "scanne ")) {
        const char* arg = trimmed + 7;
        while (*arg != '\0' && util::is_space(*arg)) ++arg;
        char target[64];
        size_t ti = 0;
        while (arg[ti] != '\0' && !util::is_space(arg[ti]) && ti + 1 < sizeof(target)) {
            target[ti] = arg[ti];
            ++ti;
        }
        target[ti] = '\0';
        if (target[0] == '\0') {
            add_message(false, "Verwendung: scanne <ip>[/<p>] [ports]");
            return;
        }
        const char* ports = arg + ti;
        while (*ports != '\0' && util::is_space(*ports)) ++ports;
        util::enqueue_sec_scan(target, ports);
        Wm::launch("sec", nullptr);
        add_message(false, "Starte Scanner in TT-Sec.");
        return;
    }

    if (util::str_starts_with_ci(trimmed, "ping ")) {
        const char* arg = trimmed + 5;
        while (*arg != '\0' && util::is_space(*arg)) ++arg;
        if (*arg == '\0') {
            add_message(false, "Verwendung: ping <ip|name>");
            return;
        }
        char cmd[256];
        size_t cp = util::str_copy(cmd, sizeof(cmd), "ping ");
        util::str_append(cmd, cp, sizeof(cmd), arg);
        util::enqueue_term_command(cmd);
        Wm::launch("term", nullptr);
        add_message(false, "Starte Ping in TT-Term.");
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
        bool is_py = util::ends_with_ci(prog, ".py");
        bool is_js = util::ends_with_ci(prog, ".js") ||
                     util::ends_with_ci(prog, ".mjs") ||
                     util::ends_with_ci(prog, ".ts");
        if (is_py || is_js) {
            const char* rt_bin = is_py ? "/bin/python.elf" : "/bin/qjs.elf";
            const char* rt_cmd = is_py ? "python " : "qjs ";
            const char* rt_label = is_py ? "Python" : "QuickJS";
            if (Vfs::normalize("/home", prog, path, sizeof(path)) != TTOS_OK) {
                util::str_copy(path, sizeof(path), prog);
            }
            VfsStat st{};
            VfsStat rt_st{};
            if (Vfs::stat(path, &st) == TTOS_OK && st.file_type != fs::VFS_TYPE_DIR &&
                Vfs::stat(rt_bin, &rt_st) == TTOS_OK) {
                char cmd[Vfs::PATH_MAX + 64];
                size_t cp = util::str_copy(cmd, sizeof(cmd), rt_cmd);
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
                rp = util::str_append(reply, rp, sizeof(reply), " mit ");
                rp = util::str_append(reply, rp, sizeof(reply), rt_label);
                util::str_append(reply, rp, sizeof(reply), " in TT-Term.");
                add_message(false, reply);
                return;
            }
            char reply[300];
            size_t rp = util::str_copy(reply, sizeof(reply), is_py ? "Python" : "JS/TS");
            rp = util::str_append(reply, rp, sizeof(reply), "-Skript oder Runtime nicht gefunden: ");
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

    // 2. Host-AI bridge if connected
    if (ttai_state() == TTAI_STATE_CONNECTED) {
        int32_t id = ttai_submit(reinterpret_cast<const uint8_t*>(trimmed), len);
        if (id == TTOS_ERR_AGAIN) {
            add_message(false, "Bridge belegt, bitte gleich nochmal.");
            return;
        }
        if (id < 0) {
            add_message(false, Vfs::strerror(id));
            return;
        }
        active_req_id_ = id;
        active_read_off_ = 0;
        raw_answer_len_ = 0;
        has_snippet_ = false;
        if (st_) st_->raw_answer[0] = '\0';
        active_msg_idx_ = add_message(false, "");
        poll_bridge_stream();
        return;
    }

    // 3. Offline fallback
    add_message(false,
                "Das habe ich im Offline-Regelmodus nicht als Befehl erkannt.\n"
                "Tippe 'hilfe' fuer Befehle (z.B. 'oeffne code', 'scanne 10.0.2.2', 'ping 10.0.2.2').\n"
                "Host-Bridge nicht verbunden.");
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

    Rect sr = status_rect();
    c.fill_round_rect(sr.x, sr.y, sr.w, sr.h, 8, theme.surface_subtle);
    c.stroke_round_rect(sr.x, sr.y, sr.w, sr.h, 8, 1, theme.surface_border);
    ui::draw_badge(c, sr.x + 8, sr.y + 5, "AI", COLOR_INDIGO_ACCENT);

    int32_t st_ai = ttai_state();
    char st_txt[96];
    uint32_t st_col = theme.text_secondary;
    if (st_ai == TTAI_STATE_CONNECTED) {
        uint8_t model[49]{};
        size_t mlen = ttai_model(model, sizeof(model) - 1);
        if (mlen >= sizeof(model)) mlen = sizeof(model) - 1;
        model[mlen] = '\0';
        size_t p = util::str_copy(st_txt, sizeof(st_txt), "Host-KI: ");
        util::str_append(st_txt, p, sizeof(st_txt), reinterpret_cast<const char*>(model));
        st_col = COLOR_STATUS_OK;
    } else if (st_ai == TTAI_STATE_WAITING) {
        util::str_copy(st_txt, sizeof(st_txt),
                       "Host-Bridge wartet (COM2) - python scripts/ai_bridge.py starten");
        st_col = theme.text_secondary;
    } else if (st_ai == TTAI_STATE_BLOCKED) {
        util::str_copy(st_txt, sizeof(st_txt), "Bridge gesperrt (Kill-Switch)");
        st_col = COLOR_DANGER;
    } else {
        util::str_copy(st_txt, sizeof(st_txt), "Kein COM2 - Offline-Modus");
        st_col = theme.text_secondary;
    }
    c.push_clip(sr.x + 48, sr.y + 2, sr.w - 56, sr.h - 4);
    c.text(sr.x + 48, sr.y + 8, st_txt, st_col, true);
    c.pop_clip();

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
            if (cur_row >= first_row && cur_row < first_row + vis_rows) {
                int y = base_y + static_cast<int>(cur_row - first_row) * LINE_H;
                c.text(cr.x + 12, y, m.is_user ? "Du:" : "TT-AI:",
                       m.is_user ? theme.accent : COLOR_INDIGO_ACCENT, true);
            }
            ++cur_row;

            const char* body = m.text[0] ? m.text : ((active_req_id_ > 0 && i == active_msg_idx_) ? "..." : "");
            size_t pos = 0;
            if (body[0] == '\0') {
                ++cur_row;
            }
            while (body[pos] != '\0') {
                size_t seg_len = 0;
                while (body[pos + seg_len] != '\0' && body[pos + seg_len] != '\n') {
                    ++seg_len;
                }
                size_t sub_rows = (seg_len == 0) ? 1 : ((seg_len + cols - 1) / cols);
                for (size_t sr_i = 0; sr_i < sub_rows; ++sr_i) {
                    if (cur_row >= first_row && cur_row < first_row + vis_rows) {
                        int y = base_y + static_cast<int>(cur_row - first_row) * LINE_H;
                        size_t off = sr_i * cols;
                        size_t take = (seg_len > off) ? ((seg_len - off > cols) ? cols : (seg_len - off)) : 0;
                        if (take > 0) {
                            c.text_n(cr.x + 20, y, body + pos + off, take, theme.text_primary, false);
                        }
                    }
                    ++cur_row;
                }
                pos += seg_len;
                if (body[pos] == '\n') {
                    ++pos;
                }
            }
            ++cur_row;
        }
        c.pop_clip();

        Rect sb{cr.x + cr.w - 12, cr.y + 4, 8, cr.h - 8};
        ui::draw_scrollbar(c, sb, total_rows, vis_rows, first_row);
    }

    if (has_snippet_) {
        ui::draw_button(c, snippet_btn_rect(), "In TT-Code oeffnen", ButtonKind::SECONDARY, true);
    }

    bool focused = win_ ? win_->focused() : true;
    ui::draw_line_edit(c, input_rect(), input_, focused, "Befehl oder Frage (z.B. 'hilfe')...", false);
    if (active_req_id_ > 0) {
        ui::draw_button(c, send_rect(), "Abbrechen", ButtonKind::DANGER, true);
    } else {
        ui::draw_button(c, send_rect(), "Senden", ButtonKind::PRIMARY, true);
    }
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

    if (has_snippet_ && ui::rect_contains(snippet_btn_rect(), ev.x, ev.y)) {
        open_snippet_in_code();
        return;
    }

    if (ui::rect_contains(input_rect(), ev.x, ev.y)) {
        ui::line_edit_click(input_, input_rect(), ev.x);
        if (win_) win_->invalidate();
    } else if (ui::rect_contains(send_rect(), ev.x, ev.y)) {
        if (active_req_id_ > 0) {
            cancel_active_request();
        } else {
            char q[256];
            util::str_copy(q, sizeof(q), input_.text());
            input_.clear();
            process_query(q);
        }
    }
}

void AiApp::on_key(const KeyEvent& ev) {
    if (!ev.pressed) {
        return;
    }
    if (ev.special == KeySpecial::ESCAPE && active_req_id_ > 0) {
        cancel_active_request();
        return;
    }
    if (ev.special == KeySpecial::ENTER) {
        if (active_req_id_ > 0) {
            return;
        }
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
