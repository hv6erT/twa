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
#include "approvals.hpp"
#include "den.hpp"
#include "drafts.hpp"
#include "guarded.hpp"
#include "probes.hpp"
#include "serials.hpp"
#include "text.hpp"
#include "twa/match.hpp"
#include "twa/rewrite.hpp"

// Episodes from the source: a series that follows a candidate in the plan gets from that
// candidate's source its years (a closed range when the series has ended) and its episode titles,
// in the original language, because the names on disk are made from them, like a film's title.
// The plan is then computed again, so the window already shows the names from the source.
//
// Episodes numbered across the series (`Part::counted`) are placed in its seasons first, by the
// counts of the seasons (`renumbered`): the candidate may bring them from matching, otherwise they
// are asked of its source before the seasons' titles, since which seasons to ask about depends on
// them.
//
// The episode cache lives in .twa/episodes.json, under the source's series key (tmdb:1396): the
// years, the original language, the counts of the seasons and the lists of seasons with their
// titles. A season that lacks any of the episodes on disk asks the source again, since a running
// series gains episodes; the years of a running series are asked again after a week too. The
// cache is only a shortcut before the network: a missing file, a broken one or one of another
// version is an empty cache.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::int64_t version = 1;
constexpr std::int64_t week = 7 * 24 * 60 * 60;

constexpr std::string_view file = "episodes.json";

// The current time in seconds since the epoch.
std::int64_t now() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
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
    std::map<int, int> sizes;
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

    const stdfs::path where = den_of(root) / file;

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

        if (const Value* sizes = talcite::json::member(one.value, "sizes"); sizes != nullptr && sizes->object() != nullptr)
            for (const talcite::json::Member& each : *sizes->object())
                if (const std::optional<int> season = counted(each.name); season && each.value.integer() != nullptr && *each.value.integer() > 0)
                    show.sizes[*season] = static_cast<int>(*each.value.integer());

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

// Writes the episode cache through a `Rewrite` (open, write, seal); a failed or abandoned rewrite
// is dropped.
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

        if (!show.sizes.empty()) {
            Object sizes;

            for (const auto& [season, count] : show.sizes) sizes.push_back({std::to_string(season), Value{static_cast<std::int64_t>(count)}});

            entry.push_back({"sizes", Value{std::move(sizes)}});
        }

        entry.push_back({"seasons", Value{std::move(seasons)}});

        shows.push_back({name, Value{std::move(entry)}});
    }

    talcite::Bytes made = codec.encoded(Value{Object{{"version", Value{version}}, {"shows", Value{std::move(shows)}}}});

    made.push_back(std::byte{'\n'});

    const Rewrite one{den_of(root) / file, Rewrite::Way::automatic};

    return one.open()
        .then([one, made = std::move(made)] { return one.write(made); })
        .then([one] { return one.seal(); })
        .finally([one] { one.drop(); });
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

// The candidate's source (`source_named`), or null when the program does not have it.
Source* source_of(const Search& search, const Candidate& one) {
    const talcite::Seam<Source>* found = source_named(search, one.source, one.pointed);

    return found != nullptr ? &found->provider() : nullptr;
}

