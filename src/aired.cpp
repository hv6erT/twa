#include "twa/plan.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "drafts.hpp"
#include "probes.hpp"
#include "twa/match.hpp"
#include "twa/rewrite.hpp"

// Episodes from the source: a series that follows a candidate in the plan gets from that
// candidate's source its years (a closed range when the series has ended) and its episode titles,
// in the original language, because the names on disk are made from them, like a film's title.
// The plan is then computed again, so the window already shows the names from the source.
//
// The episode cache lives in .twa/episodes.json, under the source's series key (tmdb:1396): the
// years, the original language and the lists of seasons with their titles. A season that lacks
// any of the episodes on disk asks the source again, since a running series gains episodes; the
// years of a running series are asked again after a week too. The cache is only a shortcut before
// the network: a missing file, a broken one or one of another version is an empty cache.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::int64_t version = 1;
constexpr std::int64_t week = 7 * 24 * 60 * 60;

constexpr std::string_view den = ".twa";
constexpr std::string_view file = "episodes.json";

// The current time in seconds since the epoch.
std::int64_t now() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// An already resolved promise.
talcite::Promise<void> done() {
    return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
}

struct Aired {
    std::string title;
    std::string original;
};

struct Season {
    std::string tongue;
    std::map<int, Aired> episodes;
};

struct Show {
    std::int64_t asked = 0;
    Years years;
    std::string language;
    std::map<int, Season> seasons;
};

using Memory = std::map<std::string, Show>;

// The integer member `name` of a JSON object, or nothing.
std::optional<std::int64_t> number_of(const Value& one, std::string_view name) {
    const Value* got = talcite::json::member(one, name);

    if (got == nullptr || got->integer() == nullptr) return std::nullopt;

    return *got->integer();
}

// The string member `name` of a JSON object, or an empty string.
std::string text_of(const Value& one, std::string_view name) {
    const Value* got = talcite::json::member(one, name);

    return got != nullptr && got->string() != nullptr ? *got->string() : std::string{};
}

// The episode cache of the library at `root`; empty when the file is missing, broken or of another
// version. A season whose number is not a number is skipped.
Memory recalled(const stdfs::path& root, const codecs::Json& codec) {
    Memory made;

    std::error_code why;

    const stdfs::path where = root / den / file;

    if (!stdfs::is_regular_file(where, why)) return made;

    Value all;

    try {
        all = codec.decoded(slurped(where));
    } catch (const std::exception&) {
        return made;
    }

    if (number_of(all, "version") != version) return made;

    const Value* shows = talcite::json::member(all, "shows");

    if (shows == nullptr || shows->object() == nullptr) return made;

    for (const talcite::json::Member& one : *shows->object()) {
        Show show;

        show.asked = number_of(one.value, "asked").value_or(0);
        show.language = text_of(one.value, "language");

        if (const std::optional<std::int64_t> from = number_of(one.value, "from")) show.years.from = static_cast<int>(*from);
        if (const std::optional<std::int64_t> to = number_of(one.value, "to")) show.years.to = static_cast<int>(*to);

        if (const Value* seasons = talcite::json::member(one.value, "seasons"); seasons != nullptr && seasons->object() != nullptr)
            for (const talcite::json::Member& each : *seasons->object()) {
                Season season;

                season.tongue = text_of(each.value, "tongue");

                if (const Value* listed = talcite::json::member(each.value, "episodes"); listed != nullptr && listed->array() != nullptr)
                    for (const Value& episode : *listed->array())
                        if (const std::optional<std::int64_t> number = number_of(episode, "number"))
                            season.episodes[static_cast<int>(*number)] = Aired{text_of(episode, "title"), text_of(episode, "original")};

                try {
                    show.seasons[std::stoi(each.name)] = std::move(season);
                } catch (const std::exception&) {
                }
            }

        made.emplace(one.name, std::move(show));
    }

    return made;
}

