#include "twa/inquiry.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "clocks.hpp"
#include "den.hpp"
#include "drafts.hpp"
#include "guarded.hpp"
#include "lanes.hpp"
#include "probes.hpp"
#include "text.hpp"
#include "unicode.hpp"
#include "twa/rewrite.hpp"

// Asking the sources what the items of a plan are, and remembering their answers.
//
// Every item is asked on its own (`inquired`), and its answer is a value of its own (`Answer`): the
// candidates it got, the sources that answered and the troubles. Nothing is shared between the
// questions of two items, so an answer can only ever reach the item it was asked for, by its path,
// and an answer that comes after its asker gave up reaches nobody. Whoever asks decides how many
// items are asked at once and what Abort means; here a plan is only prepared for the asking
// (`prepared`: the memory, the file marks, the running times), its answers applied (`answered`), and
// remembered (`remembered`).
//
// The memory lives in .twa/matches.json: one entry per item, under its relative path, with the size
// and change time of the video. A matching entry replaces the network, so entering the library a
// second time, also on another computer, asks nobody. Scores are not stored: they are computed at
// every read, so an improved scoring also applies to old results.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Object;
using talcite::json::Value;

// How many items ask the sources at once. A source's queue keeps its own limits anyway; the point
// here is that a thousand items do not stand in the queue at once with a thousand promises.
constexpr std::size_t lanes = 4;

constexpr std::int64_t version = 1;

constexpr std::string_view file = "matches.json";

// The key of the match memory has the same form as history paths, `fs::stored`, so a name that is
// not UTF-8 does not break the writing of matches.json. Separators are always forward slashes.
std::string spelled(const stdfs::path& relative) {
    std::string made = talcite::fs::stored(relative);

#ifdef _WIN32
    std::replace(made.begin(), made.end(), '\\', '/');
#endif

    return made;
}

// A point in time as seconds since the epoch.
std::int64_t seconds(std::chrono::system_clock::time_point when) {
    return std::chrono::duration_cast<std::chrono::seconds>(when.time_since_epoch()).count();
}

// The identifying mark of a file: the size and change time of the video. A folder speaks through
// the film inside it (the only one, since a folder with several films is not an item), a film on
// discs through its first disc, and a folder with none of these through itself.
struct Stamp {
    std::int64_t size = 0;
    std::int64_t written = 0;

    friend bool operator==(const Stamp&, const Stamp&) = default;
};

// The mark of the item at `from` under `root`; nothing when the file cannot be inspected. A folder
// is marked by its first film in byte order of the names, not in the order the system lists them,
// which may change, and never by a hidden file ("._Heat.mkv" from macOS). A folder with no film of
// its own (a film on discs in CD1 and CD2, a disc image as VIDEO_TS, BDMV or an .iso) is marked by
// the first disc's film or by the image, never by the folder itself: its time changes whenever a
// poster or an NFO is written into it, and the remembered choice would be lost each time.
std::optional<Stamp> stamped(const stdfs::path& root, const stdfs::path& from) {
    std::error_code why;

    stdfs::path at = root / from;

    if (const stdfs::directory_entry item{at, why}; !why && item.is_directory(why)) {
        // The first film and the first disc image in byte order, both from one reading of the folder.
        const auto before = [](const stdfs::path& one, const std::optional<stdfs::path>& best) {
            return !best || talcite::fs::to_string(one.filename()) < talcite::fs::to_string(best->filename());
        };

        std::optional<stdfs::path> first;
        std::optional<stdfs::path> image;

        for (const stdfs::directory_entry& one : stdfs::directory_iterator{at, why}) {
            if (unseen(one.path())) continue;

            const bool folder = one.is_directory(why);

            if (!folder && one.is_regular_file(why) && media(one.path()) == Media::video && !extra(one.path()) &&
                before(one.path(), first))
                first = one.path();

            if (disc_image(talcite::fs::to_string(one.path().filename()), folder) && before(one.path(), image)) image = one.path();
        }

        if (!first) {
            if (const std::vector<Disc> found = discs(at); !found.empty()) first = found.front().video;
        }

        if (!first) first = image;

        if (first) at = *first;
    }

    // One question to the disk where the standard library keeps what the entry was told (MSVC and
    // libc++); the free functions would ask once each.
    const stdfs::directory_entry entry{at, why};

    if (why) return std::nullopt;

    const stdfs::file_time_type changed = entry.last_write_time(why);

    if (why) return std::nullopt;

    Stamp made;

    made.written = seconds(clocked(changed));

    if (entry.is_regular_file(why)) made.size = static_cast<std::int64_t>(entry.file_size(why));

    return made;
}

// A remembered entry. `answered` lists the sources that have already answered about this item. The
// memory is a shortcut per source: a source enabled later, or skipped so far because an earlier one
// decided, is asked on its own, and the answers of the others stay. An entry without this field
// counts as if all sources had answered. `collections` are the collections of films found for a
// series made of numbered names; an entry without them was not asked about collections.
struct Remembered {
    Stamp stamp;
    std::int64_t asked = 0;
    std::vector<Candidate> candidates;
    std::optional<std::string> chosen;
    std::optional<std::vector<std::string>> answered;
    std::optional<std::int64_t> lasted{};
    std::optional<std::vector<Collection>> collections{};
};

using Memory = std::map<std::string, Remembered>;

// The string member `name`, or null when it is missing or not a string.
const std::string* text_of(const Value& one, std::string_view name) {
    const Value* got = talcite::json::member(one, name);

    if (got == nullptr) return nullptr;

    const std::string* made = got->string();

    return made;
}

