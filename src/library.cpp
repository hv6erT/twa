#include "library.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <regex>
#include <system_error>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/json.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "evidence.hpp"
#include "said.hpp"
#include "tables.hpp"

namespace twa {

namespace {

// The version of library.json this twa writes; one before it, or none, is the old twa's.
constexpr std::int64_t version = 2;

// The files that keep the media servers out of `.twa`: Plex and Emby 4.9 read patterns, where a
// star means everything at any depth; Jellyfin and Emby 4.8 skip a folder with an empty .ignore
// file, Kodi one with an empty .nomedia file.
constexpr std::array<std::pair<std::string_view, std::string_view>, 4> markers{{
    {".plexignore", "*\n"},
    {".embyignore", "*\n"},
    {".ignore", ""},
    {".nomedia", ""},
}};

// The endings of films and of sound, in lower case.
constexpr std::array<std::string_view, 14> film_endings{"mkv", "mp4", "avi", "m4v", "mov", "wmv", "mpg", "mpeg", "ts", "m2ts", "webm", "ogv", "flv", "vob"};

constexpr std::array<std::string_view, 10> sound_endings{"mp3", "flac", "m4a", "ogg", "opus", "wav", "wma", "aac", "ape", "wv"};

// The words of `Holding` and `Server` as library.json writes them.
constexpr std::array<std::pair<Holding, std::string_view>, 6> holding_words{
    {{Holding::films, "films"}, {Holding::music, "music"}, {Holding::memories, "memories"}, {Holding::audiobooks, "audiobooks"}, {Holding::ebooks, "ebooks"}, {Holding::comics, "comics"}}};

// The words of `Titling` as library.json writes them.
constexpr std::array<std::pair<Titling, std::string_view>, 3> titling_words{{{Titling::original_latin, "original-latin"}, {Titling::own, "own"}, {Titling::original, "original"}}};

constexpr std::array<std::pair<Server, std::string_view>, 6> server_words{
    {{Server::jellyfin, "jellyfin"}, {Server::plex, "plex"}, {Server::kodi, "kodi"}, {Server::audiobookshelf, "audiobookshelf"}, {Server::kavita, "kavita"}, {Server::komga, "komga"}}};

// The switches of what the review reports, by their names in library.json.
constexpr std::array<std::pair<std::string_view, bool Reports::*>, 7> report_fields{{{"misplaced", &Reports::misplaced},
                                                                                    {"missing", &Reports::missing},
                                                                                    {"narrow", &Reports::narrow},
                                                                                    {"junk", &Reports::junk},
                                                                                    {"albums", &Reports::albums},
                                                                                    {"lossless", &Reports::lossless},
                                                                                    {"broken", &Reports::broken}}};

// The words of `MemoryLayout` as library.json writes them.
constexpr std::array<std::pair<MemoryLayout, std::string_view>, 4> layout_words{{{MemoryLayout::days, "days"}, {MemoryLayout::months, "months"}, {MemoryLayout::events, "events"}, {MemoryLayout::kept, "kept"}}};

// Whether the ending of `name`, case aside, is one of `endings`.
template <std::size_t N>
bool ends_in(std::string_view name, const std::array<std::string_view, N>& endings) {
    const std::string ending = tal::text::lowered(tal::Path{std::string{name}}.extension());

    return std::find(endings.begin(), endings.end(), ending) != endings.end();
}

// `text` with no spaces around it.
std::string trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(" \t-");
    const auto last = text.find_last_not_of(" \t-");

