#include "twa/quickfilter.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <utility>

// The quick filter of a panel (Ctrl+F): the text typed so far and the filter from before it, and
// the filter the panel shows for the text. Like `QuickSearch` it is a value: it holds no table,
// filters nothing itself and is checked without a panel. The panel applies the filter it answers
// with, and decides what ends it (Enter, Esc, another directory, the Filter window).
namespace twa::ui {

namespace {

// The signs that stand for something in a name pattern (order.hpp): the quick filter writes them
// in brackets, so that they stand for themselves.
bool patterned(char sign) { return sign == '*' || sign == '?' || sign == '[' || sign == ';'; }

}

// The quick filter key's first press: the filter from before is kept, for Esc to bring back, and
// the text starts as that filter's when it was a quick filter's (`phrase_of`), so that it can be
// shortened, changed or erased; a pattern from the Filter window starts with none.
void QuickFilter::start(Filter now) {
    text_ = phrase_of(now.pattern).value_or(std::string{});
    before_ = std::move(now);
}

// The text is now `given`, and the answer is the filter to show: the one from before with the text
// anywhere in a name as its pattern, files and folders alike and case aside, its signs taken as
// they are (`phrased`); what the filter asks the card stays. Without text it is the one from before
// without a name pattern when that was a quick filter's, so that erasing the text and Enter take
// it away; a pattern from the Filter window stays. Outside a quick filter there is no answer.
std::optional<Filter> QuickFilter::typed(std::string given) {
    if (!before_) return std::nullopt;

    text_ = std::move(given);

    Filter made = *before_;

    if (phrase_of(made.pattern)) made.pattern.clear();

    if (!text_.empty()) {
        made.pattern = phrased(text_);
        made.only = false;
        made.exact = false;
    }

    return made;
}

// Ends the quick filter and gives the filter from before it, which Esc brings back and Enter
// compares with what stays; nothing when there was no quick filter.
std::optional<Filter> QuickFilter::ended() {
    text_.clear();

    return std::exchange(before_, std::nullopt);
}


// The name pattern of the quick filter's text: the text anywhere in a name, its signs of a pattern
// in brackets ("a;b" is "*a[;]b*").
std::string phrased(std::string_view text) {
    std::string made = "*";

    for (const char each : text) {
        if (patterned(each)) made += std::string{"["} + each + "]";
        else made += each;
    }

    return made + "*";
}

// The quick filter's text a name pattern was made from (`phrased`), or nothing for a pattern of
// another shape: one written in the Filter window, with signs of its own. "**" is the empty text,
// which matches every name as no pattern does.
std::optional<std::string> phrase_of(std::string_view pattern) {
    if (pattern.size() < 2 || pattern.front() != '*' || pattern.back() != '*') return std::nullopt;

    const std::string_view inner = pattern.substr(1, pattern.size() - 2);

    std::string made;

    for (std::size_t at = 0; at < inner.size(); ++at) {
        const char each = inner[at];

        if (each == '[') {
            if (at + 2 >= inner.size() || !patterned(inner[at + 1]) || inner[at + 2] != ']') return std::nullopt;

            made += inner[at + 1];
            at += 2;
        } else if (patterned(each)) {
            return std::nullopt;
        } else {
            made += each;
        }
    }

    return made;
}

}
