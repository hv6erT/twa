#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/form.hpp"
#include "twa/hooked.hpp"
#include "twa/mailbox.hpp"
#include "twa/shelf.hpp"

namespace twa::ui {

struct Offered {
    std::string name;
    std::string kin;
    mail::Kind kind = mail::Kind::sending;
    std::vector<shelf::Media> media;
};

class OfferDialog : public Hooked<talcite::ui::Form> {
public:
    OfferDialog(std::filesystem::path here, std::vector<std::pair<std::string, std::string>> friends);

    ~OfferDialog() override;

    [[nodiscard]] std::optional<Offered> offered() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