// The integer member `name`, or nothing when it is missing or not an integer.
std::optional<std::int64_t> number_of(const Value& one, std::string_view name) {
    const Value* got = talcite::json::member(one, name);

    if (got == nullptr || got->integer() == nullptr) return std::nullopt;

    return *got->integer();
}

// A candidate as a memory entry: source, id, kind and title, and the original title, year, running
// time, the counts of a series' seasons, poster and database ids when known. The running time and
// the counts come from the details, asked for an undecided item (`timed_up`, `sized_up`); kept
// here, they decide the next run the same way without the network.
Value written(const Candidate& one) {
    Object made{{"source", Value{one.source}}, {"id", Value{one.id}},
                {"kind", Value{std::string{nature(one.card.identity.kind).name}}},
                {"title", Value{one.card.identity.title}}};

    if (const std::string* original = one.card.description.get<std::string>(Trait::original); original != nullptr)
        made.push_back({"original", Value{*original}});

    if (one.card.identity.years.from) made.push_back({"year", Value{*one.card.identity.years.from}});

    if (const auto* minutes = one.card.description.get<std::chrono::minutes>(Trait::runtime); minutes != nullptr)
        made.push_back({"runtime", Value{static_cast<std::int64_t>(minutes->count())}});

    if (!one.seasons.empty()) {
        Object counts;

        for (const auto& [season, count] : one.seasons) counts.push_back({std::to_string(season), Value{static_cast<std::int64_t>(count)}});

        made.push_back({"seasons", Value{std::move(counts)}});
    }

    if (!one.poster.empty()) made.push_back({"poster", Value{one.poster}});

    // Database ids: candidates from different sources merge by them, also those from the memory.
    if (const auto* ids = one.card.description.get<std::map<std::string, std::string>>(Trait::ids);
        ids != nullptr && !ids->empty()) {
        Object listed;

        for (const auto& [key, value] : *ids) listed.push_back({key, Value{value}});

        made.push_back({"ids", Value{std::move(listed)}});
    }

    return Value{std::move(made)};
}

// A candidate from a memory entry, the reverse of `written`. An entry without source, id, title or a
// known kind gives nothing.
std::optional<Candidate> read(const Value& one) {
    const std::string* source = text_of(one, "source");
    const std::string* id = text_of(one, "id");
    const std::string* title = text_of(one, "title");
    const std::string* kind = text_of(one, "kind");

    if (source == nullptr || id == nullptr || title == nullptr || kind == nullptr) return std::nullopt;

    const std::optional<Kind> known = kind_named(*kind);

    if (!known) return std::nullopt;

    Candidate made;

    made.source = *source;
    made.id = *id;
    made.card.identity.kind = *known;
    made.card.identity.title = *title;

    if (const std::optional<std::int64_t> year = number_of(one, "year")) made.card.identity.years.from = static_cast<int>(*year);

    if (const std::string* original = text_of(one, "original")) made.card.description.set(Trait::original, *original);

    if (const std::optional<std::int64_t> minutes = number_of(one, "runtime"); minutes && *minutes > 0)
        made.card.description.set(Trait::runtime, std::chrono::minutes{*minutes});

    if (const Value* counts = talcite::json::member(one, "seasons"); counts != nullptr && counts->object() != nullptr)
        for (const talcite::json::Member& each : *counts->object()) {
            const std::optional<int> season = counted(each.name);

            if (season && each.value.integer() != nullptr && *each.value.integer() > 0 && *each.value.integer() < 100000)
                made.seasons[*season] = static_cast<int>(*each.value.integer());
        }

    if (const std::string* poster = text_of(one, "poster")) made.poster = *poster;

    if (const Value* ids = talcite::json::member(one, "ids"); ids != nullptr && ids->object() != nullptr) {
        std::map<std::string, std::string> listed;

        for (const talcite::json::Member& each : *ids->object())
            if (const std::string* value = each.value.string()) listed.emplace(each.name, *value);

        if (!listed.empty()) made.card.description.set(Trait::ids, std::move(listed));
    }

    return made;
}

// A collection as a memory entry: its source, id and name, and its films as candidates are written.
Value written(const Collection& one) {
    Array films;

    for (const Candidate& each : one.films) films.push_back(written(each));

    return Value{Object{{"source", Value{one.source}}, {"id", Value{one.id}}, {"name", Value{one.name}}, {"films", Value{std::move(films)}}}};
}

// A collection from a memory entry, the reverse of `written`; one without source, id or name gives
// nothing, and a film that cannot be read drops out.
std::optional<Collection> collection_read(const Value& one) {
    const std::string* source = text_of(one, "source");
    const std::string* id = text_of(one, "id");
    const std::string* name = text_of(one, "name");

    if (source == nullptr || id == nullptr || name == nullptr) return std::nullopt;

    Collection made{*source, *id, *name, {}};

    if (const Value* films = talcite::json::member(one, "films"); films != nullptr && films->array() != nullptr)
        for (const Value& each : *films->array())
            if (std::optional<Candidate> film = read(each)) made.films.push_back(std::move(*film));

    return made;
}