    return first == std::string_view::npos ? std::string{} : std::string{text.substr(first, last - first + 1)};
}

// The number `text` holds whole, or none.
std::optional<int> number_of(std::string_view text) {
    int made = 0;
    const auto [end, fault] = std::from_chars(text.data(), text.data() + text.size(), made);

    return fault == std::errc{} && end == text.data() + text.size() ? std::optional<int>{made} : std::nullopt;
}

// The phrases the services add to the names of the recordings they give, from the table of tails
// (`tables::tails`), read once.
const std::vector<std::string>& tail_phrases() {
    static const std::vector<std::string> made = [] {
        std::vector<std::string> phrases;
        const tal::json::Value table = tal::json::parsed(tables::tails);

        if (const tal::json::Value* tails = table.find("tails"); tails != nullptr && tails->kind() == tal::json::Kind::array)
            for (std::size_t at = 0; at < tails->size(); ++at)
                if (const tal::json::Value* phrase = tails->at(at).find("phrase"); phrase != nullptr && phrase->kind() == tal::json::Kind::string && !phrase->string().empty())
                    phrases.push_back(phrase->string());

        return phrases;
    }();

    return made;
}

// `stem` without what a service adds to the name of a recording: the tail with its phrase (one of
// `tail_phrases`, cut from the last " - " before it, else from the phrase, to the phrase's end),
// kept in `into.tail`, and the date of the recording at the end, with its time ("_2026-11-26",
// "_2026-11-26_18-56-24"), `into.dated` saying so; what stands after the tail stays.
std::string untailed(std::string stem, Named& into) {
    for (const std::string& phrase : tail_phrases()) {
        const std::size_t at = stem.find(phrase);

        if (at == std::string::npos) continue;

        const std::size_t dash = at == 0 ? std::string::npos : stem.rfind(" - ", at - 1);
        const std::size_t from = dash == std::string::npos ? at : dash;
        const std::size_t begins = dash == std::string::npos ? at : dash + 3;
        const std::size_t upto = at + phrase.size();

        into.tail = trimmed(std::string_view{stem}.substr(begins, upto - begins));
        stem = stem.substr(0, from) + stem.substr(upto);

        break;
    }

    static const std::regex stamped{R"((?:^|[\s._-])\d{4}-\d{2}-\d{2}(?:[\s._T-]\d{2}[-:.]\d{2}(?:[-:.]\d{2})?)?$)"};
    std::smatch found;

    if (std::regex_search(stem, found, stamped)) {
        stem = found.prefix().str();
        into.dated = true;
    }

    if (into.tail.empty() && !into.dated) return stem;

    while (!stem.empty() && std::string_view{" ._-"}.find(stem.back()) != std::string_view::npos) stem.pop_back();

    return stem;
}

// `text` with each run of white space (space, tab, line ends) made one space.
std::string single_spaced(std::string_view text) {
    std::string made;

    made.reserve(text.size());

    for (const char one : text) {
        const bool blank = one == ' ' || one == '\t' || one == '\n' || one == '\r' || one == '\f' || one == '\v';

        if (!blank) made.push_back(one);
        else if (made.empty() || made.back() != ' ') made.push_back(' ');
    }

    return made;
}

// A tag of a release from the table of tags (`tables::tags`): what it is (quality, source, codec,
// sound, language, release, format, edition), the words it matches as a whole word of a name, case
// aside, whether it marks a release beyond doubt (`strong`, as "1080p" or "x264" do, unlike "web"
// or "pl", which a title may hold), the label of an edition and whether that is another cut than
// the cinema's (`cut`).
struct Tag {
    std::string kind;
    std::regex pattern;
    bool strong = false;
    std::string label;
    bool cut = false;
};

// What stands between the words of a name.
constexpr std::string_view apart = R"([\s._\-\[\](),])";

// The tags of the table, read once.
const std::vector<Tag>& tags() {
    static const std::vector<Tag> made = [] {
        std::vector<Tag> all;
        const tal::json::Value table = tal::json::parsed(tables::tags);

        if (const tal::json::Value* listed = table.find("tags"); listed != nullptr && listed->kind() == tal::json::Kind::array)
            for (std::size_t at = 0; at < listed->size(); ++at) {
                const tal::json::Value& one = listed->at(at);
                const tal::json::Value* kind = one.find("kind");
                const tal::json::Value* pattern = one.find("pattern");
                const tal::json::Value* strong = one.find("strong");
                const tal::json::Value* label = one.find("label");
                const tal::json::Value* cut = one.find("cut");

                if (kind == nullptr || pattern == nullptr || kind->kind() != tal::json::Kind::string || pattern->kind() != tal::json::Kind::string) continue;

                all.push_back(Tag{kind->string(), std::regex{"(?:^|" + std::string{apart} + ")(" + pattern->string() + ")(?=$|" + std::string{apart} + ")", std::regex::icase},
                                  strong != nullptr && strong->kind() == tal::json::Kind::boolean && strong->boolean(),
                                  label != nullptr && label->kind() == tal::json::Kind::string ? label->string() : std::string{},
                                  cut != nullptr && cut->kind() == tal::json::Kind::boolean && cut->boolean()});
            }

        return all;
    }();

    return made;
}

// A tag found in a name: where its word starts and ends, and which tag it is.
struct Tagged {
    std::size_t from = 0;
    std::size_t upto = 0;
    const Tag* tag = nullptr;
};

// Every tag of `text`, in the order they stand; of two that start at one place, the longer.
std::vector<Tagged> tagged(const std::string& text) {
    std::vector<Tagged> made;

    for (const Tag& tag : tags())
        for (auto at = std::sregex_iterator{text.begin(), text.end(), tag.pattern}; at != std::sregex_iterator{}; ++at) {
            const auto from = static_cast<std::size_t>(at->position(1));

            made.push_back(Tagged{from, from + static_cast<std::size_t>(at->length(1)), &tag});
        }

    std::sort(made.begin(), made.end(), [](const Tagged& one, const Tagged& other) { return one.from != other.from ? one.from < other.from : one.upto > other.upto; });

    return made;
}

// Whether `text` holds a letter or a digit.
bool worded(std::string_view text) {
    return std::any_of(text.begin(), text.end(), [](char one) { return std::isalnum(static_cast<unsigned char>(one)) != 0 || static_cast<unsigned char>(one) >= 0x80; });
}

// Whether `text` is made of tags alone ("Lektor PL", "1080p BluRay"): nothing worded is left once
// they are out.
bool tags_only(const std::string& text) {
    std::string rest = text;
    std::size_t taken = 0;

    for (const Tagged& one : tagged(text)) {
        if (one.from < taken) continue;

        std::fill(rest.begin() + static_cast<std::ptrdiff_t>(one.from), rest.begin() + static_cast<std::ptrdiff_t>(one.upto), ' ');
        taken = one.upto;
    }

    return worded(text) && !worded(rest);
}

// Where the title of `text`, a name without a year, ends: at the first tag after a word that is
// none, when a tag beyond doubt (`strong`) stands from there on ("Heat 1080p BluRay x264-GRUPA"
// ends before "1080p"); the end of `text` otherwise ("The Web", "Heat Lektor PL").
std::size_t title_end(const std::string& text) {
    const std::vector<Tagged> found = tagged(text);

    for (std::size_t at = 0; at < found.size(); ++at) {
        if (!worded(std::string_view{text}.substr(0, found[at].from))) continue;

        const bool sure = std::any_of(found.begin() + static_cast<std::ptrdiff_t>(at), found.end(), [](const Tagged& one) { return one.tag->strong; });

        if (sure) return found[at].from;
    }

    return text.size();
}

// `stem` read as a name of a release in the year `now`. Its dots and underscores are spaces when it
// has no spaces, an address of a site before it goes ("www.example.pl - Heat"). The title runs up
// to the year in parentheses ("Heat (1995)", "Poirot (1989-2013)"), else up to the last lone year
// after it ("Diuna.2021.2160p", "1917.2019"), else up to a year in square brackets ("Heat [1995]");
// the year and the year it ended are taken from there. Only a year a film can have, from 1888 to
// `now`, is a year; another number stays in the title ("Blade Runner 2049 (2017)"). A name without
// a year ends before its tags of a release (`title_end`). The tags in square and curly brackets go
// ("[1080p]", "{tmdb-4780}"); a part in parentheses after the title is left out, as tags alone
// ("(Lektor PL)") or as another title ("Obsesja (Obsession)", `also`), as is a title after " / " or
// " aka "; a parenthesis that starts the name stays ("(500) Days of Summer"), and so does a number
// in parentheses that is no year ("Kosmos (2056)" before 2056). An edition the name names past its
// title ("Director's Cut") is kept apart (`edition`); one in the title itself ("The Final Cut
// (1995)") is none.
Named titled(std::string_view stem, int now) {
    std::string text{stem};

    if (text.find(' ') == std::string::npos) std::replace_if(text.begin(), text.end(), [](char one) { return one == '.' || one == '_'; }, ' ');

    static const std::regex site{R"(^\s*\[?\s*www\.[^\s\]]+\s*\]?\s*(?:-\s*)?)", std::regex::icase};

    text = std::regex_replace(text, site, "");

    Named made;
    std::smatch found;
    static const std::regex lone{R"((?=(?:^|\s)(\d{4})(?:\s|$)))"};
    const auto year_like = [now](const std::string& digits) {
        const std::optional<int> year = number_of(digits);

        return year && plausible_year(*year, now);
    };
    static const std::regex bracketed{R"(\((\d{4})(?:\s*(?:-|–)\s*(\d{4}))?\))"};
    static const std::regex boxed{R"(\[(\d{4})\])"};
    static const std::regex squared{R"(\s*\[[^\]]*\]\s*)"};
    std::optional<std::smatch> last;

    for (auto at = std::sregex_iterator{text.begin(), text.end(), lone}; at != std::sregex_iterator{}; ++at)
        if (at->position(1) > 0 && year_like(at->str(1))) last = *at;

    if (std::regex_search(text, found, bracketed) && year_like(found.str(1))) {
        made.title = std::string{std::string_view{text}.substr(0, static_cast<std::size_t>(found.position(0)))};
        made.year = number_of(found.str(1));

        if (found[2].matched) made.last_year = number_of(found.str(2));
    } else if (last) {
        made.title = std::string{std::string_view{text}.substr(0, static_cast<std::size_t>(last->position(1)))};
        made.year = number_of(last->str(1));
    } else if (std::regex_search(text, found, boxed) && found.position(0) > 0 && year_like(found.str(1))) {
        made.title = std::string{std::string_view{text}.substr(0, static_cast<std::size_t>(found.position(0)))};
        made.year = number_of(found.str(1));
    } else {
        made.title = text;
    }

    made.title = std::regex_replace(made.title, squared, " ");

    static const std::regex braced{R"(\s*\{[^}]*\}\s*)"};

    made.title = std::regex_replace(made.title, braced, " ");

    static const std::regex parenthesis{R"(\(([^()]*)\))"};
    std::string kept;
    std::size_t from = 0;

    for (auto at = std::sregex_iterator{made.title.begin(), made.title.end(), parenthesis}; at != std::sregex_iterator{}; ++at) {
        const auto where = static_cast<std::size_t>(at->position(0));
        const std::string inner = trimmed(at->str(1));
        static const std::regex numeral{R"(^\d+(?:\s*(?:-|–)\s*\d+)?$)"};

        if (!worded(std::string_view{made.title}.substr(0, where)) || std::regex_match(inner, numeral)) continue;

        kept += made.title.substr(from, where - from) + " ";
        from = where + static_cast<std::size_t>(at->length(0));

        if (!inner.empty() && !tags_only(inner)) made.also.push_back(inner);
    }

    made.title = kept + made.title.substr(from);

    static const std::regex other{R"(\s+/\s+|\s+aka\s+)", std::regex::icase};
    std::vector<std::string> titles;

    for (auto at = std::sregex_token_iterator{made.title.begin(), made.title.end(), other, -1}; at != std::sregex_token_iterator{}; ++at)
        if (std::string one = trimmed(at->str()); !one.empty()) titles.push_back(std::move(one));

    if (titles.size() > 1) {
        made.title = titles.front();
        made.also.insert(made.also.begin(), titles.begin() + 1, titles.end());
    }

    if (!made.year) made.title = made.title.substr(0, title_end(made.title));

    made.title = trimmed(single_spaced(made.title));

    std::string rest = text;

    if (const std::size_t at = rest.find(made.title); !made.title.empty() && at != std::string::npos) rest.erase(at, made.title.size());

    made.edition = edition_of(rest);

    for (std::string& one : made.also) one = trimmed(one.substr(0, title_end(one)));

    std::erase_if(made.also, [](const std::string& one) { return one.empty(); });

    return made;
}

// The season of a folder named "Season 01", "Specials" (0) or "S01", or none.
std::optional<int> season_of(std::string_view folder) {
    std::smatch found;
    const std::string text{folder};

    static const std::regex seasoned{R"((?:[Ss]eason|[Ss]ezon|S)\s*(\d{1,2}))"};

    if (tal::text::lowered(text) == "specials") return 0;

    if (std::regex_match(text, found, seasoned)) return number_of(found.str(1));

    return std::nullopt;
}

// The number `value` in at least two digits.
std::string two(int value) {
    char made[12] = {};

    (void)std::snprintf(made, sizeof made, "%02d", value);

    return made;
}

// The trouble of library.json at `root`, said for people.
std::string broken_at(const std::string& why) { return said::library::broken(why); }

}

