#pragma once

#include <memory>
#include <string>

#include "talcite/form.hpp"
#include "twa/card.hpp"
#include "twa/convention.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

class IdentityDialog : public Hooked<talcite::ui::Form> {
public:
    IdentityDialog(const std::string& name, shelf::Realm realm, const shelf::Identity& given);

    ~IdentityDialog() override;

    [[nodiscard]] shelf::Identity value() const;

    [[nodiscard]] bool changed() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