// The memory from the disk. A missing file, a broken one, or one of another version gives an empty
// memory: it is only a shortcut before the network, and asking again breaks nothing. An entry that
// cannot be read drops out by itself.
Memory recalled(const stdfs::path& root, const codecs::Json& codec) {
    Memory made;

    const stdfs::path where = den_of(root) / file;

    std::error_code why;

    if (!stdfs::is_regular_file(where, why)) return made;

    Value all;

    try {
        all = codec.decoded(slurped(where));
    } catch (const std::exception&) {
        return made;
    }

    if (number_of(all, "version") != version) return made;

    const Value* entries = talcite::json::member(all, "entries");

    if (entries == nullptr || entries->object() == nullptr) return made;

    for (const talcite::json::Member& one : *entries->object()) {
        const std::optional<std::int64_t> size = number_of(one.value, "size");
        const std::optional<std::int64_t> changed = number_of(one.value, "written");
        const Value* listed = talcite::json::member(one.value, "candidates");

        if (!size || !changed || listed == nullptr || listed->array() == nullptr) continue;

        Remembered kept;

        kept.stamp = Stamp{*size, *changed};
        kept.asked = number_of(one.value, "asked").value_or(0);

        for (const Value& each : *listed->array())
            if (std::optional<Candidate> candidate = read(each)) kept.candidates.push_back(std::move(*candidate));

        if (const std::string* chosen = text_of(one.value, "chosen")) kept.chosen = *chosen;

        if (const std::optional<std::int64_t> lasted = number_of(one.value, "lasted"); lasted && *lasted > 0) kept.lasted = lasted;

        if (const Value* answered = talcite::json::member(one.value, "answered");
            answered != nullptr && answered->array() != nullptr) {
            std::vector<std::string> named;

            for (const Value& each : *answered->array())
                if (const std::string* source = each.string()) named.push_back(*source);

            kept.answered = std::move(named);
        }

        if (const Value* collections = talcite::json::member(one.value, "collections");
            collections != nullptr && collections->array() != nullptr) {
            std::vector<Collection> found;

            for (const Value& each : *collections->array())
                if (std::optional<Collection> collection = collection_read(each)) found.push_back(std::move(*collection));

            kept.collections = std::move(found);
        }

        made.emplace(one.name, std::move(kept));
    }

    return made;
}

// Writes the memory to .twa/matches.json under `root`, replacing the file safely through `Rewrite`.
talcite::Promise<void> kept(const stdfs::path& root, const Memory& memory, const codecs::Json& codec) {
    Object entries;

    for (const auto& [name, one] : memory) {
        Array candidates;

        for (const Candidate& each : one.candidates) candidates.push_back(written(each));

        Object entry{{"size", Value{one.stamp.size}},
                     {"written", Value{one.stamp.written}},
                     {"asked", Value{one.asked}},
                     {"candidates", Value{std::move(candidates)}}};

        if (one.chosen) entry.push_back({"chosen", Value{*one.chosen}});

        if (one.lasted) entry.push_back({"lasted", Value{*one.lasted}});

        if (one.answered) {
            Array named;

            for (const std::string& each : *one.answered) named.emplace_back(each);

            entry.push_back({"answered", Value{std::move(named)}});
        }

        if (one.collections) {
            Array collections;

            for (const Collection& each : *one.collections) collections.push_back(written(each));

            entry.push_back({"collections", Value{std::move(collections)}});
        }

        entries.push_back({name, Value{std::move(entry)}});
    }

    // A refusal to encode (for example a string JSON will not accept) rejects the promise rather than
    // throwing before the promise exists: callers let it pass (`recover`), and the plan goes on.
    talcite::Bytes made;

    try {
        made = codec.encoded(Value{Object{{"version", Value{version}}, {"entries", Value{std::move(entries)}}}});
    } catch (...) {
        return talcite::failed<void>(std::current_exception());
    }

    made.push_back(std::byte{'\n'});

    const Rewrite one{den_of(root) / file, Rewrite::Way::automatic};

    return one.open()
        .then([one, made = std::move(made)] { return one.write(made); })
        .then([one] { return one.seal(); })
        .finally([one] { one.drop(); });
}

// The sources of the current search, in the order of the settings; this order leads when merging.
std::vector<std::string> ordered(const Search& search) {
    std::vector<std::string> made;

    for (const talcite::Seam<Source>& one : search.sources) made.emplace_back(one.provider().id());

    return made;
}

// The answer from the memory comes only from the sources that may be asked today: whoever disabled a
// source in the options does not get its candidates, even if they lie in .twa/matches.json. The
// candidate the user chose stays, as that is the user's decision, not a source's answer. The entry in
// the file stays whole, so a source enabled again comes back without asking the network.
std::vector<Candidate> allowed(const std::vector<Candidate>& remembered, const std::vector<std::string>& order,
                               const std::optional<std::string>& chosen) {
    std::vector<Candidate> made;

    for (const Candidate& one : remembered)
        if (std::find(order.begin(), order.end(), one.source) != order.end() || (chosen && keyed(one) == *chosen))
            made.push_back(one);

    return made;
}

// How many times a title that finds nothing is shortened by a word and asked again: films and
// series only, whose names often join two titles ("A place in the Sun Miejsce pod słońcem").
constexpr int shortenings = 6;

// The title without its last word, or nothing when two words or fewer are left: a single word of a
// longer title would find anything.
std::optional<std::string> shortened(const std::string& title) {
    const std::size_t end = title.find_last_not_of(' ');

    if (end == std::string::npos) return std::nullopt;

    const std::size_t gap = title.rfind(' ', end);

    if (gap == std::string::npos) return std::nullopt;

    const std::string made = title.substr(0, title.find_last_not_of(' ', gap) + 1);

    if (std::count(made.begin(), made.end(), ' ') < 1) return std::nullopt;

    return made;
}

