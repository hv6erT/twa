#include "languagenames.hpp"

#include <algorithm>

#include "tal/json.hpp"
#include "tal/text.hpp"

#include "tables.hpp"

// The languages of the tracks of a film: their codes of ISO 639-2 (B and T), of ISO 639-1, and
// their names in Polish and English, from the table tables/languages.json (made by
// tools/languages.py); a track's language shown by its name with its code, and the list a language
// is chosen from narrowed by the letters typed.
namespace twa {

namespace {

// The text of `object` under `name`; empty without one.
std::string text_of(const tal::json::Value& object, std::string_view name) {
    const tal::json::Value* one = object.find(name);

    return one != nullptr && one->kind() == tal::json::Kind::string ? one->string() : std::string{};
}

// The name of `one` in the language of the program: Polish under Polish, else English.
const std::string& name_of(const LanguageName& one) { return tal::text::current().base() == "pl" ? one.polish : one.english; }

}

// Every language of the table (`tables::languages`), read once, in the order of their codes.
const std::vector<LanguageName>& language_names() {
    static const std::vector<LanguageName> made = [] {
        std::vector<LanguageName> all;
        const tal::json::Value table = tal::json::parsed(tables::languages);

        if (const tal::json::Value* listed = table.find("languages"); listed != nullptr && listed->kind() == tal::json::Kind::array)
            for (std::size_t at = 0; at < listed->size(); ++at) {
                const tal::json::Value& one = listed->at(at);

                all.push_back(LanguageName{text_of(one, "code"), text_of(one, "terminology"), text_of(one, "two"), text_of(one, "pl"), text_of(one, "en")});
            }

        return all;
    }();

    return made;
}

// The language of `code`: a code of ISO 639-2 (B or T) or of ISO 639-1, or a tag of BCP 47 by its
// first part, in any case; none for a code the table does not know.
const LanguageName* language_known(std::string_view code) {
    const std::string wanted = tal::text::lowered(code.substr(0, code.find('-')));

    if (wanted.empty()) return nullptr;

    for (const LanguageName& one : language_names())
        if (one.code == wanted || one.terminology == wanted || one.two == wanted) return &one;

    return nullptr;
}

// The language of `code` as a row shows it: its name with the code given, "polski (pol)"; the code
// alone when the table does not know it.
std::string language_named(std::string_view code) {
    const LanguageName* one = language_known(code);

    return one == nullptr ? std::string{code} : name_of(*one) + " (" + std::string{code} + ")";
}

// The tag of BCP 47 of `one`: its code of ISO 639-1 when it has one, else of ISO 639-2 (T).
std::string language_tag(const LanguageName& one) { return one.two.empty() ? one.terminology : one.two; }

// The languages that the letters `typed` name: first those whose code is them (of ISO 639-2 or
// 639-1), then those whose name in the language of the program starts with them, then those whose
// name in either language holds them; every language for nothing typed.
std::vector<const LanguageName*> languages_matching(std::string_view typed) {
    const std::string wanted = tal::text::folded(tal::text::trimmed(typed));
    std::vector<const LanguageName*> exact;
    std::vector<const LanguageName*> starting;
    std::vector<const LanguageName*> holding;

    for (const LanguageName& one : language_names()) {
        const std::string own = tal::text::folded(name_of(one));

        if (wanted.empty() || one.code == wanted || one.terminology == wanted || one.two == wanted) exact.push_back(&one);
        else if (own.starts_with(wanted)) starting.push_back(&one);
        else if (own.find(wanted) != std::string::npos || tal::text::folded(one.polish).find(wanted) != std::string::npos || tal::text::folded(one.english).find(wanted) != std::string::npos)
            holding.push_back(&one);
    }

    exact.insert(exact.end(), starting.begin(), starting.end());
    exact.insert(exact.end(), holding.begin(), holding.end());

    return exact;
}

}
