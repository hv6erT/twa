#pragma once

#include <memory>

#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/skin.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

class Screen : public Hooked<talcite::ui::Root> {
public:
    [[nodiscard]] virtual const std::shared_ptr<talcite::ui::Modals>& modals() const = 0;

    virtual void leave() = 0;

    virtual void tune(const talcite::ui::Skin& worn) = 0;
};

}
