#include "twa/order.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/collate.hpp"
#include "talcite/encoding.hpp"
#include "twa/lang.hpp"
#include "text.hpp"

namespace twa::ui {

namespace {

using talcite::fs::Entry;
using talcite::fs::Kind;

// The rank of an entry: a folder, then (when so set) an executable, then the rest. This split comes
// before the key and is not reversed, as in MC (MY_ISDIR in dir.c gives 2/1/0 and compares it
// before the key, while reversing multiplies only the result of the key).
int ranked(const Entry& one, bool runnable) {
    if (one.kind == Kind::folder) return 2;

    return runnable && one.attributes.executable ? 1 : 0;
}

// The collation texts sort by: the alphabet of the program's language, so that "Łódź" stands after
// "Lublin" in Polish, or, when the comparison is case-sensitive, the code points, uppercase first, as
// the bytes in Midnight Commander; in both numbers are numbers, "Part 2" before "Part 10".
talcite::Collation collated(const Sort& how) {
    return talcite::Collation{Lang::instance().code(), talcite::CollationShape{.numeric = true, .exact = how.exact}};
}

// The sort key of a text: from the keys remembered between sorts when there are any (`SortKeys`),
// otherwise computed.
std::string key_of(const std::string& text, const talcite::Collation& by, SortKeys* keys) { return keys != nullptr ? keys->key(text, by) : by.key(text); }

// The text an entry sorts by: the extension for `Order::extension`, otherwise the name, as the sort
// key of the collation (`collated`).
std::string keyed(const Entry& one, Order order, const talcite::Collation& by, SortKeys* keys) {
    if (order == Order::extension) return key_of(talcite::fs::to_string(one.where.extension()), by, keys);

    return key_of(talcite::fs::to_string(one.where.filename()), by, keys);
}

// The key of an entry, computed once before sorting: the rank, the key text and, when sorting by
// extension or by the card, the name for equal keys. Building these strings in every comparison
// would be costly: a hundred thousand entries take close to two million comparisons. For an order
// by the card the key is the facet: whether the entry is a shelf item, and its text or number when
// the item has one.
struct Keyed {
    int rank = 0;
    std::string key;
    std::string title;
    std::string name;
    std::size_t at = 0;
    bool item = false;
    bool known = false;
    std::int64_t number = 0;
};

// The order by the card: the shelf items first, all of them together whether folder or file, and
// among them those with a value before those without one, which keep their place at the end in
// either direction. The value orders them (`Sort::reverse` reverses it); equal values and items
// without one go by the title the panel shows (`Facet::title`), as the eye reads the column, and
// only then by name. The entries that are no items (a stray file in a library root) follow in the
// order of Midnight Commander, by name.
int faced(const Keyed& one, const Keyed& two, bool reverse, bool texted) {
    if (one.item != two.item) return one.item ? -1 : 1;

    if (!one.item) {
        if (one.rank != two.rank) return one.rank > two.rank ? -1 : 1;

        return one.name.compare(two.name);
    }

    if (one.known != two.known) return one.known ? -1 : 1;

    if (one.known) {
        const int told = texted ? one.key.compare(two.key) : (one.number < two.number ? -1 : (one.number > two.number ? 1 : 0));

        if (told != 0) return reverse ? -told : told;
    }

    if (const int titled = one.title.compare(two.title); titled != 0) return titled;

    return one.name.compare(two.name);
}

// The patterns of a filter: separated by semicolons outside brackets (`[;]` is one character; a
// bracket never closed stands for itself, as in `matched`), each without the spaces around it, an
// empty one left out. A pattern that starts with an exclamation
// mark leaves out what it matches (`Filter::pattern`).
std::vector<std::string_view> split(std::string_view all) {
    std::vector<std::string_view> made;

    std::size_t from = 0;
    bool bracketed = false;

    for (std::size_t at = 0; at <= all.size(); ++at) {
        if (at < all.size()) {
            if (all[at] == '[' && !bracketed) bracketed = all.find(']', at + 1) != std::string_view::npos;
            else if (all[at] == ']') bracketed = false;

            if (all[at] != ';' || bracketed) continue;
        }

        std::string_view one = all.substr(from, at - from);

        while (!one.empty() && one.front() == ' ') one.remove_prefix(1);
        while (!one.empty() && one.back() == ' ') one.remove_suffix(1);

        if (!one.empty()) made.push_back(one);

        from = at + 1;
    }

    return made;
}

// Compares the key alone: name and extension as text (the extension, and the name when those are
// equal), size and time as numbers. `Order::none` compares nothing, so the order from disk stays.
int compared(const Keyed& one, const Keyed& two, const Entry& first, const Entry& second, const Sort& how) {
    switch (how.order) {
        case Order::none: return 0;
        case Order::size:
            return first.size < second.size ? -1 : (first.size > second.size ? 1 : 0);
        case Order::modified:
            return first.modified < second.modified ? -1 : (first.modified > second.modified ? 1 : 0);
        default: break;
    }

    const int told = one.key.compare(two.key);

    if (told != 0 || how.order == Order::name) return told;

    return one.name.compare(two.name);
}

}

// The sort key stands in the settings and in the state as a word, not a number, since people read
// and write those files. The words in the order of the sort window.
const std::array<std::pair<Order, const char*>, 11>& order_words() {
    static constexpr std::array<std::pair<Order, const char*>, 11> words{{{Order::name, "name"},
                                                                          {Order::extension, "extension"},
                                                                          {Order::size, "size"},
                                                                          {Order::modified, "written"},
                                                                          {Order::title, "title"},
                                                                          {Order::year, "year"},
                                                                          {Order::genre, "genre"},
                                                                          {Order::runtime, "runtime"},
                                                                          {Order::rated, "rated"},
                                                                          {Order::state, "state"},
                                                                          {Order::none, "none"}}};

    return words;
}

// The order named by a word; an unknown word means by name.
Order worded_order(std::string_view said) {
    for (const auto& [order, name] : order_words())
        if (said == name) return order;

    return Order::name;
}

// The word for an order.
const char* order_word(Order order) {
    for (const auto& [one, name] : order_words())
        if (one == order) return name;

    return "name";
}

// Whether the order reads the card of a shelf item or the lens rather than the entry on the disk.
bool carded(Order order) {
    switch (order) {
        case Order::title:
        case Order::year:
        case Order::genre:
        case Order::runtime:
        case Order::rated:
        case Order::state: return true;
        default: return false;
    }
}

// The name of an order for the sort window and the options, from `Lang`: sort.<word>, and for an
// order by the card sort.card.<word>, short enough for a choice (sort.title is the window's title).
const std::string& order_named(Order order) {
    const Lang& said = Lang::instance();

    return carded(order) ? said.get("sort", "card", order_word(order)) : said.get("sort", order_word(order));
}

// The sort key of `text` in the collation `by`, computed once and remembered: a sort key walks the
// text through the tables of the alphabet, the most costly part of sorting a large folder by name,
// and the same names come back at every re-sort and refresh. Keys of another collation (the
// language or the case sensitivity changed) are forgotten first.
const std::string& SortKeys::key(const std::string& text, const talcite::Collation& by) {
    if (by.language() != language_ || by.shape().numeric != shape_.numeric || by.shape().exact != shape_.exact) {
        keys_.clear();
        language_ = by.language();
        shape_ = by.shape();
    }

    if (const auto found = keys_.find(text); found != keys_.end()) return found->second;

    return keys_.emplace(text, by.key(text)).first->second;
}

// Keeps the memory in proportion to a folder of `many` entries: keys of names long gone (another
// folder, files renamed over many refreshes) are dropped all at once when they far outnumber it.
void SortKeys::bounded(std::size_t many) {
    if (keys_.size() > 2 * many + 1024) keys_.clear();
}

// Forgets every key.
void SortKeys::clear() { keys_.clear(); }

// The order of MC: folders before files (and executables before the others, when so set), within a
// rank by key, and `Sort::reverse` reverses the key alone. The ".." entry is not sorted: it always
// stands first and is added separately. The sort is stable, so that `Order::none` really keeps the
// order from disk and equal keys do not jump around on every re-sort.
// It takes a range, not the whole vector: a re-sort in place must skip the ".." at the head, while
// new content arrives still without it. Both are the same order, hence one function. An order by
// the card asks `facets` for the value of every entry once (`faced`); without them no entry is an
// item, and the order falls back to that of Midnight Commander by name. Texts compare in the order
// of the program's language unless the comparison is case-sensitive (`collated`). The keys of the
// texts come from `remembered` when the caller keeps them between sorts (`SortKeys`).
void sorted(std::vector<Entry>::iterator from, std::vector<Entry>::iterator upto,
            const Sort& how, const Facets* facets, SortKeys* remembered) {
    const bool named = how.order == Order::name || how.order == Order::extension;
    const bool faceted = carded(how.order);
    const talcite::Collation by = collated(how);
    const bool texted = how.order == Order::title || how.order == Order::genre || how.order == Order::rated;

    if (remembered != nullptr) remembered->bounded(static_cast<std::size_t>(upto - from));

    std::vector<Keyed> keys;
    keys.reserve(static_cast<std::size_t>(upto - from));

    for (auto at = from; at != upto; ++at) {
        Keyed one;
        one.rank = ranked(*at, how.runnable);
        one.at = keys.size();

        if (named) one.key = keyed(*at, how.order, by, remembered);
        if (how.order == Order::extension || faceted) one.name = keyed(*at, Order::name, by, remembered);

        if (faceted && facets != nullptr) {
            const Facet got = facets->faceted(*at, how.order);

            one.item = got.item;

            if (got.title.has_value()) one.title = key_of(*got.title, by, remembered);

            if (texted && got.text.has_value() && !got.text->empty()) {
                one.known = true;
                one.key = key_of(*got.text, by, remembered);
            } else if (!texted && got.number.has_value()) {
                one.known = true;
                one.number = *got.number;
            }
        }

        keys.push_back(std::move(one));
    }

    // The places are sorted, not the keys: a place moves as a number, a key with its strings.
    std::vector<std::size_t> order(keys.size());

    for (std::size_t at = 0; at < order.size(); ++at) order[at] = at;

    std::stable_sort(order.begin(), order.end(), [&how, &keys, from, faceted, texted](std::size_t first, std::size_t second) {
        const Keyed& one = keys[first];
        const Keyed& two = keys[second];

        if (faceted) return faced(one, two, how.reverse, texted) < 0;

        const int rank = one.rank - two.rank;

        if (rank != 0) return rank > 0;

        const int told = compared(one, two, *(from + static_cast<std::ptrdiff_t>(one.at)),
                                  *(from + static_cast<std::ptrdiff_t>(two.at)), how);

        return how.reverse ? told > 0 : told < 0;
    });

    std::vector<Entry> placed;
    placed.reserve(keys.size());

    for (const std::size_t at : order) placed.push_back(std::move(*(from + static_cast<std::ptrdiff_t>(at))));

    std::move(placed.begin(), placed.end(), from);
}

// A filter as in MC, made ready once for a whole listing: the patterns are split and, unless the
// case counts, lowered here, not again for every entry. Several patterns separated by semicolons
// let through what any of them matches, and one with an exclamation mark in front leaves out what
// it matches (`split`): `*.mkv;*.mp4;!*sample*`. A lone exclamation mark means nothing.
Patterns::Patterns(const Filter& how) : open_(how.pattern.empty()), only_(how.only), exact_(how.exact) {
    for (const std::string_view each : split(how.pattern)) {
        if (each.front() == '!') {
            if (each.size() > 1) unwanted_.push_back(exact_ ? std::string{each.substr(1)} : lowered(std::string{each.substr(1)}));

            continue;
        }

        wanted_.push_back(exact_ ? std::string{each} : lowered(std::string{each}));
    }
}

// Whether an entry passes: an empty pattern lets everything through, folders always pass when the
// filter applies to files only (`Filter::only`), and exclusions alone leave out only what they
// match.
bool Patterns::passes(const Entry& one) const {
    if (open_) return true;
    if (only_ && one.kind == Kind::folder) return true;

    const std::string name = talcite::fs::to_string(one.where.filename());
    const std::string said = exact_ ? name : lowered(name);

    for (const std::string& each : unwanted_)
        if (matched(said, each)) return false;

    if (wanted_.empty()) return true;

    return std::any_of(wanted_.begin(), wanted_.end(), [&said](const std::string& each) { return matched(said, each); });
}

// Whether a filter asks the card of a shelf item, besides the name: the marks it leaves out, the
// genres, the years, the running time or the age rating.
bool carded(const Filter& how) {
    return !how.dropped.empty() || !how.genres.empty() || how.years.from || how.years.upto || how.minutes.from || how.minutes.upto ||
           !how.rated.empty();
}

// What the card and the lens say of an entry, against the card part of a filter (`carded`): the
// mark of the lens must not be one left out (an entry the lens has not spoken of yet waits
// outside), one of the genres asked for must be among the entry's, its years must reach into the
// years asked for (a series running 1976–1987 is a film of the eighties too), and the running time
// and the age rating must be as asked. What the card does not say does not pass what is asked of
// it.
bool passed(const Carded& one, const Filter& how) {
    if (!how.dropped.empty() && (!one.mark || how.dropped.contains(*one.mark))) return false;

    if (!how.genres.empty() && std::none_of(how.genres.begin(), how.genres.end(), [&one](const std::string& wanted) {
            return std::find(one.genres.begin(), one.genres.end(), wanted) != one.genres.end();
        }))
        return false;

    if (how.years.from || how.years.upto) {
        if (!one.years.from) return false;

        const int last = one.years.upto.value_or(*one.years.from);

        if (how.years.from && last < *how.years.from) return false;
        if (how.years.upto && *one.years.from > *how.years.upto) return false;
    }

    if (how.minutes.from || how.minutes.upto) {
        if (!one.minutes) return false;
        if (how.minutes.from && *one.minutes < *how.minutes.from) return false;
        if (how.minutes.upto && *one.minutes > *how.minutes.upto) return false;
    }

    return how.rated.empty() || one.rated == how.rated;
}

// The marks of the lens stand in the state as words, the names of their roles in the skin
// (`twa.state.tidy`), in the order of urgency the panel shows them in.
const std::array<std::pair<Mark, const char*>, 6>& mark_words() {
    static constexpr std::array<std::pair<Mark, const char*>, 6> words{{{Mark::tidy, "tidy"},
                                                                        {Mark::certain, "certain"},
                                                                        {Mark::proposed, "proposed"},
                                                                        {Mark::doubtful, "doubtful"},
                                                                        {Mark::clashing, "clashing"},
                                                                        {Mark::unknown, "unknown"}}};

    return words;
}

// The mark named by a word, or nothing for a word that names none.
std::optional<Mark> worded_mark(std::string_view said) {
    for (const auto& [mark, name] : mark_words())
        if (said == name) return mark;

    return std::nullopt;
}

// The word for a mark.
const char* mark_word(Mark mark) {
    for (const auto& [one, name] : mark_words())
        if (one == mark) return name;

    return "unknown";
}


// Matches a name against a shell pattern: * any run, ? any character, [abc] and [a-z] one of the
// given, [!abc] one outside them; a [ that is never closed stands for itself. It works on
// characters as the screen shows them (clusters), not bytes, so ? consumes a whole ł, and a whole
// "e" with its accent in a name from macOS. A range in brackets compares single code points; a
// character of several (a letter with its accent) matches only when it stands in the brackets
// itself. Case-insensitive matching, when so set, passes both sides through `lowered`, which knows
// only ASCII, as MC does without help from the locale. Backtracking at * is done directly, without
// recursion.
bool matched(std::string_view name, std::string_view pattern) {
    std::size_t at = 0;
    std::size_t on = 0;
    std::size_t star = std::string_view::npos;
    std::size_t back = 0;

    // The character at `where`, a whole cluster, and the place after it.
    const auto stepped = [](std::string_view said, std::size_t& where) {
        const std::size_t began = where;

        where = talcite::cluster_after(said, where);

        return said.substr(began, where - began);
    };

    // The only code point of a character, or none for a character of several.
    const auto single = [](std::string_view one) -> std::optional<char32_t> {
        std::size_t at = 0;

        const char32_t made = talcite::utf8::decode(one, at);

        if (at != one.size()) return std::nullopt;

        return made;
    };

    while (at < name.size()) {
        if (on < pattern.size()) {
            if (pattern[on] == '*') {
                star = ++on;
                back = at;

                continue;
            }

            if (pattern[on] == '?') {
                ++on;
                (void)stepped(name, at);

                continue;
            }

            // A bracket without its closing one is an ordinary character, as in the shell.
            const std::size_t close = pattern[on] == '[' ? pattern.find(']', on + 1) : std::string_view::npos;

            if (close != std::string_view::npos) {
                std::size_t here = at;

                const std::string_view sign = stepped(name, here);
                const std::optional<char32_t> code = single(sign);

                std::size_t in = on + 1;

                const bool negated = in < close && pattern[in] == '!';

                if (negated) ++in;

                bool hit = false;

                while (in < close) {
                    const std::string_view low = stepped(pattern.substr(0, close), in);

                    if (in + 1 < close && pattern[in] == '-') {
                        ++in;

                        const std::string_view high = stepped(pattern.substr(0, close), in);
                        const std::optional<char32_t> from = single(low);
                        const std::optional<char32_t> upto = single(high);

                        if (code && from && upto && *from <= *code && *code <= *upto) hit = true;
                    } else if (low == sign) {
                        hit = true;
                    }
                }

                if (hit != negated) {
                    on = close + 1;
                    at = here;

                    continue;
                }
            } else {
                std::size_t here = at;
                std::size_t there = on;

                if (stepped(name, here) == stepped(pattern, there)) {
                    at = here;
                    on = there;

                    continue;
                }
            }
        }

        if (star == std::string_view::npos) return false;

        on = star;
        (void)stepped(name, back);
        at = back;
    }

    while (on < pattern.size() && pattern[on] == '*') ++on;

    return on == pattern.size();
}

}
