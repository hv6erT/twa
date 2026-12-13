#include "countrynames.hpp"

#include <algorithm>

#include "tal/json.hpp"
#include "tal/text.hpp"

#include "tables.hpp"

// The countries releases come from: their codes of ISO 3166-1 (and the few of MusicBrainz beyond
// them, the world and Europe, and of countries that are no more) with their names in Polish and
// English, from the table tables/countries.json (made by tools/countries.py).
namespace twa {

namespace {

// The text of `object` under `name`; empty without one.
std::string text_of(const tal::json::Value& object, std::string_view name) {
    const tal::json::Value* one = object.find(name);

    return one != nullptr && one->kind() == tal::json::Kind::string ? one->string() : std::string{};
}

}

// Every country of the table (`tables::countries`), read once, in the order of their codes.
const std::vector<CountryName>& country_names() {
    static const std::vector<CountryName> made = [] {
        std::vector<CountryName> all;
        const tal::json::Value table = tal::json::parsed(tables::countries);

        if (const tal::json::Value* listed = table.find("countries"); listed != nullptr && listed->kind() == tal::json::Kind::array)
            for (std::size_t at = 0; at < listed->size(); ++at) {
                const tal::json::Value& one = listed->at(at);

                all.push_back(CountryName{text_of(one, "code"), text_of(one, "pl"), text_of(one, "en")});
            }

        return all;
    }();

    return made;
}

// The country of `code` (in any case) by its name in the language of the program: Polish under
// Polish, else English; the code itself, in capitals, for one the table does not know.
std::string country_named(std::string_view code) {
    std::string wanted{code};

    std::transform(wanted.begin(), wanted.end(), wanted.begin(), [](char one) { return one >= 'a' && one <= 'z' ? static_cast<char>(one - 'a' + 'A') : one; });

    const std::vector<CountryName>& all = country_names();
    const auto found = std::lower_bound(all.begin(), all.end(), wanted, [](const CountryName& one, const std::string& sought) { return one.code < sought; });

    if (found == all.end() || found->code != wanted) return wanted;

    return tal::text::current().base() == "pl" ? found->polish : found->english;
}

}
