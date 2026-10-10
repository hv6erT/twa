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
#include "pictures.hpp"
#include "serials.hpp"
#include "text.hpp"

// Before execution: descriptions and posters. The plan dialog has shown the user what will happen;
// after "Carry out", items with an NFO step get the candidate's details (`detailed`), and items
// marked for a poster get the poster, checked and put in .twa/incoming, from where a `Moved` step
// will carry it into the library. Details that did not come stop nothing: the NFO is then made from
// the candidate's card from the search. A poster that did not come or failed the check simply does
// not arrive; the item keeps `pictured`, so that the caller can say so. An item that already has a
// poster loses `pictured`: there is nothing to add. Nothing goes into the library here: `incoming`
// lies in .twa.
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

// A promise that is already resolved.
talcite::Promise<void> done() {
    return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
}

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
    std::atomic<std::size_t> running{0};

    std::vector<std::optional<talcite::Promise<void>>> flights;

    talcite::Promise<Plan>::Resolve resolve;
    std::optional<talcite::Reject> reject;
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

// Whether a certain item with a chosen candidate needs anything before execution: details for its
// NFO, or a poster that a source can give.
bool needs(const Placement& one, const Search& search) {
    const Candidate* candidate = candidate_of(one);

    if (candidate == nullptr || one.standing != Standing::certain) return false;

    return (noting(one) && !one.described) || (one.pictured && picturable(search, *candidate));
}

// Whether the item already has a picture: in its folder (poster.*, or for an album cover.* or
// folder.*, as the shelf scan reads them), or as a companion file that travels with the video
// (...-poster.*).
bool postered(const std::vector<talcite::fs::Entry>& inside, const Placement& one) {
    const Candidate* candidate = candidate_of(one);
    const bool album = candidate != nullptr && candidate->card.identity.kind == Kind::album;

    const auto called = [album](const stdfs::path& name) {
        const std::string stem = lowered(talcite::fs::to_string(name.stem()));

        if (media(name) != Media::image) return false;

        return album ? stem == "cover" || stem == "folder" : stem == "poster" || stem.ends_with("-poster");
    };

    for (const talcite::fs::Entry& each : inside)
        if (each.kind == talcite::fs::Kind::file && called(each.where.filename())) return true;

    for (const Step& step : one.steps)
        if (const auto* moved = std::get_if<Moved>(&step); moved != nullptr && called(moved->to.filename())) return true;

    return false;
}

// The candidate's source in this preparation, or nothing: the candidate may have come from the
// match cache. The seam is returned by copy, because the requests run in the pool and must not
// hang on a preparation that has already ended.
std::optional<talcite::Seam<Source>> source_of(const Search& search, const Candidate& one) {
    for (const talcite::Seam<Source>& each : search.sources)
        if (each.provider().id() == one.source) return each;

    return std::nullopt;
}

// The episode details of a series, season by season: one request per season gives the cards of
// all its episodes, and each episode of the item takes its own (a file with several episodes takes
// a card for each). The candidate goes to the source with the series card from the details,
// because that card knows the original language the titles come from. A season that did not come
// leaves its episodes without details; their NFO is made from the identity alone.
talcite::Promise<void> chaptered(const Held& ready, std::size_t at) {
    const Placement& one = ready->plan.placements[at];
    const Candidate* candidate = candidate_of(one);
    const std::optional<talcite::Seam<Source>> source =
        candidate != nullptr && episodic(one) ? source_of(ready->search, *candidate) : std::nullopt;

    if (!source) return done();

    Candidate told = *candidate;

    if (one.described) told.card = *one.described;

    std::set<int> seasons;

    for (const Part& part : one.parts) seasons.insert(*part.identity.parent->number);

    const Weak weak = ready;
    const Tongue tongue = ready->search.tongue;

    talcite::Promise<void> made = done();

    for (const int season : seasons)
        made = made.then([weak, at, source = *source, told, season, tongue] {
            talcite::Promise<void> tried = source.provider().episodes(told, season, tongue).then([weak, at, season](std::vector<Card> got) {
                const Held held = weak.lock();

                if (!held) return;

                for (Part& part : held->plan.placements[at].parts) {
                    if (*part.identity.parent->number != season) continue;

                    const int first = *part.identity.number;
                    const int last = part.identity.through.value_or(first);

                    for (int number = first; number <= last; ++number)
                        for (const Card& card : got)
                            if (card.identity.number == number) part.described.push_back(card);
                }
            });

            return talcite::Promise<void>::all_settled(std::move(tried));
        });

    return made;
}

// The details for the NFO; a failure leaves the item without them. A series then gets its episode
// details; a film has no parts, so there are no season requests.
talcite::Promise<void> detailing(const Held& ready, std::size_t at) {
    Placement& one = ready->plan.placements[at];

    if (!noting(one)) return done();

    const Weak weak = ready;

    talcite::Promise<void> show = done();

    if (!one.described)
        show = talcite::Promise<void>::all_settled(detailed(ready->search, *candidate_of(one)).then([weak, at](Candidate got) {
            if (const Held held = weak.lock()) held->plan.placements[at].described = std::move(got.card);
        }));

    return show.then([weak, at] {
        const Held held = weak.lock();

        return held ? chaptered(held, at) : done();
    });
}

