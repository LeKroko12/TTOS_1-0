#pragma once

#include "gui/ui.hpp"

namespace ttos::apps {

ttos::ui::App* create_term_app();
ttos::ui::App* create_code_app();
ttos::ui::App* create_files_app();
ttos::ui::App* create_sec_app();
ttos::ui::App* create_ai_app();
ttos::ui::App* create_monitor_app();
ttos::ui::App* create_settings_app();

} // namespace ttos::apps
