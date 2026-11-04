#include "twa/plan.hpp"
#include "twa/places.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"

#include "drafts.hpp"
#include "pathtree.hpp"
#include "pictures.hpp"
#include "probes.hpp"
#include "serials.hpp"
#include "sourced.hpp"
#include "steps.hpp"

// What changed in the sources since an item in order was described: tidying up asks the source an
// approved film, series or album is known by for its details again, by its ids (a series also for
// the episodes of each of its seasons), and compares them with its NFO files and its posters. A
// field an NFO lacks is filled in; a field that differs is replaced only when it still stands as
// twa once wrote it from the source (`ours`, from `.twa/sourced.json`), since any other value
// someone wrote; a new poster (a series' own or one of its seasons') replaces only one twa put, or
// comes where there is none. An album's cover only comes where there is none: MusicBrainz gives no
// address of it, so nothing tells a new one from the old without downloading it. An item with
// something to change stands to fill in, with its details already here, so the execution does not
// ask again.
//
// By itself tidying up asks only about what went stale (`Rechecks::period`, the library's period of
// checking the sources), the longest unasked first, a few requests at a time (`Rechecks::most`; a
// series costs one and one more for each of its seasons), so a large library is not asked all at
// once; on request (`Rechecks::all`) about every item in order. A work the source answered about
// with nothing to change is remembered as asked now; one with something to change only once the
// change is carried out (`Placement::sourced`, as for what an item lacks), so that a window
// cancelled or drawn again asks about it first the next time, and nothing it found is lost.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

// At most this many items are asked about at a time, as in matching.
constexpr std::size_t lanes = 4;

// One item asked about: where it stands in the plan, the ids it is known by, what leads to its work
// (the candidate it follows, else what it is recognized as with the ids of its NFO), the seasons
// whose episodes are asked for, and the candidate with its details and the seasons' episodes once
// they came.
struct Asked {
    std::size_t at = 0;
    std::vector<std::string> ids;
    std::optional<Candidate> followed{};
    Identity identity{};
    std::map<std::string, std::string> known{};
    std::set<int> seasons{};
    std::optional<Candidate> found{};
    std::map<int, Episodes> episodes{};
};

// The items to ask about, and the next of them no lane has taken yet.
struct Asking {
    std::vector<Asked> items;
    std::atomic<std::size_t> next{0};
};

// The item as the details make it: their candidate followed, their card as its description, and
// each episode with the cards of its season's episodes (`Part::told`), standing to fill in under
// the identity it stands in its place as (`Lacking::identity`), so that its NFO files are found
// where they are, whatever the source calls the work now.
Placement renewed(const Placement& was, const Candidate& got, const std::map<int, Episodes>& episodes) {
    Placement made = was;

    made.candidates = {Ranked{got, 1.0, 1.0}};
    made.chosen = 0;
    made.described = got.card;

    for (Part& part : made.parts) {
        const auto told = episodes.find(*part.identity.parent->number);

        if (told == episodes.end()) continue;

        const int first = *part.identity.number;
        const int last = part.identity.through.value_or(first);

        part.described.clear();

        for (int number = first; number <= last; ++number)
            for (const Card& card : told->second.cards)
                if (card.identity.number == number) part.described.push_back(card);

        part.told = true;
    }

    const std::optional<Identity> identity = identity_of(was);

    made.lacking = Lacking{identity.value_or(Identity{})};

    return made;
}

