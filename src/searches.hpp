#pragma once

#include <string_view>
#include <vector>

#include "talcite/seam.hpp"
#include "twa/convention.hpp"
#include "twa/plan.hpp"
#include "twa/settings.hpp"
#include "twa/source.hpp"

namespace twa::ui {

[[nodiscard]] std::string_view listed_in(shelf::Realm realm);

[[nodiscard]] bool serves(const shelf::Source& one, shelf::Realm realm);

[[nodiscard]] shelf::Search searched(const Settings& settings, const std::vector<talcite::Seam<shelf::Source>>& sources,
                                     shelf::Realm realm);

}
