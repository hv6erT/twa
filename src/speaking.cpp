#include "speaking.hpp"

#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/text.hpp"

#include "said.hpp"

namespace twa {

namespace {

// The folder of the languages on the disk in memory.
const tal::Path folder{"/languages"};

}

// Speaks `wanted`: a language of `from` (twa's own when none) by its code, or "auto", the one
// nearest the system's (English when none is near); a code it does not have leaves English. The
// dictionary is read from a disk in memory that holds the texts of `from` (`Translations::text`),
// so that the files the rest of twa reaches stay untouched while it reads. tal formats dates, sizes
// and the order of names after the language spoken, or after the system's for "auto", which keeps
// the system's ways when twa does not speak its language.
tal::Task<void> spoken(std::string wanted, std::shared_ptr<const Translations> from) {
    if (from == nullptr) from = std::make_shared<const Translations>();

    const auto files = std::make_shared<tal::fs::Memory>();
    tal::Task<void> making = files->make(folder);

    co_await std::move(making);

    for (const Translation& one : from->all()) {
        const tal::Path file = folder / (one.code + ".json");
        tal::Task<void> writing = files->write(file, tal::bytes(*from->text(one.code)));

        co_await std::move(writing);
    }

    const std::string asked = wanted;
    tal::Task<void> reading = said::dictionary().read(std::vector<tal::Path>{folder}, std::move(wanted), files);

    co_await std::move(reading);

    const std::optional<tal::text::Language> system = tal::text::proposed();

    if (asked == "auto" && system) tal::text::choose(*system);
    else tal::text::choose(tal::text::Language{said::dictionary().code()});
}

// The languages twa carries, each with its code and its name in its own language.
std::vector<tal::Spoken> carried_languages() { return Translations{}.spoken(); }

// The code of the language twa speaks for "auto" among those it carries: the one nearest the
// system's, English when none is.
std::string system_language() { return Translations{}.system(); }

}
