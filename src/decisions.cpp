#include "decisions.hpp"

#include "tal/json.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "library.hpp"

// The decisions a person made by hand in the window of what comes in or of a review (W10f): which
// result of the sources, which name or which release an item was given, kept in .twa so that the
// same item coming again is given it at once.
namespace twa {

namespace {

// The version of decisions.json this twa writes.
constexpr std::int64_t decisions_version = 1;

// The text of `one` at `name`, or empty.
std::string text_at(const tal::json::Value& one, std::string_view name) {
    const tal::json::Value* found = one.find(name);

    return found != nullptr && found->kind() == tal::json::Kind::string ? found->string() : std::string{};
}

// Puts the text `value` at `name` in `into` when it is not empty.
void put_text(tal::json::Value& into, const std::string& name, const std::string& value) {
    if (!value.empty()) into.put(name, value);
}

}

// What a decision about the item at `where` (a `folder` or a file) is kept by: what its name says,
// past the tags of a release and the tails of services (`named`: its title, year and, of an
// episode, its season and number, in small letters), and how much of it there is (`measure`: the
// size of a film's file, the count of an album's tracks), so that only the same thing again meets
// it.
std::string decision_key(const tal::Path& where, bool folder, std::uint64_t measure, int now) {
    const Named name = named(folder ? tal::Path{std::string{where.name()} + ".mkv"} : where, now);
    std::string made = tal::text::lowered(name.title) + "|" + (name.year ? std::to_string(*name.year) : std::string{});

    if (name.season && name.episode) made += "|" + std::to_string(*name.season) + "x" + std::to_string(*name.episode);

    return made + "#" + std::to_string(measure);
}

// The decisions decisions.json `text` keeps; none for a text that is not one of this version.
Decisions decisions_read(std::string_view text) {
    Decisions made;
    tal::json::Value record;

    try {
        record = tal::json::parsed(text);
    } catch (const tal::Trouble&) {
        return made;
    }

    const tal::json::Value* version = record.kind() == tal::json::Kind::object ? record.find("version") : nullptr;
    const tal::json::Value* all = record.kind() == tal::json::Kind::object ? record.find("decisions") : nullptr;

    if (version == nullptr || version->kind() != tal::json::Kind::integer || version->integer() != decisions_version) return made;

    if (all == nullptr || all->kind() != tal::json::Kind::object) return made;

    for (const std::string& key : all->names()) {
        const tal::json::Value& one = *all->find(key);

        if (one.kind() != tal::json::Kind::object) continue;

        const tal::json::Value* by_hand = one.find("by_hand");
        Decision decision{text_at(one, "source"), text_at(one, "id"), text_at(one, "title"), by_hand != nullptr && by_hand->kind() == tal::json::Kind::boolean && by_hand->boolean(),
                          text_at(one, "release")};

        if (!decision.id.empty() || !decision.title.empty() || !decision.release.empty()) made.emplace(key, std::move(decision));
    }

    return made;
}

// decisions.json of `all`, its version first.
std::string decisions_written(const Decisions& all) {
    tal::json::Value record = tal::json::Value::object();
    tal::json::Value kept = tal::json::Value::object();

    for (const auto& [key, one] : all) {
        tal::json::Value made = tal::json::Value::object();

        put_text(made, "source", one.source);
        put_text(made, "id", one.id);
        put_text(made, "title", one.title);

        if (one.by_hand) made.put("by_hand", true);

        put_text(made, "release", one.release);
        kept.put(key, std::move(made));
    }

    record.put("version", decisions_version);
    record.put("decisions", std::move(kept));

    return tal::json::written(record, true) + "\n";
}

}
