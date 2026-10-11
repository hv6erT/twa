#include "twa/plan.hpp"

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
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "clocks.hpp"
#include "drafts.hpp"
#include "probes.hpp"
#include "twa/rewrite.hpp"
#include "guarded.hpp"
#include "unwanted.hpp"

// Matching a plan against the sources, and its memory. The plan is computed locally (`planned`);
// here the items "to be confirmed" ask the sources, the candidates are scored by us (`ranked`), and
// an item with a deciding candidate follows it: a new target, new steps, a certain state. The local
// recognition stays as it was, so undoing the choice returns to it.
//
// The memory lives in .twa/matches.json: one entry per item, under its relative path, with the size
// and change time of the video. A matching entry replaces the network, so entering the library a
// second time, also on another computer, asks nobody. Scores are not stored: they are computed at
// every read, so an improved scoring also applies to old results. The memory also keeps the user's
// choice (`confirmed`).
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

constexpr std::string_view den = ".twa";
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
// the film inside it (the only one, since a folder with several films is not an item), and a folder
// without a film through itself.
struct Stamp {
    std::int64_t size = 0;
    std::int64_t written = 0;

    friend bool operator==(const Stamp&, const Stamp&) = default;
};

// The mark of the item at `from` under `root`; nothing when the file cannot be inspected. A folder
// is marked by its first film in byte order of the names, not in the order the system lists them,
// which may change, and never by a hidden file ("._Heat.mkv" from macOS).
std::optional<Stamp> stamped(const stdfs::path& root, const stdfs::path& from) {
    std::error_code why;

    stdfs::path at = root / from;

    if (stdfs::is_directory(at, why)) {
        std::optional<stdfs::path> first;

        for (const stdfs::directory_entry& one : stdfs::directory_iterator{at, why})
            if (one.is_regular_file(why) && !unseen(one.path()) && media(one.path()) == Media::video && !extra(one.path()) &&
                (!first || talcite::fs::to_string(one.path().filename()) < talcite::fs::to_string(first->filename())))
                first = one.path();

        if (first) at = *first;
    }

    const stdfs::file_time_type changed = stdfs::last_write_time(at, why);

    if (why) return std::nullopt;

    Stamp made;

    made.written = seconds(clocked(changed));

    if (stdfs::is_regular_file(at, why)) made.size = static_cast<std::int64_t>(stdfs::file_size(at, why));

    return made;
}

// A remembered entry. `answered` lists the sources that have already answered about this item. The
// memory is a shortcut per source: a source enabled later, or skipped so far because an earlier one
// decided, is asked on its own, and the answers of the others stay. An entry without this field
// counts as if all sources had answered.
struct Remembered {
    Stamp stamp;
    std::int64_t asked = 0;
    std::vector<Candidate> candidates;
    std::optional<std::string> chosen;
    std::optional<std::vector<std::string>> answered;
    std::optional<std::int64_t> lasted{};
};

using Memory = std::map<std::string, Remembered>;

// The key of a candidate across sources: "source:id".
std::string keyed(const Candidate& one) { return one.source + ":" + one.id; }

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
// time, poster and database ids when known. The running time comes from the details, asked for an
// undecided item (`timed_up`); kept here, it decides the next run the same way without the network.
Value written(const Candidate& one) {
    Object made{{"source", Value{one.source}}, {"id", Value{one.id}},
                {"kind", Value{std::string{nature(one.card.identity.kind).name}}},
                {"title", Value{one.card.identity.title}}};

    if (const std::string* original = one.card.description.get<std::string>(Trait::original); original != nullptr)
        made.push_back({"original", Value{*original}});

    if (one.card.identity.years.from) made.push_back({"year", Value{*one.card.identity.years.from}});

    if (const auto* minutes = one.card.description.get<std::chrono::minutes>(Trait::runtime); minutes != nullptr)
        made.push_back({"runtime", Value{static_cast<std::int64_t>(minutes->count())}});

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

// The kind named as in `nature`; nothing for an unknown name.
std::optional<Kind> kind_of(std::string_view named) {
    for (int at = 0; at <= static_cast<int>(Kind::cycle); ++at) {
        const auto one = static_cast<Kind>(at);

        if (nature(one).name == named) return one;
    }

    return std::nullopt;
}

// A candidate from a memory entry, the reverse of `written`. An entry without source, id, title or a
// known kind gives nothing.
std::optional<Candidate> read(const Value& one) {
    const std::string* source = text_of(one, "source");
    const std::string* id = text_of(one, "id");
    const std::string* title = text_of(one, "title");
    const std::string* kind = text_of(one, "kind");

    if (source == nullptr || id == nullptr || title == nullptr || kind == nullptr) return std::nullopt;

    const std::optional<Kind> known = kind_of(*kind);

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

    if (const std::string* poster = text_of(one, "poster")) made.poster = *poster;

    if (const Value* ids = talcite::json::member(one, "ids"); ids != nullptr && ids->object() != nullptr) {
        std::map<std::string, std::string> listed;

        for (const talcite::json::Member& each : *ids->object())
            if (const std::string* value = each.value.string()) listed.emplace(each.name, *value);

        if (!listed.empty()) made.card.description.set(Trait::ids, std::move(listed));
    }

    return made;
}

// The memory from the disk. A missing file, a broken one, or one of another version gives an empty
// memory: it is only a shortcut before the network, and asking again breaks nothing. An entry that
// cannot be read drops out by itself.
Memory recalled(const stdfs::path& root, const codecs::Json& codec) {
    Memory made;

    const stdfs::path where = root / den / file;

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

        entries.push_back({name, Value{std::move(entry)}});
    }

    // A refusal to encode (for example a string JSON will not accept) rejects the promise rather than
    // throwing before the promise exists: callers collect it through `all_settled`, and the plan goes
    // on.
    talcite::Bytes made;

    try {
        made = codec.encoded(Value{Object{{"version", Value{version}}, {"entries", Value{std::move(entries)}}}});
    } catch (...) {
        return talcite::Promise<void>{[why = std::current_exception()](auto, auto reject) { reject(why); }};
    }

    made.push_back(std::byte{'\n'});

    const Rewrite one{root / den / file, Rewrite::Way::automatic};

    return one.open()
        .then([one, made = std::move(made)] { return one.write(made); })
        .then([one] { return one.seal(); })
        .fail([one](const std::exception&) { one.drop(); });
}

