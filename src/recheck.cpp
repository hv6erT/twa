#include "twa/plan.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"

#include "drafts.hpp"
#include "pictures.hpp"
#include "probes.hpp"
#include "sourced.hpp"

// What changed in the sources since an item in order was described: tidying up asks the source an
// approved film is known by for its details again, by its ids, and compares them with its NFO and
// its poster. A field the NFO lacks is filled in; a field that differs is replaced only when it
// still stands as twa once wrote it from the source (`ours`, from `.twa/sourced.json`), since any
// other value someone wrote; a new poster replaces only one twa put, or comes where there is none.
// An item with something to change stands to fill in, with its details already here, so the
// execution does not ask again.
//
// By itself tidying up asks only about what went stale (`Rechecks::period`, the library's period of
// checking the sources), the longest unasked first, a few at a time (`Rechecks::most`), so a large
// library is not asked all at once; on request (`Rechecks::all`) about every film in order. A work
// the source answered about with nothing to change is remembered as asked now; one with something
// to change only once the change is carried out (`Placement::sourced`, as for what an item lacks),
// so that a window cancelled or drawn again asks about it first the next time, and nothing it found
// is lost.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

// At most this many films are asked about at a time, as in matching.
constexpr std::size_t lanes = 4;

// One film asked about: where it stands in the plan, the ids it is known by, what leads to its work
// (the candidate it follows, else what it is recognized as with the ids of its NFO), and the
// candidate with its details once they came.
struct Asked {
    std::size_t at = 0;
    std::vector<std::string> ids;
    std::optional<Candidate> followed{};
    Identity identity{};
    std::map<std::string, std::string> known{};
    std::optional<Candidate> found{};
};

// The films to ask about, and the next of them no lane has taken yet.
struct Asking {
    std::vector<Asked> films;
    std::atomic<std::size_t> next{0};
};

// The changes the details bring to a film in its place (`changed_in` for its NFO, the poster), or
// nothing. A new poster address only matters to a poster twa put from the source: someone's poster
// stays, and so does one twa put when the address is the same.
std::optional<Lacking> renewal(const Library& on, const Placement& one, const Candidate& got, const Sourced* record, const codecs::Xml& xml,
                               bool pictures) {
    const std::optional<Wrote> nfo = nfo_of(on, one);

    if (!nfo) return std::nullopt;

    std::error_code why;

    Lacking made;

    const stdfs::path where = on.root / nfo->at;

    if (on.described && xml.bound() && stdfs::is_regular_file(where, why)) {
        const Changed changed = changed_in(slurped(where), got.card, record, on.layout, xml);

        if (changed.adds || !changed.replaced.empty()) {
            made.nfo = Wrote{nfo->at, false};
            made.replaced = changed.replaced;
        }
    }

    if (pictures && !got.poster.empty()) {
        const bool folder = stdfs::is_directory(on.root / one.from, why);
        const stdfs::path stem = poster_of(on, on.root / one.from, one.content, folder);
        const stdfs::path standing = poster_standing(on.root / one.from, stem, folder);

        if (standing.empty()) {
            made.poster = stem.lexically_relative(on.root);
        } else if (record != nullptr && !record->poster.empty() && record->poster != got.poster && ours(record, slurped(standing))) {
            made.poster = stem.lexically_relative(on.root);
            made.superseded = standing.lexically_relative(on.root);
        }
    }

    if (!made.nfo && !made.poster) return std::nullopt;

    return made;
}

// The films to ask about, on the pool: approved, in their places, of one video, with nothing
// already to fill in; all of them on request, otherwise those whose memory went stale, the longest
// unasked first and at most `most`.
std::vector<Asked> chosen_of(const Plan& plan, const Sourcing& memory, const Rechecks& how, std::chrono::sys_seconds now) {
    struct Stale {
        Asked one;
        std::optional<std::chrono::sys_seconds> checked;
    };

    std::vector<Stale> made;

    for (std::size_t at = 0; at < plan.placements.size(); ++at) {
        const Placement& one = plan.placements[at];

        if (one.standing != Standing::tidy || !approved(one) || one.lacking || !nfo_of(plan.library, one)) continue;

        std::vector<std::string> ids = keys_of(one);

        if (ids.empty()) continue;

        const Sourced* known = memory.find(ids);

        if (!how.all && fresh(known, how.period, now)) continue;

        // A period of zero asks only on request.
        if (!how.all && how.period.count() == 0) continue;

        Asked asked{at, std::move(ids)};

        if (one.chosen && *one.chosen < one.candidates.size()) asked.followed = one.candidates[*one.chosen].candidate;

        if (one.recognition) {
            asked.identity = one.recognition->identity;
            asked.known = one.recognition->ids;
        }

        made.push_back(Stale{std::move(asked), known != nullptr ? known->checked : std::nullopt});
    }

    std::stable_sort(made.begin(), made.end(), [](const Stale& one, const Stale& two) {
        if (!one.checked) return two.checked.has_value();

        return two.checked && *one.checked < *two.checked;
    });

    if (!how.all && made.size() > how.most) made.resize(how.most);

    std::vector<Asked> chosen;

    for (Stale& each : made) chosen.push_back(std::move(each.one));

    return chosen;
}

