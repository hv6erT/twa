#pragma once

#include <cstdint>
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
    enum class Purpose : std::uint8_t { writing, describing };

    CardDialog(const Store& settings, shelf::Item item, shelf::Library library, codecs::Xml codec,
               std::optional<shelf::Search> search = {}, talcite::Seam<talcite::ImageProvider> images = {},
               Purpose purpose = Purpose::writing);

    ~CardDialog() override;

    [[nodiscard]] shelf::Card value() const;

    void write();

    [[nodiscard]] bool busy() const;

    [[nodiscard]] bool changed() const;

    [[nodiscard]] const std::string& status() const;

    [[nodiscard]] const std::string& whence() const;

    [[nodiscard]] const std::optional<shelf::Card>& described() const;

private:
    struct Held;

    void bodied(const Store& settings, bool picturing);

    void buttoned(bool describing, bool picturing);

    void sought_online();

    void filed_picture(const char* filing);

    void listed_episodes();

    std::unique_ptr<Held> kept_;
};

}
