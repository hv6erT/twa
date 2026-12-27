#include "marc.hpp"

#include <algorithm>
#include <cstddef>

// Records of libraries in MARC 21, as the National Library of Poland gives them in JSON.

namespace twa {

// The fields of `record` (its "marc"), by their tags: each its subfields in order.
Marc::Marc(const tal::json::Value& record) {
    using tal::json::Kind;
    using tal::json::Value;

    const Value* marc = record.kind() == Kind::object ? record.find("marc") : nullptr;
    const Value* fields = marc != nullptr && marc->kind() == Kind::object ? marc->find("fields") : nullptr;

    if (fields == nullptr || fields->kind() != Kind::array) return;

    for (std::size_t at = 0; at < fields->size(); ++at) {
        const Value& one = fields->at(at);

        if (one.kind() != Kind::object || one.names().empty()) continue;

        const std::string& tag = one.names().front();
        const Value* held = one.find(tag);

        if (held->kind() == Kind::string) {
            controls_[tag] = held->string();

            continue;
        }

        const Value* parts = held->kind() == Kind::object ? held->find("subfields") : nullptr;
        Subfields made;

        for (std::size_t part = 0; parts != nullptr && parts->kind() == Kind::array && part < parts->size(); ++part) {
            const Value& each = parts->at(part);

            if (each.kind() != Kind::object || each.names().empty() || each.names().front().size() != 1) continue;

            const Value* text = each.find(each.names().front());

            made.emplace_back(each.names().front().front(), text->kind() == Kind::string ? text->string() : std::string{});
        }

        fields_.emplace_back(tag, std::move(made));
    }
}

// The text of the control field `tag`, or empty.
std::string Marc::control(const std::string& tag) const {
    const auto found = controls_.find(tag);

    return found != controls_.end() ? found->second : std::string{};
}

// The fields `tag`, in order.
std::vector<const Marc::Subfields*> Marc::all(std::string_view tag) const {
    std::vector<const Subfields*> made;

    for (const auto& [name, parts] : fields_)
        if (name == tag) made.push_back(&parts);

    return made;
}

// The first subfield `code` of the first field `tag` that has one, or empty.
std::string Marc::first(std::string_view tag, char code) const {
    for (const Subfields* one : all(tag))
        if (std::string made = of(*one, code); !made.empty()) return made;

    return {};
}

// The first subfield `code` of `one`, or empty.
std::string Marc::of(const Subfields& one, char code) {
    const auto found = std::find_if(one.begin(), one.end(), [code](const auto& part) { return part.first == code; });

    return found != one.end() ? found->second : std::string{};
}

// `text` of a field of MARC without the marks that part it from the next one (" /", " :", " ;",
// ",") and the spaces around it.
std::string unmarked_end(std::string text) {
    while (!text.empty() && std::string_view{" /:;,="}.find(text.back()) != std::string_view::npos) text.pop_back();

    text.erase(0, std::min(text.find_first_not_of(' '), text.size()));

    return text;
}

// `text` without a full stop at its end, but for one of an ellipsis or of an initial.
std::string unstopped(std::string text) {
    if (text.size() > 2 && text.back() == '.' && text[text.size() - 2] != '.' && text[text.size() - 3] != ' ' && text[text.size() - 3] != '.') text.pop_back();

    return text;
}

// The name `text` of a person as a heading of a catalogue holds it ("Le Guin, Ursula K."), first
// names first.
std::string forenames_first(const std::string& text) {
    const std::string name = unmarked_end(text);
    const std::size_t comma = name.find(", ");

    return comma == std::string::npos ? name : name.substr(comma + 2) + " " + name.substr(0, comma);
}

}
