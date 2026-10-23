#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/random.hpp"

#include "den.hpp"
#include "drafts.hpp"
#include "pictures.hpp"
#include "serials.hpp"
#include "sourced.hpp"
#include "text.hpp"

// Before execution: descriptions and posters. The plan window has shown the user what will happen;
// after "Carry out", items with an NFO step get the candidate's details (`detailed`), a series also
// those of its episodes, and items marked for a poster get the poster (a series also the posters
// of its seasons), checked and put in .twa/incoming, from where a `Moved` step will carry it into
// the library. An item in order that lacks something (`Placement::lacking`) has
// no candidate of the search: it is known by its approval or by the ids of its NFO, and the
// candidate comes from them (`identified`), without matching it again; its details also bring the
// poster's address as the source has it now, which an approval does not keep. The ids of a work
// whose details came go into `Placement::sourced`, for the memory of what the sources said. Details
// that did not come stop nothing: the NFO is then made from the candidate's card from the search. A
// poster that did not come or failed the check simply does not arrive; the item keeps `pictured`,
// so that the caller can say so. An item that already has its posters loses `pictured`: there is
// nothing to add. Nothing goes into the library here: `incoming` lies in .twa.
//
// A pump as in matching: at most `lanes` items at a time, progress and halting through `Tally`.
// Halting finishes after the items in flight; the rest goes to execution without details and
// posters.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

constexpr std::size_t lanes = 4;

// Leftovers in `incoming` older than a day: posters from an execution that did not finish.
constexpr std::chrono::hours stale{24};

// The bytes in lowercase hexadecimal, two digits per byte.
std::string hex(const talcite::Bytes& got) {
    static constexpr std::string_view digits = "0123456789abcdef";

    std::string made;

    for (const std::byte one : got) {
        const auto value = static_cast<unsigned>(one);

        made += digits[value >> 4U];
        made += digits[value & 0x0FU];
    }

    return made;
}

struct Readying {
    Plan plan;
    Search search;
    talcite::Seam<talcite::ImageProvider> images;
    std::shared_ptr<Tally> tally;

    std::vector<std::size_t> wanted;
    std::atomic<std::size_t> next{0};
};

using Held = std::shared_ptr<Readying>;
using Weak = std::weak_ptr<Readying>;

// The chosen candidate of the item, or null when none is chosen.
const Candidate* candidate_of(const Placement& one) {
    if (!one.chosen || *one.chosen >= one.candidates.size()) return nullptr;

    return &one.candidates[*one.chosen].candidate;
}

// Whether the item has an NFO step: the only `Wrote` the plan makes.
bool noting(const Placement& one) {
    return std::any_of(one.steps.begin(), one.steps.end(), [](const Step& step) { return std::holds_alternative<Wrote>(step); });
}

// Whether a certain item needs anything before execution: details for its NFO, or a poster that a
// source can give (for a series also its seasons' posters). An item to fill in may have no
// candidate yet, only the ids it is known by.
bool needs(const Placement& one, const Search& search) {
    if (one.standing != Standing::certain) return false;

    const Candidate* candidate = candidate_of(one);

    if (candidate == nullptr) return one.lacking && one.recognition && ((noting(one) && !one.described) || one.pictured);

    return (noting(one) && !one.described) || (one.pictured && (picturable(search, *candidate) || one.lacking || episodic(one)));
}

// The candidate of an item to fill in that follows none: the work its recognition knows, by the
// ids of its NFO (`identified`). Without one the item goes on without details and poster.
talcite::Promise<void> resolving(const Held& ready, std::size_t at) {
    const Placement& one = ready->plan.placements[at];

    if (candidate_of(one) != nullptr || !one.lacking || !one.recognition) return talcite::ready();

    const Weak weak = ready;

    return identified(ready->search, one.recognition->identity, one.recognition->ids)
        .then([weak, at](std::optional<Candidate> got) {
            const Held held = weak.lock();

            if (!held || !got) return;

            Placement& mine = held->plan.placements[at];

            mine.candidates = {Ranked{std::move(*got), 1.0, 1.0}};
            mine.chosen = 0;
        })
        .recover([](const std::exception&) {});
}

