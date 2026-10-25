#include "twa/digits.hpp"

#include <limits>
#include <string>

// A field of digits: years, minutes, days. Every window with such a field allowed only digits in it
// and read the number back with its own guard against a text too long for an `int`; here both are
// done once. Only digits go in, so the text is always a number or empty; what does not fit an
// `int` reads as the largest one, and the window clamps it to its own bound.
namespace twa::ui {

// A field `wide` cells wide holding the given number, empty for none; it takes only digits.
Digits::Digits(int wide, std::optional<int> given) : talcite::ui::Field(wide, given ? std::to_string(*given) : std::string{}) {
    allows([](char32_t one) { return one >= U'0' && one <= U'9'; });
}

// The number the field holds, nothing when it is empty. A number too large for an `int` reads as
// the largest `int`; a text set from outside with other signs in it reads as nothing.
std::optional<int> Digits::number() const {
    const std::string& told = text();

    if (told.empty()) return std::nullopt;

    constexpr int most = std::numeric_limits<int>::max();

    int made = 0;

    for (const char one : told) {
        if (one < '0' || one > '9') return std::nullopt;

        const int digit = one - '0';

        if (made > (most - digit) / 10) return most;

        made = made * 10 + digit;
    }

    return made;
}

}
