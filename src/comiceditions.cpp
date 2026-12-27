#include "comiceditions.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <regex>
#include <set>
#include <utility>

#include "tal/text.hpp"

#include "books.hpp"
#include "languagenames.hpp"
#include "marc.hpp"

// The series of comics the sources know: read from their records and answers, weighed against what
// the disk says of a series, and what they add to it: the number of a volume by its title, its
// title by its number.

namespace twa {

namespace {

using tal::json::Kind;
using tal::json::Value;

// How much each thing speaks for a series; an unknown one weighs 1.
constexpr double name_same = 100.0;
constexpr double name_near = 10.0;
constexpr double name_other = 0.01;
constexpr double name_of_volume = 40.0;
constexpr double volume_same = 20.0;
constexpr double number_there = 5.0;
constexpr double number_within = 3.0;
constexpr double number_beyond = 0.5;
constexpr double began_same = 5.0;
constexpr double began_other = 0.02;
constexpr double manga_same = 3.0;
constexpr double manga_other = 0.3;

// The weight of none of the series being the one, and the shares of certainty that settle it.
constexpr double unknown_weight = 20.0;
constexpr double certain_share = 0.95;
constexpr double likely_share = 0.2;

// How alike two names are to count as one written otherwise.
constexpr double alike = 0.85;

// How many volumes of a series are kept.
constexpr std::size_t most_volumes = 400;

// The string at `name` in `one`, or empty.
std::string text_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;

    return found != nullptr && found->kind() == Kind::string ? found->string() : std::string{};
}

// The whole number at `name` in `one`, or none; one in a string counts.
std::optional<std::int64_t> number_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;

    if (found == nullptr) return std::nullopt;

    if (found->kind() == Kind::integer) return found->integer();

    if (found->kind() != Kind::string || found->string().empty() || found->string().size() > 9 || !std::all_of(found->string().begin(), found->string().end(), [](char digit) { return digit >= '0' && digit <= '9'; }))
        return std::nullopt;

    return std::stoll(found->string());
}

// The object at `name` in `one`, or none.
const Value* object_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;

    return found != nullptr && found->kind() == Kind::object ? found : nullptr;
}

// The array at `name` in `one`, or none.
const Value* array_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;

    return found != nullptr && found->kind() == Kind::array ? found : nullptr;
}

// The strings of the array at `name` in `one`.
std::vector<std::string> strings_at(const Value& one, std::string_view name) {
    const Value* found = array_at(one, name);
    std::vector<std::string> made;

    for (std::size_t at = 0; found != nullptr && at < found->size(); ++at)
        if (found->at(at).kind() == Kind::string) made.push_back(found->at(at).string());

    return made;
}

// The first year in `text`, when a comic can be of it.
std::optional<int> year_within(const std::string& text) {
    static const std::regex pattern{R"((?:^|\D)(1[89]\d\d|20\d\d)(?!\d))"};
    std::smatch found;

    return std::regex_search(text, found, pattern) ? std::optional<int>{std::stoi(found.str(1))} : std::nullopt;
}

// Adds `name` to `all` unless it is there or empty.
void add_once(std::vector<std::string>& all, std::string name) {
    if (!name.empty() && std::find(all.begin(), all.end(), name) == all.end()) all.push_back(std::move(name));
}

// The number a series of a catalogue gives a volume ("5", "t. 5"); empty for one of another kind
// ("album 208"), which numbers what a publisher issues.
std::string number_in_series(const std::string& text) {
    static const std::regex shape{R"(^\s*(?:(?:t|tom|vol|cz|nr)\.?\s*)?\[?(\d{1,3}(?:\s*-\s*\d{1,3})?)\]?\s*$)", std::regex::icase};
    std::smatch found;
    const std::string bare = unmarked_end(text);

    return bare.size() < 40 && std::regex_match(bare, found, shape) ? comic_number(found.str(1)) : std::string{};
}

// A comic a record of a catalogue describes: the series it is of and its volume there.
struct Catalogued {
    std::string series{};
    std::string language{};
    ComicVolume volume{};
};

// Whether `text` names a part in what draws: "[rys. Grzegorz]", "ilustracje", "kolory".
constexpr std::array<std::string_view, 3> drawing{"rys", "ilustr", "kolor"};

// The same of what writes.
constexpr std::array<std::string_view, 3> writing{"scen", "tekst", "napis"};