// Whether the item already has a picture: in its folder (poster.*, or for an album cover.* or
// folder.*, as the shelf scan reads them), or as a companion file that travels with the video
// (...-poster.*).
bool postered(const std::vector<talcite::fs::Entry>& inside, const Placement& one) {
    const Candidate* candidate = candidate_of(one);
    const Kind kind = candidate != nullptr ? candidate->card.identity.kind : Kind::movie;

    const auto called = [kind](const stdfs::path& name) { return poster_named(name, kind); };

    for (const talcite::fs::Entry& each : inside)
        if (each.kind == talcite::fs::Kind::file && called(each.where.filename())) return true;

    for (const Step& step : one.steps)
        if (const auto* moved = std::get_if<Moved>(&step); moved != nullptr && called(moved->to.filename())) return true;

    return false;
}

// The candidate's source in this preparation (`source_named`), or nothing: the candidate may have
// come from the match cache. The seam is returned by copy, because the requests run in the pool
// and must not hang on a preparation that has already ended.
std::optional<talcite::Seam<Source>> source_of(const Search& search, const Candidate& one) {
    if (const talcite::Seam<Source>* found = source_named(search, one.source, one.pointed)) return *found;

    return std::nullopt;
}

// The seasons of a series item whose episodes the source is to be asked for: for an item to fill
// in, those its NFO files and posters to fill in belong to (`Fill::season`, `Poster::season`);
// otherwise every season of its episodes, when it writes NFO files or gets posters. A season whose
// episodes the source has told already (`Part::told`, by a check of the sources) is not asked
// again.
std::set<int> seasons_wanted(const Placement& one) {
    std::set<int> made;

    if (one.lacking) {
        for (const Fill& each : one.lacking->nfos)
            if (each.season) made.insert(*each.season);

        for (const Poster& each : one.lacking->posters)
            if (each.season) made.insert(*each.season);
    } else if (noting(one) || one.pictured) {
        for (const Part& part : one.parts) made.insert(*part.identity.parent->number);
    }

    std::erase_if(made, [&one](int season) {
        return std::all_of(one.parts.begin(), one.parts.end(),
                           [season](const Part& part) { return *part.identity.parent->number != season || part.told; });
    });

    return made;
}

// The episode details of a series, season by season (`seasons_wanted`): one request per season
// gives the cards of all its episodes, and each episode of the item takes its own (a file with
// several episodes takes a card for each), and the address of the season's poster, which the
// candidate keeps (`Candidate::season_posters`). The candidate goes to the source with the series
// card from the details, because that card knows the original language the titles come from. A
// season that did not come leaves its episodes without details; their NFO is made from the identity
// alone.
talcite::Promise<void> chaptered(const Held& ready, std::size_t at) {
    const Placement& one = ready->plan.placements[at];
    const Candidate* candidate = candidate_of(one);
    const std::optional<talcite::Seam<Source>> source =
        candidate != nullptr && episodic(one) ? source_of(ready->search, *candidate) : std::nullopt;

    if (!source) return talcite::ready();

    Candidate told = *candidate;

    if (one.described) told.card = *one.described;

    const Weak weak = ready;
    const Tongue tongue = ready->search.tongue;

    talcite::Promise<void> made = talcite::ready();

    for (const int season : seasons_wanted(one))
        made = std::move(made).then([weak, at, source = *source, told, season, tongue] {
            return source.provider()
                .episodes(told, season, tongue)
                .then([weak, at, season](Episodes got) {
                    const Held held = weak.lock();

                    if (!held) return;

                    Placement& mine = held->plan.placements[at];

                    for (Part& part : mine.parts) {
                        if (*part.identity.parent->number != season) continue;

                        const int first = *part.identity.number;
                        const int last = part.identity.through.value_or(first);

                        part.described.clear();

                        for (int number = first; number <= last; ++number)
                            for (const Card& card : got.cards)
                                if (card.identity.number == number) part.described.push_back(card);

                        part.told = true;
                    }

                    if (!got.poster.empty()) mine.candidates[*mine.chosen].candidate.season_posters[season] = got.poster;
                })
                .recover([](const std::exception&) {});
        });

    return made;
}