// Candidates by title. When the title finds nothing, it is shortened from its end word by word and
// asked again, `left` more times: a name with the original and the translated title together finds
// nothing as a whole, but its first title alone does. The candidates are scored against the whole
// name afterwards, so a shorter question widens the search without loosening the choice.
talcite::Promise<std::vector<Candidate>> titled_from(talcite::Seam<Source> from, Identity wanted, Tongue tongue, int left) {
    return from.provider().seek(wanted, tongue).then(
        [from, wanted, tongue, left](std::vector<Candidate> got) -> talcite::Promise<std::vector<Candidate>> {
            const std::optional<std::string> shorter = got.empty() && left > 0 ? shortened(wanted.title) : std::nullopt;

            if (!shorter)
                return talcite::ready(std::vector<Candidate>(std::move(got)));

            Identity less = wanted;

            less.title = *shorter;

            return titled_from(from, std::move(less), tongue, left - 1);
        });
}

// Candidates for an item from one source: first by the ids the item carries (an IMDb id from the
// release's NFO), when the source can look them up; otherwise, or when that finds nothing, by title.
talcite::Promise<std::vector<Candidate>> sought(talcite::Seam<Source> from, Recognition known, Tongue tongue) {
    const Kind kind = known.identity.kind;
    const int left = kind == Kind::movie || kind == Kind::series ? shortenings : 0;

    if (known.ids.empty()) return titled_from(from, std::move(known.identity), std::move(tongue), left);

    return from.provider()
        .identified(known.ids, tongue)
        .then([from, identity = known.identity, tongue, left](std::vector<Candidate> got) -> talcite::Promise<std::vector<Candidate>> {
            if (got.empty()) return titled_from(from, identity, tongue, left);

            return talcite::ready(std::vector<Candidate>(std::move(got)));
        });
}

// A question one source answered about an item: the title and the year asked, and whether anything
// came back.
struct Hearing {
    std::string source;
    std::string title;
    std::optional<int> year;
    bool found = false;
};

// Whether the source's earlier answers hold what a reading would find. A search by title finds the
// titles that start with the words asked, so a reading whose title is one asked, or extends it,
// finds nothing new when that question found nothing, or was asked without a year, or with the
// reading's own year.
bool covered(const std::vector<Hearing>& heard, std::string_view source, const Identity& reading) {
    const std::string mine = unicode::caseless(reading.title);

    return std::any_of(heard.begin(), heard.end(), [&](const Hearing& one) {
        if (one.source != source) return false;

        const std::string asked = unicode::caseless(one.title);
        const bool extends = mine == asked || (mine.size() > asked.size() && mine.starts_with(asked) && mine[asked.size()] == ' ');

        return extends && (!one.found || !one.year || one.year == reading.years.from);
    });
}

// The readings an item is asked by, in order: its recognition, then one for each other reading of
// its name (`Recognition::alternatives`), by title alone.
std::vector<Recognition> rereadings(const Recognition& known) {
    std::vector<Recognition> made{known};

    for (const Identity& other : known.alternatives) {
        Recognition one = known;

        one.identity = other;
        one.ids.clear();
        one.alternatives.clear();

        made.push_back(std::move(one));
    }

    return made;
}

// How many candidates of one item have their running time asked from the details, and how far
// below the best they may score: only those that could still win are worth a question.
constexpr std::size_t timed_most = 3;
constexpr double reach = 0.2;

// The running times of the leading candidates of an undecided item whose film file told its own
// running time: search results do not carry it, the details of the candidate's source do. Each
// answer puts only the running time into the candidate as the source gave it, so the memory grows by
// one number. A refused or failed question leaves the candidate without it. The candidates are the
// answer's own (`found`), touched only after every question is over.
talcite::Promise<void> timed_up(Search search, Recognition known, std::vector<std::string> order,
                                std::shared_ptr<std::vector<Candidate>> found) {
    if (!known.runtime) co_return;

    const std::vector<Ranked> sorted = ranked(known, merged(*found, order));

    if (sorted.empty() || decisive(sorted)) co_return;

    struct Told {
        std::mutex guard;
        std::vector<std::pair<std::string, std::chrono::minutes>> got;
    };

    const auto told = std::make_shared<Told>();

    std::vector<talcite::Promise<void>> asked;

    for (const Ranked& each : sorted) {
        if (asked.size() == timed_most || each.score < sorted.front().score - reach) break;

        const Candidate& candidate = each.candidate;

        if (candidate.card.identity.kind != Kind::movie || candidate.card.description.get<std::chrono::minutes>(Trait::runtime) != nullptr)
            continue;

        const auto source = std::find_if(search.sources.begin(), search.sources.end(),
                                         [&candidate](const talcite::Seam<Source>& seam) { return seam.provider().id() == candidate.source; });

        if (source == search.sources.end()) continue;

        const talcite::Seam<Source> from = *source;
        const Tongue tongue = search.tongue;

        asked.push_back(guarded<Candidate>([&from, &candidate, &tongue] { return from.provider().detail(candidate, tongue); })
                            .then([told, key = keyed(candidate)](const Candidate& got) {
                                const auto* minutes = got.card.description.get<std::chrono::minutes>(Trait::runtime);

                                if (minutes == nullptr || minutes->count() <= 0) return;

                                const std::lock_guard<std::mutex> held{told->guard};

                                told->got.emplace_back(key, *minutes);
                            }));
    }

    if (asked.empty()) co_return;

    (void)co_await settled(std::move(asked));

    const std::lock_guard<std::mutex> kept{told->guard};

    for (const auto& [key, minutes] : told->got)
        for (Candidate& each : *found)
            if (keyed(each) == key) each.card.description.set(Trait::runtime, minutes);
}

// How many series candidates of one item have the counts of their seasons asked, and how far below
// the best: as for the running time.
constexpr std::size_t sized_most = 3;