// Whether one of `words` begins somewhere in `text`.
template <std::size_t N>
bool worded(const std::string& text, const std::array<std::string_view, N>& words) {
    return std::any_of(words.begin(), words.end(), [&text](std::string_view one) { return text.find(one) != std::string::npos; });
}

// Who made the comic of `marc`: by the role a heading gives him, else by what the statement of the
// record says before his surname ("[rys. Grzegorz] Rosiński , [scen. Jean] Van Hamme"); one of whom
// neither says it is an author.
ComicPeople people_of(const Marc& marc) {
    const std::string stated = tal::text::lowered(marc.first("245", 'c'));
    ComicPeople made;

    for (const std::string_view tag : {std::string_view{"100"}, std::string_view{"700"}})
        for (const Marc::Subfields* one : marc.all(tag)) {
            const std::string heading = unmarked_end(Marc::of(*one, 'a'));
            const std::string name = forenames_first(heading);
            const std::string role = tal::text::lowered(Marc::of(*one, 'e'));

            if (name.empty()) continue;

            if (role.find("tłum") != std::string::npos || role.find("przekł") != std::string::npos) {
                add_once(made.translators, name);

                continue;
            }

            if (worded(role, drawing)) {
                add_once(made.artists, name);

                continue;
            }

            if (worded(role, writing)) {
                add_once(made.writers, name);

                continue;
            }

            const std::size_t at = stated.find(tal::text::lowered(heading.substr(0, heading.find(','))));
            const std::size_t from = at == std::string::npos || at == 0 ? std::string::npos : stated.find_last_of(",;", at - 1);
            const std::string before = at == std::string::npos ? std::string{} : stated.substr(from == std::string::npos ? 0 : from, from == std::string::npos ? at : at - from);

            if (worded(before, drawing) && !worded(before, writing)) add_once(made.artists, name);
            else if (worded(before, writing) && !worded(before, drawing)) add_once(made.writers, name);
            else add_once(made.authors, name);
        }

    return made;
}

// What the record `record` of the National Library says of a comic of the series `asked`: a volume
// by its number in the title ("Naruto. T. 1, Naruto Uzumaki"), else by the series it is said to be
// of (800, 490, 830: the one of the name asked first; those of publishers number their own), else a
// comic alone. None without a title.
std::optional<Catalogued> catalogued(const Value& record, const std::string& asked) {
    static const std::regex numbered{R"(^\s*\[?\s*(t|tom|cz|część|vol|nr|z|zesz|zeszyt)\.?\s*(\d{1,3}(?:\s*-\s*\d{1,3})?)\s*\]?\s*$)", std::regex::icase};
    const Marc marc{record};
    const std::string title = unmarked_end(marc.first("245", 'a'));
    const std::string part = unstopped(unmarked_end(marc.first("245", 'n')));
    Catalogued made;
    std::smatch found;

    if (title.empty()) return std::nullopt;

    if (part.size() < 40 && std::regex_match(part, found, numbered)) {
        const char mark = static_cast<char>(found.str(1).front() | 0x20);

        made.series = unstopped(title);
        made.volume.form = mark == 'n' || mark == 'z' ? ComicForm::issue : ComicForm::volume;
        made.volume.number = comic_number(found.str(2));
        made.volume.title = unstopped(unmarked_end(marc.first("245", 'p')));
    } else {
        std::string own;

        for (const auto& [tag, code] : {std::pair{std::string_view{"800"}, 't'}, std::pair{std::string_view{"490"}, 'a'}, std::pair{std::string_view{"830"}, 'a'}})
            for (const Marc::Subfields* one : marc.all(tag)) {
                std::string named = Marc::of(*one, code);

                named = unstopped(unmarked_end(named.substr(0, named.find(" /"))));

                if (tag == "800" && own.empty()) own = named;

                if (words_key(named) != asked) continue;

                if (made.series.empty()) made.series = named;

                if (made.volume.number.empty()) made.volume.number = number_in_series(Marc::of(*one, 'v'));
            }

        if (made.series.empty() && !own.empty() && words_key(own) != words_key(title)) {
            made.series = own;

            for (const Marc::Subfields* one : marc.all("800"))
                if (made.volume.number.empty()) made.volume.number = number_in_series(Marc::of(*one, 'v'));
        }

        if (made.series.empty()) made.series = unstopped(title);
        else if (words_key(title) != words_key(made.series)) made.volume.title = unstopped(title);

        if (made.volume.number.empty() && made.volume.title.empty()) made.volume.form = ComicForm::alone;
    }

    made.volume.year = year_within(text_at(record, "publicationYear"));

    for (const std::string_view tag : {std::string_view{"260"}, std::string_view{"264"}})
        if (made.volume.publisher.empty()) made.volume.publisher = unmarked_end(marc.first(tag, 'b'));

    std::erase(made.volume.publisher, '"');

    // A title in brackets is one the cataloguer supplied.
    if (made.volume.title.size() > 2 && made.volume.title.front() == '[' && made.volume.title.back() == ']') made.volume.title = made.volume.title.substr(1, made.volume.title.size() - 2);

    if (const std::string fixed = marc.control("008"); fixed.size() >= 38)
        if (const LanguageName* language = language_known(fixed.substr(35, 3))) made.language = language_tag(*language);

    made.volume.people = people_of(marc);

    return made;
}