// The servers a library that holds `one` can be laid out for, the default first.
std::vector<Server> servers_of(Holding one) {
    if (one == Holding::audiobooks) return {Server::audiobookshelf, Server::jellyfin, Server::plex};

    if (one == Holding::ebooks) return {Server::audiobookshelf, Server::jellyfin, Server::kavita};

    if (one == Holding::comics) return {Server::kavita, Server::komga};

    return {Server::jellyfin, Server::plex, Server::kodi};
}

// The word of `one` in library.json.
std::string_view holding_word(Holding one) {
    for (const auto& [value, word] : holding_words)
        if (value == one) return word;

    return "films";
}

// The word of `one` in library.json.
std::string_view server_word(Server one) {
    for (const auto& [value, word] : server_words)
        if (value == one) return word;

    return "jellyfin";
}

// The word of `one` in library.json.
std::string_view titling_word(Titling one) {
    for (const auto& [value, word] : titling_words)
        if (value == one) return word;

    return "original-latin";
}

std::string_view layout_word(MemoryLayout one) {
    for (const auto& [value, word] : layout_words)
        if (value == one) return word;

    return "days";
}

// library.json of `one`, its version first.
std::string written(const Library& one) {
    tal::json::Value made = tal::json::Value::object();

    made.put("version", tal::json::Value{version});
    made.put("kind", tal::json::Value{std::string{holding_word(one.holding)}});
    made.put("server", tal::json::Value{std::string{server_word(one.server)}});
    made.put("nfo", tal::json::Value{one.nfo});
    made.put("certain", tal::json::Value{one.certain});
    made.put("trash_days", tal::json::Value{static_cast<std::int64_t>(one.trash_days)});
    made.put("retag", tal::json::Value{one.retag});
    made.put("convert", tal::json::Value{one.convert});
    made.put("choosing", tal::json::Value{static_cast<std::int64_t>(one.choosing)});
    made.put("layout", tal::json::Value{std::string{layout_word(one.layout)}});
    made.put("dated_names", tal::json::Value{one.dated_names});
    made.put("write_dates", tal::json::Value{one.write_dates});

    made.put("titling", tal::json::Value{std::string{titling_word(one.titling)}});

    tal::json::Value reports = tal::json::Value::object();

    for (const auto& [name, member] : report_fields) reports.put(std::string{name}, tal::json::Value{one.reports.*member});

    made.put("reports", std::move(reports));

    tal::json::Value folded = tal::json::Value::array();

    for (const std::string& group : one.folded) folded.push(tal::json::Value{group});

    made.put("folded", std::move(folded));

    return tal::json::written(made, true) + "\n";
}

