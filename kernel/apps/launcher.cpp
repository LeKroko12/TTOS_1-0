#include "apps/registry.hpp"
#include "apps/common/util.hpp"
#include "fs/vfs.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "ttos/abi/ai.h"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/sys.h"
#include "ttos/abi/types.h"

namespace ttos::apps {

namespace {

using ttos::fs::Vfs;
using ttos::fs::VfsDirEntry;
using ttos::gui::Wm;

constexpr size_t HOME_SCAN_NODE_LIMIT = 200;
constexpr size_t DIR_LIST_CAP         = 64;

struct InlineAnswerState {
    AnswerState state;
    int32_t     req_id;
    size_t      read_off;
    size_t      buf_len;
    size_t      chunks;
    bool        truncated;
    char        question[256];
    char        buf[4096];
};

InlineAnswerState g_answer{};
ttos_desk_handoff_t g_launcher_handoff{};

const char* error_text_for_submit(int32_t err) {
    switch (err) {
        case TTOS_ERR_AGAIN:   return "KI belegt, bitte gleich nochmal";
        case TTOS_ERR_NOENT:   return "Lokale Engine nicht verfuegbar.";
        case TTOS_ERR_NETDOWN: return "Host-Bridge nicht verbunden.";
        case TTOS_ERR_PERM:    return "Host-Route gesperrt (Einstellung: lokal).";
        default:               return Vfs::strerror(err);
    }
}

void reset_answer_state() {
    util::mem_zero(&g_answer, sizeof(g_answer));
    g_answer.state = AnswerState::IDLE;
}

void init_result(LaunchResult& r, LaunchKind kind, const char* title, const char* subtitle, const char* target) {
    util::mem_zero(&r, sizeof(r));
    r.kind = kind;
    util::str_copy(r.title, sizeof(r.title), title);
    util::str_copy(r.subtitle, sizeof(r.subtitle), subtitle);
    util::str_copy(r.target, sizeof(r.target), target);
}

void trim_query(const char* src, char* dst, size_t cap) {
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    while (*src != '\0' && util::is_space(*src)) {
        ++src;
    }
    size_t len = util::str_copy(dst, cap, src);
    while (len > 0 && util::is_space(dst[len - 1])) {
        dst[--len] = '\0';
    }
}

void match_apps(const char* q, LaunchResult* out, size_t limit, size_t& count) {
    size_t n = app_count();
    bool is_prefix[16]{};

    for (size_t i = 0; i < n && i < 16 && count < limit; ++i) {
        const AppInfo* app = app_at(i);
        if (!app) {
            continue;
        }
        if (q[0] == '\0' || util::str_starts_with_ci(app->id, q) || util::str_starts_with_ci(app->title, q)) {
            is_prefix[i] = true;
            init_result(out[count++], LaunchKind::APP, app->title, "Built-in App", app->id);
        }
    }

    if (q[0] == '\0') {
        return;
    }

    for (size_t i = 0; i < n && i < 16 && count < limit; ++i) {
        if (is_prefix[i]) {
            continue;
        }
        const AppInfo* app = app_at(i);
        if (!app) {
            continue;
        }
        if (util::str_contains_ci(app->id, q) || util::str_contains_ci(app->title, q)) {
            init_result(out[count++], LaunchKind::APP, app->title, "Built-in App", app->id);
        }
    }
}

constexpr const char* TARGET_POWEROFF = "__poweroff";
constexpr const char* TARGET_REBOOT   = "__reboot";

void match_power_actions(const char* q, LaunchResult* out, size_t limit, size_t& count) {
    if (!q || q[0] == '\0' || count >= limit) {
        return;
    }
    size_t qlen = util::str_len(q);
    bool hit_poweroff = util::str_starts_with_ci(q, "herunter") ||
                        util::str_starts_with_ci(q, "shutdown") ||
                        (qlen >= 3 && (util::str_starts_with_ci("herunterfahren", q) ||
                                       util::str_starts_with_ci("shutdown", q)));
    bool hit_reboot   = util::str_starts_with_ci(q, "neustart") ||
                        util::str_starts_with_ci(q, "reboot") ||
                        (qlen >= 3 && (util::str_starts_with_ci("neustart", q) ||
                                       util::str_starts_with_ci("reboot", q)));
    if (hit_poweroff && count < limit) {
        init_result(out[count++], LaunchKind::APP, "Herunterfahren", "System ausschalten", TARGET_POWEROFF);
    }
    if (hit_reboot && count < limit) {
        init_result(out[count++], LaunchKind::APP, "Neustart", "System neu starten", TARGET_REBOOT);
    }
}

void match_bin_programs(const char* q, LaunchResult* out, size_t limit, size_t& count) {
    if (q[0] == '\0' || count >= limit) {
        return;
    }
    auto* entries = static_cast<VfsDirEntry*>(kmalloc(sizeof(VfsDirEntry) * DIR_LIST_CAP));
    if (!entries) {
        return;
    }

    size_t bin_cnt = 0;
    if (Vfs::list("/bin", entries, DIR_LIST_CAP, &bin_cnt) == TTOS_OK) {
        bool matched_prefix[DIR_LIST_CAP]{};
        for (int pass = 0; pass < 2 && count < limit; ++pass) {
            for (size_t i = 0; i < bin_cnt && count < limit; ++i) {
                if (entries[i].file_type == ttos::fs::VFS_TYPE_DIR) {
                    continue;
                }
                if (!util::ends_with_ci(entries[i].name, ".elf")) {
                    continue;
                }
                if (pass == 1 && matched_prefix[i]) {
                    continue;
                }
                bool hit = (pass == 0)
                    ? util::str_starts_with_ci(entries[i].name, q)
                    : util::str_contains_ci(entries[i].name, q);
                if (!hit) {
                    continue;
                }
                if (pass == 0) {
                    matched_prefix[i] = true;
                }

                char stem[48];
                util::str_copy(stem, sizeof(stem), entries[i].name);
                size_t sl = util::str_len(stem);
                if (sl > 4) {
                    stem[sl - 4] = '\0';
                }

                char full_path[256];
                util::join_path("/bin", entries[i].name, full_path, sizeof(full_path));
                init_result(out[count++], LaunchKind::PROGRAM, stem, "Programm (/bin)", full_path);
            }
        }
    }

    kfree(entries);
}

struct HomeScanState {
    char        dir_queue[HOME_SCAN_NODE_LIMIT][256];
    VfsDirEntry dir_entries[DIR_LIST_CAP];
    LaunchResult prefix_hits[16];
    LaunchResult sub_hits[16];
};

void match_home_files(const char* q, LaunchResult* out, size_t limit, size_t& count) {
    if (q[0] == '\0' || count >= limit || !Vfs::is_unlocked()) {
        return;
    }

    auto* scan = static_cast<HomeScanState*>(kzalloc(sizeof(HomeScanState)));
    if (!scan) {
        return;
    }

    size_t q_head = 0;
    size_t q_tail = 0;
    util::str_copy(scan->dir_queue[q_tail++], 256, "/home");

    size_t checked_nodes = 0;
    size_t prefix_count  = 0;
    size_t sub_count     = 0;

    while (q_head < q_tail && checked_nodes < HOME_SCAN_NODE_LIMIT) {
        const char* cur_dir = scan->dir_queue[q_head++];
        size_t n = 0;
        if (Vfs::list(cur_dir, scan->dir_entries, DIR_LIST_CAP, &n) != TTOS_OK) {
            continue;
        }
        for (size_t i = 0; i < n && checked_nodes < HOME_SCAN_NODE_LIMIT; ++i) {
            ++checked_nodes;
            const VfsDirEntry& ent = scan->dir_entries[i];

            char full_path[256];
            util::join_path(cur_dir, ent.name, full_path, sizeof(full_path));

            if (util::str_starts_with_ci(ent.name, q)) {
                if (prefix_count < 16) {
                    init_result(scan->prefix_hits[prefix_count++], LaunchKind::FILE,
                                ent.name, full_path, full_path);
                }
            } else if (util::str_contains_ci(ent.name, q)) {
                if (sub_count < 16) {
                    init_result(scan->sub_hits[sub_count++], LaunchKind::FILE,
                                ent.name, full_path, full_path);
                }
            }

            if (ent.file_type == ttos::fs::VFS_TYPE_DIR && q_tail < HOME_SCAN_NODE_LIMIT) {
                util::str_copy(scan->dir_queue[q_tail++], 256, full_path);
            }
        }
    }

    for (size_t i = 0; i < prefix_count && count < limit; ++i) {
        out[count++] = scan->prefix_hits[i];
    }
    for (size_t i = 0; i < sub_count && count < limit; ++i) {
        out[count++] = scan->sub_hits[i];
    }

    kfree(scan);
}

} // namespace

size_t launcher_query(const char* query, LaunchResult* out, size_t max) {
    if (!out || max == 0) {
        return 0;
    }

    char q[256];
    trim_query(query, q, sizeof(q));

    size_t count = 0;
    size_t limit = (max > 1) ? (max - 1) : 1;

    const char* ai_query = q;
    if (q[0] == '?') {
        ai_query = q + 1;
        while (*ai_query != '\0' && util::is_space(*ai_query)) {
            ++ai_query;
        }
    } else if (q[0] == '>') {
        const char* cmd = q + 1;
        while (*cmd != '\0' && util::is_space(*cmd)) {
            ++cmd;
        }
        if (*cmd != '\0' && count < limit) {
            init_result(out[count++], LaunchKind::COMMAND, cmd, "Befehl in TT-Term ausfuehren", cmd);
        }
    } else {
        match_apps(q, out, limit, count);
        match_power_actions(q, out, limit, count);
        match_bin_programs(q, out, limit, count);
        match_home_files(q, out, limit, count);
    }

    if (count < max) {
        char subtitle[64];
        launcher_answer_status(subtitle, sizeof(subtitle));
        init_result(out[count++], LaunchKind::ASSISTANT, "TT-AI fragen", subtitle, ai_query);
    }

    return count;
}

void launcher_activate(const LaunchResult& result) {
    switch (result.kind) {
        case LaunchKind::APP:
            if (util::str_eq(result.target, TARGET_POWEROFF)) {
                Wm::show_power_dialog(false);
            } else if (util::str_eq(result.target, TARGET_REBOOT)) {
                Wm::show_power_dialog(true);
            } else {
                Wm::launch(result.target, nullptr);
            }
            break;
        case LaunchKind::FILE:
            Wm::open_path(result.target);
            break;
        case LaunchKind::PROGRAM:
            Wm::launch("term", result.target);
            break;
        case LaunchKind::COMMAND:
            util::enqueue_term_command(result.target);
            Wm::launch("term", nullptr);
            break;
        case LaunchKind::ASSISTANT: {
            size_t tlen = util::str_len(result.target);
            if (tlen == 0) {
                Wm::launch("ai", nullptr);
            } else {
                if (tlen > TTOS_AI_PROMPT_MAX) {
                    tlen = TTOS_AI_PROMPT_MAX;
                }
                util::mem_zero(&g_launcher_handoff, sizeof(g_launcher_handoff));
                util::str_copy(g_launcher_handoff.app_id, sizeof(g_launcher_handoff.app_id), "ai");
                g_launcher_handoff.kind     = TTOS_HANDOFF_AI_QUERY;
                g_launcher_handoff.flags    = 0;
                g_launcher_handoff.text_len = static_cast<uint32_t>(tlen);
                g_launcher_handoff.split    = 0;
                util::mem_copy(g_launcher_handoff.text, result.target, tlen);
                Wm::handoff(0, g_launcher_handoff);
                util::secure_zero(&g_launcher_handoff, sizeof(g_launcher_handoff));
            }
            break;
        }
    }
}

bool launcher_answer_start(const char* text) {
    if (!text) {
        return false;
    }
    const char* p = text;
    while (*p != '\0' && util::is_space(*p)) {
        ++p;
    }
    if (*p == '?') {
        ++p;
        while (*p != '\0' && util::is_space(*p)) {
            ++p;
        }
    }
    char trimmed[256];
    size_t qlen = util::str_copy(trimmed, sizeof(trimmed), p);
    while (qlen > 0 && util::is_space(trimmed[qlen - 1])) {
        trimmed[--qlen] = '\0';
    }
    if (qlen == 0 || util::is_ai_system_command(trimmed)) {
        return false;
    }

    launcher_answer_cancel();
    util::str_copy(g_answer.question, sizeof(g_answer.question), trimmed);

    ttos_ai_params_t params{};
    params.route             = TTOS_AI_ROUTE_DEFAULT;
    params.max_tokens        = 0;
    params.temperature_milli = TTOS_AI_TEMP_DEFAULT;
    params.top_p_milli       = 0;
    params.seed              = 0;
    params.model[0]          = '\0';

    int32_t id = ttai_submit_ex(0, &params, reinterpret_cast<const uint8_t*>(trimmed), qlen);
    if (id > 0) {
        g_answer.state     = AnswerState::RUNNING;
        g_answer.req_id    = id;
        g_answer.read_off  = 0;
        g_answer.buf_len   = 0;
        g_answer.chunks    = 0;
        g_answer.truncated = false;
        g_answer.buf[0]    = '\0';
    } else {
        g_answer.state    = AnswerState::ERROR;
        g_answer.req_id   = 0;
        g_answer.read_off = 0;
        g_answer.buf_len  = util::str_copy(g_answer.buf, sizeof(g_answer.buf), error_text_for_submit(id));
    }
    return true;
}

AnswerState launcher_answer_poll(char* out, size_t cap) {
    if (g_answer.state == AnswerState::RUNNING && g_answer.req_id > 0) {
        if (!g_answer.truncated) {
            while (g_answer.buf_len < sizeof(g_answer.buf) - 1) {
                uint8_t chunk[512];
                size_t avail = (sizeof(g_answer.buf) - 1) - g_answer.buf_len;
                size_t to_read = (avail < sizeof(chunk)) ? avail : sizeof(chunk);
                int32_t status = TTAI_REQ_RUNNING;
                int64_t n = ttai_read(g_answer.req_id, g_answer.read_off, chunk, to_read, &status);
                if (n < 0) {
                    g_answer.state   = AnswerState::ERROR;
                    g_answer.req_id  = 0;
                    g_answer.buf_len = util::str_copy(g_answer.buf, sizeof(g_answer.buf),
                                                      Vfs::strerror(static_cast<int>(n)));
                    break;
                }
                if (n > 0) {
                    size_t un = static_cast<size_t>(n);
                    size_t take = (status == TTAI_REQ_RUNNING)
                        ? util::utf8_complete_prefix_len(chunk, un)
                        : un;
                    if (take > 0) {
                        util::mem_copy(g_answer.buf + g_answer.buf_len, chunk, take);
                        g_answer.buf_len += take;
                        g_answer.buf[g_answer.buf_len] = '\0';
                        g_answer.read_off += take;
                        ++g_answer.chunks;
                    }
                    if (take == 0 && status == TTAI_REQ_RUNNING) {
                        break;
                    }
                    if (g_answer.buf_len >= sizeof(g_answer.buf) - 1) {
                        uint8_t dummy = 0;
                        int32_t st2 = TTAI_REQ_RUNNING;
                        int64_t more = ttai_read(g_answer.req_id, g_answer.read_off, &dummy, 1, &st2);
                        if (more > 0 || st2 == TTAI_REQ_RUNNING) {
                            g_answer.truncated = true;
                        }
                        status = st2;
                    }
                }
                if (status == TTAI_REQ_ERROR) {
                    uint8_t err_buf[256];
                    int32_t st2 = TTAI_REQ_ERROR;
                    int64_t en = ttai_read(g_answer.req_id, 0, err_buf, sizeof(err_buf) - 1, &st2);
                    g_answer.state  = AnswerState::ERROR;
                    g_answer.req_id = 0;
                    if (en > 0) {
                        err_buf[en] = '\0';
                        g_answer.buf_len = util::str_copy(g_answer.buf, sizeof(g_answer.buf),
                                                          reinterpret_cast<const char*>(err_buf));
                    } else {
                        g_answer.buf_len = util::str_copy(g_answer.buf, sizeof(g_answer.buf),
                                                          "Fehler bei KI-Anfrage.");
                    }
                    break;
                }
                if (status == TTAI_REQ_DONE &&
                    (n == 0 || g_answer.truncated || g_answer.buf_len >= sizeof(g_answer.buf) - 1)) {
                    g_answer.state  = AnswerState::DONE;
                    g_answer.req_id = 0;
                    break;
                }
                if (n == 0) {
                    break;
                }
            }
        } else {
            uint8_t dummy = 0;
            int32_t status = TTAI_REQ_RUNNING;
            int64_t rc = ttai_read(g_answer.req_id, g_answer.read_off, &dummy, 0, &status);
            if (rc < 0) {
                g_answer.state   = AnswerState::ERROR;
                g_answer.req_id  = 0;
                g_answer.buf_len = util::str_copy(g_answer.buf, sizeof(g_answer.buf),
                                                  Vfs::strerror(static_cast<int>(rc)));
            } else if (status == TTAI_REQ_DONE) {
                g_answer.state  = AnswerState::DONE;
                g_answer.req_id = 0;
            } else if (status == TTAI_REQ_ERROR) {
                uint8_t err_buf[256];
                int32_t st2 = TTAI_REQ_ERROR;
                int64_t en = ttai_read(g_answer.req_id, 0, err_buf, sizeof(err_buf) - 1, &st2);
                g_answer.state  = AnswerState::ERROR;
                g_answer.req_id = 0;
                if (en > 0) {
                    err_buf[en] = '\0';
                    g_answer.buf_len = util::str_copy(g_answer.buf, sizeof(g_answer.buf),
                                                      reinterpret_cast<const char*>(err_buf));
                } else {
                    g_answer.buf_len = util::str_copy(g_answer.buf, sizeof(g_answer.buf),
                                                      "Fehler bei KI-Anfrage.");
                }
            }
        }
    }

    if (out && cap > 0) {
        if (g_answer.state == AnswerState::IDLE) {
            out[0] = '\0';
        } else {
            size_t fit = util::utf8_fit_len(g_answer.buf, g_answer.buf_len, cap - 1);
            util::mem_copy(out, g_answer.buf, fit);
            out[fit] = '\0';
        }
    }
    return g_answer.state;
}

size_t launcher_answer_status(char* out, size_t cap) {
    if (!out || cap == 0) {
        return 0;
    }
    ttos_ai_info_t info{};
    ttai_get_info(&info);
    if (info.route == TTOS_AI_ROUTE_LOCAL && info.local_state != TTOS_AI_LOCAL_NONE) {
        char model[TTOS_AI_MODEL_NAME_MAX];
        if (info.local_model[0] != '\0') {
            util::str_copy(model, sizeof(model), info.local_model);
        } else if (!util::resolve_default_model_name(model, sizeof(model))) {
            util::str_copy(model, sizeof(model), "lokal");
        }
        size_t p = util::str_copy(out, cap, "Lokal: ");
        return util::str_append(out, p, cap, model);
    }
    if (info.route == TTOS_AI_ROUTE_HOST && info.host_state == TTAI_STATE_CONNECTED) {
        size_t p = util::str_copy(out, cap, "Host-KI: ");
        return util::str_append(out, p, cap, info.host_model);
    }
    return util::str_copy(out, cap, "Offline-Assistent");
}

void launcher_answer_cancel() {
    if (g_answer.state == AnswerState::RUNNING && g_answer.req_id > 0) {
        ttai_cancel(g_answer.req_id);
    }
    reset_answer_state();
}

void launcher_answer_to_ai() {
    if (g_answer.state != AnswerState::IDLE && g_answer.question[0] != '\0') {
        bool is_done = (g_answer.state == AnswerState::DONE);
        if (g_answer.state == AnswerState::RUNNING && g_answer.req_id > 0) {
            ttai_cancel(g_answer.req_id);
        }
        size_t q_len = util::str_len(g_answer.question);
        if (q_len > 255) {
            q_len = 255;
        }
        size_t max_a = (TTOS_HANDOFF_TEXT_MAX > q_len) ? (TTOS_HANDOFF_TEXT_MAX - q_len) : 0;
        size_t a_len = (g_answer.buf_len < max_a) ? g_answer.buf_len : max_a;

        util::mem_zero(&g_launcher_handoff, sizeof(g_launcher_handoff));
        util::str_copy(g_launcher_handoff.app_id, sizeof(g_launcher_handoff.app_id), "ai");
        if (a_len == 0 && !is_done) {
            g_launcher_handoff.kind     = TTOS_HANDOFF_AI_QUERY;
            g_launcher_handoff.flags    = 0;
            g_launcher_handoff.text_len = static_cast<uint32_t>(q_len);
            g_launcher_handoff.split    = 0;
            util::mem_copy(g_launcher_handoff.text, g_answer.question, q_len);
        } else {
            if (a_len == 0) {
                g_launcher_handoff.text[q_len] = ' ';
                a_len = 1;
            } else {
                util::mem_copy(g_launcher_handoff.text + q_len, g_answer.buf, a_len);
            }
            util::mem_copy(g_launcher_handoff.text, g_answer.question, q_len);
            g_launcher_handoff.kind     = TTOS_HANDOFF_AI_ANSWER;
            g_launcher_handoff.flags    = is_done ? TTOS_HANDOFF_F_COMPLETE : 0;
            g_launcher_handoff.text_len = static_cast<uint32_t>(q_len + a_len);
            g_launcher_handoff.split    = static_cast<uint32_t>(q_len);
        }
        Wm::handoff(0, g_launcher_handoff);
        util::secure_zero(&g_launcher_handoff, sizeof(g_launcher_handoff));
        reset_answer_state();
        return;
    }
    reset_answer_state();
    Wm::launch("ai", nullptr);
}

} // namespace ttos::apps
