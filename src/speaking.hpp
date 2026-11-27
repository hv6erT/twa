#pragma once

#include <memory>
#include <string>
#include <vector>

#include "tal/task.hpp"
#include "tal/texts.hpp"

#include "translations.hpp"

namespace twa {

[[nodiscard]] tal::Task<void> spoken(std::string wanted, std::shared_ptr<const Translations> from = nullptr);

[[nodiscard]] std::vector<tal::Spoken> carried_languages();

[[nodiscard]] std::string system_language();

}