// The details for the NFO, and for an item to fill in that wants a poster its candidate has no
// address for, the details that bring the address; a failure leaves the item without them. The
// details that came mark the work as asked (`sourced`). A series then gets its episode details and
// the addresses of its seasons' posters (`chaptered`), also when it only gets posters; a film has
// no parts, so there are no season requests.
talcite::Promise<void> detailing(const Held& ready, std::size_t at) {
    Placement& one = ready->plan.placements[at];
    const Candidate* candidate = candidate_of(one);

    if (candidate == nullptr) return talcite::ready();

    const bool addressing = one.pictured && one.lacking && candidate->poster.empty();
    const bool seasoning = episodic(one) && !seasons_wanted(one).empty();

    if (!noting(one) && !addressing && !seasoning) return talcite::ready();

    const Weak weak = ready;

    talcite::Promise<void> show = talcite::ready();

    if (!one.described || addressing)
        show = detailed(ready->search, *candidate)
                   .then([weak, at](Candidate got) {
                       const Held held = weak.lock();

                       if (!held) return;

                       Placement& mine = held->plan.placements[at];
                       Candidate& followed = mine.candidates[*mine.chosen].candidate;

                       if (!got.poster.empty()) {
                           followed.poster = got.poster;
                           followed.pictured = got.pictured;
                       }

                       mine.described = std::move(got.card);
                       mine.sourced = keys_of(mine);
                   })
                   .recover([](const std::exception&) {});

    return std::move(show).then([weak, at] {
        const Held held = weak.lock();

        return held ? chaptered(held, at) : talcite::ready();
    });
}

// One poster to put: where it goes (a path without its extension under the root), for which
// season (none for the item's own), the candidate whose address it comes from, and the poster twa
// put before that it takes the place of (`Poster::superseded`).
struct Wanted {
    stdfs::path at;
    std::optional<int> season;
    Candidate from;
    std::optional<stdfs::path> superseded{};
};

// The candidate of a season's poster: the series' candidate with the season's address in place of
// its own (`Candidate::season_posters`), so that only the source that told it downloads it; nothing
// when the source gave no address for the season, or is not here to ask.
std::optional<Candidate> season_candidate(const Search& search, const Candidate& show, int season) {
    const auto found = show.season_posters.find(season);

    if (found == show.season_posters.end() || found->second.empty() || !source_of(search, show)) return std::nullopt;

    Candidate made = show;

    made.poster = found->second;
    made.pictured.clear();

    return made;
}

// Whether a picture will stand at the stem once the item's steps are done: one a step brings there,
// or one that stands now where the steps take it from (`before_steps`). The disk is read directly,
// so this runs on the pool.
bool pictured_after(const Library& on, const Placement& one, const stdfs::path& stem) {
    for (const Step& step : one.steps)
        if (const auto* moved = std::get_if<Moved>(&step); moved != nullptr && moved->to.parent_path() / moved->to.stem() == stem)
            if (media(moved->to) == Media::image) return true;

    return !pictured_at(on.root / before_steps(one.steps, stem)).empty();
}