// Gives the volumes of `one` without a number that of another edition of the same title, where the
// editions agree on it.
void number_by_titles(ComicEdition& one) {
    std::map<std::string, std::set<std::string>> numbers;

    for (const ComicVolume& volume : one.volumes)
        if (!volume.number.empty() && !volume.title.empty()) numbers[words_key(volume.title)].insert(volume.number);

    for (ComicVolume& volume : one.volumes) {
        if (!volume.number.empty() || volume.title.empty()) continue;

        if (const auto found = numbers.find(words_key(volume.title)); found != numbers.end() && found->second.size() == 1) volume.number = *found->second.begin();
    }
}

// The people of a series: all of its volumes together.
ComicPeople people_joined_of(const std::vector<ComicVolume>& all) {
    ComicPeople made;

    for (const ComicVolume& one : all) {
        for (const std::string& name : one.people.writers) add_once(made.writers, name);

        for (const std::string& name : one.people.artists) add_once(made.artists, name);

        for (const std::string& name : one.people.authors) add_once(made.authors, name);

        for (const std::string& name : one.people.translators) add_once(made.translators, name);
    }

    // One a volume tells the part of is no mere author in another.
    std::erase_if(made.authors, [&made](const std::string& name) {
        return std::find(made.writers.begin(), made.writers.end(), name) != made.writers.end() || std::find(made.artists.begin(), made.artists.end(), name) != made.artists.end();
    });

    return made;
}

// The names `one` goes by, as they are compared.
std::set<std::string> keys_of(const ComicEdition& one) {
    std::set<std::string> made{words_key(one.title)};

    for (const std::string& other : one.others)
        if (std::string key = words_key(other); !key.empty()) made.insert(std::move(key));

    return made;
}

// Whether the numbers of `volume` and `known` are one: of the same kind, or of any where a source
// tells no kinds apart (`plain`).
bool numbered_alike(const ComicVolume& volume, const Comic& known, bool plain) {
    return !known.number.empty() && volume.number == known.number && (plain ? known.form != ComicForm::special : volume.form == known.form);
}

// Whether every volume of `one` is of one kind, so that its numbers may be those of volumes or of
// issues alike.
bool plain_numbers(const ComicEdition& one) {
    return std::all_of(one.volumes.begin(), one.volumes.end(), [&one](const ComicVolume& other) { return other.form == one.volumes.front().form; });
}

// Whether the titles `one` and `other` of volumes are one, by their keys.
bool titled_alike(const std::string& one, const std::string& other) { return !one.empty() && !other.empty() && (one == other || likeness(one, other) >= alike); }

// The strings `all` as an array.
Value strings(const std::vector<std::string>& all) {
    Value made = Value::array();

    for (const std::string& one : all) made.push(one);

    return made;
}

// Puts the people `one` into `made`.
void put_people(Value& made, const ComicPeople& one) {
    for (const auto& [name, all] : {std::pair{"writers", &one.writers}, std::pair{"artists", &one.artists}, std::pair{"authors", &one.authors}, std::pair{"translators", &one.translators}})
        if (!all->empty()) made.put(name, strings(*all));
}

// The people `record` holds (`put_people`).
ComicPeople people_kept(const Value& record) { return ComicPeople{strings_at(record, "writers"), strings_at(record, "artists"), strings_at(record, "authors"), strings_at(record, "translators")}; }

}