// The remembered candidate the user once followed, as long as a source still returns it.
std::optional<std::size_t> confirmed_in(const std::vector<Ranked>& ranked, const std::optional<std::string>& chosen) {
    if (!chosen) return std::nullopt;

    for (std::size_t at = 0; at < ranked.size(); ++at) {
        const Candidate& one = ranked[at].candidate;

        if (keyed(one) == *chosen || std::find(one.also.begin(), one.also.end(), *chosen) != one.also.end()) return at;
    }

    return std::nullopt;
}

// Whether the source is a spare one: asked only when the others are not sure (`Search::spare`).
bool spared(const Search& search, const Source& one) {
    return std::find(search.spare.begin(), search.spare.end(), one.id()) != search.spare.end();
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

// The state of one matching run. The items to ask line up in a queue (`wanted`), and a few pumps
// (`lanes`) take one at a time from it; each holds only its current promise, like the execution
// pump. An item's result lands in its own slot (`found`), so the pumps share no data apart from
// source troubles and the counter, which are under a lock or atomic.
struct Hunt {
    Plan plan;
    Search search;
    codecs::Json codec;
    std::shared_ptr<Tally> tally;

    Memory memory;
    std::int64_t now = 0;
    std::vector<std::string> order;
    // The sources in the order they are asked: the others first, then the spare ones.
    std::vector<std::size_t> asking;

    std::vector<std::size_t> wanted;
    std::vector<std::optional<Stamp>> stamps;
    std::vector<std::vector<Candidate>> found;
    // Per item: the sources that answered earlier (from the memory, not asked again), and those that
    // answered in this run. Each item is driven by one pump at a time, so no lock is needed.
    std::vector<std::vector<std::string>> skipped;
    std::vector<std::vector<std::string>> answered;
    // A byte, not a bit: std::vector<bool> packs several flags into one word, and the pumps write
    // them at the same time, each its own, but in the same word, which is a data race.
    std::vector<std::uint8_t> asked;

    std::atomic<std::size_t> next{0};
    std::atomic<std::size_t> running{0};

    std::mutex guard;
    std::vector<bool> closed;

    std::vector<std::optional<talcite::Promise<void>>> flights;
    std::optional<talcite::Promise<void>> ending;

    talcite::Promise<Plan>::Resolve resolve;
    std::optional<talcite::Reject> reject;
};

using Held = std::shared_ptr<Hunt>;
using Weak = std::weak_ptr<Hunt>;

// A promise that is already resolved.
talcite::Promise<void> done() {
    return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
}

// Records a trouble with a source, once per source and reason. A missing key and a rejected key
// close the source until the end of the run, since every further question would end the same way.
void troubled(Hunt& hunt, std::size_t source, const std::exception& why) {
    const auto* trouble = dynamic_cast<const SourceTrouble*>(&why);

    const SourceTrouble::Why cause = trouble != nullptr ? trouble->why() : SourceTrouble::Why::broken;

    const std::lock_guard<std::mutex> held{hunt.guard};

    if (cause != SourceTrouble::Why::broken) hunt.closed[source] = true;

    hindered(hunt.plan, std::string{hunt.search.sources[source].provider().name()}, why);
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
                return talcite::Promise<std::vector<Candidate>>{[got = std::move(got)](auto resolve, auto) mutable { resolve(std::move(got)); }};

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

            return talcite::Promise<std::vector<Candidate>>{[got = std::move(got)](auto resolve, auto) mutable { resolve(std::move(got)); }};
        });
}