// One question to the source: about the series (no season), about the counts of its seasons
// (`sizes`), or about one season of the item's series.
struct Work {
    std::size_t placement = 0;
    std::optional<int> season;
    bool sizes = false;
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

// Whether the item holds episodes numbered across the series, which only the counts of the seasons
// place.
bool counted_across(const Placement& one) {
    return std::any_of(one.parts.begin(), one.parts.end(), [](const Part& part) { return part.counted.has_value(); });
}

// The questions about the counts of the seasons: for every series that follows a candidate from one
// of this run's sources, holds episodes numbered across the series, and neither the candidate nor
// the cache knows the counts.
std::vector<Work> sized_works(const Run& run) {
    std::vector<Work> made;

    for (std::size_t at = 0; at < run.plan.placements.size(); ++at) {
        const Placement& one = run.plan.placements[at];
        const Candidate* show = followed(one);

        if (show == nullptr || !show->seasons.empty() || !counted_across(one) || source_of(run.search, *show) == nullptr) continue;

        const auto known = run.memory.find(keyed(*show));

        if (known == run.memory.end() || known->second.sizes.empty()) made.push_back(Work{at, std::nullopt, true});
    }

    return made;
}

// The counts of the seasons go into the candidates the series follow, when the cache knows them and
// the candidate does not, and the episodes take their places by them (`renumbered`).
void placed_by_sizes(Run& run) {
    for (Placement& one : run.plan.placements) {
        if (followed(one) == nullptr) continue;

        Candidate& chosen = one.candidates[*one.chosen].candidate;

        if (const auto known = run.memory.find(keyed(chosen)); chosen.seasons.empty() && known != run.memory.end())
            chosen.seasons = known->second.sizes;

        renumbered(one, chosen.seasons);
    }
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

    if (work.sizes) {
        return from.seasons(show)
            .then([run, key](const std::map<int, int>& sizes) {
                if (sizes.empty()) return;

                run->memory[key].sizes = sizes;
                run->changed = true;
            })
            .recover([run, &from](const std::exception& why) { troubled(*run, from, why); });
    }

    if (!work.season) {
        return from.detail(show, tongue)
            .then([run, key](const Candidate& got) {
                const Card& card = got.card;
                Show& kept = run->memory[key];

                kept.asked = now();
                kept.years = card.identity.years;

                if (const std::string* language = card.description.get<std::string>(Trait::language))
                    kept.language = *language;

                run->changed = true;
            })
            .recover([run, &from](const std::exception& why) { troubled(*run, from, why); });
    }

    const int season = *work.season;
    const Candidate told = run->memory.contains(key) ? informed(show, run->memory[key]) : show;

    return from.episodes(told, season, tongue)
        .then([run, key, season, tongue](const Episodes& got) {
            Season made;

            made.tongue = tongue.language;

            for (const Card& card : got.cards) {
                const std::string* original = card.description.get<std::string>(Trait::original);

                made.episodes[*card.identity.number] =
                    Aired{card.identity.title, original != nullptr ? *original : std::string{}};
            }

            run->memory[key].seasons[season] = std::move(made);
            run->changed = true;
        })
        .recover([run, &from](const std::exception& why) { troubled(*run, from, why); });
}

// Asks the questions from `at` onwards, one at a time, counting progress in the tally, until the
// end or until the tally is halted; Abort cuts the question in flight short (`abortable`).
talcite::Promise<void> worked(const Held& run, std::size_t at) {
    if (at >= run->works.size() || run->tally->halted.load()) return talcite::ready();

    return run->tally->abortable(asked(run, run->works[at])).then([run, at] {
        if (run->tally->halted.load()) return talcite::ready();

        run->tally->done.fetch_add(1);

        return worked(run, at + 1);
    });
}

// Whether the item follows its approval as the ledger keeps it, not a choice made now: the person
// approved the series with its years, so they stand, and the source's years, which may differ from
// one answer to another, do not rename a series in order. The episode titles still come from the
// cache, since the approval holds none.
bool approving(const Placement& one) { return one.approval && one.approval->way == Approval::Way::follows && !one.confirmed; }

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
// and the source's queue keeps to its own limits anyway. First the counts of the seasons where
// episodes numbered across the series need them (`sized_works`), and the episodes take their places
// (`placed_by_sizes`); then the series and the seasons the episodes stand in. Progress and stopping
// go through `Tally`. Trouble with a source does not stop the run: it goes into `hitches`, and the
// series keeps what is known. At the end the titles and years go into the items (the years of a
// kept approval stay, `approving`), the plan is computed again, and the cache, if anything was
// added, goes to disk.
talcite::Promise<Plan> aired(Plan plan, Search search, codecs::Json codec, std::shared_ptr<Tally> tally) {
    auto run = std::make_shared<Run>();

    run->plan = std::move(plan);
    run->search = std::move(search);
    run->codec = std::move(codec);
    run->tally = tally ? std::move(tally) : std::make_shared<Tally>();

    return talcite::run(talcite::io(), [run]() {
               run->memory = recalled(run->plan.library.root, run->codec);
               // Offline (for the lens) only the cache is used, with no questions about episodes.
               if (!run->search.offline) run->works = sized_works(*run);
               run->tally->whole.fetch_add(run->works.size());
           })
        .then([run] { return worked(run, 0); })
        .then([run] {
            return talcite::run(talcite::io(), [run]() {
                placed_by_sizes(*run);

                run->works = run->search.offline || run->tally->halted.load() ? std::vector<Work>{} : planned_works(*run);
                run->tally->whole.fetch_add(run->works.size());
            });
        })
        .then([run] { return worked(run, 0); })
        .then([run] {
            return talcite::run(talcite::io(), [run]() -> bool {
                bool touched = false;

                for (Placement& one : run->plan.placements) {
                    const Candidate* show = followed(one);

                    if (show == nullptr) continue;

                    const auto known = run->memory.find(keyed(*show));

                    if (known == run->memory.end() && !counted_across(one)) continue;

                    Candidate& chosen = one.candidates[*one.chosen].candidate;

                    renumbered(one, chosen.seasons);

                    if (known != run->memory.end()) {
                        if (known->second.years.from && !approving(one)) chosen.card.identity.years = known->second.years;

                        titled(one, known->second);
                    }

                    one = redrawn(run->plan.library, std::move(one));
                    touched = true;
                }

                if (touched) settle(run->plan.library, run->plan);

                return run->changed;
            });
        })
        .then([run](bool changed) {
            if (!changed) return talcite::ready();

            const stdfs::path root = run->plan.library.root;

            std::error_code why;

            stdfs::create_directories(den_of(root), why);

            return kept(root, run->memory, run->codec).recover([](const std::exception&) {});
        })
        .then([run] { return std::move(run->plan); });
}

namespace {

// Whether an item holds an episode a drop's frame made (`Part::framed`).
bool frames(const Placement& one) {
    return std::any_of(one.parts.begin(), one.parts.end(), [](const Part& part) { return part.framed; });
}

// Whether the counts of the seasons leave out a framed episode of the item: a season they do not
// have, or a number past its count. Empty counts say nothing either way.
bool outside(const Placement& one, const std::map<int, int>& sizes) {
    return std::any_of(one.parts.begin(), one.parts.end(), [&sizes](const Part& part) {
        if (!part.framed) return false;

        const auto found = sizes.find(*part.identity.parent->number);

        return found == sizes.end() || part.identity.through.value_or(*part.identity.number) > found->second;
    });
}

// The counts of the seasons the cache knows of a series: the counts the source gave, and for a
// season without one the highest number in its list of episodes.
std::map<int, int> counted_in(const Show& show) {
    std::map<int, int> made = show.sizes;

    for (const auto& [number, season] : show.seasons)
        if (!made.contains(number) && !season.episodes.empty()) made[number] = season.episodes.rbegin()->first;

    return made;
}

// The series of a framed item as its source knows it: the candidate the item follows (the series'
// approval), and without one the series its tvshow.nfo names by ids, from the first source that
// knows series and finds them. A refusal is a hitch of the plan, and nothing comes of it.
talcite::Promise<std::optional<Candidate>> shown(Plan& plan, const Search& search, const Placement& one) {
    if (const Candidate* show = followed(one)) co_return *show;

    if (!one.recognition || one.recognition->ids.empty()) co_return std::nullopt;

    for (const talcite::Seam<Source>& each : search.sources) {
        Source& from = each.provider();

        if (!from.suits(Kind::series)) continue;

        try {
            for (Candidate& got : co_await guarded<std::vector<Candidate>>([&from, &one, &search] {
                     return from.identified(one.recognition->ids, search.tongue);
                 }))
                if (got.card.identity.kind == Kind::series) co_return std::move(got);
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception& why) {
            hindered(plan, std::string{from.name()}, why);
        }
    }

    co_return std::nullopt;
}

}

// The episodes a drop into a series folder framed that the series' source does not know, let go:
// the series follows its approval or the ids of its tvshow.nfo (`shown`), and the counts of its
// seasons, from the episode cache (`counted_in`), or from the source when the cache leaves a framed
// episode out, say which episodes it has. Each framed episode they leave out becomes an item of its
// own, recognized by its name alone as anything dropped in is (`alone`), with the item it would be
// under the series kept beside it (`Placement::otherwise`), so that the person may still put it
// there. Without the network, without the series' source, or without counts, nothing is let go:
// nothing then says the source lacks the episode. The cache keeps the counts it got.
talcite::Promise<Plan> unframed(Plan plan, Search search, codecs::Json codec) {
    if (search.offline || std::none_of(plan.placements.begin(), plan.placements.end(), [](const Placement& one) { return frames(one); }))
        co_return std::move(plan);

    const stdfs::path root = plan.library.root;

    Memory memory = co_await talcite::run(talcite::io(), [root, codec] { return recalled(root, codec); });

    struct Counted {
        std::map<int, int> sizes;
        Candidate show;
    };

    bool changed = false;
    std::map<std::size_t, Counted> counts;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        if (!frames(plan.placements[at])) continue;

        const std::optional<Candidate> show = co_await shown(plan, search, plan.placements[at]);

        if (!show) continue;

        const std::string key = keyed(*show);
        const auto known = memory.find(key);

        std::map<int, int> sizes = known != memory.end() ? counted_in(known->second) : std::map<int, int>{};

        if (outside(plan.placements[at], sizes))
            if (Source* from = source_of(search, *show)) {
                try {
                    std::map<int, int> got = co_await guarded<std::map<int, int>>([from, &show] { return from->seasons(*show); });

                    if (!got.empty()) {
                        memory[key].sizes = got;
                        sizes = std::move(got);
                        changed = true;
                    }
                } catch (const talcite::Cancelled&) {
                    throw;
                } catch (const std::exception& why) {
                    hindered(plan, std::string{from->name()}, why);
                }
            }

        counts.emplace(at, Counted{std::move(sizes), *show});
    }

