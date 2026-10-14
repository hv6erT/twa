#include "twa/shelf.hpp"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "talcite/pool.hpp"
#include "talcite/promise.hpp"
#include "twa/nfo.hpp"

#include "probes.hpp"

// The episodes of a series as they lie in its folder, for the window that corrects their titles
// all at once: the season folders and the episodes loose in the series folder, each episode with
// the file it is in, the NFO it is described by, and what it is known as. Episodes outside the
// series folder, which tidying up has yet to bring in, are not here; they have cards of their own.
namespace twa::shelf {

namespace {

// The number a season goes by in the order: a season without one (specials as a folder of their
// own name) comes first, as season zero does.
int ordinal(const Identity& one) {
    if (one.parent && one.parent->number) return *one.parent->number;

    return 0;
}

// The episodes of one file: one for an ordinary file, one for every number of a file with several
// (`S01E01E02`), each under its own number and with its own title from the NFO, which holds a root
// for each of them; a number without its root has no title yet, rather than the title of another.
// A single root without a number belongs to the first episode of the file.
// The season of each episode belongs to the series as its card knows it, not as the scan names it
// from the folder, since writing an episode writes the title of its show too. A file that is not an
// episode gives none.
void taken(const Item& one, const Identity& series, const codecs::Xml& xml, std::vector<Episode>& into) {
    const Identity& who = one.card.identity;

    if (who.kind != Kind::episode || !who.number) return;

    const int first = *who.number;
    const int last = std::max(first, who.through.value_or(first));

    std::optional<Nfo> described;

    std::error_code why;

    if (last > first && xml.bound() && !one.nfo.empty() && std::filesystem::is_regular_file(one.nfo, why)) {
        described.emplace(xml);

        try {
            described->bytes(slurped(one.nfo));
        } catch (const std::exception&) {
            described.reset();
        }
    }

    std::shared_ptr<const Identity> season = who.parent;

    if (season) {
        Identity show = series;
        Identity made = *season;

        show.parent.reset();
        made.parent = std::make_shared<const Identity>(std::move(show));
        season = std::make_shared<const Identity>(std::move(made));
    }

    for (int number = first; number <= last; ++number) {
        Identity made = who;

        made.number = number;
        made.through.reset();
        made.parent = season;

        if (described) {
            described->aim(number);
            made.title = number > first && described->unnumbered() ? std::string{} : described->title();
        }

        into.push_back(Episode{one.path, one.nfo, std::move(made)});
    }
}

}

// The episodes of the series, on the pool, in the order of seasons and numbers: what the shelf scan
// sees in the series folder and in each of its season folders.
talcite::Promise<std::vector<Episode>> episodes(Item series, Library on, codecs::Readers readers) {
    return talcite::run(talcite::io(), [series = std::move(series), on = std::move(on), readers = std::move(readers)]() {
        std::vector<Episode> made;

        for (const Item& one : scanned(series.path, on, readers)) {
            if (one.card.identity.kind != Kind::season) {
                taken(one, series.card.identity, readers.xml, made);

                continue;
            }

            for (const Item& inner : scanned(one.path, on, readers)) taken(inner, series.card.identity, readers.xml, made);
        }

        std::stable_sort(made.begin(), made.end(), [](const Episode& left, const Episode& right) {
            return std::tuple{ordinal(left.identity), left.identity.number.value_or(0)} <
                   std::tuple{ordinal(right.identity), right.identity.number.value_or(0)};
        });

        return made;
    });
}

}