// The series the records `records` of the National Library describe, asked for `asked`: the volumes
// of each together, under the name most of them give it, each once, those without a number numbered
// by other editions of the same title (`number_by_titles`).
std::vector<ComicEdition> catalogue_comics(const std::vector<Value>& records, std::string_view asked) {
    const std::string key = words_key(asked);
    std::vector<ComicEdition> made;
    std::map<std::string, std::size_t> places;
    std::vector<std::map<std::string, std::size_t>> names;

    for (const Value& record : records) {
        std::optional<Catalogued> one = catalogued(record, key);

        if (!one) continue;

        const std::string its = words_key(one->series);

        if (its.empty()) continue;

        const auto [place, fresh] = places.emplace(its, made.size());

        if (fresh) {
            ComicEdition edition;

            edition.source = "bn-comics";
            edition.id = its;
            made.push_back(std::move(edition));
            names.emplace_back();
        }

        ComicEdition& edition = made[place->second];

        ++names[place->second][one->series];

        if (edition.language.empty()) edition.language = one->language;

        if (edition.volumes.size() < most_volumes && std::find(edition.volumes.begin(), edition.volumes.end(), one->volume) == edition.volumes.end()) edition.volumes.push_back(std::move(one->volume));
    }

    for (std::size_t at = 0; at < made.size(); ++at) {
        ComicEdition& one = made[at];
        std::map<std::string, std::size_t> publishers;

        one.title = std::max_element(names[at].begin(), names[at].end(), [](const auto& first, const auto& second) { return first.second < second.second; })->first;
        number_by_titles(one);
        one.people = people_joined_of(one.volumes);

        for (const ComicVolume& volume : one.volumes)
            if (!volume.publisher.empty()) ++publishers[volume.publisher];

        if (!publishers.empty()) one.publisher = std::max_element(publishers.begin(), publishers.end(), [](const auto& first, const auto& second) { return first.second < second.second; })->first;
    }

    return made;
}

// The manga AniList describes in `media`: its names (romaji first, then English, its own and the
// others), who made it, the country and the year it began, and how many volumes it has once it is
// finished. None without a number or a name.
std::optional<ComicEdition> manga_edition(const Value& media) {
    const std::optional<std::int64_t> id = number_at(media, "id");
    const Value* title = object_at(media, "title");
    ComicEdition made;

    if (!id || title == nullptr) return std::nullopt;

    for (const std::string_view name : {std::string_view{"romaji"}, std::string_view{"english"}, std::string_view{"native"}}) {
        std::string held = text_at(*title, name);

        if (made.title.empty()) made.title = std::move(held);
        else if (held != made.title) add_once(made.others, std::move(held));
    }

    if (made.title.empty()) return std::nullopt;

    for (std::string& one : strings_at(media, "synonyms"))
        if (one != made.title) add_once(made.others, std::move(one));

    made.source = "anilist-manga";
    made.id = std::to_string(*id);
    made.country = text_at(media, "countryOfOrigin");
    made.manga = true;
    made.address = text_at(media, "siteUrl");

    if (const Value* start = object_at(media, "startDate"))
        if (const std::optional<std::int64_t> year = number_at(*start, "year"); year && *year > 1800 && *year < 2200) made.began = static_cast<int>(*year);

    if (const std::optional<std::int64_t> volumes = number_at(media, "volumes"); volumes && *volumes > 0 && *volumes < 2000) made.whole = static_cast<int>(*volumes);

    const Value* staff = object_at(media, "staff");
    const Value* edges = staff != nullptr ? array_at(*staff, "edges") : nullptr;

    for (std::size_t at = 0; edges != nullptr && at < edges->size(); ++at) {
        const Value& edge = edges->at(at);
        const Value* node = object_at(edge, "node");
        const Value* name = node != nullptr ? object_at(*node, "name") : nullptr;
        const std::string role = tal::text::lowered(text_at(edge, "role"));
        const std::string person = name != nullptr ? text_at(*name, "full") : std::string{};

        if (role.starts_with("story") || role.starts_with("original story")) add_once(made.people.writers, person);

        if (role.starts_with("art") || role.starts_with("story & art")) add_once(made.people.artists, person);
    }

    return made;
}