// What library.json `text` says: a library of this twa; one of the old twa (a version before this
// one, or none); or broken, with why and where, for a text that is not JSON, not an object, or
// whose fields are missing or unknown. Its tags written from MusicBrainz (`retag`) and the
// threshold of choosing alone (`choosing`, one of `choosing_thresholds`) may be missing: off; so
// may the layout of memories (`layout`: by days), their names by the moment taken (`dated_names`:
// on) and the writing of their dates set right (`write_dates`: on), what the review reports
// (`reports`, an object of switches, each missing on) and the groups folded in its window
// (`folded`: none).
Shelf read_shelf(std::string_view text) {
    Shelf made;
    tal::json::Value document;

    try {
        document = tal::json::parsed(text);
    } catch (const tal::Trouble& why) {
        return Shelf{Found::broken, {}, broken_at(why.what())};
    }

    if (document.kind() != tal::json::Kind::object) return Shelf{Found::broken, {}, broken_at(said::library::not_object())};

    const tal::json::Value* given = document.find("version");

    if (given == nullptr || given->kind() != tal::json::Kind::integer || given->integer() < version) return Shelf{Found::old, {}, {}};

    if (given->integer() > version) return Shelf{Found::broken, {}, broken_at(said::library::newer(std::to_string(given->integer())))};

    const auto field = [&document](std::string_view name, tal::json::Kind kind) -> const tal::json::Value* {
        const tal::json::Value* one = document.find(name);

        return one != nullptr && one->kind() == kind ? one : nullptr;
    };
    const auto wrong = [](std::string_view name, const tal::json::Value* where) {
        const std::string place = where == nullptr ? std::string{} : said::library::place(std::to_string(where->line()), std::to_string(where->column()));

        return Shelf{Found::broken, {}, broken_at(said::library::field(std::string{name}) + place)};
    };

    const tal::json::Value* kind = field("kind", tal::json::Kind::string);
    const tal::json::Value* server = field("server", tal::json::Kind::string);
    const tal::json::Value* nfo = field("nfo", tal::json::Kind::boolean);
    const tal::json::Value* certain = field("certain", tal::json::Kind::boolean);

    made.found = Found::library;

    const auto holding = std::find_if(holding_words.begin(), holding_words.end(), [kind](const auto& one) { return kind != nullptr && one.second == kind->string(); });

    if (holding == holding_words.end()) return wrong("kind", document.find("kind"));

    const auto served = std::find_if(server_words.begin(), server_words.end(), [server](const auto& one) { return server != nullptr && one.second == server->string(); });

    const std::vector<Server> able = servers_of(holding->first);

    if (served == server_words.end() || std::find(able.begin(), able.end(), served->first) == able.end()) return wrong("server", document.find("server"));

    if (nfo == nullptr) return wrong("nfo", document.find("nfo"));

    if (certain == nullptr) return wrong("certain", document.find("certain"));

    made.library = Library{holding->first, served->first, nfo->boolean(), certain->boolean()};

    if (const tal::json::Value* days = document.find("trash_days")) {
        if (days->kind() != tal::json::Kind::integer || days->integer() < 0 || days->integer() > 3650) return wrong("trash_days", days);

        made.library.trash_days = static_cast<int>(days->integer());
    }

    if (const tal::json::Value* retag = document.find("retag")) {
        if (retag->kind() != tal::json::Kind::boolean) return wrong("retag", retag);

        made.library.retag = retag->boolean();
    }

    if (const tal::json::Value* convert = document.find("convert")) {
        if (convert->kind() != tal::json::Kind::boolean) return wrong("convert", convert);

        made.library.convert = convert->boolean();
    }

    if (const tal::json::Value* choosing = document.find("choosing")) {
        if (choosing->kind() != tal::json::Kind::integer || std::find(choosing_thresholds.begin(), choosing_thresholds.end(), choosing->integer()) == choosing_thresholds.end())
            return wrong("choosing", choosing);

        made.library.choosing = static_cast<int>(choosing->integer());
    }

    if (const tal::json::Value* titling = document.find("titling")) {
        const auto named = std::find_if(titling_words.begin(), titling_words.end(), [titling](const auto& one) { return titling->kind() == tal::json::Kind::string && one.second == titling->string(); });

        if (named == titling_words.end()) return wrong("titling", titling);

        made.library.titling = named->first;
    }

    if (const tal::json::Value* layout = document.find("layout")) {
        const auto laid = std::find_if(layout_words.begin(), layout_words.end(), [layout](const auto& one) { return layout->kind() == tal::json::Kind::string && one.second == layout->string(); });

        if (laid == layout_words.end()) return wrong("layout", layout);

        made.library.layout = laid->first;
    }

    if (const tal::json::Value* dated = document.find("dated_names")) {
        if (dated->kind() != tal::json::Kind::boolean) return wrong("dated_names", dated);

        made.library.dated_names = dated->boolean();
    }

    if (const tal::json::Value* writing = document.find("write_dates")) {
        if (writing->kind() != tal::json::Kind::boolean) return wrong("write_dates", writing);

        made.library.write_dates = writing->boolean();
    }

    if (const tal::json::Value* reports = document.find("reports")) {
        if (reports->kind() != tal::json::Kind::object) return wrong("reports", reports);

        for (const auto& [name, member] : report_fields) {
            const tal::json::Value* one = reports->find(name);

            if (one == nullptr) continue;

            if (one->kind() != tal::json::Kind::boolean) return wrong(std::string{"reports."} + std::string{name}, one);

            made.library.reports.*member = one->boolean();
        }
    }

    if (const tal::json::Value* folded = document.find("folded")) {
        if (folded->kind() != tal::json::Kind::array) return wrong("folded", folded);

        for (std::size_t at = 0; at < folded->size(); ++at) {
            if (folded->at(at).kind() != tal::json::Kind::string) return wrong("folded", &folded->at(at));

            made.library.folded.push_back(folded->at(at).string());
        }
    }

    return made;
}

