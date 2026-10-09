#include "twa/sieve.hpp"

#include <algorithm>
#include <cctype>
#include <exception>

#include "talcite/fs.hpp"
#include "twa/order.hpp"

// **Sito na to, co przychodzi przez sieć** (S2e): reguły człowieka z ustawień — wzorce nazw, które
// nie wchodzą (domyślnie pliki uruchamiane i skrypty), i największy plik. Biorący przesiewa las,
// zanim cokolwiek pobierze, więc plik zatrzymany sitem nigdy nie trafia na dysk. Wzorzec jak
// w filtrze panelu (`*`, `?`, `[a-z]`), na samą nazwę pliku i bez wielkości liter — Windows też ich
// nie rozróżnia.
namespace twa::share {

namespace {

using talcite::json::Array;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::uint64_t giga = 1'000'000'000;

std::string lowered(std::string text) {
    for (char& one : text)
        if (one >= 'A' && one <= 'Z') one = static_cast<char>(one - 'A' + 'a');

    return text;
}

}

bool passes(const Sieve& sieve, const Shared& one) {
    if (sieve.largest != 0 && one.size > sieve.largest) return false;

    const std::string name = lowered(talcite::fs::to_string(one.shown.filename()));

    return std::none_of(sieve.blocked.begin(), sieve.blocked.end(),
                        [&name](const std::string& pattern) { return ui::matched(name, lowered(pattern)); });
}

std::vector<Shared> sifted(const std::vector<Shared>& forest, const Sieve& sieve) {
    std::vector<Shared> made;

    std::copy_if(forest.begin(), forest.end(), std::back_inserter(made), [&sieve](const Shared& one) { return passes(sieve, one); });

    return made;
}

// Z ustawień: wzorce i największy plik w gigabajtach (zero — bez granicy).
Sieve sieve_of(const Settings& settings) {
    Sieve made;

    try {
        made.blocked = settings.get<std::vector<std::string>>("share", "blocked");

        const int largest = settings.get<int>("share", "largest");

        made.largest = largest > 0 ? static_cast<std::uint64_t>(largest) * giga : 0;
    } catch (const std::exception&) {
    }

    return made;
}

Value described(const Sieve& one) {
    Array blocked;

    for (const std::string& each : one.blocked) blocked.push_back(Value{each});

    return Value{Object{{"blocked", Value{std::move(blocked)}}, {"largest", Value{static_cast<std::int64_t>(one.largest)}}}};
}

Sieve sieve_from(const Value& one) {
    Sieve made;

    if (const Value* blocked = talcite::json::member(one, "blocked"); blocked != nullptr && blocked->array() != nullptr)
        for (const Value& each : *blocked->array())
            if (each.string() != nullptr && !each.string()->empty()) made.blocked.push_back(*each.string());

    if (const Value* largest = talcite::json::member(one, "largest"); largest != nullptr && largest->integer() != nullptr && *largest->integer() > 0)
        made.largest = static_cast<std::uint64_t>(*largest->integer());

    return made;
}

}