// Asks the sources in turn for one item, from the step `step` of the asking order (`Hunt::asking`);
// candidates from all of them go to one list.
talcite::Promise<void> asked_from(const Held& hunt, std::size_t slot, std::size_t step) {
    // After Abort the item asks no further source: what came so far is its answer.
    if (step >= hunt->asking.size() || hunt->tally->halted.load()) return done();

    const std::size_t source = hunt->asking[step];

    const Placement& one = hunt->plan.placements[hunt->wanted[slot]];
    const Identity& identity = one.recognition->identity;

    bool open = false;

    {
        const std::lock_guard<std::mutex> held{hunt->guard};

        open = !hunt->closed[source];
    }

    Source& from = hunt->search.sources[source].provider();

    const std::vector<std::string>& before = hunt->skipped[slot];
    const bool known = std::find(before.begin(), before.end(), from.id()) != before.end();

    if (!open || known || !from.suits(identity.kind)) return asked_from(hunt, slot, step + 1);

    const Weak weak = hunt;

    talcite::Promise<void> tried = sought(hunt->search.sources[source], *one.recognition, hunt->search.tongue)
                                       .then([weak, slot, named = std::string{from.id()}](std::vector<Candidate> got) {
                                           if (const Held held = weak.lock()) {
                                               for (Candidate& each : got) held->found[slot].push_back(std::move(each));

                                               held->answered[slot].push_back(named);
                                           }
                                       })
                                       .fail([weak, source](const std::exception& why) {
                                           if (const Held held = weak.lock()) troubled(*held, source, why);
                                       });

    // Order is precedence: when the candidates gathered so far, merged into works, already decide,
    // the further sources are not asked, the spare ones last of all. Each source appends only to
    // this item's `found`, and this item is driven by one pump at a time, so it is read without a
    // lock.
    return talcite::Promise<void>::all_settled(std::move(tried)).then([weak, slot, step] {
        const Held held = weak.lock();

        if (!held) return done();

        const Placement& at = held->plan.placements[held->wanted[slot]];

        if (decisive(ranked(*at.recognition, merged(held->found[slot], held->order)))) return done();

        return asked_from(held, slot, step + 1);
    });
}

// How many candidates of one item have their running time asked from the details, and how far
// below the best they may score: only those that could still win are worth a question.
constexpr std::size_t timed_most = 3;
constexpr double reach = 0.2;

// The running times of the leading candidates of an undecided item whose film file told its own
// running time: search results do not carry it, the details of the candidate's source do. Each
// answer puts only the running time into the candidate as the source gave it (`found`), so the
// memory grows by one number. A refused or failed question leaves the candidate without it.
talcite::Promise<void> timed_up(const Held& hunt, std::size_t slot) {
    const Placement& one = hunt->plan.placements[hunt->wanted[slot]];

    if (!one.recognition || !one.recognition->runtime || hunt->tally->halted.load()) return done();

    const std::vector<Ranked> sorted = ranked(*one.recognition, merged(hunt->found[slot], hunt->order));

    if (sorted.empty() || decisive(sorted)) return done();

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

        const auto source = std::find_if(hunt->search.sources.begin(), hunt->search.sources.end(),
                                         [&candidate](const talcite::Seam<Source>& seam) { return seam.provider().id() == candidate.source; });

        if (source == hunt->search.sources.end()) continue;

        const talcite::Seam<Source> from = *source;
        const Tongue tongue = hunt->search.tongue;

        asked.push_back(guarded<Card>([&from, &candidate, &tongue] { return from.provider().detail(candidate, tongue); })
                            .then([told, key = keyed(candidate)](Card card) {
                                const auto* minutes = card.description.get<std::chrono::minutes>(Trait::runtime);

                                if (minutes == nullptr || minutes->count() <= 0) return;

                                const std::lock_guard<std::mutex> held{told->guard};

                                told->got.emplace_back(key, *minutes);
                            }));
    }

    if (asked.empty()) return done();

    const Weak weak = hunt;

    return talcite::Promise<void>::all_settled(std::move(asked)).then([weak, slot, told] {
        const Held held = weak.lock();

        if (!held) return;

        const std::lock_guard<std::mutex> kept{told->guard};

        for (const auto& [key, minutes] : told->got)
            for (Candidate& each : held->found[slot])
                if (keyed(each) == key) each.card.description.set(Trait::runtime, minutes);
    });
}

void finished(const Held& hunt);

// The memory entry after a run that asked the sources: the candidates of this run (including what
// the memory already gave), plus the candidates of sources disabled today from a matching entry,
// which come back when the user enables the source. The sources that answered are those that
// answered before (`skipped`, taken from the same entry) and those that answered now.
Remembered renewed(const Hunt& hunt, std::size_t slot, const std::optional<std::string>& chosen) {
    Remembered made{*hunt.stamps[slot], hunt.now, hunt.found[slot], chosen, std::nullopt};

    // The running time of the film file, in seconds, so that the lens has it without reading the file.
    if (const Placement& one = hunt.plan.placements[hunt.wanted[slot]]; one.recognition && one.recognition->runtime)
        made.lasted = one.recognition->runtime->count();

    std::vector<std::string> answered = hunt.skipped[slot];

    const auto was = hunt.memory.find(spelled(hunt.plan.placements[hunt.wanted[slot]].from));

    if (was != hunt.memory.end() && was->second.stamp == *hunt.stamps[slot]) {
        for (const Candidate& one : was->second.candidates) {
            const bool off = std::find(hunt.order.begin(), hunt.order.end(), one.source) == hunt.order.end();
            const bool there = std::any_of(made.candidates.begin(), made.candidates.end(),
                                           [&one](const Candidate& each) { return keyed(each) == keyed(one); });

            if (off && !there) made.candidates.push_back(one);
        }
    }

    for (const std::string& each : hunt.answered[slot])
        if (std::find(answered.begin(), answered.end(), each) == answered.end()) answered.push_back(each);

    made.answered = std::move(answered);

    return made;
}

