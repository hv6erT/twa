#pragma once

#include <string>

#include "twa/shelf.hpp"

namespace twa::ui {

[[nodiscard]] std::string composition(const shelf::Item& item);

[[nodiscard]] std::string sheet(const shelf::Item& item);

}
