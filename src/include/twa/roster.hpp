#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/form.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

class Roster : public Hooked<talcite::ui::Form> {
public:
    Roster(std::vector<std::string> titles, std::size_t shown);

    Roster(std::string title, std::vector<std::string> titles, std::size_t shown);

    ~Roster() override;

    [[nodiscard]] std::optional<std::size_t> which() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
