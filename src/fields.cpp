#include "fields.hpp"

#include <utility>

// The fields of JSON messages and files as plain values, for the sharing side: the daemon's talk,
// the forests, invitations, friends and boxes. A field that is missing or of another type gives
// the empty value, so a reader checks what it needs and skips the rest.
namespace twa {

using talcite::json::Array;
using talcite::json::Value;

// The text held by a JSON value; empty when it is missing or not a string.
std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

// The text cut to at most `most` bytes, back to the start of a character: a cut inside a
// character would leave broken UTF-8, which the JSON codec refuses to write, so a long name from a
// friend would stop every later save of the records it lands in.
std::string clipped(std::string text, std::size_t most) {
    if (text.size() <= most) return text;

    std::size_t at = most;

    while (at > 0 && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) --at;

    text.resize(at);

    return text;
}

// The boolean held by a JSON value; false when it is missing or not a boolean.
bool flag_of(const Value* one) { return one != nullptr && one->boolean() != nullptr && *one->boolean(); }

// A non-negative JSON integer, or nothing for a missing, non-integer or negative value.
std::optional<std::uint64_t> whole(const Value* one) {
    if (one == nullptr || one->integer() == nullptr || *one->integer() < 0) return std::nullopt;

    return static_cast<std::uint64_t>(*one->integer());
}

// The strings of a JSON array; other elements, and anything that is not an array, are skipped.
std::vector<std::string> texts_of(const Value* list) {
    std::vector<std::string> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const Value& one : *list->array())
        if (one.string() != nullptr) made.push_back(*one.string());

    return made;
}

// The strings as a JSON array.
Value listed(const std::vector<std::string>& these) {
    Array made;

    for (const std::string& one : these) made.push_back(Value{one});

    return Value{std::move(made)};
}

}
