#include "twa/digits.hpp"

#include <limits>
#include <string>
#include <string_view>

// A field of digits: years, minutes, days, limits, numeric settings. Every window with such a field
// allowed only digits in it and read the number back with its own guard against a text too long
// for an `int`; here both are done once. Only digits go in (and a minus where a number may be
// negative), so the text is a number, empty, or a minus out of place; what does not fit an `int`
// reads as the largest one (the smallest below zero), and the window clamps it to its own bound.
// The digits stand at the right edge, as numbers stand in a column: the ones under the ones. The
// settings window had its own field for that and the other windows left their numbers at the left;
// one field keeps the rule in one place.
namespace twa::ui {

// A field `wide` cells wide holding the given number, empty for none, its digits at the right edge;
// it takes only digits, and a minus when the number may be `negative`.
Digits::Digits(int wide, std::optional<int> given, bool negative)
    : talcite::ui::Field(wide, given ? std::to_string(*given) : std::string{}) {
    justify(talcite::ui::Justify::right);

    allows([negative](char32_t one) { return (one >= U'0' && one <= U'9') || (negative && one == U'-'); });
}

// The number the field holds, nothing when it is empty or holds a minus alone. A number beyond an
// `int` reads as the largest `int`, or the smallest below zero; a minus anywhere but in front, or a
// text set from outside with other signs in it, reads as nothing. The digits are counted below
// zero, where an `int` reaches one further than above it.
std::optional<int> Digits::number() const {
    const std::string& told = text();
    const bool below = !told.empty() && told.front() == '-';
    const std::string_view digits = std::string_view{told}.substr(below ? 1 : 0);

    if (digits.empty()) return std::nullopt;

    constexpr int least = std::numeric_limits<int>::min();

    int made = 0;

    for (const char one : digits) {
        if (one < '0' || one > '9') return std::nullopt;

        const int digit = one - '0';

        if (made < (least + digit) / 10) return below ? least : std::numeric_limits<int>::max();

        made = made * 10 - digit;
    }

    if (below) return made;

    return made == least ? std::numeric_limits<int>::max() : -made;
}

}