// The poster: whether the item already has one, the download, the check, the write to `incoming`,
// and the step into the library.
talcite::Promise<void> picturing(const Held& ready, std::size_t at) {
    const Placement& one = ready->plan.placements[at];
    const Candidate* candidate = candidate_of(one);

    if (!one.pictured || !picturable(ready->search, *candidate)) return done();

    const Weak weak = ready;
    const stdfs::path root = ready->plan.library.root;

    // A loose item is not a folder: then there is no listing and only the companion files count.
    // A series starts at the series folder when that stands in the library, so its poster is here,
    // in the item's listing.
    const auto inside = std::make_shared<std::vector<talcite::fs::Entry>>();

    talcite::Promise<void> listing = talcite::Promise<void>::all_settled(
        talcite::fs::list(root / one.from).then([inside](std::vector<talcite::fs::Entry> got) { *inside = std::move(got); }));

    talcite::Promise<void> tried =
        std::move(listing)
            .then([weak, at, inside]() -> talcite::Promise<talcite::Bytes> {
                const std::vector<talcite::fs::Entry>& got = *inside;

                const Held held = weak.lock();

                if (!held) return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};

                Placement& mine = held->plan.placements[at];

                if (postered(got, mine)) {
                    mine.pictured = false;

                    return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};
                }

                return posted(held->search, *candidate_of(mine));
            })
            .then([weak, at, root](talcite::Bytes got) -> talcite::Promise<void> {
                const Held held = weak.lock();

                if (!held || got.empty()) return done();

                const std::string ending = proven(got, held->images);
                const stdfs::path name = incoming() / talcite::fs::from_string(hex(talcite::random(6)) + ending);

                return talcite::fs::make_folder(root / incoming())
                    .then([root, name, got] { return talcite::fs::write(root / name, got, talcite::fs::Conflict::fail); })
                    .then([weak, at, name, ending] {
                        if (const Held again = weak.lock()) {
                            Placement& mine = again->plan.placements[at];
                            const Kind kind = candidate_of(mine)->card.identity.kind;

                            mine.steps.push_back(Moved{name, mine.to / talcite::fs::from_string(std::string{pictured_as(kind)} + ending)});
                        }
                    });
            });

    return talcite::Promise<void>::all_settled(std::move(tried));
}

// Resolves the preparation with the completed plan.
void finished(const Held& ready) { ready->resolve(std::move(ready->plan)); }

// The work for the next wanted item (details, then the poster, then one more done in the tally),
// or nothing when halted or when all items are taken.
std::optional<talcite::Promise<void>> next(const Held& ready) {
    if (ready->tally->halted.load()) return std::nullopt;

    const std::size_t slot = ready->next.fetch_add(1);

    if (slot >= ready->wanted.size()) return std::nullopt;

    const std::size_t at = ready->wanted[slot];
    const Weak weak = ready;
    const std::shared_ptr<Tally> tally = ready->tally;

    return detailing(ready, at)
        .then([weak, at] {
            const Held held = weak.lock();

            return held ? picturing(held, at) : done();
        })
        .then([tally] { tally->done.fetch_add(1); });
}

// Runs items one after another in one lane; the last lane to run dry resolves the plan, and an
// error rejects it.
void pumped(const Held& ready, std::size_t lane) {
    std::optional<talcite::Promise<void>> unit = next(ready);

    if (!unit) {
        if (ready->running.fetch_sub(1) == 1) finished(ready);

        return;
    }

    const Weak weak = ready;

    ready->flights[lane] = unit->then([weak, lane] {
                                   if (const Held held = weak.lock()) pumped(held, lane);
                               })
                               .fail([weak](const std::exception& why) {
                                   if (const Held held = weak.lock()) (*held->reject)(why.what());
                               });

    ready->flights[lane]->start();
}

// Sweeps away the leftovers of an execution that did not finish. What cannot be removed stays until
// the next time.
talcite::Promise<void> swept(const stdfs::path& root) {
    const stdfs::path where = root / incoming();

    return talcite::fs::list(where)
        .then([](std::vector<talcite::fs::Entry> got) {
            const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());

            talcite::Promise<void> made = done();

            for (const talcite::fs::Entry& one : got)
                if (one.kind == talcite::fs::Kind::file && now - one.modified > stale)
                    made = made.then([gone = one.where] {
                        return talcite::Promise<void>::all_settled(talcite::fs::erase(gone));
                    });

            return made;
        });
}

}

// Prepares a plan for execution: details and posters for the items that need them, at most `lanes`
// at a time, after sweeping stale leftovers out of `incoming`.
talcite::Promise<Plan> readied(Plan plan, Search search, talcite::Seam<talcite::ImageProvider> images,
                               std::shared_ptr<Tally> tally) {
    auto ready = std::make_shared<Readying>();

    ready->plan = std::move(plan);
    ready->search = std::move(search);
    ready->images = std::move(images);
    ready->tally = tally ? std::move(tally) : std::make_shared<Tally>();

    for (std::size_t at = 0; at < ready->plan.placements.size(); ++at)
        if (needs(ready->plan.placements[at], ready->search)) ready->wanted.push_back(at);

    ready->flights.resize(lanes);
    ready->tally->done.store(0);
    ready->tally->whole.store(ready->wanted.size());

    const stdfs::path root = ready->plan.library.root;

    return talcite::Promise<void>::all_settled(swept(root)).then([ready] {
        return talcite::Promise<Plan>{[ready](auto resolve, auto reject) {
            ready->resolve = std::move(resolve);
            ready->reject.emplace(std::move(reject));
            ready->running.store(lanes);

            for (std::size_t lane = 0; lane < lanes; ++lane) pumped(ready, lane);
        }};
    });
}

}
