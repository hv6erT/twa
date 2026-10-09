#include "text.hpp"

#include <cctype>
#include <charconv>
#include <system_error>
#include <utility>

namespace twa {

// Małe litery ASCII — tyle zna MC bez współpracy z locale i tyle potrzeba nazwom plików przy
// porównaniu bez wielkości liter.
std::string lowered(std::string said) {
    for (char& one : said) one = static_cast<char>(std::tolower(static_cast<unsigned char>(one)));

    return said;
}

// Bez odstępów, tabulatorów i końców wiersza po obu stronach — w środku zostaje wszystko.
std::string trimmed(std::string_view given) {
    const std::size_t from = given.find_first_not_of(" \t\r\n");

    if (from == std::string_view::npos) return {};

    const std::size_t upto = given.find_last_not_of(" \t\r\n");

    return std::string{given.substr(from, upto - from + 1)};
}

// Kawałki po rozdzielaczu, przycięte, bez pustych — tak wchodzą listy, identyfikatory i wiersze
// obsady w karcie, i słowa w polu ustawień: „a,, b" to dwa słowa.
std::vector<std::string> split(std::string_view given, char by) {
    std::vector<std::string> made;

    std::size_t from = 0;

    while (from <= given.size()) {
        const std::size_t at = given.find(by, from);
        std::string piece = trimmed(given.substr(from, at == std::string_view::npos ? given.size() - from : at - from));

        if (!piece.empty()) made.push_back(std::move(piece));

        if (at == std::string_view::npos) break;

        from = at + 1;
    }

    return made;
}

// Odwrotność `split` po przecinku: słowa rozdzielone przecinkiem i odstępem.
std::string joined(const std::vector<std::string>& these) {
    std::string made;

    for (const std::string& one : these) made += (made.empty() ? "" : ", ") + one;

    return made;
}

// Liczba całkowita i nic poza nią — znak po cyfrach albo pusty napis to pustka.
std::optional<int> counted(std::string_view given) {
    int made = 0;

    const auto [end, why] = std::from_chars(given.data(), given.data() + given.size(), made);

    if (why != std::errc{} || end != given.data() + given.size()) return std::nullopt;

    return made;
}

// Co najmniej dwie cyfry: `05`, `12`, `123` — numery sezonów, odcinków, miesięcy i dni.
std::string padded(int value) {
    const std::string made = std::to_string(value);

    return made.size() < 2 ? "0" + made : made;
}

std::string dated(const std::chrono::year_month_day& given) {
    return std::to_string(static_cast<int>(given.year())) + "-" + padded(static_cast<int>(static_cast<unsigned>(given.month()))) +
           "-" + padded(static_cast<int>(static_cast<unsigned>(given.day())));
}

// `yyyy-mm-dd` i nic innego; data, której kalendarz nie zna (`2023-02-30`), nie wchodzi.
std::optional<std::chrono::year_month_day> undated(std::string_view given) {
    if (given.size() != 10 || given[4] != '-' || given[7] != '-') return std::nullopt;

    const std::optional<int> year = counted(given.substr(0, 4));
    const std::optional<int> month = counted(given.substr(5, 2));
    const std::optional<int> day = counted(given.substr(8, 2));

    if (!year || !month || !day) return std::nullopt;

    const std::chrono::year_month_day made{std::chrono::year{*year}, std::chrono::month{static_cast<unsigned>(*month)},
                                           std::chrono::day{static_cast<unsigned>(*day)}};

    if (!made.ok()) return std::nullopt;

    return made;
}

}
