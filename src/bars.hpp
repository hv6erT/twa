#pragma once

#include <memory>
#include <string>

#include "talcite/event.hpp"
#include "talcite/legend.hpp"
#include "talcite/legenditem.hpp"
#include "talcite/menuitem.hpp"

namespace twa::ui {

[[nodiscard]] std::shared_ptr<talcite::ui::MenuItem> itemed(const std::string& said, const std::string& key,
                                                            std::string hint = {});

std::shared_ptr<talcite::ui::LegendItem> tagged(talcite::ui::Legend& legend, const char* section,
                                                talcite::ui::Code key, const char* text);

std::shared_ptr<talcite::ui::LegendItem> lively(talcite::ui::Legend& legend, const char* section,
                                                talcite::ui::Code key, const char* text);

void blank(talcite::ui::Legend& legend, talcite::ui::Code key);

}