// The posters an item gets. An item to fill in gets those it lacks (`Lacking::posters`), each in
// its place, taking the place of the one it supersedes. Any other gets its own poster in the folder
// it goes to, unless one is there already (`postered`), and a series the poster of each season the
// source has one for, where none will stand (`pictured_after`). Runs on the pool.
std::vector<Wanted> wanted_of(const Search& search, const Library& on, const Placement& one, const std::vector<talcite::fs::Entry>& inside) {
    const Candidate* candidate = candidate_of(one);

    std::vector<Wanted> made;

    if (candidate == nullptr) return made;

    if (one.lacking) {
        for (const Poster& each : one.lacking->posters)
            if (!each.season) {
                if (picturable(search, *candidate)) made.push_back(Wanted{each.at, std::nullopt, *candidate, each.superseded});
            } else if (std::optional<Candidate> from = season_candidate(search, *candidate, *each.season)) {
                made.push_back(Wanted{each.at, each.season, std::move(*from), each.superseded});
            }

        return made;
    }

    const Kind kind = candidate->card.identity.kind;

    if (picturable(search, *candidate) && !postered(inside, one))
        made.push_back(Wanted{one.to / talcite::fs::from_string(std::string{pictured_as(kind)}), std::nullopt, *candidate});

    if (kind == Kind::series)
        for (const auto& [season, stem] : season_posters_of(on, one))
            if (std::optional<Candidate> from = season_candidate(search, *candidate, season); from && !pictured_after(on, one, stem))
                made.push_back(Wanted{stem, season, std::move(*from)});

    return made;
}

// One poster: the download, the check, the write to `incoming`, and the step into the library, with
// the step that takes the poster it supersedes to the trash first, only now that the new one is
// here; the item remembers where it put which (`Placement::posted`). A poster that does not come or
// fails the check simply does not arrive.
talcite::Promise<void> posting(const Held& ready, std::size_t at, Wanted one) {
    const Weak weak = ready;
    const stdfs::path root = ready->plan.library.root;

    return posted(ready->search, one.from)
        .then([weak, at, root, one](talcite::Bytes got) -> talcite::Promise<void> {
            const Held held = weak.lock();

            if (!held || got.empty()) return talcite::ready();

            const std::string ending = proven(got, held->images);
            const stdfs::path name = incoming() / talcite::fs::from_string(hex(talcite::random(6)) + ending);

            return talcite::fs::make_folder(root / incoming())
                .then([root, name, got] { return talcite::fs::write(root / name, got, talcite::fs::Conflict::fail); })
                .then([weak, at, name, ending, one] {
                    const Held again = weak.lock();

                    if (!again) return;

                    Placement& mine = again->plan.placements[at];

                    if (one.superseded) mine.steps.push_back(Trashed{*one.superseded});

                    stdfs::path to = one.at;

                    to += talcite::fs::from_string(ending);

                    mine.steps.push_back(Moved{name, to});
                    mine.posted.push_back(Posted{to, one.season, one.from.poster});
                });
        })
        .recover([](const std::exception&) {});
}

// The posters of an item, one after another (`wanted_of`, `posting`). An item that turns out to
// want none loses `pictured`: there is nothing to add. A loose item is not a folder: then there is
// no listing and only the companion files count.
talcite::Promise<void> picturing(const Held& ready, std::size_t at) {
    const Placement& one = ready->plan.placements[at];

    if (!one.pictured || candidate_of(one) == nullptr) return talcite::ready();

    const Weak weak = ready;
    const stdfs::path root = ready->plan.library.root;

    // A series starts at the series folder when that stands in the library, so its poster is here,
    // in the item's listing. A dropped item starts outside the library, and what already stands
    // there stands at its place: a series a drop adds episodes to has its poster in its folder.
    const auto inside = std::make_shared<std::vector<talcite::fs::Entry>>();
    const stdfs::path listed = one.from.is_absolute() ? root / one.to : root / one.from;

    return talcite::fs::list(listed)
        .then([inside](std::vector<talcite::fs::Entry> got) { *inside = std::move(got); })
        .recover([](const std::exception&) {})
        .then([weak, at, inside]() -> talcite::Promise<std::vector<Wanted>> {
            const Held held = weak.lock();

            if (!held) return talcite::ready(std::vector<Wanted>{});

            return talcite::run(talcite::io(), [search = held->search, on = held->plan.library, one = held->plan.placements[at], inside] {
                return wanted_of(search, on, one, *inside);
            });
        })
        .then([weak, at](std::vector<Wanted> wanted) -> talcite::Promise<void> {
            const Held held = weak.lock();

            if (!held) return talcite::ready();

            if (wanted.empty()) {
                held->plan.placements[at].pictured = false;

                return talcite::ready();
            }

            talcite::Promise<void> made = talcite::ready();

            for (Wanted& each : wanted)
                made = std::move(made).then([weak, at, each = std::move(each)] {
                    const Held again = weak.lock();

                    return again ? posting(again, at, each) : talcite::ready();
                });

            return made;
        })
        .recover([](const std::exception&) {});
}

