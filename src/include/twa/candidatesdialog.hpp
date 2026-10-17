#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/form.hpp"
#include "talcite/picture.hpp"
#include "talcite/seam.hpp"
#include "twa/card.hpp"
#include "twa/hooked.hpp"
#include "twa/match.hpp"
#include "twa/plan.hpp"

namespace twa::ui {

class CandidatesDialog : public Hooked<talcite::ui::Form> {
public:
    struct Offer {
        std::string text;
        std::string about;
    };

    struct Answer {
        enum class Kind : std::uint8_t { picked, none, offered };

        Kind kind = Kind::none;
        std::vector<shelf::Ranked> candidates;
        std::size_t chosen = 0;
        std::optional<shelf::Candidate> detail;
        std::optional<talcite::Bytes> poster;
    };

    CandidatesDialog(shelf::Identity wanted, std::vector<shelf::Ranked> candidates, shelf::Search search,
                     talcite::Seam<talcite::ImageProvider> images = {}, std::vector<Offer> offers = {});

    ~CandidatesDialog() override;

    [[nodiscard]] std::optional<Answer> answer() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
