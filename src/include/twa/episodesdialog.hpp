#pragma once

#include <memory>

#include "talcite/form.hpp"
#include "twa/codecs.hpp"
#include "twa/hooked.hpp"
#include "twa/shelf.hpp"

namespace twa::ui {

class EpisodesDialog : public Hooked<talcite::ui::Form> {
public:
    EpisodesDialog(shelf::Item series, shelf::Library library, codecs::Readers readers);

    ~EpisodesDialog() override;

    [[nodiscard]] bool busy() const;

    [[nodiscard]] bool changed() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