// Writes the episode cache through a `Rewrite` (open, write, seal); on failure the rewrite is
// dropped.
talcite::Promise<void> kept(const stdfs::path& root, const Memory& memory, const codecs::Json& codec) {
    Object shows;

    for (const auto& [name, show] : memory) {
        Object seasons;

        for (const auto& [number, season] : show.seasons) {
            Array episodes;

            for (const auto& [count, one] : season.episodes)
                episodes.push_back(Value{Object{{"number", Value{static_cast<std::int64_t>(count)}},
                                                {"title", Value{one.title}},
                                                {"original", Value{one.original}}}});

            seasons.push_back({std::to_string(number), Value{Object{{"tongue", Value{season.tongue}}, {"episodes", Value{std::move(episodes)}}}}});
        }

        Object entry{{"asked", Value{show.asked}}, {"language", Value{show.language}}};

        if (show.years.from) entry.push_back({"from", Value{static_cast<std::int64_t>(*show.years.from)}});
        if (show.years.to) entry.push_back({"to", Value{static_cast<std::int64_t>(*show.years.to)}});

        entry.push_back({"seasons", Value{std::move(seasons)}});

        shows.push_back({name, Value{std::move(entry)}});
    }

    talcite::Bytes made = codec.encoded(Value{Object{{"version", Value{version}}, {"shows", Value{std::move(shows)}}}});

    made.push_back(std::byte{'\n'});

    const Rewrite one{root / den / file, Rewrite::Way::automatic};

    return one.open()
        .then([one, made = std::move(made)] { return one.write(made); })
        .then([one] { return one.seal(); })
        .fail([one](const std::exception&) { one.drop(); });
}

// The cache key of a candidate's series: the source and the id, as in tmdb:1396.
std::string keyed(const Candidate& one) { return one.source + ":" + one.id; }

// The candidate a series item follows, or null when the item follows none or is not a series. The
// candidate number is always within the list: `chosen` and matching make sure of that.
const Candidate* followed(const Placement& one) {
    if (!one.chosen) return nullptr;

    const Candidate& made = one.candidates[*one.chosen].candidate;

    return made.card.identity.kind == Kind::series ? &made : nullptr;
}

// The candidate's source among the sources of this run, or null when it is not one of them.
Source* source_of(const Search& search, const Candidate& one) {
    for (const talcite::Seam<Source>& each : search.sources)
        if (each.provider().id() == one.source) return &each.provider();

    return nullptr;
}

// One question to the source: about the series (no season) or about one season of the item's series.
struct Work {
    std::size_t placement = 0;
    std::optional<int> season;
};

struct Run {
    Plan plan;
    Search search;
    codecs::Json codec;
    std::shared_ptr<Tally> tally;

    Memory memory;
    bool changed = false;
    std::vector<Work> works;
};

using Held = std::shared_ptr<Run>;

// Records a source's trouble, once per pair of source and reason, as in matching.
void troubled(Run& run, const Source& from, const std::exception& why) { hindered(run.plan, std::string{from.name()}, why); }

// Whether the cached season is enough: the same language, and every episode of the item from that
// season is in it.
bool remembered(const Show& show, int season, const Placement& one, const std::string& tongue) {
    const auto found = show.seasons.find(season);

    if (found == show.seasons.end() || found->second.tongue != tongue) return false;

    for (const Part& part : one.parts)
        if (*part.identity.parent->number == season && !found->second.episodes.contains(*part.identity.number)) return false;

    return true;
}

// The work of a run: for every series that follows a candidate from one of this run's sources, a
// question about the series when the cache does not know it or a running series was asked more
// than a week ago, and a question about every season the cache is not enough for.
std::vector<Work> planned_works(const Run& run) {
    std::vector<Work> made;

    for (std::size_t at = 0; at < run.plan.placements.size(); ++at) {
        const Placement& one = run.plan.placements[at];
        const Candidate* show = followed(one);

        if (show == nullptr || source_of(run.search, *show) == nullptr) continue;

        const auto known = run.memory.find(keyed(*show));

        if (known == run.memory.end() || (!known->second.years.to && now() - known->second.asked > week))
            made.push_back(Work{at, std::nullopt});

        std::set<int> seasons;

        for (const Part& part : one.parts) seasons.insert(*part.identity.parent->number);

        for (const int season : seasons)
            if (known == run.memory.end() || !remembered(known->second, season, one, run.search.tongue.language))
                made.push_back(Work{at, season});
    }

    return made;
}

// The candidate with what the cache knows about the series: a season is asked for with the original
// language.
Candidate informed(Candidate one, const Show& show) {
    if (!show.language.empty()) one.card.description.set(Trait::language, show.language);

    return one;
}

talcite::Promise<void> worked(const Held& run, std::size_t at);

