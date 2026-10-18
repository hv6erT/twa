#pragma once

#include <cstdint>
#include <memory>
#include <optional>

#include "talcite/form.hpp"
#include "twa/history.hpp"
#include "twa/hooked.hpp"
#include "twa/shelf.hpp"

namespace twa::ui {

enum class Removal : std::uint8_t { forget, erase };

class RemovalDialog : public Hooked<talcite::ui::Form> {
public:
    RemovalDialog(shelf::Library library, shelf::Hoard hoard);

    ~RemovalDialog() override;

    [[nodiscard]] std::optional<Removal> answer() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