// The pump's next item. An item answered from the memory does not go to the network, so the pump
// takes the next one at once, without a promise; for the network it returns the promise of the
// questions. The pump does not touch the disk: the file marks are computed at the start, on the pool,
// because the continuation of a source's answer can arrive on the loop thread.
std::optional<talcite::Promise<void>> next(const Held& hunt) {
    for (;;) {
        if (hunt->tally->halted.load()) return std::nullopt;

        const std::size_t slot = hunt->next.fetch_add(1);

        if (slot >= hunt->wanted.size()) return std::nullopt;

        const Placement& one = hunt->plan.placements[hunt->wanted[slot]];

        // Memory first: what is remembered goes into `found` even when the network may not be asked
        // (`offline`, the lens) or none of the enabled sources knows the kind; such items are finished
        // only by the condition below. An answer with nothing left after filtering out disabled
        // sources is not an answer, so the allowed sources are asked.
        const auto remembered = hunt->memory.find(spelled(one.from));

        const Kind kind = one.recognition->identity.kind;

        if (remembered != hunt->memory.end() && hunt->stamps[slot] && remembered->second.stamp == *hunt->stamps[slot]) {
            const Remembered& was = remembered->second;

            hunt->found[slot] = allowed(was.candidates, hunt->order, was.chosen);
            hunt->skipped[slot] = was.answered ? *was.answered : hunt->order;

            // The memory is enough when it already decides, or when all enabled sources that know
            // this kind have answered; otherwise only the missing ones are asked.
            const bool whole = std::all_of(hunt->search.sources.begin(), hunt->search.sources.end(),
                                           [&](const talcite::Seam<Source>& each) {
                                               return !each.provider().suits(kind) ||
                                                      std::find(hunt->skipped[slot].begin(), hunt->skipped[slot].end(),
                                                                each.provider().id()) != hunt->skipped[slot].end();
                                           });

            const bool decided = decisive(ranked(*one.recognition, merged(hunt->found[slot], hunt->order)));

            if (whole || decided) {
                hunt->tally->done.fetch_add(1);

                continue;
            }
        }

        // A kind no source knows asks nobody, and leaves no empty answer in the memory that would
        // hide a source added later. Without the network nobody is asked.

        if (hunt->search.offline ||
            std::none_of(hunt->search.sources.begin(), hunt->search.sources.end(),
                         [kind](const talcite::Seam<Source>& each) { return each.provider().suits(kind); })) {
            hunt->tally->done.fetch_add(1);

            continue;
        }

        hunt->asked[slot] = 1;

        const std::shared_ptr<Tally> tally = hunt->tally;

        const Weak weak = hunt;

        return asked_from(hunt, slot, 0)
            .then([weak, slot] {
                const Held held = weak.lock();

                return held ? timed_up(held, slot) : done();
            })
            .then([tally] { tally->done.fetch_add(1); });
    }
}

// Runs one pump on `lane`: takes the next item and, when its questions are done, takes the next one
// again. The last pump to run dry finishes the run.
void pumped(const Held& hunt, std::size_t lane) {
    std::optional<talcite::Promise<void>> unit = next(hunt);

    if (!unit) {
        if (hunt->running.fetch_sub(1) == 1) finished(hunt);

        return;
    }

    const Weak weak = hunt;

    hunt->flights[lane] = unit->then([weak, lane] {
                                  if (const Held held = weak.lock()) pumped(held, lane);
                              })
                              .fail([weak](const std::exception& why) {
                                  if (const Held held = weak.lock()) (*held->reject)(why.what());
                              });

    hunt->flights[lane]->start();
}

