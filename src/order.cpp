#include "twa/order.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "talcite/encoding.hpp"
#include "text.hpp"

namespace twa::ui {

namespace {

using talcite::fs::Entry;
using talcite::fs::Kind;

// Stopień wpisu: katalog, potem (gdy tak ustawiono) wykonywalny, potem reszta — ten podział stoi
// **przed kluczem i poza odwróceniem**, jak w MC (`MY_ISDIR` w `dir.c` daje 2/1/0 i porównuje to
// przed kluczem, a `reverse` mnoży tylko wynik klucza).
int ranked(const Entry& one, bool runnable) {
    if (one.kind == Kind::folder) return 2;

    return runnable && one.attributes.executable ? 1 : 0;
}

std::string keyed(const Entry& one, Order order, bool exact) {
    const std::string name = talcite::fs::to_string(one.where.filename());

    if (order == Order::extension) {
        const std::string ending = talcite::fs::to_string(one.where.extension());

        return exact ? ending : lowered(ending);
    }

    return exact ? name : lowered(name);
}

// Klucz wpisu policzony raz, przed sortowaniem: stopień, napis klucza i — przy rozszerzeniu — nazwa
// na równe rozszerzenia. Dawniej każde porównanie składało te napisy od nowa, kilka razy, a porównań
// przy stu tysiącach wpisów jest blisko dwa miliony.
struct Keyed {
    int rank = 0;
    std::string key;
    std::string name;
    std::size_t at = 0;
};

// Porównanie klucza samego: nazwa i rozszerzenie po napisie (rozszerzenie, a przy równych
// nazwa), rozmiar i czas po liczbie, `none` niczego nie porównuje — zostaje kolejność z dysku.
int compared(const Keyed& one, const Keyed& two, const Entry& first, const Entry& second, const Sort& how) {
    switch (how.order) {
        case Order::none: return 0;
        case Order::size:
            return first.size < second.size ? -1 : (first.size > second.size ? 1 : 0);
        case Order::modified:
            return first.modified < second.modified ? -1 : (first.modified > second.modified ? 1 : 0);
        default: break;
    }

    const int told = one.key.compare(two.key);

    if (told != 0 || how.order == Order::name) return told;

    return one.name.compare(two.name);
}

}

// Porządek z MC: katalogi przed plikami (i wykonywalne przed innymi, gdy tak ustawiono), w obrębie
// stopnia po kluczu, a `reverse` odwraca sam klucz. `..` nie sortujemy: stoi zawsze na czele
// i wchodzi osobno. Sortowanie jest **stabilne**, żeby `none` naprawdę zostawiało kolejność
// z dysku, a równe klucze nie skakały przy każdym przesortowaniu.
// Zakres, a nie cały wektor: przesortowanie w miejscu musi ominąć `..` stojące na czele, a nowa
// treść wchodzi jeszcze bez niego. Jedno i drugie to ten sam porządek, więc jedna funkcja.
void sorted(std::vector<Entry>::iterator from, std::vector<Entry>::iterator upto,
            const Sort& how) {
    const bool spelled = how.order == Order::name || how.order == Order::extension;

    std::vector<Keyed> keys;
    keys.reserve(static_cast<std::size_t>(upto - from));

    for (auto at = from; at != upto; ++at) {
        Keyed one;
        one.rank = ranked(*at, how.runnable);
        one.at = keys.size();

        if (spelled) one.key = keyed(*at, how.order, how.exact);
        if (how.order == Order::extension) one.name = keyed(*at, Order::name, how.exact);

        keys.push_back(std::move(one));
    }

    std::stable_sort(keys.begin(), keys.end(), [&how, from](const Keyed& one, const Keyed& two) {
        const int rank = one.rank - two.rank;

        if (rank != 0) return rank > 0;

        const int told = compared(one, two, *(from + static_cast<std::ptrdiff_t>(one.at)),
                                  *(from + static_cast<std::ptrdiff_t>(two.at)), how);

        return how.reverse ? told > 0 : told < 0;
    });

    std::vector<Entry> placed;
    placed.reserve(keys.size());

    for (const Keyed& one : keys) placed.push_back(std::move(*(from + static_cast<std::ptrdiff_t>(one.at))));

    std::move(placed.begin(), placed.end(), from);
}

// Filtr jak w MC: pusty wzorzec przepuszcza wszystko; katalogi przechodzą zawsze, gdy filtr jest
// na same pliki (`only`).
bool passed(const Entry& one, const Filter& how) {
    if (how.pattern.empty()) return true;
    if (how.only && one.kind == Kind::folder) return true;

    const std::string name = talcite::fs::to_string(one.where.filename());

    return how.exact ? matched(name, how.pattern) : matched(lowered(name), lowered(how.pattern));
}


// Wzorzec powłoki na nazwę: `*` dowolny ciąg, `?` dowolny znak, `[abc]` i `[a-z]` jeden
// z podanych, `[!abc]` jeden spoza. Po znakach, nie po bajtach — `?` ma zjeść całe `ł`. Bez
// wielkości liter, gdy tak ustawiono: obie strony przez `lowered`, które zna tylko ASCII, i tyle
// zna też MC bez współpracy z locale. Cofanie przy `*` liczone wprost, bez rekursji w głąb.
bool matched(std::string_view name, std::string_view pattern) {
    std::size_t at = 0;
    std::size_t on = 0;
    std::size_t star = std::string_view::npos;
    std::size_t back = 0;

    const auto stepped = [](std::string_view said, std::size_t& where) {
        const std::size_t began = where;
        const char32_t sign = talcite::utf8::decode(said, where);

        if (where == began) ++where;

        return sign;
    };

    while (at < name.size()) {
        if (on < pattern.size()) {
            if (pattern[on] == '*') {
                star = ++on;
                back = at;

                continue;
            }

            if (pattern[on] == '?') {
                ++on;
                (void)stepped(name, at);

                continue;
            }

            if (pattern[on] == '[') {
                const std::size_t close = pattern.find(']', on + 1);

                if (close != std::string_view::npos) {
                    std::size_t here = at;

                    const char32_t sign = stepped(name, here);

                    std::size_t in = on + 1;

                    const bool negated = in < close && pattern[in] == '!';

                    if (negated) ++in;

                    bool hit = false;

                    while (in < close) {
                        const char32_t low = stepped(pattern, in);

                        if (in + 1 < close && pattern[in] == '-') {
                            ++in;

                            const char32_t high = stepped(pattern, in);

                            if (low <= sign && sign <= high) hit = true;
                        } else if (low == sign) {
                            hit = true;
                        }
                    }

                    if (hit != negated) {
                        on = close + 1;
                        at = here;

                        continue;
                    }
                }
            } else {
                std::size_t here = at;
                std::size_t there = on;

                if (stepped(name, here) == stepped(pattern, there)) {
                    at = here;
                    on = there;

                    continue;
                }
            }
        }

        if (star == std::string_view::npos) return false;

        on = star;
        (void)stepped(name, back);
        at = back;
    }

    while (on < pattern.size() && pattern[on] == '*') ++on;

    return on == pattern.size();
}

}