// What `.twa` at exactly `root` of `files` says: none without library.json (or without `.twa`),
// else as `read_shelf` reads it; a file that cannot be read is broken with the reason.
tal::Task<Shelf> shelf_at(tal::Port<tal::fs::Files> files, tal::Path root) {
    const tal::Path file = root / den / described_in;
    std::optional<tal::Bytes> bytes;
    std::string trouble;

    try {
        tal::Task<std::optional<tal::Bytes>> reading = files->read(file);

        bytes = co_await std::move(reading);
    } catch (const tal::Trouble& why) {
        trouble = why.what();
    }

    if (!trouble.empty()) co_return Shelf{Found::broken, {}, broken_at(trouble)};

    if (!bytes) co_return Shelf{};

    co_return read_shelf(tal::text::of(*bytes));
}

// The library `folder` of `files` lies in: the nearest of it and the folders above it that holds
// library.json, with what that says; none when no folder up to the root does.
tal::Task<std::optional<std::pair<tal::Path, Shelf>>> shelf_of(tal::Port<tal::fs::Files> files, tal::Path folder) {
    ShelfFinder finder{std::move(files)};
    tal::Task<std::optional<std::pair<tal::Path, Shelf>>> finding = finder.of(std::move(folder));

    co_return co_await std::move(finding);
}

// The library `folder` lies in, as `shelf_of` finds it, each folder on the way asked once for all
// that is asked of this finder: thousands of files are told apart by their few folders.
tal::Task<std::optional<std::pair<tal::Path, Shelf>>> ShelfFinder::of(tal::Path folder) {
    std::vector<std::string> passed;
    std::optional<std::pair<tal::Path, Shelf>> made;

    for (tal::Path at = folder;; at = at.parent()) {
        if (const auto known = found_.find(at.text()); known != found_.end()) {
            made = known->second;

            break;
        }

        tal::Task<Shelf> reading = shelf_at(files_, at);
        const Shelf found = co_await std::move(reading);

        passed.push_back(at.text());

        if (found.found != Found::none) {
            made = std::pair{at, found};

            break;
        }

        if (at.root() || at.parent().same(at)) break;
    }

    for (std::string& one : passed) found_.emplace(std::move(one), made);

    co_return made;
}

// Founds the library `library` at `root` of `files`: `.twa` with the markers that keep the media
// servers out of it, hidden on Windows as the folder of Git is, and library.json last, since that
// is what makes the folder a library, so that founding cut short leaves no library behind. Founding
// again writes what is given. Throws `Trouble` exists for a root within another library.
tal::Task<void> found_library(tal::Port<tal::fs::Files> files, tal::Path root, Library library) {
    if (!root.root() && !root.parent().same(root)) {
        tal::Task<std::optional<std::pair<tal::Path, Shelf>>> looking = shelf_of(files, root.parent());
        const std::optional<std::pair<tal::Path, Shelf>> above = co_await std::move(looking);

        if (above && above->second.found == Found::library) throw tal::Trouble{tal::Kind::exists, said::library::within(above->first.text()), root.text()};
    }

    const tal::Path folder = root / den;

    try {
        tal::Task<void> making = files->make(folder);

        co_await std::move(making);
    } catch (const tal::Trouble& why) {
        if (why.kind() != tal::Kind::exists) throw;
    }

    for (const auto& [name, text] : markers) {
        const tal::Path marker = folder / name;
        tal::Task<void> writing = files->write(marker, tal::bytes(text));

        co_await std::move(writing);
    }

#ifdef _WIN32
    tal::Task<std::optional<tal::fs::Entry>> looking = files->look(folder);
    const std::optional<tal::fs::Entry> entry = co_await std::move(looking);

    if (!entry) throw tal::Trouble{tal::Kind::missing, "There is no " + folder.text() + ".", folder.text()};

    tal::fs::Attributes attributes = entry->attributes;

    attributes.hidden = true;

    tal::Task<void> hiding = files->change(folder, tal::fs::Changing{attributes});

    co_await std::move(hiding);
#endif

    tal::Task<void> describing = rewrite_library(files, root, library);

    co_await std::move(describing);
}