// The end of the run, on the pool: scoring, choice, new places, collisions of the whole plan, and
// the memory. Items that an interruption did not let through stay as they were.
void finished(const Held& hunt) {
    const Weak weak = hunt;

    hunt->ending = talcite::Promise<bool>{[weak](auto resolve, auto) {
                       const Held held = weak.lock();

                       if (!held) return;

                       Hunt& one = *held;
                       const stdfs::path root = one.plan.library.root;
                       const bool remembering = one.plan.cause != Cause::drop;

                       bool changed = false;

                       for (std::size_t slot = 0; slot < one.wanted.size(); ++slot) {
                           if (slot >= one.next.load()) break;

                           Placement& placement = one.plan.placements[one.wanted[slot]];
                           const std::string name = spelled(placement.from);

                           std::optional<std::string> remembered;

                           if (const auto was = one.memory.find(name); was != one.memory.end())
                               remembered = was->second.chosen;

                           // A run with a source trouble does not store answers: an empty list after
                           // a missing key would stay in the memory, and nobody would ask once the key
                           // is entered.
                           if (remembering && one.plan.hitches.empty() && one.asked[slot] != 0 && one.stamps[slot]) {
                               one.memory[name] = renewed(one, slot, remembered);
                               changed = true;
                           }

                           std::vector<Ranked> sorted =
                               ranked(*placement.recognition, merged(one.found[slot], one.order));

                           if (sorted.size() > one.search.most) sorted.resize(one.search.most);

                           placement.candidates = std::move(sorted);
                           placement.chosen.reset();
                           placement.confirmed = false;

                           if (const std::optional<std::size_t> kept = confirmed_in(placement.candidates, remembered)) {
                               placement.chosen = kept;
                               placement.confirmed = true;
                           } else if (remembered && remembered->empty()) {
                               // "None of them": the user already rejected the candidates once, so the
                               // program does not choose instead, even if one of them decides.
                               placement.confirmed = true;
                           } else if (decisive(placement.candidates)) {
                               placement.chosen = 0;
                           }

                           if (placement.chosen) placement = redrawn(one.plan.library, std::move(placement));
                       }

                       // Entries for paths no longer in the plan are removed, but not when offline:
                       // the lens only looks and does not touch the disk.
                       std::map<std::string, bool> present;

                       for (const Placement& each : one.plan.placements) present[spelled(each.from)] = true;

                       for (auto at = one.memory.begin(); !one.search.offline && at != one.memory.end();) {
                           if (present.contains(at->first)) {
                               ++at;
                           } else {
                               at = one.memory.erase(at);
                               changed = true;
                           }
                       }

                       settle(one.plan.library, one.plan);

                       resolve(changed);
                   }}
                       .then([weak](bool changed) {
                           const Held held = weak.lock();

                           if (!held || !changed) return done();

                           const stdfs::path root = held->plan.library.root;

                           std::error_code why;

                           stdfs::create_directories(root / den, why);

                           // A memory that cannot be written does not spoil the plan; the next run asks
                           // the network.
                           return talcite::Promise<void>::all_settled(kept(root, held->memory, held->codec));
                       })
                       .then([weak]() -> talcite::Promise<void> {
                           const Held held = weak.lock();

                           if (!held) return done();

                           // A series that follows a candidate also takes the years and episode titles
                           // from the source.
                           return aired(std::move(held->plan), held->search, held->codec, held->tally).then([weak](Plan made) {
                               if (const Held again = weak.lock()) again->resolve(std::move(made));
                           });
                       })
                       // Trouble anywhere at the end of the run rejects the matching, rather than
                       // leaving a promise that never settles and a plan dialog that waits forever.
                       .fail([weak](const std::exception& why) {
                           if (const Held held = weak.lock()) (*held->reject)(why.what());
                       });

    hunt->ending->start();
}

}

// Matches the items "to be confirmed": the memory, and without it the sources, at most `lanes`
// items at once. Progress and interruption go through `Tally`, as in execution. A source trouble
// does not interrupt the plan: it goes into `hitches`, and the items stay on the local recognition.
// A copy of another film (`Placement::twin`) waits only for a tick and another version of a known
// film (`Placement::rival`) for the person's answer, so neither is matched.
talcite::Promise<Plan> matched(Plan plan, Search search, codecs::Json codec, std::shared_ptr<Tally> tally) {
    auto hunt = std::make_shared<Hunt>();

    hunt->plan = std::move(plan);
    hunt->search = std::move(search);
    hunt->codec = std::move(codec);
    hunt->tally = tally ? std::move(tally) : std::make_shared<Tally>();
    hunt->now = seconds(std::chrono::system_clock::now());
    hunt->order = ordered(hunt->search);

    for (const bool spare : {false, true})
        for (std::size_t at = 0; at < hunt->search.sources.size(); ++at)
            if (spared(hunt->search, hunt->search.sources[at].provider()) == spare) hunt->asking.push_back(at);

    for (std::size_t at = 0; at < hunt->plan.placements.size(); ++at) {
        const Placement& one = hunt->plan.placements[at];

        if (one.standing == Standing::doubtful && one.recognition && !one.twin && !one.rival) hunt->wanted.push_back(at);
    }

    hunt->stamps.resize(hunt->wanted.size());
    hunt->found.resize(hunt->wanted.size());
    hunt->skipped.resize(hunt->wanted.size());
    hunt->answered.resize(hunt->wanted.size());
    hunt->asked.resize(hunt->wanted.size(), 0);
    hunt->closed.resize(hunt->search.sources.size(), false);
    hunt->flights.resize(lanes);
    hunt->tally->whole.store(hunt->wanted.size());

    return talcite::Promise<Plan>{[hunt](auto resolve, auto reject) {
        hunt->resolve = std::move(resolve);
        hunt->reject.emplace(std::move(reject));
        // A drop-in has no memory: its items lie outside the library, while the memory knows items by
        // their paths in the library, and would remove the entries of all items missing from the
        // drop-in plan.
        if (hunt->plan.cause != Cause::drop) hunt->memory = recalled(hunt->plan.library.root, hunt->codec);

        // Abort and a cancelled run stop here too, between items: the matching window shows no
        // progress yet, and on a network share this part alone can take a while.
        const auto stopping = [&hunt] { return hunt->tally->halted.load() || unwanted(); };

        for (std::size_t slot = 0; slot < hunt->wanted.size() && !stopping(); ++slot)
            hunt->stamps[slot] = stamped(hunt->plan.library.root, hunt->plan.placements[hunt->wanted[slot]].from);

        // The running time of each film's one video file: from the memory when the file is the same,
        // otherwise read from its container here, on the pool, since the pumps do not touch the
        // disk. Without the network (the lens) the file is not read: a lens runs at every visit of
        // the library, and the memory already holds what a tidying run read.
        for (std::size_t slot = 0; slot < hunt->wanted.size() && !stopping(); ++slot) {
            Placement& one = hunt->plan.placements[hunt->wanted[slot]];

            if (one.content.empty() || one.recognition->identity.kind != Kind::movie || one.recognition->runtime) continue;

            if (const auto was = hunt->memory.find(spelled(one.from));
                was != hunt->memory.end() && hunt->stamps[slot] && was->second.stamp == *hunt->stamps[slot] && was->second.lasted) {
                one.recognition->runtime = std::chrono::seconds{*was->second.lasted};

                continue;
            }

            if (hunt->search.offline || !hunt->search.meta.bound()) continue;

            try {
                const talcite::meta::Description told = hunt->search.meta.described(one.content).await();

                if (told.properties.duration)
                    one.recognition->runtime = std::chrono::duration_cast<std::chrono::seconds>(*told.properties.duration);
            } catch (const std::exception&) {
            }
        }

        hunt->running.store(lanes);

        for (std::size_t lane = 0; lane < lanes; ++lane) pumped(hunt, lane);
    }};
}

