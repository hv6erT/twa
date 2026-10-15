#pragma once

#include <memory>
#include <optional>
#include <string>

#include "talcite/form.hpp"
#include "talcite/picture.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/hooked.hpp"
#include "twa/plan.hpp"
#include "twa/shelf.hpp"
#include "twa/store.hpp"

namespace twa::ui {

class CardDialog : public Hooked<talcite::ui::Form> {
public:
    CardDialog(const Store& settings, shelf::Item item, shelf::Library library, codecs::Xml codec,
               std::optional<shelf::Search> search = {}, talcite::Seam<talcite::ImageProvider> images = {});

    ~CardDialog() override;

    [[nodiscard]] shelf::Card value() const;

    void write();

    [[nodiscard]] bool busy() const;

    [[nodiscard]] bool changed() const;

    [[nodiscard]] const std::string& status() const;

    [[nodiscard]] const std::string& whence() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