// The series Comic Vine describes in `volume`: its name, the year it began, its publisher, how many
// issues it has and its page. None without a number or a name.
std::optional<ComicEdition> vine_edition(const Value& volume) {
    const std::optional<std::int64_t> id = number_at(volume, "id");
    ComicEdition made;

    made.title = text_at(volume, "name");

    if (!id || made.title.empty()) return std::nullopt;

    made.source = "comicvine";
    made.id = std::to_string(*id);
    made.address = text_at(volume, "site_detail_url");
    made.began = year_within(text_at(volume, "start_year"));

    if (const Value* publisher = object_at(volume, "publisher")) made.publisher = text_at(*publisher, "name");

    if (const std::optional<std::int64_t> issues = number_at(volume, "count_of_issues"); issues && *issues > 0 && *issues < 5000) made.whole = static_cast<int>(*issues);

    return made;
}

// The issue Comic Vine describes in `issue`; none without a number.
std::optional<ComicVolume> vine_issue(const Value& issue) {
    ComicVolume made;

    made.form = ComicForm::issue;
    made.number = comic_number(text_at(issue, "issue_number"));
    made.title = text_at(issue, "name");
    made.year = year_within(text_at(issue, "cover_date"));

    return made.number.empty() ? std::nullopt : std::optional<ComicVolume>{std::move(made)};
}

// `one` as the file of the answers keeps it.
Value comic_edition_saved(const ComicEdition& one) {
    Value made = Value::object();

    made.put("source", one.source);
    made.put("id", one.id);
    made.put("title", one.title);

    for (const auto& [name, text] : {std::pair{"publisher", &one.publisher}, std::pair{"country", &one.country}, std::pair{"language", &one.language}, std::pair{"address", &one.address}})
        if (!text->empty()) made.put(name, *text);

    if (!one.others.empty()) made.put("others", strings(one.others));

    if (one.began) made.put("began", *one.began);

    if (one.whole) made.put("whole", *one.whole);

    if (one.manga) made.put("manga", true);

    put_people(made, one.people);

    if (one.volumes.empty()) return made;

    Value volumes = Value::array();

    for (const ComicVolume& volume : one.volumes) {
        Value each = Value::object();

        each.put("form", static_cast<std::int64_t>(volume.form));

        for (const auto& [name, text] : {std::pair{"number", &volume.number}, std::pair{"title", &volume.title}, std::pair{"publisher", &volume.publisher}})
            if (!text->empty()) each.put(name, *text);

        if (volume.year) each.put("year", *volume.year);

        put_people(each, volume.people);
        volumes.push(std::move(each));
    }

    made.put("volumes", std::move(volumes));

    return made;
}

// The series `record` holds (`comic_edition_saved`), or none for what is not one.
std::optional<ComicEdition> comic_edition_read(const Value& record) {
    ComicEdition made;

    made.source = text_at(record, "source");
    made.id = text_at(record, "id");
    made.title = text_at(record, "title");

    if (made.source.empty() || made.id.empty() || made.title.empty()) return std::nullopt;

    const auto small = [](const Value& from, std::string_view name) {
        const std::optional<std::int64_t> found = number_at(from, name);

        return found && *found > 0 && *found < 10000 ? std::optional<int>{static_cast<int>(*found)} : std::nullopt;
    };
    const Value* manga = record.find("manga");

    made.publisher = text_at(record, "publisher");
    made.country = text_at(record, "country");
    made.language = text_at(record, "language");
    made.address = text_at(record, "address");
    made.others = strings_at(record, "others");
    made.began = small(record, "began");
    made.whole = small(record, "whole");
    made.manga = manga != nullptr && manga->kind() == Kind::boolean && manga->boolean();
    made.people = people_kept(record);

    const Value* volumes = array_at(record, "volumes");

    for (std::size_t at = 0; volumes != nullptr && at < volumes->size(); ++at) {
        const Value& each = volumes->at(at);
        const std::int64_t form = number_at(each, "form").value_or(0);
        ComicVolume volume;

        if (form >= 0 && form <= static_cast<std::int64_t>(ComicForm::special)) volume.form = static_cast<ComicForm>(form);

        volume.number = text_at(each, "number");
        volume.title = text_at(each, "title");
        volume.publisher = text_at(each, "publisher");
        volume.year = small(each, "year");
        volume.people = people_kept(each);
        made.volumes.push_back(std::move(volume));
    }

    return made;
}

