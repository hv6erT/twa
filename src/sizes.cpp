#include "twa/sizes.hpp"

#include <array>
#include <cmath>
#include <string>
#include <utility>

#include "twa/lang.hpp"

// How sizes are written: one notation for the size column, This computer, and the frame of the
// preview and the editor. Three settings: the form (`panel.sizes`: the whole number or a brief one),
// the divisor (`panel.units`: 1024 or 1000) and the prefixes (`panel.prefixes`: as in MC or by the
// standard). The choice lives in the program once, like the language (`Lang`): the panels screen
// sets it from the settings, and every place that shows a size reads it, including the preview
// frame, which does not know the settings. The decimal separator comes from the language
// (`meta.decimal`).
namespace twa::ui {

namespace {

Sizes chosen;

// The prefix for `step` (1 is kilo, 4 tera, 6 exa; `uintmax_t` reaches no further). With 1024, MC
// uses capital letters and with 1000 lowercase ones (the SI units option in MC); by the standard,
// binary IEC prefixes (Ki, Mi, Gi, Ti) and decimal SI ones (k, M, G, T), so the notation itself
// shows which divisor was used.
std::string_view prefix(int step, const Sizes& how) {
    static constexpr std::array<std::string_view, 7> mc_binary{"", "K", "M", "G", "T", "P", "E"};
    static constexpr std::array<std::string_view, 7> mc_decimal{"", "k", "m", "g", "t", "p", "e"};
    static constexpr std::array<std::string_view, 7> norm_binary{"", "Ki", "Mi", "Gi", "Ti", "Pi", "Ei"};
    static constexpr std::array<std::string_view, 7> norm_decimal{"", "k", "M", "G", "T", "P", "E"};

    const auto& which = how.norm ? (how.thousand ? norm_decimal : norm_binary) : (how.thousand ? mc_decimal : mc_binary);

    return which[static_cast<std::size_t>(step)];
}

// The brief form: a number with at most three digits before the decimal separator, with one digit
// after it below 100, in the smallest unit in which it stays below a thousand. A rounding that would
// give a thousand (999.6 → 1000) moves on to the next unit.
std::pair<std::string, int> briefly(std::uintmax_t much, const Sizes& how, std::string_view point) {
    if (much < 1000) return {std::to_string(much), 0};

    const double base = how.thousand ? 1000.0 : 1024.0;

    double value = static_cast<double>(much);
    int step = 0;

    while (value >= 1000.0 && step < 6) {
        value /= base;
        ++step;
    }

    for (;;) {
        if (const long long tenths = std::llround(value * 10.0); tenths < 1000)
            return {std::to_string(tenths / 10) + std::string{point} + std::to_string(tenths % 10), step};

        if (const long long whole = std::llround(value); whole < 1000 || step == 6) return {std::to_string(whole), step};

        value /= base;
        ++step;
    }
}

}

// Sets the size notation the whole program uses.
void sizes(Sizes given) { chosen = given; }

// The size notation the whole program uses.
const Sizes& sizes() { return chosen; }

// A size in the column, `room` cells wide. The long form works like size_trunc_len in MC: the whole
// number while it fits in the field, then the next unit (dividing without rounding). The brief form
// is `briefly`. The decimal separator comes from the language.
std::string sized(std::uintmax_t much, int room, const Sizes& how, std::string_view point) {
    if (how.brief) {
        const auto [number, step] = briefly(much, how, point);

        return number + std::string{prefix(step, how)};
    }

    const std::uintmax_t base = how.thousand ? 1000 : 1024;

    std::string made = std::to_string(much);

    for (int step = 1; step <= 6; ++step) {
        if (static_cast<int>(made.size()) <= room) return made;

        much /= base;
        made = std::to_string(much) + std::string{prefix(step, how)};
    }

    return made;
}

// A size in the column with the program's notation and the language's decimal separator.
std::string sized(std::uintmax_t much, int room) { return sized(much, room, chosen, Lang::instance().get("meta", "decimal")); }

// A size in the frame of the preview and the editor: there is room enough, so always the brief form,
// with the unit "B" and a space: "12.3 MiB", "12.9 MB", "512 B". Prefixes and divisor come from the
// settings.
std::string spoken(std::uintmax_t much, const Sizes& how, std::string_view point) {
    const auto [number, step] = briefly(much, how, point);

    return number + " " + std::string{prefix(step, how)} + "B";
}

// A size for the frame with the program's notation and the language's decimal separator.
std::string spoken(std::uintmax_t much) { return spoken(much, chosen, Lang::instance().get("meta", "decimal")); }

}
