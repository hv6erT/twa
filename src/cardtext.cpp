#include "twa/card.hpp"

#include <chrono>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "text.hpp"

// A card as text and back. A field of the card dialog holds a trait's value as text: a list
// separated by commas, minutes as a number, a date as yyyy-mm-dd, identifiers as type=value, the cast
// one line per actor as Name as Role. The conversion belongs to the card model, not to the dialog,
// because the panel columns show the same values.
namespace twa::shelf {

// A value as the text of a field. It is the inverse of `valued`, so that what came from an NFO file
// goes back there unchanged when nobody touched it. A boolean has no text: in the dialog it is a
// yes/no choice.
std::string texted(const Value& value) {
    if (const auto* text = std::get_if<std::string>(&value)) return *text;
    if (const auto* minutes = std::get_if<std::chrono::minutes>(&value)) return std::to_string(minutes->count());
    if (const auto* day = std::get_if<std::chrono::year_month_day>(&value)) return dated(*day);
    if (const auto* list = std::get_if<std::vector<std::string>>(&value)) return joined(*list);

    if (const auto* actors = std::get_if<std::vector<Actor>>(&value)) {
        std::string made;

        for (const Actor& one : *actors) {
            made += one.name;

            if (!one.role.empty()) made += " as " + one.role;

            made += "\n";
        }

        return made;
    }

    if (const auto* ids = std::get_if<std::map<std::string, std::string>>(&value)) {
        std::vector<std::string> pairs;

        for (const auto& [type, id] : *ids) pairs.push_back(type + "=" + id);

        return joined(pairs);
    }

    return {};
}

// The text of a field as a trait's value, by the type in the table of rules. Returns nullopt when
// the text cannot be read; the caller tells the user which field it was. Actors keep the thumbnails
// of the `known` actors of the same name.
std::optional<Value> valued(const Rule& rule, std::string_view given, const std::vector<Actor>& known) {
    const std::string text{given};

    if (rule.holds<std::string>()) return Value{text};

    if (rule.holds<std::chrono::minutes>()) {
        const std::optional<int> got = counted(text);

        if (!got || *got < 0) return std::nullopt;

        return Value{std::chrono::minutes{*got}};
    }

    if (rule.holds<std::chrono::year_month_day>()) {
        const std::optional<std::chrono::year_month_day> got = undated(text);

        if (!got) return std::nullopt;

        return Value{*got};
    }

    if (rule.holds<std::vector<std::string>>()) return Value{split(text, ',')};

    if (rule.holds<std::vector<Actor>>()) {
        std::vector<Actor> made;

        for (const std::string& line : split(text, '\n')) {
            Actor one;

            const std::size_t at = line.find(" as ");

            one.name = trimmed(at == std::string::npos ? line : line.substr(0, at));

            if (at != std::string::npos) one.role = trimmed(line.substr(at + 4));

            for (const Actor& was : known)
                if (was.name == one.name) one.thumb = was.thumb;

            made.push_back(std::move(one));
        }

        return Value{std::move(made)};
    }

    if (rule.holds<std::map<std::string, std::string>>()) {
        std::map<std::string, std::string> made;

        for (const std::string& pair : split(text, ',')) {
            const std::size_t at = pair.find('=');

            if (at == std::string::npos) return std::nullopt;

            const std::string type = trimmed(pair.substr(0, at));
            const std::string id = trimmed(pair.substr(at + 1));

            if (type.empty() || id.empty()) return std::nullopt;

            made[type] = id;
        }

        return Value{std::move(made)};
    }

    return std::nullopt;
}

// The years as they stand in a directory name (`ranged` in `names.cpp`): an open range is 2001-, a
// closed one 2001-2004. The dialog shows the same form, so that it accepts what the name holds.
std::string yeared(const Years& years, bool ranged) {
    if (!years.from) return {};

    std::string made = std::to_string(*years.from);

    if (ranged) made += "-";
    if (ranged && years.to.has_value()) made += std::to_string(*years.to);

    return made;
}

// The inverse of `yeared`: 2001, 2001- (an open range, which also has only a start) or 2001-2004.
// An empty text means no years. Any other text gives nullopt; the caller tells the user which field
// it was.
std::optional<Years> unyeared(std::string_view given) {
    const std::string years = trimmed(given);

    if (years.empty()) return Years{};

    const std::size_t dash = years.find('-');
    const std::string after = dash == std::string::npos ? std::string{} : years.substr(dash + 1);
    const std::optional<int> from = counted(dash == std::string::npos ? years : years.substr(0, dash));
    const std::optional<int> to = after.empty() ? std::nullopt : counted(after);

    if (!from || *from <= 0 || (!after.empty() && (!to || *to <= 0))) return std::nullopt;

    return Years{*from, to};
}

}
