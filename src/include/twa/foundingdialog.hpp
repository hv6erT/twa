#pragma once

#include <memory>

#include "talcite/form.hpp"
#include "twa/history.hpp"
#include "twa/hooked.hpp"
#include "twa/shelf.hpp"

namespace twa::ui {

class FoundingDialog : public Hooked<talcite::ui::Form> {
public:
    FoundingDialog(shelf::Inspection guess, shelf::Den den, shelf::Hoard hoard, shelf::Library start);

    ~FoundingDialog() override;

    [[nodiscard]] shelf::Library value() const;

    [[nodiscard]] bool changed() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