// The changes the details bring to an item in its place (`now`, from `renewed`; the paths come from
// the item as it was, `was`): each NFO file the cards would change (`changed_in`) or that is
// missing, and each poster that is missing, or that twa put and the source has another for now (a
// new address, and the bytes standing still twa's). An album's cover only where none stands.
// Nothing when nothing changes. Runs on the pool.
std::optional<Lacking> renewal(const Plan& plan, const Placement& was, const Placement& now, const Search& search, const Sourced* record,
                               bool pictures) {
    const Library& on = plan.library;
    const codecs::Xml& xml = plan.readers.xml;
    const Cards cards{plan, now};
    const Candidate& got = now.candidates.front().candidate;

    Lacking made = *now.lacking;

    if (on.described && xml.bound())
        for (const Fill& each : nfos_of(on, was)) {
            if (each.nfo.fresh) {
                made.nfos.push_back(each);

                continue;
            }

            const std::optional<std::vector<Card>> these = cards.of(each.nfo.at);

            if (!these || these->empty()) continue;

            const Changed changed = changed_in(slurped(on.root / each.nfo.at), *these, record, on.layout, xml);

            if (changed.adds || !changed.replaced.empty()) made.nfos.push_back(Fill{each.nfo, changed.replaced, each.season});
        }

    if (pictures) {
        const bool album = got.card.identity.kind == Kind::album;

        for (const PosterPlace& each : posters_of(on, was)) {
            const std::optional<int>& season = each.poster.season;
            const auto seasonal = season ? got.season_posters.find(*season) : got.season_posters.end();
            const std::string address = !season ? got.poster : seasonal != got.season_posters.end() ? seasonal->second : std::string{};
            const bool given = season ? !address.empty() : picturable(search, got);

            if (!given) continue;

            if (each.standing.empty()) {
                made.posters.push_back(each.poster);

                continue;
            }

            if (album || record == nullptr || address.empty()) continue;

            const auto recorded = record->addresses.find(scope_of(season));

            if (recorded == record->addresses.end() || recorded->second == address || !ours(record, slurped(on.root / each.standing))) continue;

            Poster replacing = each.poster;

            replacing.superseded = each.standing;

            made.posters.push_back(std::move(replacing));
        }
    }

    if (made.nfos.empty() && made.posters.empty()) return std::nullopt;

    return made;
}

// The folder whose films in order were all asked about again after a check (`Plan::checked`): the
// one asked for on request, or the one checked before when it holds it; without a request what was
// checked before stays.
std::optional<stdfs::path> checked_after(const std::optional<stdfs::path>& before, const Rechecks& how) {
    if (!how.all) return before;

    if (before && twa::within(how.within, *before)) return before;

    return how.within;
}

// The items to ask about, on the pool: approved, in their places, with NFO files or posters to
// compare, with nothing already to fill in; on request all of them in the folder asked for
// (`Rechecks::within`), otherwise those whose memory went stale, the longest unasked first, as many
// as fit in `most` requests (the first always).
std::vector<Asked> chosen_of(const Plan& plan, const Sourcing& memory, const Rechecks& how, std::chrono::sys_seconds now) {
    struct Stale {
        Asked one;
        std::optional<std::chrono::sys_seconds> checked;
        bool asked = false;
    };

    std::vector<Stale> made;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        const Placement& one = plan.placements[at];

        if (one.standing != Standing::tidy || !approved(one) || one.lacking) continue;

        if (nfos_of(plan.library, one).empty() && posters_of(plan.library, one).empty()) continue;

        std::vector<std::string> ids = keys_of(one);

        if (ids.empty()) continue;

        const Sourced* known = memory.find(ids);
        const bool requested = how.all && meets(one.from, how.within);

        if (!requested && fresh(known, how.period, now)) continue;

        // A period of zero asks only on request.
        if (!requested && how.period.count() == 0) continue;

        Asked asked{at, std::move(ids)};

        if (one.chosen && *one.chosen < one.candidates.size()) asked.followed = one.candidates[*one.chosen].candidate;

        if (one.recognition) {
            asked.identity = one.recognition->identity;
            asked.known = one.recognition->ids;
        }

        if (episodic(one))
            for (const Part& part : one.parts) asked.seasons.insert(*part.identity.parent->number);

        made.push_back(Stale{std::move(asked), known != nullptr ? known->checked : std::nullopt, requested});
    }

    std::stable_sort(made.begin(), made.end(), [](const Stale& one, const Stale& two) {
        if (!one.checked) return two.checked.has_value();

        return two.checked && *one.checked < *two.checked;
    });

    // The requested ones go whatever they cost; the stale ones after them share `most`.
    std::vector<Asked> chosen;

    for (Stale& each : made)
        if (each.asked) chosen.push_back(std::move(each.one));

    std::size_t requests = 0;

    for (Stale& each : made) {
        if (each.asked) continue;

        const std::size_t costs = 1 + each.one.seasons.size();

        if (requests > 0 && requests + costs > how.most) break;

        requests += costs;

        chosen.push_back(std::move(each.one));
    }

    return chosen;
}

