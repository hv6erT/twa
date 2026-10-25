#pragma once

#include <memory>
#include <string>

#include "talcite/event.hpp"
#include "talcite/keybar.hpp"
#include "talcite/keybaritem.hpp"
#include "talcite/menuitem.hpp"

namespace twa::ui {

[[nodiscard]] std::shared_ptr<talcite::ui::MenuItem> itemed(const std::string& said, const std::string& key,
                                                            std::string hint = {});

std::shared_ptr<talcite::ui::KeyBarItem> tagged(talcite::ui::KeyBar& bar, const char* section,
                                                talcite::ui::Code key, const char* text);

std::shared_ptr<talcite::ui::KeyBarItem> lively(talcite::ui::KeyBar& bar, const char* section,
                                                talcite::ui::Code key, const char* text);

void blank(talcite::ui::KeyBar& bar, talcite::ui::Code key);

}