// How much what the disk says (`clues`) speaks for the series `one`: its name (or, of a comic
// alone, that a volume of it goes by the name), a volume of it with the number and the title of one
// on the disk, or the title alone where the disk has no number, that the numbers are there or are
// not more than it has, the year it began and whether it is a manga.
double comic_weight(const ComicClues& clues, const ComicEdition& one) {
    const std::string key = words_key(clues.series);
    const bool plain = plain_numbers(one);
    double made = name_other;
    std::size_t same = 0;
    std::size_t there = 0;
    std::size_t within = 0;
    std::size_t beyond = 0;

    for (const std::string& name : keys_of(one)) made = std::max(made, name == key ? name_same : likeness(name, key) >= alike ? name_near : name_other);

    if (made <= name_other && std::any_of(one.volumes.begin(), one.volumes.end(), [&key](const ComicVolume& volume) { return titled_alike(words_key(volume.title), key); })) made = name_of_volume;

    for (const Comic& known : clues.held) {
        const std::string title = words_key(known.title);
        bool matched = false;
        bool numbered = false;

        for (const ComicVolume& volume : one.volumes) {
            const bool number = numbered_alike(volume, known, plain);

            numbered = numbered || number;
            matched = matched || ((number || known.number.empty()) && titled_alike(words_key(volume.title), title));
        }

        if (matched) ++same;
        else if (numbered) ++there;
        else if (!known.number.empty() && known.form != ComicForm::special && one.whole && std::atoi(known.number.c_str()) > *one.whole) ++beyond;
        else if (!known.number.empty() && one.whole && one.volumes.empty()) ++within;
    }

    if (same > 0) made *= volume_same * (same > 1 ? 2.0 : 1.0);
    else if (there > 0) made *= number_there;
    else if (within > 0) made *= number_within;

    if (beyond > 0) made *= number_beyond;

    if (clues.began && one.began) made *= *clues.began == *one.began ? began_same : began_other;

    if (clues.manga) made *= one.manga ? manga_same : one.source == "comicvine" ? manga_other : 1.0;

    return made;
}

// The series `all` weighed against `clues`: those of one name at more sources count as one, which
// weighs as much as the best of them, so that they do not contend (`groups` says which each is of);
// its share of certainty makes it certain or close. The best is the first of its weight, by the
// order of the sources.
ComicsJudged comics_judged(const ComicClues& clues, const std::vector<ComicEdition>& all) {
    std::vector<std::vector<std::size_t>> groups;
    std::vector<std::set<std::string>> names;
    std::vector<double> weights;
    ComicsJudged made;
    double total = unknown_weight;

    for (std::size_t at = 0; at < all.size(); ++at) {
        const std::set<std::string> keys = keys_of(all[at]);
        std::size_t group = groups.size();

        weights.push_back(comic_weight(clues, all[at]));

        for (std::size_t one = 0; one < groups.size() && group == groups.size(); ++one) {
            const ComicEdition& first = all[groups[one].front()];
            const bool apart = first.source == all[at].source || (first.began && all[at].began && first.source != "anilist-manga" && all[at].source != "anilist-manga" && *first.began != *all[at].began);

            if (!apart && std::any_of(keys.begin(), keys.end(), [&](const std::string& key) { return names[one].contains(key); })) group = one;
        }

        if (group == groups.size()) {
            groups.emplace_back();
            names.emplace_back();
        }

        made.groups.push_back(group);
        groups[group].push_back(at);
        names[group].insert(keys.begin(), keys.end());
    }

    std::vector<double> most;

    for (const std::vector<std::size_t>& group : groups) {
        double best = 0.0;

        for (const std::size_t at : group) best = std::max(best, weights[at]);

        most.push_back(best);
        total += best;
    }

    for (const double one : weights) made.certainties.push_back(one / total);

    for (const double one : most) made.series.push_back(one / total);

    if (all.empty()) return made;

    made.best = static_cast<std::size_t>(std::max_element(weights.begin(), weights.end()) - weights.begin());
    made.certainty = made.certainties[made.best];
    made.verdict = made.certainty >= certain_share ? Verdict::certain : made.certainty >= likely_share ? Verdict::close : Verdict::none;

    return made;
}

