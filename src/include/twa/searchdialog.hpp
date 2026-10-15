#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "talcite/comb.hpp"
#include "talcite/form.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

struct Sought {
    std::string what;
    std::string with;
    talcite::Sift how;
    bool backwards = false;
    bool all = false;
};

class SearchDialog : public Hooked<talcite::ui::Form> {
public:
    enum class Mode : std::uint8_t { find, replace };

    explicit SearchDialog(Mode mode, Sought given = {});

    ~SearchDialog() override;

    [[nodiscard]] Mode mode() const;

    [[nodiscard]] Sought value() const;

    [[nodiscard]] bool changed() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
