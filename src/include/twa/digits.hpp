#pragma once

#include <optional>

#include "talcite/field.hpp"

namespace twa::ui {

class Digits : public talcite::ui::Field {
public:
    Digits(int wide, std::optional<int> given);

    [[nodiscard]] std::optional<int> number() const;
};

}
