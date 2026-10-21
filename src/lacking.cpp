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
#include "pictures.hpp"
#include "probes.hpp"
#include "sourced.hpp"

// What the items in order lack, seen on the disk: tidying up finds approved films in their places
// whose NFO is missing or holds no story yet, or which have no poster, and the plan window offers
// to fill them in. Nothing is asked of the sources here; the details and the poster come before the
// execution (`readied`), by the ids the item is known by, without matching it again.
//
// A source may simply not have what is missing: a story nobody wrote, a poster nobody uploaded.
// What a source said lately about the work (`.twa/sourced.json`, `fresh`) is not offered again
// until the library's period of checking the sources again has passed; an NFO that is missing
// altogether is always offered, since it can be written from what the approval knows.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

// Whether the NFO at `where` holds no story: neither a plot nor an outline. An NFO that cannot be
// read lacks nothing that could be filled in: the step would be missed anyway.
bool storyless(const stdfs::path& where, const codecs::Xml& codec) {
    try {
        Nfo one{codec};

        one.bytes(slurped(where));

        const Description told = one.description();

        return !told.has(Trait::plot) && !told.has(Trait::outline);
    } catch (const std::exception&) {
        return false;
    }
}

// Whether a film in its place has a poster: in its folder any picture the servers and tidying up
// read as one (`poster_named`), beside a loose video the one its layout names (`poster_of`).
bool postered(const Library& on, const Placement& one, bool folder) {
    if (!folder) return !pictured_at(poster_of(on, on.root / one.from, one.content, false)).empty();

    std::error_code why;

    for (const stdfs::directory_entry& each : stdfs::directory_iterator{on.root / one.from, why})
        if (each.is_regular_file(why) && poster_named(each.path().filename(), Kind::movie)) return true;

    return false;
}

// What an approved film of one video in its place lacks (`nfo_of` tells it is one): its NFO (the
// library wants NFO files, and it has none or one without a story), and its poster (posters are
// wanted). A story and a poster come only from the sources, so without any to ask (`Lacks::asking`)
// they are not offered, and what the sources were asked about lately (`asked`) is not offered
// again; an NFO that is missing altogether is written from what the approval knows.
std::optional<Lacking> lacking_of(const Library& on, const Placement& one, const codecs::Xml& codec, const Lacks& wanted, bool asked) {
    std::optional<Wrote> nfo = nfo_of(on, one);

    if (!nfo) return std::nullopt;

    std::error_code why;

    Lacking made;

    if (on.described && codec.bound()) {
        const stdfs::path where = on.root / nfo->at;

        if (!stdfs::is_regular_file(where, why)) {
            nfo->fresh = true;
            made.nfo = std::move(*nfo);
        } else if (wanted.asking && !asked && storyless(where, codec)) {
            nfo->fresh = false;
            made.nfo = std::move(*nfo);
        }
    }

    if (wanted.pictures && wanted.asking && !asked) {
        const bool folder = stdfs::is_directory(on.root / one.from, why);

        if (!postered(on, one, folder)) made.poster = poster_of(on, on.root / one.from, one.content, folder).lexically_relative(on.root);
    }

    if (!made.nfo && !made.poster) return std::nullopt;

    return made;
}

}

// What the films in order lack (`Lacking`), on the pool, for a tidy-up: only an approved film that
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