// Writes library.json of `library` at `root` of `files`, whole or not at all.
tal::Task<void> rewrite_library(tal::Port<tal::fs::Files> files, tal::Path root, Library library) {
    const tal::Path described = root / den / described_in;
    tal::Task<void> writing = files->write(described, tal::bytes(written(library)));

    co_await std::move(writing);
}

// Whether `entry` has the name of a folder twa keeps for itself, `.twa` or `.twa-stara`: it is no
// item of a library, neither where it lies nor in another.
bool named_as_den(const tal::fs::Entry& entry) { return entry.where.name() == den || entry.where.name() == aside; }

// Which of `entries` is the folder `.twa` (of a library, when the folder it lies in is one), if
// any: the first.
std::optional<std::size_t> den_of(const std::vector<tal::fs::Entry>& entries) {
    for (std::size_t at = 0; at < entries.size(); ++at) {
        const tal::fs::Entry& one = entries[at];
        const bool folder = one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder);

        if (folder && one.where.name() == den) return at;
    }

    return std::nullopt;
}

// Whether `typed` confirms the removal of the library named `name`: that very name, letter by
// letter (case and marks counting), around which spaces are let be.
bool removal_confirmed(std::string_view typed, std::string_view name) {
    const auto first = typed.find_first_not_of(' ');
    const auto last = typed.find_last_not_of(' ');
    const std::string_view kept = first == std::string_view::npos ? std::string_view{} : typed.substr(first, last - first + 1);

    return !name.empty() && kept == name;
}

// Moves `.twa` at `root` of `files` aside, as `.twa-stara`, or `.twa-stara-2` and on when that is
// taken; nothing is deleted. The place it went to.
tal::Task<tal::Path> set_aside(tal::Port<tal::fs::Files> files, tal::Path root) {
    for (int number = 1;; ++number) {
        const tal::Path to = root / (std::string{aside} + (number == 1 ? std::string{} : "-" + std::to_string(number)));
        bool taken = false;

        try {
            const tal::Path kept = root / den;
            tal::Task<void> moving = files->move(kept, to, tal::fs::Moving{tal::fs::Conflict::fail});

            co_await std::move(moving);
        } catch (const tal::Trouble& why) {
            if (why.kind() != tal::Kind::exists) throw;

            taken = true;
        }

        if (!taken) co_return to;
    }
}

// The label of the edition `text` names ("Director's Cut", "Extended"), the first one in it, by the
// table of tags; empty for none.
std::string edition_of(std::string_view text) {
    for (const Tagged& one : tagged(std::string{text}))
        if (one.tag->kind == "edition") return one.tag->label;

    return {};
}

// Whether the name of a release `stem` marks another cut than the cinema's (DC, Director's Cut,
// Extended, Unrated…), case aside, by the table of tags.
bool edition_marked(std::string_view stem) {
    const std::vector<Tagged> found = tagged(std::string{stem});

    return std::any_of(found.begin(), found.end(), [](const Tagged& one) { return one.tag->cut; });
}

// Whether `name` is a film by its ending.
bool video(std::string_view name) { return ends_in(name, film_endings); }

// `place`, which lies in `from` or is `from` itself, as it lies under `to` instead: `to` for
// `from`, `to/a/b` for `from/a/b`.
tal::Path rebased(const tal::Path& place, const tal::Path& from, const tal::Path& to) {
    std::vector<std::string> names;

    for (tal::Path at = place; !at.same(from) && !at.empty() && !at.parent().same(at); at = at.parent()) names.emplace_back(at.name());

    tal::Path made = to;

    for (auto name = names.rbegin(); name != names.rend(); ++name) made = made / *name;

    return made;
}

// `place` as the records of the library at `root` keep it: under `root` relative to it ("Heat
// (1995)/Heat (1995).mkv"), so that it holds on every computer, else whole; empty for none.
std::string kept_place(const tal::Path& place, const tal::Path& root) {
    if (place.empty()) return {};

    if (place.within(root)) return under(root, place);

    return std::string{place.stored()};
}

// The place the records keep as `text` (`kept_place`), under `root` again.
tal::Path place_kept(const std::string& text, const tal::Path& root) {
    if (text.empty()) return {};

    const tal::Path whole = tal::Path::restored(text);

    if (whole.absolute()) return whole;

    tal::Path made = root;
    std::size_t at = 0;

    while (at <= text.size()) {
        const std::size_t slash = std::min(text.find('/', at), text.size());

        if (slash > at) made = made / text.substr(at, slash - at);

        at = slash + 1;
    }

    return made;
}

// `file` as it lies under `root`, its folders parted by "/", or its whole path when it lies
// elsewhere.
std::string under(const tal::Path& root, const tal::Path& file) {
    const std::string whole = file.text();
    const std::string base = root.text();

    if (!file.within(root) || whole.size() <= base.size()) return whole;

    std::string made = whole.substr(base.size());

    while (!made.empty() && (made.front() == '/' || made.front() == '\\')) made.erase(made.begin());

    std::replace(made.begin(), made.end(), '\\', '/');

    return made;
}

// The path `relative` (parted by "/") under `root`.
tal::Path joined_under(const tal::Path& root, std::string_view relative) {
    tal::Path made = root;

    for (std::size_t from = 0; from < relative.size();) {
        const std::size_t end = std::min(relative.find('/', from), relative.size());

        if (end > from) made = made / relative.substr(from, end - from);

        from = end + 1;
    }

    return made;
}

