#include "twa/sharing.hpp"

#include <optional>
#include <set>
#include <string_view>
#include <utility>

#include "twa/lang.hpp"

// What the sharing window shows, gathered from the daemon's answers: invitations, fetches and
// friends at one moment (`Seen`). The three pages read the same picture, because they name one
// another's records: an invitation says which friend took it, a fetch which friend it came from.
namespace twa::ui {

namespace {

// The state named `name`, or nothing for a name that is not a state.
std::optional<share::Bond> bond_of(const std::string& name) {
    for (const share::Bond one : {share::Bond::asking, share::Bond::agreed, share::Bond::refused})
        if (share::named(one) == name) return one;

    return std::nullopt;
}

// The string held by `one`, or empty when it is missing or not a string.
std::string text_of(const talcite::json::Value* one) {
    return one != nullptr && one->string() != nullptr ? *one->string() : std::string{};
}

}

// The friends from the daemon's list, each with its state and fingerprint. Entries that are not a
// proper friend or carry an unknown state are skipped.
std::vector<Acquainted> acquainted_of(const talcite::json::Value* list) {
    std::vector<Acquainted> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const talcite::json::Value& each : *list->array()) {
        std::optional<share::Friend> one = share::friend_of(each);
        const std::optional<share::Bond> bond = bond_of(text_of(talcite::json::member(each, "bond")));

        if (!one || !bond) continue;

        made.push_back(Acquainted{std::move(*one), *bond, text_of(talcite::json::member(each, "print"))});
    }

    return made;
}

// The reason for a refusal or a trouble in words for a person; an unknown code (a system message,
// a network trouble) and an empty one are returned as they came.
std::string reason_of(const std::string& code) {
    static const std::set<std::string_view> known{
        "bad",     "unknown",  "revoked",   "expired",   "exhausted", "denied",      "version",   "forgotten",
        "paused",  "stalled",  "crowded",   "changed",   "nowhere",   "no-space",    "unreachable", "not-serving",
        "not-taking", "unknown-ask", "done", "cancelled", "empty", "no-library", "no-friendship", "unknown-friend",
        "wrong-key"};

    if (!known.contains(code)) return code;

    return Lang::instance().get("reason", code);
}

// The name of the friend who is the person `person` (an invitation knows who took it by the
// person's id), or nothing when no friend is.
std::string person_named(const Seen& seen, const std::string& person) {
    for (const Acquainted& one : seen.friends)
        if (!person.empty() && one.known.person == person) return one.known.name;

    return {};
}

}
