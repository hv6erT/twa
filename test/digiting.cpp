#include "twa/digits.hpp"

#include <limits>
#include <memory>
#include <optional>
#include <string>

#include "talcite/root.hpp"

#include "proving.hpp"
#include "stage.hpp"

// A field of digits gives back its number, nothing when it is empty, and the largest `int` for a
// number that does not fit one, so the window can clamp it to its own bound.
TRIAL("Digits: the number in the field, nothing for an empty one, the largest int beyond it") {
    twa::ui::Digits one{6, 1995};

    same(one.text(), std::string{"1995"});
    same(one.number(), (std::optional<int>{1995}));

    one.text("");
    same(one.number(), (std::optional<int>{}));

    one.text("2147483647");
    same(one.number(), (std::optional<int>{std::numeric_limits<int>::max()}));

    one.text("2147483648");
    same(one.number(), (std::optional<int>{std::numeric_limits<int>::max()}));

    one.text("99999999999");
    same(one.number(), (std::optional<int>{std::numeric_limits<int>::max()}));

    one.text("12a");
    same(one.number(), (std::optional<int>{}));

    const twa::ui::Digits none{6, std::nullopt};

    ought(none.text().empty());
}

// Only digits go in by typing; a minus or a letter is dropped.
TRIAL("Digits: only digits go in") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Digits>(6, std::nullopt);

    top.children().add(one);

    one->focus();

    typed(top, "1x-9");

    same(one->text(), std::string{"19"});
    same(one->number(), (std::optional<int>{19}));
}
