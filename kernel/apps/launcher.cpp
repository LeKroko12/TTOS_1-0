#include "apps/registry.hpp"
#include "apps/common/util.hpp"
#include "fs/vfs.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/types.h"

namespace ttos::apps {

namespace {

using ttos::fs::Vfs;
using ttos::fs::VfsDirEntry;
using ttos::gui::Wm;

constexpr size_t HOME_SCAN_NODE_LIMIT = 200;
constexpr size_t DIR_LIST_CAP         = 64;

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
        match_bin_programs(q, out, limit, count);
        match_home_files(q, out, limit, count);
    }

    if (count < max) {
        char subtitle[64];
        if (ttai_state() == TTAI_STATE_CONNECTED) {
            uint8_t model[49]{};
            size_t mlen = ttai_model(model, sizeof(model) - 1);
            if (mlen >= sizeof(model)) {
                mlen = sizeof(model) - 1;
            }
            model[mlen] = '\0';
            size_t sp = util::str_copy(subtitle, sizeof(subtitle), "Host-KI: ");
            util::str_append(subtitle, sp, sizeof(subtitle), reinterpret_cast<const char*>(model));
        } else {
            util::str_copy(subtitle, sizeof(subtitle), "Offline-Assistent");
        }
        init_result(out[count++], LaunchKind::ASSISTANT, "TT-AI fragen", subtitle, ai_query);
    }

    return count;
}

void launcher_activate(const LaunchResult& result) {
    switch (result.kind) {
        case LaunchKind::APP:
            Wm::launch(result.target, nullptr);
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
        case LaunchKind::ASSISTANT:
            util::enqueue_ai_query(result.target);
            Wm::launch("ai", nullptr);
            break;
    }
}

} // namespace ttos::apps
