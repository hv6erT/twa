#pragma once

#include <memory>

#include "talcite/form.hpp"
#include "twa/history.hpp"
#include "twa/hooked.hpp"
#include "twa/shelf.hpp"

namespace twa::ui {

class LibraryDialog : public Hooked<talcite::ui::Form> {
public:
    LibraryDialog(shelf::Library library, shelf::Den den, shelf::Hoard hoard, shelf::Library defaults);

    ~LibraryDialog() override;

    [[nodiscard]] shelf::Library value() const;

    [[nodiscard]] bool changed() const;

    [[nodiscard]] bool removing() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
