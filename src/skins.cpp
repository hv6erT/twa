#include "skins.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/json.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "skinfiles.hpp"

namespace twa {

namespace {

// The ending of the file of a skin.
constexpr std::string_view ending = ".json";

// The skins twa carries, in the order it offers them: its own, then those of Midnight Commander.
const std::array<std::pair<std::string_view, const std::string_view*>, 10> carried{{
    {"zmierzch", &skinfiles::zmierzch},
    {"papier", &skinfiles::papier},
    {"default", &skinfiles::default_},
    {"dark", &skinfiles::dark},
    {"gotar", &skinfiles::gotar},
    {"julia256", &skinfiles::julia256},
    {"modarin256", &skinfiles::modarin256},
    {"nicedark", &skinfiles::nicedark},
    {"sand256", &skinfiles::sand256},
    {"xoria256", &skinfiles::xoria256},
}};

}

// The skin `name` out of `text`, the JSON of its file: an object of the sheet of tal ("sheet") and,
// if it likes, where the skin comes from ("from", such as "MC"), and nothing else. A text that is
// not such a skin throws `Trouble` of kind `malformed`.
Skin skin_of(std::string name, std::string_view text) {
    const tal::json::Value document = tal::json::parsed(text);

    if (document.kind() != tal::json::Kind::object) throw tal::Trouble{tal::Kind::malformed, "A skin is an object."};

    const tal::json::Value* sheet = document.find("sheet");
    const tal::json::Value* from = document.find("from");

    if (sheet == nullptr || sheet->kind() != tal::json::Kind::object) throw tal::Trouble{tal::Kind::malformed, "A skin holds its sheet as an object."};

    if (from != nullptr && from->kind() != tal::json::Kind::string) throw tal::Trouble{tal::Kind::malformed, "Where a skin comes from is a text."};

    if (document.names().size() != (from != nullptr ? 2U : 1U)) throw tal::Trouble{tal::Kind::malformed, "A skin holds only its sheet and where it comes from."};

    return Skin{std::move(name), from != nullptr ? from->string() : std::string{}, tal::StyleSheet::parsed(tal::json::written(*sheet))};
}

// The skins twa carries; they are its own, so one that does not read is a mistake of the program.
Skins::Skins() {
    for (const auto& [name, text] : carried) all_.push_back(skin_of(std::string{name}, *text));
}

// Adds the person's skins, the files "<name>.json" in `folder` of `files`: a skin of the name of
// one carried takes its place, another comes after them, by name. A file that cannot be read or is
// no skin is left out and said in `troubles`; a folder that is not there holds none.
tal::Task<void> Skins::read(tal::Port<tal::fs::Files> files, tal::Path folder) {
    std::vector<tal::fs::Entry> found;

    try {
        const std::optional<tal::fs::Entry> there = co_await files->look(folder);

        if (!there) co_return;

        found = co_await files->list(folder);
    } catch (const tal::Trouble&) {
        co_return;
    }

    std::sort(found.begin(), found.end(), [](const tal::fs::Entry& one, const tal::fs::Entry& other) { return one.where.name() < other.where.name(); });

    for (const tal::fs::Entry& one : found) {
        const std::string_view file = one.where.name();

        if (one.reach != tal::fs::Type::file || !file.ends_with(ending) || file.size() == ending.size()) continue;

        try {
            const std::optional<tal::Bytes> bytes = co_await files->read(one.where, tal::fs::Range{0, tal::json::Limits{}.bytes + 1});

            if (bytes) put(skin_of(std::string{file.substr(0, file.size() - ending.size())}, tal::text::of(*bytes)));
        } catch (const tal::Trouble& why) {
            troubles_.push_back(SkinTrouble{std::string{file}, why.what()});
        }
    }
}

// The skin `name`, or the first one (zmierzch) for a name no skin has.
const Skin& Skins::named(std::string_view name) const {
    const auto found = std::find_if(all_.begin(), all_.end(), [name](const Skin& one) { return one.name == name; });

    return found != all_.end() ? *found : all_.front();
}

// Puts `one` in the place of the skin of its name, or after all of them.
void Skins::put(Skin one) {
    const auto found = std::find_if(all_.begin(), all_.end(), [&one](const Skin& other) { return other.name == one.name; });

    if (found != all_.end()) *found = std::move(one);
    else all_.push_back(std::move(one));
}

}
