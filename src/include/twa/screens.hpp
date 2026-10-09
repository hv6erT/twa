#pragma once

#include <cstddef>
#include <memory>
#include <vector>

#include "talcite/root.hpp"

namespace twa::ui {

class Screens {
public:
    explicit Screens(std::shared_ptr<talcite::ui::Root> first);

    talcite::ui::Root& add(std::shared_ptr<talcite::ui::Root> given);

    talcite::ui::Root& remove(const talcite::ui::Root& which);

    [[nodiscard]] talcite::ui::Root& next(const talcite::ui::Root& from) const;

    [[nodiscard]] talcite::ui::Root& previous(const talcite::ui::Root& from) const;

    [[nodiscard]] std::size_t many() const;

    [[nodiscard]] talcite::ui::Root& operator[](std::size_t at) const;

private:
    [[nodiscard]] std::size_t found(const talcite::ui::Root& which) const;

    std::vector<std::shared_ptr<talcite::ui::Root>> held_;
    std::vector<std::shared_ptr<talcite::ui::Root>> gone_;
};

}