// The counts of the seasons of the leading series candidates of an undecided series item, which
// knows the episodes it holds (`Recognition::held`): search results do not carry them, the source
// does (`Source::seasons`). Each answer puts only the counts into the candidate, so the memory
// grows by them alone; a refused or failed question leaves the candidate without them. The
// candidates are the answer's own (`found`), touched only after every question is over.
talcite::Promise<void> sized_up(Search search, Recognition known, std::vector<std::string> order,
                                std::shared_ptr<std::vector<Candidate>> found) {
    if (known.held.empty()) co_return;

    const std::vector<Ranked> sorted = ranked(known, merged(*found, order));

    if (sorted.empty() || decisive(sorted)) co_return;

    struct Told {
        std::mutex guard;
        std::vector<std::pair<std::string, std::map<int, int>>> got;
    };

    const auto told = std::make_shared<Told>();

    std::vector<talcite::Promise<void>> asked;

    for (const Ranked& each : sorted) {
        if (asked.size() == sized_most || each.score < sorted.front().score - reach) break;

        const Candidate& candidate = each.candidate;

        if (candidate.card.identity.kind != Kind::series || !candidate.seasons.empty()) continue;

        const auto source = std::find_if(search.sources.begin(), search.sources.end(),
                                         [&candidate](const talcite::Seam<Source>& seam) { return seam.provider().id() == candidate.source; });

        if (source == search.sources.end()) continue;

        const talcite::Seam<Source> from = *source;

        asked.push_back(guarded<std::map<int, int>>([&from, &candidate] { return from.provider().seasons(candidate); })
                            .then([told, key = keyed(candidate)](std::map<int, int> counts) {
                                if (counts.empty()) return;

                                const std::lock_guard<std::mutex> held{told->guard};

                                told->got.emplace_back(key, std::move(counts));
                            }));
    }

    if (asked.empty()) co_return;

    (void)co_await settled(std::move(asked));

    const std::lock_guard<std::mutex> kept{told->guard};

    for (const auto& [key, counts] : told->got)
        for (Candidate& each : *found)
            if (keyed(each) == key) each.seasons = counts;
}

// The candidates of an answer, merged into works in the order of the settings, scored against what
// the item is known as, and cut to `most`.
std::vector<Ranked> scored(const Recognition& known, const std::vector<Candidate>& found, const std::vector<std::string>& order,
                           std::size_t most) {
    std::vector<Ranked> made = ranked(known, merged(found, order));

    if (made.size() > most) made.resize(most);

    return made;
}

// Whether the memory's answer is enough: it decides already, or every enabled source that knows the
// kind has answered.
bool enough(const Search& search, const Recognition& known, const std::vector<Candidate>& had, const std::vector<std::string>& skipped,
            const std::vector<std::string>& order) {
    const Kind kind = known.identity.kind;

    const bool whole = std::all_of(search.sources.begin(), search.sources.end(), [&](const talcite::Seam<Source>& each) {
        return !each.provider().suits(kind) || std::find(skipped.begin(), skipped.end(), each.provider().id()) != skipped.end();
    });

    return whole || decisive(ranked(known, merged(had, order)));
}

}

// What the memory knows and the marks of the files, kept from the preparation to the remembering:
// the answers are written under the marks the files had when the asking began, and the memory as it
// was read then is what they renew.
struct Remembrance {
    stdfs::path root;
    codecs::Json codec;
    Memory memory;
    std::map<stdfs::path, std::optional<Stamp>> stamps;
    std::vector<std::string> order;
    std::int64_t now = 0;
    bool remembering = false;
    bool offline = false;
};

// The question about an item, by its recognition: a series the plan made of numbered names (some of
// its episodes with a season neither a code nor a folder gave, `Part::guessed`) is asked about
// collections of films too, since "Rambo 1", "Rambo 2" may as well be films (K3: only such an item,
// whose kind is in doubt). The item must have a recognition.
Question question_of(const Placement& one) {
    Question made{one.from, *one.recognition};

    made.sequenced = std::any_of(one.parts.begin(), one.parts.end(), [](const Part& part) { return part.guessed; });

    return made;
}

// The items to ask about: those to confirm, with a recognition to ask by. What is approved already
// says what it is, even when a doubt about its files keeps it to confirm. A copy of another film
// (`Placement::twin`) waits only for a tick, and another version of a known film or the tracks an
// album meets at its place (`disputed`) for the person's answer, so neither is asked about.
std::vector<std::size_t> askable(const Plan& plan) {
    std::vector<std::size_t> made;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        const Placement& one = plan.placements[at];

        if (one.standing == Standing::doubtful && one.recognition && !one.twin && !disputed(one) && !approved(one)) made.push_back(at);
    }

    return made;
}