// The user's choice: the candidate the item follows, or "none of them", in which case the item
// returns to the local recognition, and the flag says this too is the user's decision, which the
// next matching will not change. The place, steps and collisions of the whole plan are computed
// again; collisions ask the disk, so this runs on the pool.
talcite::Promise<Plan> chosen(Plan plan, std::size_t placement, std::optional<std::size_t> candidate) {
    return talcite::Promise<Plan>{[plan = std::move(plan), placement, candidate](auto resolve, auto) mutable {
        if (placement >= plan.placements.size()) throw std::out_of_range{"There is no such placement in the plan."};

        Placement& one = plan.placements[placement];

        if (candidate && *candidate >= one.candidates.size())
            throw std::out_of_range{"There is no such candidate for the placement."};

        one.chosen = candidate;
        one.confirmed = true;
        one = redrawn(plan.library, std::move(one));

        // A new identity has a new place, so what stood at the old one says nothing any more.
        one.rival.reset();
        one.present = false;

        settle(plan.library, plan);

        resolve(std::move(plan));
    }};
}

// The person's answer about a version (`Placement::rival`): beside the old file, or in its place.
// The item gets its steps from the layout anew, and `settle` faces the library with them the way
// the answer says.
talcite::Promise<Plan> rivaled(Plan plan, std::size_t placement, Rivalry how) {
    return talcite::Promise<Plan>{[plan = std::move(plan), placement, how](auto resolve, auto) mutable {
        if (placement >= plan.placements.size()) throw std::out_of_range{"There is no such placement in the plan."};

        Placement& one = plan.placements[placement];

        one = redrawn(plan.library, std::move(one));
        one.rival.reset();
        one.present = false;
        one.rivalry = how;

        settle(plan.library, plan);

        resolve(std::move(plan));
    }};
}

// Stores the user's choices in the memory. An item whose candidate the user followed records it in
// its entry as "source:id", and "none of them" as an empty choice. The entry also takes the item's
// candidates, because after a manual search the list differs from the one from the network (and
// when there was no entry, one is created). An item without a user's decision has its choice
// removed. The rest of the memory stays.
talcite::Promise<void> memorized(const Plan& plan, codecs::Json codec) {
    const stdfs::path root = plan.library.root;

    return talcite::Promise<std::optional<Memory>>{[plan, codec, root](auto resolve, auto) {
               Memory memory = recalled(root, codec);

               bool changed = false;

               for (const Placement& one : plan.placements) {
                   const std::string name = spelled(one.from);

                   std::optional<std::string> wanted;

                   if (one.confirmed)
                       wanted = one.chosen && *one.chosen < one.candidates.size()
                                    ? keyed(one.candidates[*one.chosen].candidate)
                                    : std::string{};

                   auto at = memory.find(name);

                   if (at == memory.end()) {
                       if (!wanted) continue;

                       const std::optional<Stamp> stamp = stamped(root, one.from);

                       if (!stamp) continue;

                       Remembered fresh;

                       fresh.stamp = *stamp;
                       fresh.asked = seconds(std::chrono::system_clock::now());

                       for (const Ranked& each : one.candidates) fresh.candidates.push_back(each.candidate);

                       at = memory.emplace(name, std::move(fresh)).first;
                   }

                   if (at->second.chosen != wanted) {
                       at->second.chosen = wanted;
                       changed = true;
                   }

                   if (!wanted) continue;

                   std::vector<Candidate> listed;

                   for (const Ranked& each : one.candidates) listed.push_back(each.candidate);

                   if (at->second.candidates != listed) {
                       at->second.candidates = std::move(listed);
                       changed = true;
                   }
               }

               resolve(changed ? std::optional<Memory>{std::move(memory)} : std::nullopt);
           }}
        .then([root, codec](const std::optional<Memory>& memory) {
            if (!memory) return done();

            std::error_code why;

            stdfs::create_directories(root / den, why);

            return kept(root, *memory, codec);
        });
}