// Whether `name` is sound by its ending.
bool sound(std::string_view name) { return ends_in(name, sound_endings); }

// What a library of what `census` counted holds, films being the videos whose names say no moment
// they were taken: music where sound outnumbers films and is at least as much as the photos and the
// recordings so named, but audiobooks where half of it is in files with chapters (M4B); e-books
// where they outnumber all the rest, not all of them PDF; comics where those outnumber it; memories
// where the photos and those recordings outnumber films; films otherwise.
Holding guessed(const Census& census) {
    const std::size_t films = census.videos - std::min(census.dated, census.videos);
    const std::size_t memories = census.photos + census.dated;

    if (census.comics > films + census.sounds + census.chaptered + census.readable && census.comics >= memories) return Holding::comics;

    if (census.readable > census.printed && census.readable > films + census.sounds + census.chaptered && census.readable >= memories) return Holding::ebooks;

    const std::size_t sounds = census.sounds + census.chaptered;

    if (sounds > films && sounds >= memories) return census.chaptered * 2 >= sounds ? Holding::audiobooks : Holding::music;

    return memories > films ? Holding::memories : Holding::films;
}

namespace {

// `text` without the spaces, dots, underscores and dashes at its end.
std::string unended(std::string text) {
    while (!text.empty() && std::string_view{" ._-"}.find(text.back()) != std::string_view::npos) text.pop_back();

    return text;
}

// The series an episode named `before` (what stands before its number in the name) in `file`
// belongs to, in the year `now`: the folder above "Season 01" or the file's own folder when its
// name says a year, else what stands before the number; the season the folder says, when it is
// such a folder.
Named series_of(const tal::Path& file, const std::string& before, int now) {
    tal::Path series = file.parent();
    const std::optional<int> season = season_of(series.name());

    if (season) series = series.parent();

    Named made = titled(series.name(), now);
    const Named own = titled(unended(before), now);

    if (!made.year && !own.title.empty()) made = own;

    made.season = season;

    return made;
}

}

// The film or the episode `file` is by its name in the year `now`: the title and the year from the
// name of the file, or from its folder where the file's own name has no year; an episode ("S01E05",
// "S01 E05", "S01.E05", "1x05", "Season 1 Episode 5", "sezon 1 odcinek 5"; two at once,
// "S01E05E06" or "S01E05-E06", up to `last_episode`) with the title after " - " as the episode's,
// the series from the folder above "Season 01" or from its own folder. An episode without its
// season ("odc. 5", "odcinek 5", "E05", "Ep 5", of a miniseries "1of6" or "Part 1 of 6") takes the
// season of its folder when that is "Season 01", else none; "odc" or "odcinek" without a
// number (perhaps with a copy's "(1)" after it) is an episode whose number the name does not say
// (`episodic`). A part at the end after a dash, a dot or an underscore ("- part1", ".cd2") is kept
// apart; what a service adds to the name of its recording goes first (`untailed`).
Named named(const tal::Path& file, int now) {
    Named cut;
    std::string stem = untailed(std::string{file.stem()}, cut);
    std::optional<int> part;
    std::smatch found;
    static const std::regex parted{R"((?:\s*-\s*|[._])(?:part|pt|cd|disc|disk)[\s._-]?(\d{1,2})$)", std::regex::icase};
    static const std::regex episodic{
        R"([Ss](\d{1,2})[\s._-]?[Ee](\d{1,3})(?:-?[Ee](\d{1,3}))?|(?:^|[\s._])(\d{1,2})x(\d{2,3})(?=$|[\s._])|(?:^|[\s._-])(?:season|sezon)[\s._]*(\d{1,2})[\s._,-]*(?:episode|odcinek|ep|odc)\.?[\s._]*(\d{1,3})(?=$|[\s._)\]-]))",
        std::regex::icase};

    if (std::regex_search(stem, found, parted)) {
        part = number_of(found.str(1));
        stem = found.prefix().str();
    }

    if (std::regex_search(stem, found, episodic)) {
        const std::size_t form = found[1].matched ? 1 : found[4].matched ? 4 : 6;
        const std::string after = found.suffix().str();
        const std::size_t dash = after.find(" - ");
        tal::Path series = file.parent();

        if (season_of(series.name())) series = series.parent();

        Named made = titled(series.name(), now);
        const Named own = titled(found.prefix().str(), now);

        if (!made.year && !own.title.empty()) made = own;

        made.season = number_of(found.str(form));
        made.episode = number_of(found.str(form + 1));

        if (form == 1 && found[3].matched) made.last_episode = number_of(found.str(3));
        made.episode_title = dash == std::string::npos ? std::string{} : trimmed(std::string_view{after}.substr(dash + 3));
        made.part = part;
        made.tail = cut.tail;
        made.dated = cut.dated;

        return made;
    }

    static const std::regex miniseries{R"((?:^|[\s._-])(?:part[\s._]*)?(\d{1,2})[\s._]*of[\s._]*\d{1,2}(?=$|[\s._)\]-]))", std::regex::icase};

    if (std::regex_search(stem, found, miniseries)) {
        const std::string after = found.suffix().str();
        const std::size_t dash = after.find(" - ");
        Named made = series_of(file, found.prefix().str(), now);

        made.episode = number_of(found.str(1));
        made.episode_title = dash == std::string::npos ? std::string{} : trimmed(std::string_view{after}.substr(dash + 3));
        made.part = part;
        made.tail = cut.tail;
        made.dated = cut.dated;

        return made;
    }

    static const std::regex counted{R"((?:^|[\s._-])(?:odc(?:inek)?\.?\s*|ep\.?\s*|e)(\d{1,3})(?=$|[\s._)\]-]))", std::regex::icase};
    static const std::regex unnumbered{R"((?:^|[\s._-])odc(?:inek)?\.?(?:\s*\(\d{1,3}\))?\s*$)", std::regex::icase};

    if (std::regex_search(stem, found, counted)) {
        const std::string after = found.suffix().str();
        const std::size_t dash = after.find(" - ");
        Named made = series_of(file, found.prefix().str(), now);

        made.episode = number_of(found.str(1));
        made.episode_title = dash == std::string::npos ? std::string{} : trimmed(std::string_view{after}.substr(dash + 3));
        made.part = part;
        made.tail = cut.tail;
        made.dated = cut.dated;

        return made;
    }

    if (std::regex_search(stem, found, unnumbered)) {
        Named made = series_of(file, found.prefix().str(), now);

        made.episodic = true;
        made.part = part;
        made.tail = cut.tail;
        made.dated = cut.dated;

        return made;
    }

    Named made = titled(stem, now);

    if (!made.year) {
        const Named folder = titled(file.parent().name(), now);

        if (folder.year) made = folder;
    }

    made.part = part;
    made.tail = cut.tail;
    made.dated = cut.dated;

    return made;
}

