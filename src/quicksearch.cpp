#include "twa/quicksearch.hpp"

#include <algorithm>
#include <utility>

#include "text.hpp"

// The quick search of a panel (Ctrl+S, as in Midnight Commander): the text typed so far and
// whether the search goes on, and where the cursor should go for it. It holds no table and moves
// nothing: it answers with a row, and the panel puts the cursor there. The rows it searches are
// the names of the panel, lowercased once (`lows`), from row `first` on, so that `..` is never a
// match. It does not decide when it ends either: the panel ends it on a move by hand in the table
// (`ScrollEvent::by_hand`), on Esc and in another directory. That makes it a value that is checked
// without a panel.
namespace twa::ui {

// The search key's first press: the search goes on with an empty text, so that the letters that
// follow go to it and not to the command line.
void QuickSearch::start() {
    text_.clear();
    active_ = true;
}

// Ends the search and forgets its text.
void QuickSearch::stop() {
    text_.clear();
    active_ = false;
}

// The text is now `given`: the row of the first name that starts with it, ignoring the case of
// ASCII letters, or nothing when none does (the cursor stays). A text that extends the one before
// goes on from the row under the cursor, `now`: the cursor stands on a match of the shorter text,
// the first one or the one the search key went on to, and a match of the longer one is also a
// match of the shorter. Any other text starts from the top. An empty text ends the search.
std::optional<std::size_t> QuickSearch::typed(std::string given, const std::vector<std::string>& lows, std::size_t first,
                                              std::optional<std::size_t> now) {
    const std::string wanted = lowered(given);
    const bool extends = !text_.empty() && given.starts_with(text_);
    const std::size_t from = extends && now.has_value() ? std::max(first, *now) : first;

    std::optional<std::size_t> made;

    if (!wanted.empty())
        for (std::size_t at = from; at < lows.size(); ++at)
            if (lows[at].starts_with(wanted)) {
                made = at;

                break;
            }

    text_ = std::move(given);
    active_ = !text_.empty();

    return made;
}

// The search key during a search: the row of the next name after `now` that starts with the text,
// from the top again after the last; without a cursor, the first match. Nothing without a text or
// a match.
std::optional<std::size_t> QuickSearch::next(const std::vector<std::string>& lows, std::size_t first,
                                             std::optional<std::size_t> now) const {
    if (text_.empty() || lows.empty()) return std::nullopt;

    const std::string wanted = lowered(text_);
    const std::size_t from = now.value_or(lows.size() - 1);

    for (std::size_t step = 1; step <= lows.size(); ++step) {
        const std::size_t at = (from + step) % lows.size();

        if (at >= first && lows[at].starts_with(wanted)) return at;
    }

    return std::nullopt;
}

}