// Prepares the asking about some items of a plan (`these`, of the `askable` ones), on the pool: the
// memory, the file marks and the running times of the films. An item the memory answers well
// enough, or one no source may be asked about (without the network, or when no source knows its
// kind), gets its answer at once, from what the memory holds; every other one becomes a question,
// carrying what the memory already holds and which sources it already heard. A drop-in has no
// memory: its items lie outside the library, while the memory knows items by their paths in the
// library. The running time of a film comes from the memory while the file is the same, otherwise
// from its container; without the network (the lens) the file is not read, since a lens runs at
// every visit of the library. A preparation after another one in the same window (`known`) reads
// no memory of its own: it takes that one's and adds the marks of its items, so one memory knows
// every item the window asked about and writes all its answers.
talcite::Promise<Prepared> prepared(Plan plan, std::vector<std::size_t> these, Search search, codecs::Json codec,
                                    std::shared_ptr<const Remembrance> known) {
    return talcite::run(talcite::io(), [plan = std::move(plan), these = std::move(these), search = std::move(search),
                                        codec = std::move(codec), known = std::move(known)](talcite::Work& work) mutable {
        auto memory = known ? std::make_shared<Remembrance>(*known) : std::make_shared<Remembrance>();

        if (!known) {
            memory->root = plan.library.root;
            memory->codec = codec;
            memory->order = ordered(search);
            memory->now = seconds(std::chrono::system_clock::now());
            memory->remembering = plan.cause != Cause::drop;
            memory->offline = search.offline;

            if (memory->remembering) memory->memory = recalled(memory->root, codec);
        }

        Prepared made;

        // The marks of the items first, in lanes (`spread`): on a network share each costs a few
        // round trips. A preparation cancelled meanwhile gives nothing.
        auto froms = std::make_shared<std::vector<stdfs::path>>();

        for (const std::size_t at : these) froms->push_back(plan.placements[at].from);

        std::vector<std::optional<Stamp>> stamps;

        try {
            stamps = spread<std::optional<Stamp>>(froms->size(), [root = memory->root, froms](std::size_t at) { return stamped(root, (*froms)[at]); });
        } catch (const talcite::Cancelled&) {
            return made;
        }

        for (std::size_t index = 0; index < these.size(); ++index) {
            // A cancelled preparation stops between items.
            if (work.stop().stopped()) break;

            const Placement& one = plan.placements[these[index]];

            const std::optional<Stamp> stamp = stamps[index];

            memory->stamps[one.from] = stamp;

            Question question = question_of(one);

            const auto was = memory->memory.find(spelled(one.from));
            const bool same = was != memory->memory.end() && stamp && was->second.stamp == *stamp;

            if (!one.content.empty() && question.known.identity.kind == Kind::movie && !question.known.runtime) {
                if (same && was->second.lasted) {
                    question.known.runtime = std::chrono::seconds{*was->second.lasted};
                } else if (!search.offline && search.meta.bound()) {
                    try {
                        const talcite::meta::Description told = search.meta.described(one.content).get();

                        if (told.properties.duration)
                            question.known.runtime = std::chrono::duration_cast<std::chrono::seconds>(*told.properties.duration);
                    } catch (const std::exception&) {
                    }
                }
            }

            if (same) {
                question.had = allowed(was->second.candidates, memory->order, was->second.chosen);
                question.skipped = was->second.answered ? *was->second.answered : memory->order;

                if (question.sequenced) question.collections = was->second.collections;
            }

            const Kind kind = question.known.identity.kind;
            const bool nobody = search.offline || std::none_of(search.sources.begin(), search.sources.end(), [kind](const talcite::Seam<Source>& each) {
                                    return each.provider().suits(kind);
                                });

            // A series made of numbered names is asked about collections once, too.
            const bool collected = !question.sequenced || question.collections.has_value();

            if (nobody || (same && collected && enough(search, question.known, question.had, question.skipped, memory->order))) {
                Answer known;
                known.from = one.from;
                known.known = question.known;
                known.found = question.had;
                known.candidates = scored(question.known, question.had, memory->order, search.most);
                known.answered = question.skipped;
                known.collections = question.collections;

                made.answers.push_back(std::move(known));

                continue;
            }

            made.questions.push_back(std::move(question));
        }

        made.memory = std::move(memory);

        return made;
    });
}

// Asks the sources about one item, in the order of the settings: each source that knows its kind,
// that the memory did not already hear (`Question::skipped`) and that a key trouble has not closed
// for the run (`closed`), until the candidates gathered, merged into works, decide. Every source
// hears the likeliest reading first; while nothing decides, the other readings of the item's name
// follow (`rereadings`), each source skipping a reading its earlier answers hold (`covered`). A
// source's refusal is a hitch of the answer, and a missing or rejected key closes the source for
// the rest of the run (`Answer::closed`), since every further question would end the same way. An
// answer that misses a source, refused or closed, is not complete, so the memory does not keep it
// as if every source had spoken. Then the running times of the leading candidates (`timed_up`), for
// a series the counts of their seasons (`sized_up`), and for a series made of numbered names the
// collections of films whose name answers its title (`Source::collections`), unless the memory
// knows them. The answer is the item's own value: nothing is shared with the questions about other
// items.
talcite::Promise<Answer> inquired(Search search, Question question, std::vector<std::string> closed) {
    const std::vector<std::string> order = ordered(search);
    const Kind kind = question.known.identity.kind;

    Answer made;
    made.from = question.from;
    made.known = question.known;
    made.answered = question.skipped;
    made.fresh = true;

    const auto found = std::make_shared<std::vector<Candidate>>(question.had);
    const std::vector<Recognition> readings = rereadings(question.known);

    std::vector<Hearing> heard;

    for (std::size_t at = 0; at < readings.size(); ++at) {
        const Recognition& reading = readings[at];

        if (at > 0 && decisive(ranked(question.known, merged(*found, order)))) break;

        for (const talcite::Seam<Source>& each : search.sources) {
            const Source& from = each.provider();
            const std::string id{from.id()};

            if (!from.suits(kind) || std::find(question.skipped.begin(), question.skipped.end(), id) != question.skipped.end()) continue;

            if (std::find(closed.begin(), closed.end(), id) != closed.end()) {
                made.complete = false;

                continue;
            }

            if (at > 0 && covered(heard, id, reading.identity)) continue;

            // A source that throws instead of answering fails the whole question, as a fault of the
            // program, not of the source: the caller decides what that means.
            talcite::Promise<std::vector<Candidate>> going = sought(each, reading, search.tongue);

            try {
                std::vector<Candidate> got = co_await std::move(going);

                heard.push_back(Hearing{id, reading.identity.title, reading.identity.years.from, !got.empty()});

                for (Candidate& one : got) found->push_back(std::move(one));

                if (at == 0) made.answered.push_back(id);
            } catch (const talcite::Cancelled&) {
                throw;
            } catch (const std::exception& why) {
                const auto* trouble = dynamic_cast<const SourceTrouble*>(&why);

                if (trouble != nullptr && trouble->why() != SourceTrouble::Why::broken) {
                    made.closed.push_back(id);
                    closed.push_back(id);
                }

                made.hitches.push_back(hitch_of(std::string{from.name()}, why));
                made.complete = false;
            }

            if (decisive(ranked(question.known, merged(*found, order)))) break;
        }
    }

    co_await timed_up(search, question.known, order, found);
    co_await sized_up(search, question.known, order, found);

    if (question.sequenced) {
        if (question.collections) {
            made.collections = question.collections;
        } else {
            std::vector<Collection> collections;

            for (const talcite::Seam<Source>& each : search.sources) {
                const Source& from = each.provider();

                if (!from.suits(Kind::movie) || std::find(closed.begin(), closed.end(), std::string{from.id()}) != closed.end()) continue;

                talcite::Promise<std::vector<Collection>> going =
                    guarded<std::vector<Collection>>([&each, &question, &search] { return each.provider().collections(question.known.identity, search.tongue); });

                try {
                    for (Collection& one : co_await std::move(going)) collections.push_back(std::move(one));
                } catch (const talcite::Cancelled&) {
                    throw;
                } catch (const std::exception& why) {
                    made.hitches.push_back(hitch_of(std::string{from.name()}, why));
                    made.complete = false;
                }
            }

            made.collections = std::move(collections);
        }
    }

    made.found = std::move(*found);
    made.candidates = scored(question.known, made.found, order, search.most);

    co_return made;
}