// The comics `known` of one series completed by the series `one` of a source: the number of one
// that has none by its title (or by its name, when that is the title of a volume), the title of one
// that has none by its number; nothing where the editions of `one` do not agree, unless those of
// one publisher do, whose numbers and titles are those of two of `known` at least. The name of the
// series goes over theirs when `renaming`.
std::vector<Comic> comics_by(std::vector<Comic> known, const ComicEdition& one, bool renaming) {
    const std::set<std::string> names = keys_of(one);
    const bool plain = plain_numbers(one);
    std::map<std::string, std::size_t> agreeing;

    for (const Comic& comic : known) {
        const std::string title = words_key(comic.title);
        std::set<std::string> publishers;

        for (const ComicVolume& volume : one.volumes)
            if (!volume.publisher.empty() && numbered_alike(volume, comic, plain) && titled_alike(words_key(volume.title), title)) publishers.insert(volume.publisher);

        for (const std::string& publisher : publishers) ++agreeing[publisher];
    }

    const auto trusted = std::max_element(agreeing.begin(), agreeing.end(), [](const auto& first, const auto& second) { return first.second < second.second; });
    const std::string publisher = trusted != agreeing.end() && trusted->second > 1 ? trusted->first : std::string{};

    // The volume of `one` that `fits`, where those that do say one thing of `said`: of the
    // publisher trusted first, then of all.
    const auto agreed_on = [&one, &publisher](const auto& fits, const auto& said) {
        for (const bool own : {true, false}) {
            const ComicVolume* found = nullptr;
            bool torn = false;

            if (own && publisher.empty()) continue;

            for (const ComicVolume& volume : one.volumes) {
                if ((own && volume.publisher != publisher) || !fits(volume) || said(volume).empty()) continue;

                torn = torn || (found != nullptr && said(volume) != said(*found));
                found = found == nullptr ? &volume : found;
            }

            if (found != nullptr) return torn ? nullptr : found;
        }

        return static_cast<const ComicVolume*>(nullptr);
    };

    for (Comic& comic : known) {
        const std::string named = words_key(comic.series);

        if (comic.form == ComicForm::alone) {
            const bool by_name = comic.title.empty() && !names.contains(named);
            const std::string title = by_name ? named : words_key(comic.title);
            const ComicVolume* found = agreed_on([&title](const ComicVolume& volume) { return titled_alike(words_key(volume.title), title); }, [](const ComicVolume& volume) { return volume.number; });

            if (found != nullptr) {
                comic.form = found->form;
                comic.number = found->number;
                comic.title = found->title;

                if (by_name) comic.series = one.title;
            }
        } else if (comic.title.empty()) {
            const ComicVolume* found = agreed_on([&](const ComicVolume& volume) { return numbered_alike(volume, comic, plain); }, [](const ComicVolume& volume) { return words_key(volume.title); });

            if (found != nullptr && !names.contains(words_key(found->title))) comic.title = found->title;
        }

        if (renaming) comic.series = one.title;
    }

    return known;
}

// The numbers the volumes of `one` titled as the comic `known` have, each once in their order: more
// than one where its editions number it otherwise.
std::vector<std::string> numbers_titled(const ComicEdition& one, const Comic& known) {
    const std::string title = words_key(known.title);
    std::vector<std::string> made;

    for (const ComicVolume& volume : one.volumes)
        if (titled_alike(words_key(volume.title), title)) add_once(made, volume.number);

    std::sort(made.begin(), made.end());

    return made;
}

// The volume of `one` the comic `known` is, by its number, that of its title first; null when none.
const ComicVolume* volume_of(const ComicEdition& one, const Comic& known) {
    const std::string title = words_key(known.title);
    const bool plain = plain_numbers(one);
    const ComicVolume* made = nullptr;

    for (const ComicVolume& volume : one.volumes) {
        const bool number = numbered_alike(volume, known, plain) || (known.form == ComicForm::alone && volume.form == ComicForm::alone);

        if (!number) continue;

        if (titled_alike(words_key(volume.title), title)) return &volume;

        if (made == nullptr) made = &volume;
    }

    return made;
}

// The series `at` of `all` first, then the same one at the other sources, as they were `judged`.
std::vector<const ComicEdition*> same_series(const std::vector<ComicEdition>& all, const ComicsJudged& judged, std::size_t at) {
    std::vector<const ComicEdition*> made;

    if (at >= all.size() || judged.groups.size() != all.size()) return made;

    made.push_back(&all[at]);

    for (std::size_t one = 0; one < all.size(); ++one)
        if (one != at && judged.groups[one] == judged.groups[at]) made.push_back(&all[one]);

    return made;
}