namespace {

// The answers of a manual search as they come: the candidates of each source asked, in the order
// they were asked, and the refusal to report when nobody answered.
struct Gathered {
    std::mutex guard;
    std::vector<std::vector<Candidate>> found;
    std::exception_ptr trouble;
    bool keyed = false;
    bool answered = false;
};

// Asks, all at once, the sources that know the kind and are spare or not as `spare` says; each
// answer goes into its own slot of `gathered`. Settles when every one of them has answered or
// refused.
talcite::Promise<void> gathered_from(const Search& search, const Identity& wanted, const std::shared_ptr<Gathered>& gathered,
                                     bool spare) {
    std::vector<talcite::Promise<void>> asked;

    for (const talcite::Seam<Source>& one : search.sources) {
        if (!one.provider().suits(wanted.kind) || spared(search, one.provider()) != spare) continue;

        std::size_t slot = 0;

        {
            const std::lock_guard<std::mutex> held{gathered->guard};

            slot = gathered->found.size();

            gathered->found.emplace_back();
        }

        asked.push_back(guarded<std::vector<Candidate>>([&one, &wanted, &search] {
                            return one.provider().seek(wanted, search.tongue);
                        })
                            .then([gathered, slot](std::vector<Candidate> got) {
                                const std::lock_guard<std::mutex> held{gathered->guard};

                                gathered->found[slot] = std::move(got);
                                gathered->answered = true;
                            })
                            .fail([gathered](const std::exception& why) {
                                const std::lock_guard<std::mutex> held{gathered->guard};

                                const auto* trouble = dynamic_cast<const SourceTrouble*>(&why);
                                const SourceTrouble::Why cause = trouble != nullptr ? trouble->why() : SourceTrouble::Why::broken;

                                // A key trouble (missing or rejected) tells the user more than a broken
                                // exchange, because there is something to do about it: once present, it
                                // stays; otherwise the latest refusal takes its place.
                                if (gathered->keyed) return;

                                gathered->keyed = cause != SourceTrouble::Why::broken;
                                // A TLS handshake failure with a reason stays as it is, so the dialog can
                                // say why the server did not answer.
                                const talcite::net::TlsTrouble* tls = insecure(why);

                                gathered->trouble = trouble != nullptr ? std::make_exception_ptr(*trouble)
                                                    : tls != nullptr   ? std::make_exception_ptr(*tls)
                                                                       : std::make_exception_ptr(SourceTrouble{cause, why.what()});
                            }));
    }

    return talcite::Promise<void>::all_settled(std::move(asked));
}

// The candidates gathered so far, merged into works in the order of the settings and scored
// against what the user seeks, all of them.
std::vector<Ranked> scored(Gathered& gathered, const Identity& wanted, const std::vector<std::string>& order) {
    const std::lock_guard<std::mutex> held{gathered.guard};

    std::vector<Candidate> all;

    for (const std::vector<Candidate>& some : gathered.found)
        for (const Candidate& one : some) all.push_back(one);

    Recognition ours;

    ours.identity = wanted;

    return ranked(ours, merged(std::move(all), order));
}

}

// A manual search: all sources that know the kind, at once; the candidates go into one list, are
// scored against what the user seeks, and cut to `most`. Spare sources (`Search::spare`) are asked
// afterwards, and only when the others gave no decisive candidate. A source that refuses does not
// spoil the others' result; when none answers and some refused, the promise carries the refusal so
// that the dialog can say why there is nothing, preferring a key refusal over a broken exchange.
talcite::Promise<std::vector<Ranked>> sought(Search search, Identity wanted) {
    const auto gathered = std::make_shared<Gathered>();
    const auto kept = std::make_shared<const Search>(std::move(search));

    // The list for the dialog: the refusal when nobody answered, otherwise the best candidates.
    const auto finished = [gathered, kept, wanted] {
        std::vector<Ranked> made = scored(*gathered, wanted, ordered(*kept));

        {
            const std::lock_guard<std::mutex> held{gathered->guard};

            if (!gathered->answered && gathered->trouble) std::rethrow_exception(gathered->trouble);
        }

        if (made.size() > kept->most) made.resize(kept->most);

        return made;
    };

    return gathered_from(*kept, wanted, gathered, false).then([gathered, kept, wanted, finished]() -> talcite::Promise<std::vector<Ranked>> {
        const bool spares = std::any_of(kept->sources.begin(), kept->sources.end(), [&](const talcite::Seam<Source>& one) {
            return one.provider().suits(wanted.kind) && spared(*kept, one.provider());
        });

        if (!spares || decisive(scored(*gathered, wanted, ordered(*kept))))
            return talcite::Promise<std::vector<Ranked>>{[finished](auto resolve, auto) { resolve(finished()); }};

        return gathered_from(*kept, wanted, gathered, true).then([kept, finished] { return finished(); });
    });
}

