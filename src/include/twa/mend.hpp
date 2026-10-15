#pragma once

#include <memory>

#include "talcite/root.hpp"
#include "talcite/skin.hpp"
#include "twa/hooked.hpp"
#include "twa/settings.hpp"

namespace twa::ui {

class Mend : public Hooked<talcite::ui::Root> {
public:
    Mend(Settings& settings, const talcite::ui::Skin& worn);

    ~Mend() override;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
