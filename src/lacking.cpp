#include "twa/plan.hpp"

#include <chrono>
#include <exception>
#include <filesystem>
#include <optional>
#include <system_error>
#include <utility>

#include "talcite/fs.hpp"
#include "twa/nfo.hpp"

#include "drafts.hpp"
#include "probes.hpp"
#include "sourced.hpp"

// What the items in order lack, seen on the disk: tidying up finds approved films, series and
// albums in their places whose NFO files are missing or hold no story yet, or which have no poster
// (a series also for each of its seasons, an album its cover), and the plan window offers to fill
// them in. Nothing is asked of the sources here; the details and the posters come before the
// execution (`readied`), by the ids the item is known by, without matching it again.
//
// A source may simply not have what is missing: a story nobody wrote, a poster nobody uploaded.
// What a source said lately about the work (`.twa/sourced.json`, `fresh`) is not offered again
// until the library's period of checking the sources again has passed; an NFO that is missing
// altogether is always offered, since it can be written from what the approval knows.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

// Whether the NFO at `where` holds no story: neither a plot nor an outline, in a file of a kind
// that carries one (a film, a series, an episode; a season and an album have none to lack). An NFO
// that cannot be read lacks nothing that could be filled in: the step would be missed anyway.
bool storyless(const stdfs::path& where, const codecs::Xml& codec) {
    try {
        Nfo one{codec};

        one.bytes(slurped(where));

        const std::optional<Kind> kind = one.kind();

        if (kind != Kind::movie && kind != Kind::series && kind != Kind::episode) return false;

        const Description told = one.description();

        return !told.has(Trait::plot) && !told.has(Trait::outline);
    } catch (const std::exception&) {
        return false;
    }
}

// What an approved item in its place lacks: its NFO files (`nfos_of`, when the library wants NFO
// files: one missing, or one without a story), and its posters (`posters_of`, when posters are
// wanted: one where none stands). A story and a poster come only from the sources, so without any
// to ask (`Lacks::asking`) they are not offered, and what the sources were asked about lately
// (`asked`) is not offered again; an NFO that is missing altogether is written from what the
// approval knows. What it lacks it lacks as what it stands in its place as (`Lacking::identity`).
std::optional<Lacking> lacking_of(const Library& on, const Placement& one, const codecs::Xml& codec, const Lacks& wanted, bool asked) {
    const std::optional<Identity> identity = identity_of(one);

    if (!identity) return std::nullopt;

    Lacking made{*identity};

    if (on.described && codec.bound())
        for (const Fill& each : nfos_of(on, one))
            if (each.nfo.fresh || (wanted.asking && !asked && storyless(on.root / each.nfo.at, codec))) made.nfos.push_back(each);

    if (wanted.pictures && wanted.asking && !asked)
        for (const PosterPlace& each : posters_of(on, one))
            if (each.standing.empty()) made.posters.push_back(each.poster);

    if (made.nfos.empty() && made.posters.empty()) return std::nullopt;

    return made;
}

}

// What the items in order lack (`Lacking`), on the pool, for a tidy-up: only an approved item that
// stands in its place with nothing to do is looked at. The memory of what the sources said is read
// once; the library's period of checking them again (`Lacks::recheck`) says how long what they said
// stays fresh.
talcite::Promise<Plan> lacked(Plan plan, Lacks wanted, codecs::Json codec) {
    return talcite::run(talcite::io(), [plan = std::move(plan), wanted, codec]() mutable {
        if (plan.cause != Cause::tidy) return std::move(plan);

        const Sourcing memory = Sourcing::recalled(plan.library.root, codec);
        const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
        const codecs::Xml xml = plan.readers.xml;

        for (Placement& one : plan.placements) {
            one.lacking.reset();

            if (one.standing != Standing::tidy || !approved(one)) continue;

            const bool asked = fresh(memory.find(keys_of(one)), wanted.recheck, now);

            one.lacking = lacking_of(plan.library, one, xml, wanted, asked);
        }

        return std::move(plan);
    });
}

}