// The candidates an item already had, joined with the answers of every source: a candidate already
// listed (by its key or one absorbed into it) is not added twice, but what came merged with it from
// other sources joins it (`also`, and the card completed); the rest merges by work in the order of
// the sources (`merged`), and each work keeps the best score among the entries it is made of. The
// list is ordered by score again, equal scores in the order they came.
std::vector<Ranked> joined(std::vector<Ranked> had, std::vector<Ranked> found, const Search& search) {
    std::vector<Ranked> all = std::move(had);

    for (Ranked& one : found) {
        const std::string key = keyed(one.candidate);

        const auto there = std::find_if(all.begin(), all.end(), [&key](const Ranked& each) {
            return keyed(each.candidate) == key ||
                   std::find(each.candidate.also.begin(), each.candidate.also.end(), key) != each.candidate.also.end();
        });

        if (there == all.end()) {
            all.push_back(std::move(one));

            continue;
        }

        for (const std::string& absorbed : one.candidate.also)
            if (absorbed != keyed(there->candidate) &&
                std::find(there->candidate.also.begin(), there->candidate.also.end(), absorbed) == there->candidate.also.end())
                there->candidate.also.push_back(absorbed);

        completed(there->candidate.card, one.candidate.card);
    }

    std::vector<Candidate> pooled;

    for (const Ranked& one : all) pooled.push_back(one.candidate);

    std::vector<std::string> order;

    for (const talcite::Seam<Source>& one : search.sources) order.emplace_back(one.provider().id());

    std::vector<Ranked> made;

    for (Candidate& one : merged(std::move(pooled), order)) {
        Ranked ranked{one, 0.0, 0.0};
        bool first = true;

        for (const Ranked& each : all) {
            const std::string key = keyed(each.candidate);

            if (key != keyed(one) && std::find(one.also.begin(), one.also.end(), key) == one.also.end()) continue;

            if (first || each.score > ranked.score) {
                ranked.score = each.score;
                ranked.coverage = each.coverage;
            }

            first = false;
        }

        made.push_back(std::move(ranked));
    }

    std::stable_sort(made.begin(), made.end(), [](const Ranked& one, const Ranked& two) { return one.score > two.score; });

    return made;
}

// The details of a candidate, assembled from several sources. First the leading source, whose
// refusal is a refusal of the details. Then, at once, every other enabled source that knows the
// candidate: one absorbed when merging (`also`) gives its own details, and one that recognizes the
// card by its ids (`knows`) adds what it knows (`added`). They are combined in the order of the
// settings (`completed`), so the result does not depend on who answers first, and an earlier source
// wins over a later one. A refusal of a completing source spoils nothing: the card keeps what
// arrived. A source that added by id something the card did not have yet goes into `filled`, for the
// "Sources:" line of the hint.
talcite::Promise<Candidate> detailed(Search search, Candidate one) {
    const auto leader = std::find_if(search.sources.begin(), search.sources.end(),
                                     [&one](const talcite::Seam<Source>& each) { return each.provider().id() == one.source; });

    if (leader == search.sources.end())
        return talcite::Promise<Candidate>{[](auto, auto reject) {
            reject(std::make_exception_ptr(std::runtime_error{"There is no source for the candidate."}));
        }};

    const talcite::Seam<Source> first = *leader;

    return guarded<Card>([&first, &one, &search] { return first.provider().detail(one, search.tongue); })
        .then([search, one](Card card) -> talcite::Promise<Candidate> {
            struct Heard {
                std::mutex guard;
                std::vector<std::optional<Card>> got;
                std::vector<bool> adding;
            };

            const auto heard = std::make_shared<Heard>();

            heard->got.resize(search.sources.size());
            heard->adding.resize(search.sources.size());

            std::vector<talcite::Promise<void>> asked;

            for (std::size_t at = 0; at < search.sources.size(); ++at) {
                const talcite::Seam<Source>& each = search.sources[at];
                const std::string id{each.provider().id()};

                if (id == one.source) continue;

                const auto absorbed = std::find_if(one.also.begin(), one.also.end(),
                                                   [&id](const std::string& key) { return key.starts_with(id + ":"); });

                const auto kept = [heard, at](Card got) {
                    const std::lock_guard<std::mutex> held{heard->guard};

                    heard->got[at] = std::move(got);
                };

                if (absorbed != one.also.end()) {
                    Candidate theirs{one.card, id, absorbed->substr(id.size() + 1), {}, {}, {}, {}};

                    asked.push_back(guarded<Card>([&each, &theirs, &search] { return each.provider().detail(theirs, search.tongue); })
                                        .then(kept));
                } else if (each.provider().knows(card)) {
                    heard->adding[at] = true;

                    asked.push_back(guarded<Description>([&each, &card, &search] { return each.provider().added(card, search.tongue); })
                                        .then([kept](Description told) {
                                            Card made;

                                            made.description = std::move(told);

                                            kept(std::move(made));
                                        }));
                }
            }

            return talcite::Promise<void>::all_settled(std::move(asked)).then([heard, search, one, card = std::move(card)]() mutable {
                const std::lock_guard<std::mutex> held{heard->guard};

                Candidate made = one;

                made.card = std::move(card);

                for (std::size_t at = 0; at < heard->got.size(); ++at) {
                    if (!heard->got[at]) continue;

                    const Card before = made.card;

                    completed(made.card, *heard->got[at]);

                    if (heard->adding[at] && made.card != before) made.filled.emplace_back(search.sources[at].provider().id());
                }

                return made;
            });
        });
}

// Where the hint comes from: the leading source, those absorbed when merging, and those that
// completed the card, each once, in this order, with the address of the entry if the source knows
// it. A source outside the current list drops out, as there is nobody to ask for the address.
std::vector<Origin> origins(const Search& search, const Candidate& one) {
    std::vector<std::string> named{one.source};

    for (const std::string& key : one.also) named.push_back(key.substr(0, key.find(':')));

    for (const std::string& id : one.filled) named.push_back(id);

    std::vector<Origin> made;

    for (const std::string& id : named) {
        if (std::any_of(made.begin(), made.end(), [&id](const Origin& each) { return each.source == id; })) continue;

        for (const talcite::Seam<Source>& each : search.sources)
            if (each.provider().id() == id) made.push_back(Origin{id, each.provider().address(one.card)});
    }

    return made;
}

}