namespace {

// The answers applied to the plan: each item, found by its path, takes its candidates and follows
// the one that decides, if any, as a proposal, with a new place and steps (`redrawn`); the local
// recognition stays, so undoing the choice returns to it. What the person decided is kept by the
// ledger, not here. The answers' troubles join the plan's, once per source and reason. Then the
// clashes and standings of the whole plan, with the disk asked anew only about the items answered
// (`settle` with them fresh): the others stand as the last settling found them.
Plan applied(Plan plan, const std::vector<Answer>& answers) {
    std::map<stdfs::path, std::size_t> places;
    std::set<std::size_t> fresh;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) places.emplace(plan.placements[at].from, at);

    for (const Answer& answer : answers) {
        const auto at = places.find(answer.from);

        if (at == places.end()) continue;

        Placement& placement = plan.placements[at->second];

        fresh.insert(at->second);

        // The running time read from the film file for the question stays with the item.
        if (placement.recognition && answer.known.runtime) placement.recognition->runtime = answer.known.runtime;

        placement.candidates = answer.candidates;
        placement.collections = answer.collections.value_or(std::vector<Collection>{});
        placement.chosen.reset();
        placement.confirmed = false;

        if (decisive(placement.candidates)) placement.chosen = 0;

        if (placement.chosen) placement = redrawn(plan.library, std::move(placement));

        for (const Hitch& one : answer.hitches)
            if (std::none_of(plan.hitches.begin(), plan.hitches.end(), [&one](const Hitch& each) {
                    return each.source == one.source && each.why == one.why && each.secure == one.secure;
                }))
                plan.hitches.push_back(one);
    }

    settle(plan.library, plan, fresh);

    return plan;
}

}

// The answers applied to a plan on the pool (`applied`), and a series that follows a candidate takes
// the years and episode titles from the source.
talcite::Promise<Plan> answered(Plan plan, std::vector<Answer> answers, Search search, codecs::Json codec) {
    Plan made = co_await talcite::run(talcite::io(), [plan = std::move(plan), answers = std::move(answers)]() mutable {
        return applied(std::move(plan), answers);
    });

    co_return co_await aired(std::move(made), std::move(search), std::move(codec));
}

// Writes what the sources answered into the memory, on the pool. An answer asked now and complete
// (every source it needed spoke) renews its item's entry: the candidates of this run (including
// what the memory gave), plus the candidates of sources disabled today from a matching entry, which
// come back when the person enables the source, with the sources that answered, and the running
// time of the film file in seconds, so that the lens has it without reading the file. An answer
// with a trouble is not kept: an empty list after a missing key would stay in the memory, and nobody
// would ask once the key is entered. Entries for paths no longer in the plan are removed, but not
// without the network: the lens only looks and does not touch the disk. A drop-in remembers nothing.
// A memory that cannot be written spoils nothing; the next run asks the network.
talcite::Promise<void> remembered(Plan plan, std::shared_ptr<const Remembrance> memory, std::vector<Answer> answers) {
    if (!memory || !memory->remembering) co_return;

    const std::optional<Memory> changed = co_await talcite::run(talcite::io(), [plan = std::move(plan), memory, answers = std::move(answers)]() {
        Memory made = memory->memory;

        bool changed = false;

        for (const Answer& answer : answers) {
            const auto stamp = memory->stamps.find(answer.from);

            if (!answer.fresh || !answer.complete || stamp == memory->stamps.end() || !stamp->second) continue;

            const std::string name = spelled(answer.from);
            const auto was = made.find(name);

            Remembered fresh{*stamp->second, memory->now, answer.found, was != made.end() ? was->second.chosen : std::nullopt, answer.answered};

            if (answer.known.runtime) fresh.lasted = answer.known.runtime->count();

            fresh.collections = answer.collections;

            if (was != made.end() && was->second.stamp == *stamp->second) {
                for (const Candidate& one : was->second.candidates) {
                    const bool off = std::find(memory->order.begin(), memory->order.end(), one.source) == memory->order.end();
                    const bool there = std::any_of(fresh.candidates.begin(), fresh.candidates.end(),
                                                   [&one](const Candidate& each) { return keyed(each) == keyed(one); });

                    if (off && !there) fresh.candidates.push_back(one);
                }
            }

            made[name] = std::move(fresh);
            changed = true;
        }

        if (!memory->offline) {
            std::map<std::string, bool> present;

            for (const Placement& each : plan.placements) present[spelled(each.from)] = true;

            for (auto at = made.begin(); at != made.end();) {
                if (present.contains(at->first)) {
                    ++at;
                } else {
                    at = made.erase(at);
                    changed = true;
                }
            }
        }

        return changed ? std::optional<Memory>{std::move(made)} : std::nullopt;
    });

    if (!changed) co_return;

    std::error_code why;

    stdfs::create_directories(den_of(memory->root), why);

    co_await kept(memory->root, *changed, memory->codec).recover([](const std::exception&) {});
}

