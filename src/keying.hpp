#pragma once

#include <memory>
#include <string>

#include "talcite/field.hpp"
#include "talcite/grid.hpp"
#include "talcite/tick.hpp"
#include "twa/hooked.hpp"
#include "twa/invitation.hpp"
#include "twa/lang.hpp"

namespace twa::ui {

struct Keying {
    std::shared_ptr<talcite::ui::Field> key;
    std::shared_ptr<talcite::ui::Tick> show;
    std::shared_ptr<talcite::ui::Field> reaches;
    Hooks heard;
};

[[nodiscard]] Keying keying(const Lang& said);

void rowed(talcite::ui::Grid& rows, const Keying& one, const Lang& said, const char* hint_section);

[[nodiscard]] std::string recognized(Keying& one);

}