// The candidate of an item in order: the one it follows, or the work its ids name (`identified`).
talcite::Promise<std::optional<Candidate>> known_as(const Search& search, const Asked& one) {
    if (one.followed) return talcite::ready(one.followed);

    if (one.known.empty()) return talcite::ready(std::optional<Candidate>{});

    return identified(search, one.identity, one.known);
}

// One lane of the asking: the next item no lane has taken, its candidate and its details, and for a
// series the episodes of each of its seasons from the source of the details, until none is left.
// An item whose source does not answer stays without them; a season that does not come stays
// without its episodes.
talcite::Promise<void> pumped(Search search, std::shared_ptr<Asking> asking) {
    for (std::size_t slot = asking->next.fetch_add(1); slot < asking->items.size(); slot = asking->next.fetch_add(1)) {
        Asked& one = asking->items[slot];

        try {
            std::optional<Candidate> got = co_await known_as(search, one);

            if (!got) continue;

            one.found = co_await detailed(search, std::move(*got));
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
            continue;
        }

        const talcite::Seam<Source>* source = source_named(search, one.found->source, one.found->pointed);

        if (source == nullptr) continue;

        for (const int season : one.seasons) {
            try {
                one.episodes[season] = co_await source->provider().episodes(*one.found, season, search.tongue);
            } catch (const talcite::Cancelled&) {
                throw;
            } catch (const std::exception&) {
            }
        }
    }
}

}

// Asks the sources again about the items in order (`Rechecks`) and lays what changed over the plan:
// each item with something to change stands to fill in (`Placement::lacking`), with its details,
// its episodes' and the candidate they came for, so that `readied` does not ask again. The items
// are asked about at most `lanes` at a time; a source that does not answer leaves its item as it
// was. Without sources, or for anything but tidying up, the plan stays.
talcite::Promise<Plan> rechecked(Plan plan, Search search, Rechecks how, codecs::Json codec) {
    if (plan.cause != Cause::tidy || search.sources.empty() || search.offline) {
        plan.checked = checked_after(plan.checked, how);

        co_return plan;
    }

    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    const stdfs::path root = plan.library.root;

    auto memory = std::make_shared<Sourcing>(co_await talcite::run(talcite::io(), [root, codec] { return Sourcing::recalled(root, codec); }));

    auto asking = std::make_shared<Asking>();

    asking->items = co_await talcite::run(talcite::io(), [&plan, memory, how, now] { return chosen_of(plan, *memory, how, now); });

    std::vector<talcite::Promise<void>> pumps;

    for (std::size_t lane = 0; lane < lanes; ++lane) pumps.push_back(pumped(search, asking));

    co_await talcite::all(std::move(pumps));

    plan = co_await talcite::run(talcite::io(), [plan = std::move(plan), search, asking, memory, how, now]() mutable {
        for (Asked& each : asking->items) {
            if (!each.found) continue;

            Placement& one = plan.placements[each.at];
            const Sourced* record = memory->find(each.ids);

            Candidate got = *each.found;

            for (const auto& [season, told] : each.episodes)
                if (!told.poster.empty()) got.season_posters[season] = told.poster;

            Placement made = renewed(one, got, each.episodes);

            if (std::optional<Lacking> changes = renewal(plan, one, made, search, record, how.pictures)) {
                made.lacking = std::move(changes);
                one = std::move(made);
            }

            std::vector<std::string> ids = each.ids;

            for (const std::string& more : keys_of(one)) ids.push_back(more);

            if (const auto* card = got.card.description.get<std::map<std::string, std::string>>(Trait::ids))
                for (const auto& [kind, id] : *card) ids.push_back(kind + ":" + id);

            if (one.lacking) one.sourced = std::move(ids);
            else memory->checked(ids, now);
        }

        plan.checked = checked_after(plan.checked, how);

        return std::move(plan);
    });

    // The memory is written only when an item was remembered as asked now.
    const bool remembered = std::any_of(asking->items.begin(), asking->items.end(), [&plan](const Asked& each) {
        return each.found && !plan.placements[each.at].lacking;
    });

    if (!remembered) co_return plan;

    try {
        co_await memory->kept(root, codec);
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }

    co_return plan;
}

}