// What the file of the comic `one`, which says `told`, is to say of it for `server`: its series,
// its number and its title as it is named (`told_as`), and what the file does not say as the
// editions `known` of its series do: who wrote and drew it, and that a manga of Japan is read from
// right to left. Who published and translated it, when and in what language are of one edition, so
// they are taken only where the person has `chosen` the series or the file has the title of a
// volume of it, and only where those volumes agree. What Comic Vine alone knows is never written,
// for its terms allow no copy of its data elsewhere: neither a title the comic has from there.
ComicTold comic_described(const Comic& one, const ComicTold& told, Server server, const std::vector<const ComicEdition*>& known, bool chosen) {
    const std::string title = words_key(one.title);
    const std::string stated = words_key(told.title);
    std::vector<const ComicVolume*> volumes;
    std::vector<const ComicEdition*> open;
    bool open_title = false;
    bool vine_title = false;
    Comic named = one;

    for (const ComicEdition* edition : known) {
        const bool plain = plain_numbers(*edition);
        const bool vine = edition->source == "comicvine";

        if (!vine) open.push_back(edition);

        for (const ComicVolume& volume : edition->volumes) {
            const std::string its = words_key(volume.title);
            const bool titled = titled_alike(its, title);

            if (titled) (vine ? vine_title : open_title) = true;

            if (vine || (!title.empty() && !its.empty() && !titled)) continue;

            if (numbered_alike(volume, one, plain) || (titled && one.number.empty()) || (one.form == ComicForm::alone && volume.form == ComicForm::alone)) volumes.push_back(&volume);
        }
    }

    if (told.title.empty() && vine_title && !open_title) named.title.clear();

    ComicTold made = told_as(named, told, server);
    ComicPeople people;

    for (const ComicVolume* volume : volumes)
        if (people.empty()) people = volume->people;

    for (const ComicEdition* edition : open)
        if (people.empty()) people = edition->people;

    if (made.writer.empty() && made.artist.empty() && people.writers.empty()) made.writer = people_joined(people.authors);

    if (made.writer.empty()) made.writer = people_joined(people.writers);

    if (made.artist.empty()) made.artist = people_joined(people.artists);

    if (made.reading.empty() || made.reading == "Unknown")
        if (std::any_of(open.begin(), open.end(), [](const ComicEdition* edition) { return edition->manga && edition->country == "JP"; })) made.reading = "YesAndRightToLeft";

    if (!chosen) std::erase_if(volumes, [&stated](const ComicVolume* volume) { return !titled_alike(words_key(volume->title), stated); });

    if (volumes.empty()) return made;

    // What the volumes say by `said`, where they say one thing.
    const auto agreed = [&volumes](const auto& said) {
        std::string found;

        for (const ComicVolume* volume : volumes) {
            const std::string its = said(*volume);

            if (its.empty()) continue;

            if (!found.empty() && its != found) return std::string{};

            found = its;
        }

        return found;
    };

    if (made.publisher.empty()) made.publisher = agreed([](const ComicVolume& volume) { return volume.publisher; });

    if (made.translator.empty()) made.translator = agreed([](const ComicVolume& volume) { return people_joined(volume.people.translators); });

    if (!made.year)
        if (const std::string year = agreed([](const ComicVolume& volume) { return volume.year ? std::to_string(*volume.year) : std::string{}; }); !year.empty()) made.year = std::stoi(year);

    for (const ComicEdition* edition : open)
        if (made.language.empty() && !edition->volumes.empty()) made.language = edition->language;

    return made;
}

// The last volume `one` tells of: the highest number of those it holds, or how many there are; none
// when it says neither.
std::optional<int> last_volume(const ComicEdition& one) {
    std::optional<int> made = one.whole;

    for (const ComicVolume& volume : one.volumes)
        if (const int number = std::atoi(volume.number.c_str()); number > 0 && number < 2000 && (!made || number > *made)) made = number;

    return made;
}

// The names `all` parted by ", ", at most three of them, "…" after them for more.
std::string people_joined(const std::vector<std::string>& all) {
    constexpr std::size_t most = 3;
    std::string made;

    for (std::size_t at = 0; at < all.size() && at < most; ++at) made += (made.empty() ? "" : ", ") + all[at];

    return all.size() > most ? made + ", …" : made;
}

}
