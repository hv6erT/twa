#include "translations.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <utility>
#include <vector>

#include "tal/json.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"
#include "tal/wording.hpp"

#include "languages.hpp"
#include "said.hpp"

namespace twa {

namespace {

// The code of English, under every language.
constexpr std::string_view english_code = "en-US";

// The ending of the file of a language.
constexpr std::string_view ending = ".json";

// The languages twa carries, English first.
const std::array<std::pair<std::string_view, const std::string_view*>, 2> carried{{{english_code, &languages::en_US}, {"pl-PL", &languages::pl_PL}}};

// The languages whose plural tal counts as its rules say, by their base: those with a rule of their
// own, and those that tell one from the rest.
constexpr std::array<std::string_view, 22> ruled{"ja", "ko", "zh", "es", "it", "fr", "pt", "cs", "sk", "pl", "ru", "uk",
                                                 "en", "de", "nl", "sv", "da", "nb", "fi", "el", "hu", "tr"};

// The names of the plural forms, in the order of `tal::text::Plural`.
constexpr std::array<std::string_view, 6> plural_names{"zero", "one", "two", "few", "many", "other"};

// The English texts, read once.
const tal::json::Value& english() {
    static const tal::json::Value made = tal::json::parsed(languages::en_US);

    return made;
}

// The texts of English as tal's dictionary reads them (`tal::wording::entries`), but the name of
// the language, which every file gives of its own.
const std::vector<tal::wording::Entry>& leaves() {
    static const std::vector<tal::wording::Entry> made = [] {
        std::vector<tal::wording::Problem> ignored;
        std::vector<tal::wording::Entry> all = tal::wording::entries(english(), ignored);

        std::erase_if(all, [](const tal::wording::Entry& one) { return one.road.front() == "meta"; });

        return all;
    }();

    return made;
}

// The texts of English by their roads.
const std::map<std::vector<std::string>, const tal::wording::Entry*>& by_road() {
    static const std::map<std::vector<std::string>, const tal::wording::Entry*> made = [] {
        std::map<std::vector<std::string>, const tal::wording::Entry*> all;

        for (const tal::wording::Entry& one : leaves()) all.emplace(one.road, &one);

        return all;
    }();

    return made;
}

// The name of the language in `document` (`meta.name`), or empty when it has none as a text.
std::string name_in(const tal::json::Value& document) {
    const tal::json::Value* name = tal::wording::found(document, {"meta", "name"});

    return name != nullptr && name->kind() == tal::json::Kind::string ? name->string() : std::string{};
}

// The object of English `english` at `road` again, each text taken from the first of `choices`
// that holds one fit for it in `language`, and left out when none does; an object left empty is
// left out too. The name of the language comes the same way.
tal::json::Value chosen(const tal::json::Value& english_one, std::vector<std::string>& road, const std::vector<const tal::json::Value*>& choices, const tal::text::Language& language) {
    tal::json::Value made = tal::json::Value::object();

    for (std::size_t at = 0; at < english_one.size(); ++at) {
        const tal::json::Value& value = english_one.at(at);

        road.push_back(english_one.names()[at]);

        if (value.kind() == tal::json::Kind::object && !tal::wording::forms(value)) {
            tal::json::Value inner = chosen(value, road, choices, language);

            if (inner.size() != 0) made.put(road.back(), std::move(inner));
        } else {
            const auto leaf = by_road().find(road);
            const bool named = road.size() == 2 && road.front() == "meta" && road.back() == "name";

            for (const tal::json::Value* one : choices) {
                const tal::json::Value* given = tal::wording::found(*one, road);

                if (given == nullptr) continue;

                if (named ? given->kind() == tal::json::Kind::string && !given->string().empty() : leaf != by_road().end() && tal::wording::unfit(*leaf->second, *given, language).empty()) {
                    made.put(road.back(), *given);
                    break;
                }
            }
        }

        road.pop_back();
    }

    return made;
}

// The object `english_one` again as a file of `language` to translate: each text from `given` when
// it holds one at its place, whatever it is, else English, a text for a number in every plural
// form of the language (the English "one" for "one", "other" for the rest); then what `given`
// holds beside English, as it is. `added` counts the texts taken from English.
tal::json::Value completed(const tal::json::Value& english_one, const tal::json::Value* given, const tal::text::Language& language, std::size_t& added) {
    tal::json::Value made = tal::json::Value::object();

    for (std::size_t at = 0; at < english_one.size(); ++at) {
        const std::string& name = english_one.names()[at];
        const tal::json::Value& value = english_one.at(at);
        const tal::json::Value* theirs = given != nullptr && given->kind() == tal::json::Kind::object ? given->find(name) : nullptr;

        if (value.kind() == tal::json::Kind::object && !tal::wording::forms(value)) {
            made.put(name, completed(value, theirs, language, added));
        } else if (theirs != nullptr) {
            made.put(name, *theirs);
        } else if (value.kind() == tal::json::Kind::string) {
            made.put(name, value);
            ++added;
        } else {
            tal::json::Value counted = tal::json::Value::object();
            const tal::json::Value* other = value.find("other");

            for (const tal::text::Plural one : tal::text::plurals(language)) {
                const std::string_view form = plural_names[static_cast<std::size_t>(one)];
                const tal::json::Value* same = value.find(form);

                counted.put(std::string{form}, same != nullptr ? *same : other != nullptr ? *other : tal::json::Value{std::string{}});
            }

            made.put(name, std::move(counted));
            ++added;
        }
    }

    if (given != nullptr && given->kind() == tal::json::Kind::object)
        for (std::size_t at = 0; at < given->size(); ++at)
            if (english_one.find(given->names()[at]) == nullptr) made.put(given->names()[at], given->at(at));

    return made;
}

// The carried language of `code`, or none.
const std::string_view* carried_text(std::string_view code) {
    for (const auto& [one, text] : carried)
        if (one == code) return text;

    return nullptr;
}

}

// Whether tal knows how the language `code` counts: its base among those with rules of their own
// or among those that tell one from the rest.
bool plural_known(std::string_view code) {
    const tal::text::Language language{code};

    return std::find(ruled.begin(), ruled.end(), language.base()) != ruled.end();
}

// The share of the texts of English that `one` translates, in whole per cents rounded down, so that
// 100 means all.
std::size_t share_of(const Translation& one) {
    if (one.of == 0) return 100;

    return one.texts * 100 / one.of;
}

// The languages twa carries, each with its own name, none changed by a file.
Translations::Translations() {
    for (const auto& [code, text] : carried) {
        all_.push_back(Translation{std::string{code}, name_in(tal::json::parsed(*text)), {}, false, 0, leaves().size()});
        texts_.emplace(code, std::string{*text});
    }
}

// Reads the person's languages, the files "<code>.json" in `folder` of `files`, over those twa
// carries: a file of a language twa carries puts the texts of it that fit over twa's own (`texts`
// counts them); another is a language of its own, after twa's by code, when it is JSON, names its
// language (`meta.name`) and tal knows its plural (`texts` counts what it translates of `of`). A
// file that cannot be read or is none of these is left out and said in `troubles`; a name that is
// no code, but for one beginning with "_" (the template), is said too. A missing folder holds none.
tal::Task<void> Translations::read(tal::Port<tal::fs::Files> files, tal::Path folder) {
    *this = Translations{};

    std::vector<tal::fs::Entry> found_here;

    try {
        const std::optional<tal::fs::Entry> there = co_await files->look(folder);

        if (!there) co_return;

        found_here = co_await files->list(folder);
    } catch (const tal::Trouble&) {
        co_return;
    }

    std::sort(found_here.begin(), found_here.end(), [](const tal::fs::Entry& one, const tal::fs::Entry& other) { return one.where.name() < other.where.name(); });

    for (const tal::fs::Entry& one : found_here) {
        const std::string file{one.where.name()};

        if (one.reach != tal::fs::Type::file || !file.ends_with(ending) || file.starts_with("_")) continue;

        const std::string code = file.substr(0, file.size() - ending.size());

        if (!tal::wording::code(code)) {
            troubles_.push_back(TranslationTrouble{file, said::translations::uncoded()});
            continue;
        }

        const std::string_view* own_text = carried_text(code);

        if (own_text == nullptr && !plural_known(code)) {
            troubles_.push_back(TranslationTrouble{file, said::translations::plural()});
            continue;
        }

        std::string text;
        tal::json::Value document;

        try {
            const std::optional<tal::Bytes> bytes = co_await files->read(one.where, tal::fs::Range{0, tal::json::Limits{}.bytes + 1});

            if (!bytes) continue;

            text = tal::text::of(*bytes);
            document = tal::json::parsed(text);
        } catch (const tal::Trouble& why) {
            troubles_.push_back(TranslationTrouble{file, why.what()});
            continue;
        }

        if (document.kind() != tal::json::Kind::object) {
            troubles_.push_back(TranslationTrouble{file, said::translations::shapeless()});
            continue;
        }

        const tal::text::Language language{code};
        std::size_t fit = 0;

        for (const tal::wording::Entry& leaf : leaves())
            if (const tal::json::Value* given = tal::wording::found(document, leaf.road); given != nullptr && tal::wording::unfit(leaf, *given, language).empty()) ++fit;

        if (own_text != nullptr) {
            const tal::json::Value builtin = tal::json::parsed(*own_text);
            std::size_t changing = 0;

            for (const tal::wording::Entry& leaf : leaves())
                if (const tal::json::Value* given = tal::wording::found(document, leaf.road); given != nullptr && tal::wording::unfit(leaf, *given, language).empty()) {
                    const tal::json::Value* before = tal::wording::found(builtin, leaf.road);

                    if (before == nullptr || tal::json::written(*before) != tal::json::written(*given)) ++changing;
                }

            std::vector<std::string> road;
            const tal::json::Value merged = chosen(english(), road, {&document, &builtin}, language);

            for (Translation& carried_one : all_)
                if (carried_one.code == code) {
                    carried_one.file = file;
                    carried_one.texts = changing;

                    if (const std::string named = name_in(document); !named.empty()) carried_one.name = named;
                }

            texts_[code] = tal::json::written(merged);
            continue;
        }

        const std::string name = name_in(document);

        if (name.empty()) {
            troubles_.push_back(TranslationTrouble{file, said::translations::nameless()});
            continue;
        }

        all_.push_back(Translation{code, name, file, true, fit, leaves().size()});
        texts_[code] = std::move(text);
        given_[code] = texts_[code];
    }
}

// The language of `code`, or none.
const Translation* Translations::find(std::string_view code) const {
    for (const Translation& one : all_)
        if (one.code == code) return &one;

    return nullptr;
}

// The text of the file twa gives tal's dictionary for `code`: twa's own with the person's texts
// over it, or the person's file; none for a language there is not.
std::optional<std::string> Translations::text(std::string_view code) const {
    const auto at = texts_.find(code);

    return at != texts_.end() ? std::optional<std::string>{at->second} : std::nullopt;
}

// The languages, each with its code and name.
std::vector<tal::Spoken> Translations::spoken() const {
    std::vector<tal::Spoken> made;

    for (const Translation& one : all_) made.push_back(tal::Spoken{one.code, one.name});

    return made;
}

// The code of the language spoken for "auto": the one nearest the system's among the codes in
// order, as tal's dictionary finds it among its files, English when none is.
std::string Translations::system() const {
    const std::optional<tal::text::Language> system_one = tal::text::proposed();
    std::vector<std::string> codes;

    for (const Translation& one : all_) codes.push_back(one.code);

    std::sort(codes.begin(), codes.end());

    const std::string found_one = system_one ? tal::Texts::nearest(system_one->tag(), codes) : std::string{};

    return found_one.empty() ? std::string{english_code} : found_one;
}

// The file of the person's language `code` with the texts it lacks in English, in the order of
// English, to translate (`completed`), `added` telling how many; none for a language not their own.
std::optional<std::string> Translations::filled(std::string_view code, std::size_t& added) const {
    added = 0;

    const auto at = given_.find(code);

    if (at == given_.end()) return std::nullopt;

    const tal::json::Value given = tal::json::parsed(at->second);

    return tal::json::written(completed(english(), &given, tal::text::Language{code}, added), true);
}

// The file of English to translate: twa's English as it is, indented.
std::string template_text() { return tal::json::written(english(), true); }

}
