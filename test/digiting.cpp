#include "twa/digits.hpp"

#include <limits>
#include <memory>
#include <optional>
#include <string>

#include "talcite/root.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// A field of digits gives back its number, nothing when it is empty, and the largest `int` for a
// number that does not fit one, so the window can clamp it to its own bound.
TRIAL("Digits: the number in the field, nothing for an empty one, the largest int beyond it") {
    twa::ui::Digits one{6, 1995};

    SAME(one.text(), std::string{"1995"});
    SAME(one.number(), (std::optional<int>{1995}));

    one.text("");
    SAME(one.number(), (std::optional<int>{}));

    one.text("2147483647");
    SAME(one.number(), (std::optional<int>{std::numeric_limits<int>::max()}));

    one.text("2147483648");
    SAME(one.number(), (std::optional<int>{std::numeric_limits<int>::max()}));

    one.text("99999999999");
    SAME(one.number(), (std::optional<int>{std::numeric_limits<int>::max()}));

    one.text("12a");
    SAME(one.number(), (std::optional<int>{}));

    const twa::ui::Digits none{6, std::nullopt};

    OUGHT(none.text().empty());
}

// Only digits go in by typing; a minus or a letter is dropped.
TRIAL("Digits: only digits go in") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Digits>(6, std::nullopt);

    top.children().add(one);

    one->focus();

    typed(top, "1x-9");

    SAME(one->text(), std::string{"19"});
    SAME(one->number(), (std::optional<int>{19}));
}

// A number that may be negative takes a minus in front; a minus alone is no number yet, and one
// anywhere else reads as nothing. Beyond an `int` it reads as the smallest one.
TRIAL("Digits: a negative number takes a minus in front") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Digits>(6, std::nullopt, true);

    top.children().add(one);

    one->focus();

    typed(top, "-");
    SAME(one->number(), (std::optional<int>{}));

    typed(top, "12");
    SAME(one->text(), std::string{"-12"});
    SAME(one->number(), (std::optional<int>{-12}));

    one->text("-2147483648");
    SAME(one->number(), (std::optional<int>{std::numeric_limits<int>::min()}));

    one->text("-99999999999");
    SAME(one->number(), (std::optional<int>{std::numeric_limits<int>::min()}));

    one->text("1-2");
    SAME(one->number(), (std::optional<int>{}));

    one->text("--5");
    SAME(one->number(), (std::optional<int>{}));

    const twa::ui::Digits shown{6, -7, true};

    SAME(shown.text(), std::string{"-7"});
    SAME(shown.number(), (std::optional<int>{-7}));
}

// The digits stand at the right edge of the field, as numbers stand in a column; the last cell is
// the caret's, where the next digit goes.
TRIAL("Digits: the digits stand at the right edge") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Digits>(6, 42);

    top.children().add(one);

    SAME(read(top.render({{0, 0}, {6, 1}}), 0), std::string{"   42"});
}
