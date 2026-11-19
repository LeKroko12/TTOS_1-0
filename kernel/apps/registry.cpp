#include "apps/registry.hpp"
#include "apps/app_factories.hpp"
#include "apps/common/util.hpp"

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
    },
    {
        "code",
        "TT-Code",
        "{}",
        0xFF007AFFU,
        820,
        540,
        "txt py js ts c h cpp hpp rs md cfg conf ttsh",
        create_code_app,
    },
    {
        "files",
        "TT-Files",
        "[]",
        0xFF34AADCU,
        760,
        480,
        nullptr,
        create_files_app,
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
    },
    {
        "ai",
        "TT-AI",
        "AI",
        0xFF5856D6U,
        600,
        460,
        nullptr,
        create_ai_app,
    },
    {
        "monitor",
        "TT-Monitor",
        "%",
        0xFF28CD41U,
        760,
        480,
        nullptr,
        create_monitor_app,
    },
    {
        "settings",
        "TT-Settings",
        "*",
        0xFF8E8E93U,
        640,
        460,
        nullptr,
        create_settings_app,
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

} // namespace ttos::apps