// The candidate of a film in order: the one it follows, or the work its ids name (`identified`).
talcite::Promise<std::optional<Candidate>> known_as(const Search& search, const Asked& one) {
    if (one.followed) return talcite::ready(one.followed);

    if (one.known.empty()) return talcite::ready(std::optional<Candidate>{});

    return identified(search, one.identity, one.known);
}

// One lane of the asking: the next film no lane has taken, its candidate and its details, until
// none is left. A film whose source does not answer stays without them.
talcite::Promise<void> pumped(Search search, std::shared_ptr<Asking> asking) {
    for (std::size_t slot = asking->next.fetch_add(1); slot < asking->films.size(); slot = asking->next.fetch_add(1)) {
        Asked& one = asking->films[slot];

        try {
            std::optional<Candidate> got = co_await known_as(search, one);

            if (got) one.found = co_await detailed(search, std::move(*got));
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
        }
    }
}

}

// Asks the sources again about the films in order (`Rechecks`) and lays what changed over the plan:
// each film with something to change stands to fill in (`Placement::lacking`), with its details and
// the candidate they came for, so that `readied` does not ask again. The films are asked about at
// most `lanes` at a time; a source that does not answer leaves its film as it was. Without sources,
// or for anything but tidying up, the plan stays.
talcite::Promise<Plan> rechecked(Plan plan, Search search, Rechecks how, codecs::Json codec) {
    if (plan.cause != Cause::tidy || search.sources.empty() || search.offline) {
        plan.checked = plan.checked || how.all;

        co_return plan;
    }

    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    const stdfs::path root = plan.library.root;

    auto memory = std::make_shared<Sourcing>(co_await talcite::run(talcite::io(), [root, codec] { return Sourcing::recalled(root, codec); }));

    auto asking = std::make_shared<Asking>();

    asking->films = co_await talcite::run(talcite::io(), [&plan, memory, how, now] { return chosen_of(plan, *memory, how, now); });

    std::vector<talcite::Promise<void>> pumps;

    for (std::size_t lane = 0; lane < lanes; ++lane) pumps.push_back(pumped(search, asking));

    co_await talcite::all(std::move(pumps));

    plan = co_await talcite::run(talcite::io(), [plan = std::move(plan), asking, memory, how, now, codec]() mutable {
        const codecs::Xml xml = plan.readers.xml;

        for (Asked& each : asking->films) {
            if (!each.found) continue;

            Placement& one = plan.placements[each.at];
            const Sourced* record = memory->find(each.ids);

            std::optional<Lacking> changes = renewal(plan.library, one, *each.found, record, xml, how.pictures);

            if (changes) {
                one.candidates = {Ranked{*each.found, 1.0, 1.0}};
                one.chosen = 0;
                one.described = each.found->card;
                one.lacking = std::move(changes);
            }

            std::vector<std::string> ids = each.ids;

            for (const std::string& more : keys_of(one)) ids.push_back(more);

            if (const auto* card = each.found->card.description.get<std::map<std::string, std::string>>(Trait::ids))
                for (const auto& [kind, id] : *card) ids.push_back(kind + ":" + id);

            if (one.lacking) one.sourced = std::move(ids);
            else memory->checked(ids, now);
        }

        plan.checked = plan.checked || how.all;

        return std::move(plan);
    });

    // The memory is written only when a film was remembered as asked now.
    const bool remembered = std::any_of(asking->films.begin(), asking->films.end(), [&plan](const Asked& each) {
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