// Matches the items "to be confirmed": the memory, and without it the sources, at most `lanes`
// items at once, each asked on its own (`inquired`). Progress and interruption go through `Tally`:
// Abort lets go of the questions in flight, and an answer that comes after it is nobody's, since it
// is a value its question returns, not something it writes into the run. A key trouble closes its
// source for the questions asked after it. A source trouble does not interrupt the plan: it goes
// into `hitches`, and the items stay on the local recognition. Then the answers are applied
// (`applied`), remembered, and a series that
// follows a candidate takes the years and episode titles from the source.
talcite::Promise<Plan> matched(Plan plan, Search search, codecs::Json codec, std::shared_ptr<Tally> tally) {
    if (!tally) tally = std::make_shared<Tally>();

    tally->whole.store(askable(plan).size());

    // Abort before the first question stops the reading of the files too: on a network share the
    // preparation alone can take a while, and the window shows no progress yet.
    if (tally->halted.load()) co_return co_await aired(std::move(plan), std::move(search), std::move(codec), std::move(tally));

    const auto boxed = std::make_shared<std::optional<Prepared>>();

    co_await tally->abortable(prepared(plan, askable(plan), search, codec, nullptr).then([boxed](Prepared got) { *boxed = std::move(got); }));

    if (tally->halted.load()) co_return co_await aired(std::move(plan), std::move(search), std::move(codec), std::move(tally));

    Prepared ready = std::move(**boxed);

    tally->done.fetch_add(ready.answers.size());

    // The answers of the questions, each in the slot of its question, written only by the pump that
    // asked it and read only after every pump is over; the sources closed so far, shared by the pumps.
    struct Run {
        std::vector<Question> questions;
        std::vector<std::optional<Answer>> answers;
        std::atomic<std::size_t> next{0};
        std::mutex guard;
        std::vector<std::string> closed;
    };

    const auto run = std::make_shared<Run>();

    run->questions = std::move(ready.questions);
    run->answers.resize(run->questions.size());

    // One pump: takes the next question and, when its answer is in, the next one again, until the
    // queue runs dry or Abort comes. Abort cuts the question in flight short; its answer, if it still
    // comes, lands in a box nobody reads.
    const auto pumped = [](std::shared_ptr<Run> run, Search search, std::shared_ptr<Tally> tally) -> talcite::Promise<void> {
        for (;;) {
            if (tally->halted.load()) co_return;

            const std::size_t slot = run->next.fetch_add(1);

            if (slot >= run->questions.size()) co_return;

            std::vector<std::string> closed;

            {
                const std::lock_guard<std::mutex> held{run->guard};

                closed = run->closed;
            }

            const auto box = std::make_shared<std::optional<Answer>>();

            co_await tally->abortable(inquired(search, run->questions[slot], std::move(closed)).then([box](Answer got) { *box = std::move(got); }));

            if (tally->halted.load()) co_return;

            {
                const std::lock_guard<std::mutex> held{run->guard};

                for (const std::string& each : (*box)->closed)
                    if (std::find(run->closed.begin(), run->closed.end(), each) == run->closed.end()) run->closed.push_back(each);
            }

            run->answers[slot] = std::move(*box);
            tally->done.fetch_add(1);
        }
    };

    std::vector<talcite::Promise<void>> pumps;

    for (std::size_t lane = 0; lane < lanes; ++lane) pumps.push_back(pumped(run, search, tally));

    // Trouble anywhere after the preparation rejects the matching with its text, rather than
    // leaving a promise that never settles and a plan window that waits forever.
    try {
        co_await talcite::all(std::move(pumps));

        std::vector<Answer> answers = std::move(ready.answers);

        for (std::optional<Answer>& one : run->answers)
            if (one) answers.push_back(std::move(*one));

        // The job owns the answers and gives them back with the plan: a matching cancelled while
        // the job runs resumes and ends its frame at once, and a reference into the frame would
        // then be read by the job after the frame is gone.
        auto [made, kept] = co_await talcite::run(talcite::io(), [plan = std::move(plan), answers = std::move(answers)]() mutable {
            Plan done = applied(std::move(plan), answers);

            return std::pair<Plan, std::vector<Answer>>{std::move(done), std::move(answers)};
        });

        co_await remembered(made, ready.memory, std::move(kept));

        co_return co_await aired(std::move(made), search, codec, tally);
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception& why) {
        throw talcite::Rejected{why.what()};
    }
}

}