// `text` as a part of a name of a file on every system and share: a colon after a word as " -"
// ("Mission: Impossible" as "Mission - Impossible"), the other colons and the slashes as "-",
// what Windows refuses (? * " < > | and control characters) left out, the spaces and the dots at
// the ends taken away.
std::string file_safe(std::string_view text) {
    std::string made;

    for (std::size_t at = 0; at < text.size(); ++at) {
        const char one = text[at];
        const auto code = static_cast<unsigned char>(one);

        if (one == ':' && at + 1 < text.size() && text[at + 1] == ' ' && !made.empty() && made.back() != ' ') made += " -";
        else if (one == ':' || one == '/' || one == '\\') made += '-';
        else if (code < 32 || std::string_view{"?*\"<>|"}.find(one) != std::string_view::npos) continue;
        else made += one;
    }

    std::string squeezed;

    for (const char one : made)
        if (!(one == ' ' && !squeezed.empty() && squeezed.back() == ' ')) squeezed += one;

    while (!squeezed.empty() && (squeezed.back() == ' ' || squeezed.back() == '.')) squeezed.pop_back();

    while (!squeezed.empty() && squeezed.front() == ' ') squeezed.erase(squeezed.begin());

    return squeezed;
}

// Where the film or episode `name` goes under the root of a library for `server`, with the ending
// `extension`: nowhere (empty) for an episode whose name does not say both its season and its
// number; "Title (Year)/Title (Year).mkv" for a film on every server; an episode in its series
// folder (the years it ran on Jellyfin, the year it began elsewhere), its season folder ("Season
// 01", season 0 "Specials" on Kodi and "Season 00" elsewhere), as "Title S01E05 - Episode.mkv" (two
// episodes at once as "S01E05-E06", which every server reads); a part after the name as " - part1",
// which every server stacks. The titles are made safe for
// every system first (`file_safe`): a title of a source may hold a colon or a slash.
std::string placed(const Named& given, Server server, std::string_view extension) {
    Named name = given;

    name.title = file_safe(name.title);
    name.episode_title = file_safe(name.episode_title);

    const std::string ending = (name.part ? " - part" + std::to_string(*name.part) : std::string{}) + (extension.empty() ? std::string{} : "." + std::string{extension});

    if (name.serial() && !name.numbered()) return {};

    if (!name.season || !name.episode) {
        const std::string titled = name.title + (name.year ? " (" + std::to_string(*name.year) + ")" : std::string{});

        return titled + "/" + titled + ending;
    }

    std::string years;

    if (name.year) years = " (" + std::to_string(*name.year) + (server == Server::jellyfin && name.last_year ? "-" + std::to_string(*name.last_year) : std::string{}) + ")";

    const std::string season = *name.season == 0 && server == Server::kodi ? std::string{"Specials"} : "Season " + two(*name.season);
    const std::string range = name.last_episode && *name.last_episode > *name.episode ? "-E" + two(*name.last_episode) : std::string{};
    const std::string episode = name.title + " S" + two(*name.season) + "E" + two(*name.episode) + range + (name.episode_title.empty() ? std::string{} : " - " + name.episode_title);

    return name.title + years + "/" + season + "/" + episode + ending;
}

// The numbers of the sources the name `name` gives in brackets of Jellyfin or Plex
// ("[tmdbid-949]", "{imdb-tt0113277}", "[tvdbid-76107]"), as written, each after a space.
std::string marks_of(std::string_view name) {
    static const std::regex mark{R"([\[{](?:tmdb|imdb|tvdb)(?:id)?-[0-9a-z]+[\]}])", std::regex::icase};
    const std::string text{name};
    std::string made;

    for (auto at = std::sregex_iterator{text.begin(), text.end(), mark}; at != std::sregex_iterator{}; ++at) made += " " + at->str();

    return made;
}

// `target` (where `placed` puts a work) keeping the numbers of the sources the name `now` (where
// it lies) gives in brackets: those of its first folder on the first folder, those of its file on
// the file, before the ending the two share. Empty stays empty.
std::string marks_kept(std::string target, std::string_view now) {
    const std::size_t parted = now.find('/');
    const std::size_t last = now.rfind('/');
    std::string_view file = last == std::string_view::npos ? now : now.substr(last + 1);
    std::string_view extension;

    if (const std::size_t dot = file.rfind('.'); dot != std::string_view::npos && dot > 0) {
        extension = file.substr(dot);
        file = file.substr(0, dot);
    }

    const std::string folder_marks = parted == std::string_view::npos ? std::string{} : marks_of(now.substr(0, parted));
    const std::string file_marks = marks_of(file);
    const std::size_t target_parted = target.find('/');

    if (target.empty() || target_parted == std::string::npos) return target;

    const std::size_t ending = !extension.empty() && target.ends_with(extension) ? target.size() - extension.size() : target.size();

    target.insert(ending, file_marks);
    target.insert(target_parted, folder_marks);

    return target;
}

}
