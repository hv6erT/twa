#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/form.hpp"
#include "twa/clash.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

class ClashDialog : public Hooked<talcite::ui::Form> {
public:
    enum class Place : std::uint8_t { copy, move, library };

    enum class There : std::uint8_t { stands, comes, comes_from_outside, beside };

    struct Answer {
        enum class Way : std::uint8_t { replace, both, skip, abort, identity, trash };
        enum class Rest : std::uint8_t { ask, same, better };

        Way way = Way::skip;
        std::string incoming;
        std::string present;
        Rest rest = Rest::ask;
        bool identical = true;
    };

    struct Seat {
        int disc = 1;
        int number = 0;
    };

    struct Episode {
        int season = 1;
        int number = 0;
    };

    struct Setting {
        Place place = Place::copy;
        std::string title;
        std::string counter;
        std::string source;
        std::string target;
        bool more = false;
        Answer::Rest rest = Answer::Rest::ask;
        bool identical = true;
        bool kinds = false;
        shelf::Naming naming;
        std::string proposed;
        std::optional<Seat> seat{};
        std::optional<Episode> episode{};
        bool versions = true;
        std::size_t remaining = 0;
        There present = There::stands;
        std::string present_from{};
        bool copy = false;
        bool swappable = true;
    };

    ClashDialog(Setting setting, shelf::Look incoming, shelf::Look present, std::optional<bool> same,
                std::vector<std::string> taken);

    ~ClashDialog() override;

    [[nodiscard]] std::optional<Answer> answer() const;

    [[nodiscard]] static std::optional<Answer::Way> kept_better(const shelf::Weighing& weighing);

private:
    struct Held;

    void choices();

    void names();

    void chosen(Answer::Way way);

    std::unique_ptr<Held> kept_;
};

}
