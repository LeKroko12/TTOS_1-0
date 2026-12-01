#include "apps/registry.hpp"
#include "apps/app_factories.hpp"
#include "apps/common/util.hpp"
#include "gui/wm.hpp"
#include "proc/proc.hpp"
#include "ttos/abi/sys.h"
#include "ttos/abi/types.h"

namespace ttos::apps {

namespace {

constexpr size_t APP_COUNT = 7;

const AppInfo REGISTRY[APP_COUNT] = {
    {
        "term",
        "TT-Term",
        ">_",
        0xFF1F2430U,
        720,
        440,
        "ttsh",
        create_term_app,
        nullptr,
    },
    {
        "code",
        "TT-Code",
        "{}",
        0xFF007AFFU,
        820,
        540,
        "txt py js ts c h cpp hpp rs md cfg conf ttsh",
        nullptr,
        "/bin/tt_code.elf",
    },
    {
        "files",
        "TT-Files",
        "[]",
        0xFF34AADCU,
        760,
        480,
        nullptr,
        nullptr,
        "/bin/tt_files.elf",
    },
    {
        "sec",
        "TT-Sec",
        "#",
        0xFFFF3B30U,
        780,
        500,
        nullptr,
        create_sec_app,
        nullptr,
    },
    {
        "ai",
        "TT-AI",
        "AI",
        0xFF5856D6U,
        600,
        460,
        nullptr,
        nullptr,
        "/bin/tt_ai.elf",
    },
    {
        "monitor",
        "TT-Monitor",
        "%",
        0xFF28CD41U,
        760,
        480,
        nullptr,
        nullptr,
        "/bin/tt_monitor.elf",
    },
    {
        "settings",
        "TT-Settings",
        "*",
        0xFF8E8E93U,
        760,
        520,
        nullptr,
        nullptr,
        "/bin/tt_settings.elf",
    },
};

bool extensions_contain(const char* exts, const char* ext) {
    if (!exts || !ext || !*ext) {
        return false;
    }
    const char* p = exts;
    while (*p != '\0') {
        while (*p == ' ') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        const char* tok_start = p;
        while (*p != '\0' && *p != ' ') {
            ++p;
        }
        size_t tok_len = static_cast<size_t>(p - tok_start);
        size_t ext_len = util::str_len(ext);
        if (tok_len == ext_len) {
            bool match = true;
            for (size_t i = 0; i < tok_len; ++i) {
                if (util::char_lower(tok_start[i]) != util::char_lower(ext[i])) {
                    match = false;
                    break;
                }
            }
            if (match) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

size_t app_count() {
    return APP_COUNT;
}

const AppInfo* app_at(size_t index) {
    if (index >= APP_COUNT) {
        return nullptr;
    }
    return &REGISTRY[index];
}

const AppInfo* app_find(const char* id) {
    if (!id) {
        return nullptr;
    }
    for (size_t i = 0; i < APP_COUNT; ++i) {
        if (util::str_eq(REGISTRY[i].id, id)) {
            return &REGISTRY[i];
        }
    }
    return nullptr;
}

const AppInfo* app_for_path(const char* abs_path) {
    const char* ext = util::extname_ptr(abs_path);
    if (!ext) {
        return nullptr;
    }
    for (size_t i = 0; i < APP_COUNT; ++i) {
        if (extensions_contain(REGISTRY[i].extensions, ext)) {
            return &REGISTRY[i];
        }
    }
    return nullptr;
}

int32_t app_handoff(const char* app_id, uint32_t kind, const char* text, size_t len) {
    if (!app_id || !*app_id) {
        return TTOS_ERR_NOENT;
    }
    const AppInfo* info = app_find(app_id);
    if (!info) {
        return TTOS_ERR_NOENT;
    }

    if (util::str_eq(app_id, "term") && kind == TTOS_HANDOFF_TERM_LINE) {
        if (!text || len == 0 || len > 255) {
            return TTOS_ERR_INVAL;
        }
        for (size_t i = 0; i < len; ++i) {
            if (static_cast<uint8_t>(text[i]) < 0x20U) {
                return TTOS_ERR_INVAL;
            }
        }
        char line[256];
        util::mem_copy(line, text, len);
        line[len] = '\0';

        char sender[32];
        uint32_t src_pid = ttos::gui::Wm::focused_pid();
        if (src_pid == 0) {
            util::str_copy(sender, sizeof(sender), "Desktop");
        } else {
            bool resolved = false;
            static ttos::gui::WinListEntry s_wins[16];
            size_t wn = ttos::gui::Wm::list_windows(s_wins, 16);
            for (size_t i = 0; i < wn; ++i) {
                if (s_wins[i].owner_pid == src_pid) {
                    const AppInfo* src_app = app_find(s_wins[i].app_id);
                    if (src_app && src_app->title && src_app->title[0] != '\0') {
                        util::str_copy(sender, sizeof(sender), src_app->title);
                        resolved = true;
                        break;
                    }
                }
            }
            if (!resolved) {
                if (!ttos::proc::name_of(src_pid, sender, sizeof(sender)) || sender[0] == '\0') {
                    util::str_copy(sender, sizeof(sender), "App");
                }
            }
        }

        util::enqueue_term_handoff(line, sender);
        util::secure_zero(line, sizeof(line));
        int64_t lrc = ttos::gui::Wm::launch_ex("term", nullptr);
        return (lrc < 0) ? static_cast<int32_t>(lrc) : TTOS_OK;
    }

    if (util::str_eq(app_id, "sec") && kind == TTOS_HANDOFF_SEC_SCAN) {
        if (!text || len == 0 || len > 191) {
            return TTOS_ERR_INVAL;
        }
        for (size_t i = 0; i < len; ++i) {
            uint8_t b = static_cast<uint8_t>(text[i]);
            if (b < 0x20U || b > 0x7EU) {
                return TTOS_ERR_INVAL;
            }
        }
        char buf[192];
        util::mem_copy(buf, text, len);
        buf[len] = '\0';

        size_t pos = 0;
        while (pos < len && buf[pos] == ' ') {
            ++pos;
        }
        char target[64];
        size_t ti = 0;
        while (pos < len && buf[pos] != ' ' && ti + 1 < sizeof(target)) {
            target[ti++] = buf[pos++];
        }
        target[ti] = '\0';
        if (target[0] == '\0') {
            return TTOS_ERR_INVAL;
        }
        while (pos < len && buf[pos] == ' ') {
            ++pos;
        }
        char ports[128];
        size_t pi = 0;
        while (pos < len && pi + 1 < sizeof(ports)) {
            ports[pi++] = buf[pos++];
        }
        while (pi > 0 && ports[pi - 1] == ' ') {
            --pi;
        }
        ports[pi] = '\0';

        util::enqueue_sec_scan(target, ports);
        int64_t lrc = ttos::gui::Wm::launch_ex("sec", nullptr);
        return (lrc < 0) ? static_cast<int32_t>(lrc) : TTOS_OK;
    }

    return TTOS_ERR_INVAL;
}

} // namespace ttos::apps