// Asks the source one question and stores the answer in the cache. A failure is recorded as a
// hitch and does not stop the run.
talcite::Promise<void> asked(const Held& run, const Work& work) {
    const Candidate show = *followed(run->plan.placements[work.placement]);
    Source& from = *source_of(run->search, show);
    const std::string key = keyed(show);
    const Tongue tongue = run->search.tongue;

    if (!work.season) {
        talcite::Promise<void> tried = from.detail(show, tongue)
                                           .then([run, key](const Card& card) {
                                               Show& kept = run->memory[key];

                                               kept.asked = now();
                                               kept.years = card.identity.years;

                                               if (const std::string* language = card.description.get<std::string>(Trait::language))
                                                   kept.language = *language;

                                               run->changed = true;
                                           })
                                           .fail([run, &from](const std::exception& why) { troubled(*run, from, why); });

        return talcite::Promise<void>::all_settled(std::move(tried));
    }

    const int season = *work.season;
    const Candidate told = run->memory.contains(key) ? informed(show, run->memory[key]) : show;

    talcite::Promise<void> tried = from.episodes(told, season, tongue)
                                       .then([run, key, season, tongue](const std::vector<Card>& cards) {
                                           Season made;

                                           made.tongue = tongue.language;

                                           for (const Card& card : cards) {
                                               const std::string* original = card.description.get<std::string>(Trait::original);

                                               made.episodes[*card.identity.number] =
                                                   Aired{card.identity.title, original != nullptr ? *original : std::string{}};
                                           }

                                           run->memory[key].seasons[season] = std::move(made);
                                           run->changed = true;
                                       })
                                       .fail([run, &from](const std::exception& why) { troubled(*run, from, why); });

    return talcite::Promise<void>::all_settled(std::move(tried));
}

// Asks the questions from `at` onwards, one at a time, counting progress in the tally, until the
// end or until the tally is halted.
talcite::Promise<void> worked(const Held& run, std::size_t at) {
    if (at >= run->works.size() || run->tally->halted.load()) return done();

    return asked(run, run->works[at]).then([run, at] {
        run->tally->done.fetch_add(1);

        return worked(run, at + 1);
    });
}

// Episode titles from the cache: the original one, or without it the one in the language; an empty
// title keeps the title from disk. A file with several episodes takes the title of the first.
void titled(Placement& one, const Show& show) {
    for (Part& part : one.parts) {
        const auto season = show.seasons.find(*part.identity.parent->number);

        if (season == show.seasons.end()) continue;

        const auto episode = season->second.episodes.find(*part.identity.number);

        if (episode == season->second.episodes.end()) continue;

        const std::string& title = episode->second.original.empty() ? episode->second.title : episode->second.original;

        if (!title.empty()) part.identity.title = title;
    }
}

}

// Episodes and years of the series that follow a candidate, on the pool: from the cache, and
// without it from the candidate's source, one question at a time, because a plan holds few series
// and the source's queue keeps to its own limits anyway. Progress and stopping go through `Tally`.
// Trouble with a source does not stop the run: it goes into `hitches`, and the series keeps what is
// known. At the end the titles and years go into the items, the plan is computed again, and the
// cache, if anything was added, goes to disk.
talcite::Promise<Plan> aired(Plan plan, Search search, codecs::Json codec, std::shared_ptr<Tally> tally) {
    auto run = std::make_shared<Run>();

    run->plan = std::move(plan);
    run->search = std::move(search);
    run->codec = std::move(codec);
    run->tally = tally ? std::move(tally) : std::make_shared<Tally>();

    return talcite::Promise<void>{[run](auto resolve, auto) {
               run->memory = recalled(run->plan.library.root, run->codec);
               // Offline (for the lens) only the cache is used, with no questions about episodes.
               if (!run->search.offline) run->works = planned_works(*run);
               run->tally->whole.fetch_add(run->works.size());

               resolve();
           }}
        .then([run] { return worked(run, 0); })
        .then([run] {
            return talcite::Promise<bool>{[run](auto resolve, auto) {
                bool touched = false;

                for (Placement& one : run->plan.placements) {
                    const Candidate* show = followed(one);

                    if (show == nullptr) continue;

                    const auto known = run->memory.find(keyed(*show));

                    if (known == run->memory.end()) continue;

                    Candidate& chosen = one.candidates[*one.chosen].candidate;

                    if (known->second.years.from) chosen.card.identity.years = known->second.years;

                    titled(one, known->second);

                    one = redrawn(run->plan.library, std::move(one));
                    touched = true;
                }

                if (touched) settle(run->plan.library, run->plan);

                resolve(run->changed);
            }};
        })
        .then([run](bool changed) {
            if (!changed) return done();

            const stdfs::path root = run->plan.library.root;

            std::error_code why;

            stdfs::create_directories(root / den, why);

            return talcite::Promise<void>::all_settled(kept(root, run->memory, run->codec));
        })
        .then([run] { return std::move(run->plan); });
}

}