// The work for the next wanted item (its candidate when it has none, details, then the poster, then
// one more done in the tally), or nothing when halted or when all items are taken.
std::optional<talcite::Promise<void>> next(const Held& ready) {
    if (ready->tally->halted.load()) return std::nullopt;

    const std::size_t slot = ready->next.fetch_add(1);

    if (slot >= ready->wanted.size()) return std::nullopt;

    const std::size_t at = ready->wanted[slot];
    const Weak weak = ready;
    const std::shared_ptr<Tally> tally = ready->tally;

    return resolving(ready, at)
        .then([weak, at] {
            const Held held = weak.lock();

            return held ? detailing(held, at) : talcite::ready();
        })
        .then([weak, at] {
            const Held held = weak.lock();

            return held ? picturing(held, at) : talcite::ready();
        })
        .then([tally] { tally->done.fetch_add(1); });
}

// Runs items one after another in one lane, until halted or until all items are taken; Abort cuts
// the item in flight short (`abortable`).
talcite::Promise<void> pumped(Held ready) {
    while (std::optional<talcite::Promise<void>> unit = next(ready)) co_await ready->tally->abortable(std::move(*unit));
}

// Sweeps away the leftovers of an execution that did not finish. What cannot be removed stays until
// the next time.
talcite::Promise<void> swept(const stdfs::path& root) {
    const stdfs::path where = root / incoming();

    return talcite::fs::list(where)
        .then([](std::vector<talcite::fs::Entry> got) {
            const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());

            talcite::Promise<void> made = talcite::ready();

            for (const talcite::fs::Entry& one : got)
                if (one.kind == talcite::fs::Kind::file && now - one.modified > stale)
                    made = std::move(made).then([gone = one.where] {
                        return talcite::fs::erase(gone).recover([](const std::exception&) {});
                    });

            return made;
        });
}

}

// Prepares a plan for execution: details and posters for the items that need them, at most `lanes`
// at a time, after sweeping stale leftovers out of `incoming`. An error in a lane rejects the
// preparation with its text.
talcite::Promise<Plan> readied(Plan plan, Search search, talcite::Seam<talcite::ImageProvider> images,
                               std::shared_ptr<Tally> tally) {
    auto ready = std::make_shared<Readying>();

    ready->plan = std::move(plan);
    ready->search = std::move(search);
    ready->images = std::move(images);
    ready->tally = tally ? std::move(tally) : std::make_shared<Tally>();

    for (std::size_t at = 0; at < ready->plan.placements.size(); ++at)
        if (needs(ready->plan.placements[at], ready->search)) ready->wanted.push_back(at);

    ready->tally->done.store(0);
    ready->tally->whole.store(ready->wanted.size());

    co_await swept(ready->plan.library.root).recover([](const std::exception&) {});

    std::vector<talcite::Promise<void>> pumps;

    for (std::size_t lane = 0; lane < lanes; ++lane) pumps.push_back(pumped(ready));

    try {
        co_await talcite::all(std::move(pumps));
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception& why) {
        throw talcite::Rejected{why.what()};
    }

    co_return std::move(ready->plan);
}

}