    Plan made = co_await talcite::run(talcite::io(), [plan = std::move(plan), counts = std::move(counts), root, changed]() mutable {
        if (changed) {
            std::error_code why;

            stdfs::create_directories(den_of(root), why);
        }

        std::vector<Placement> loose;

        for (auto& [at, counted] : counts)
            for (Placement& single : released(plan.library, plan.placements[at], counted.sizes)) {
                // The episode follows the series, so that keeping it there is following that.
                if (!single.chosen) {
                    single.candidates = {Ranked{counted.show, 1.0, 1.0}};
                    single.chosen = 0;
                    single = redrawn(plan.library, std::move(single));
                }

                Placement own = alone(plan.library, single.from, {}, plan.readers);

                own.context = single.context;
                own.print = printed(single.from);
                own.otherwise = std::make_shared<const Placement>(std::move(single));

                loose.push_back(std::move(own));
            }

        if (loose.empty()) return std::move(plan);

        for (auto at = counts.rbegin(); at != counts.rend(); ++at)
            if (plan.placements[at->first].parts.empty())
                plan.placements.erase(plan.placements.begin() + static_cast<std::ptrdiff_t>(at->first));

        for (Placement& one : loose) plan.placements.push_back(std::move(one));

        settle(plan.library, plan);

        return std::move(plan);
    });

    if (changed) co_await kept(root, memory, codec).recover([](const std::exception&) {});

    co_return made;
}

}
