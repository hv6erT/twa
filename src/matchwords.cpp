#include "matchwords.hpp"

#include <string>

#include "text.hpp"

// Words of the windows that suggest and match a card (the candidates, the card, the identity
// window, the info sheet): where a suggestion came from and the key of a confidence level.
namespace twa::ui {

// The "Sources:" line next to a suggestion, in the candidates window and in the card: every source
// that contributed to it, by its name from `Lang` and the address of its entry, in the order of the
// settings. Empty when no source contributed.
std::string credited(const std::vector<shelf::Origin>& from, const Lang& said) {
    std::string listed;

    for (const shelf::Origin& one : from) {
        if (!listed.empty()) listed += " · ";

        listed += said.get("sources", one.source);

        if (!one.address.empty()) listed += " " + one.address;
    }

    return listed.empty() ? std::string{} : filled(said.get("card", "whence"), {listed});
}

// The `Lang` key of a confidence level, under "plan" "confidence" for its word and under
// "twa.confidence." for its colors in the skin.
const char* confident(shelf::Confidence level) {
    switch (level) {
        case shelf::Confidence::full: return "full";
        case shelf::Confidence::high: return "high";
        case shelf::Confidence::medium: return "medium";
        case shelf::Confidence::low: return "low";
        case shelf::Confidence::minimal: return "minimal";
    }

    return "minimal";
}

}
