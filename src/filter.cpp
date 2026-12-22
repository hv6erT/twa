#include "filter.hpp"

#include <utility>

#include "tal/text.hpp"

#include "said.hpp"

namespace twa {

namespace {

// Whether `one` is a folder or a link to one.
bool foldered(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// One character of a name or of the filter's text as the filter compares it: without its marks
// unless they count (`Filtering::unmarked`), folded unless the case counts.
std::string compared(std::string_view one, const Filtering& how) {
    std::string made{how.unmarked ? tal::text::unmarked(one) : std::string{one}};

    return how.cased ? made : tal::text::folded(made);
}

// The mask as an expression: "*" any run of characters, "?" one character (a pair of surrogates
// too, as Windows writes a character past the first plane), anything else itself.
std::wstring masked(std::wstring_view mask) {
    constexpr std::wstring_view special = L"\\^$.|+()[]{}";
    std::wstring made;

    for (const wchar_t one : mask) {
        if (one == L'*') {
            made += L".*";
        } else if (one == L'?') {
            made += L"(?:[\\uD800-\\uDBFF][\\uDC00-\\uDFFF]|.)";
        } else {
            if (special.find(one) != std::wstring_view::npos) made += L'\\';

            made += one;
        }
    }

    return made;
}

// The masks of `text`, parted by ";" (the spaces around each left out, an empty one skipped), as
// one expression that fits a name any of them fits (`masked`).
std::wstring masks_joined(std::wstring_view text) {
    std::wstring made;

    for (std::size_t from = 0; from <= text.size();) {
        const std::size_t end = std::min(text.find(L';', from), text.size());
        std::wstring_view one = text.substr(from, end - from);

        while (!one.empty() && one.front() == L' ') one.remove_prefix(1);
        while (!one.empty() && one.back() == L' ') one.remove_suffix(1);

        if (!one.empty()) made += (made.empty() ? L"" : L"|") + masked(one);

        from = end + 1;
    }

    return L"(?:" + made + L")";
}

}

// Why an expression does not compile, in words.
std::string fault_said(std::regex_constants::error_type fault) {
    if (fault == std::regex_constants::error_paren) return said::filter::paren();
    if (fault == std::regex_constants::error_brack) return said::filter::brack();
    if (fault == std::regex_constants::error_brace || fault == std::regex_constants::error_badbrace) return said::filter::brace();
    if (fault == std::regex_constants::error_badrepeat) return said::filter::repeat();
    if (fault == std::regex_constants::error_escape) return said::filter::escape();
    if (fault == std::regex_constants::error_range) return said::filter::range();

    return said::filter::wrong();
}

// The name of a way of matching in the settings: "text", "mask" or "pattern".
std::string_view matching_name(Matching one) {
    switch (one) {
        case Matching::mask: return "mask";
        case Matching::pattern: return "pattern";
        case Matching::text: break;
    }

    return "text";
}

// The way of matching named `name` in the settings; any other name is `Matching::text`.
Matching matching_of(std::string_view name) {
    if (name == "mask") return Matching::mask;
    if (name == "pattern") return Matching::pattern;

    return Matching::text;
}

// The filter of `text` as `how` says: a name holding the text (`Matching::text`), a whole name the
// mask fits, or one of the masks parted by ";" (`Matching::mask`, `masks_joined`), or a name in
// which the expression (ECMAScript) finds something (`Matching::pattern`). The name and the text
// are compared character by character without case and marks when those do not count; in an
// expression a character after "\" stays as written. An expression that does not compile leaves the
// filter with its fault, admitting everything.
Filter::Filter(std::string text, Filtering how) : text_(std::move(text)), how_(how) {
    std::string made;

    for (std::size_t at = 0; at < text_.size();) {
        const std::size_t from = at;

        (void)tal::text::decoded(text_, at);

        const std::string_view one = std::string_view{text_}.substr(from, at - from);

        if (how_.matching == Matching::pattern && one == "\\" && at < text_.size()) {
            const std::size_t next = at;

            (void)tal::text::decoded(text_, at);
            made += one;
            made += std::string_view{text_}.substr(next, at - next);

            continue;
        }

        made += compared(one, how_);
    }

    wanted_ = tal::text::wide(made);

    if (how_.matching == Matching::text) return;

    try {
        pattern_ = std::make_shared<const std::wregex>(how_.matching == Matching::mask ? masks_joined(wanted_) : wanted_, std::regex_constants::ECMAScript);
    } catch (const std::regex_error& failed) {
        fault_ = failed.code();
    }
}

// Where in `name` the filter finds its text, as marks of the part "hit" over the bytes of the name;
// none for a mask, which fits the whole name. Nothing when it finds nothing; no marks for a filter
// without text or with a fault, which finds everything.
std::optional<std::vector<tal::Mark>> Filter::found(std::string_view name) const {
    if (wanted_.empty() || fault_) return std::vector<tal::Mark>{};

    const Seen one = seen(name);
    std::vector<tal::Mark> made;

    if (how_.matching == Matching::text) {
        for (std::size_t at = one.units.find(wanted_); at != std::wstring::npos; at = one.units.find(wanted_, at + wanted_.size()))
            made.push_back(tal::Mark{one.at[at], one.at[at + wanted_.size()], "hit", {}});

        if (made.empty()) return std::nullopt;

        return made;
    }

    if (how_.matching == Matching::mask) {
        if (!std::regex_match(one.units, *pattern_)) return std::nullopt;

        return made;
    }

    if (!std::regex_search(one.units, *pattern_)) return std::nullopt;

    for (auto at = std::wsregex_iterator{one.units.begin(), one.units.end(), *pattern_}; at != std::wsregex_iterator{}; ++at) {
        const auto from = static_cast<std::size_t>(at->position());
        const auto many = static_cast<std::size_t>(at->length());

        if (many != 0) made.push_back(tal::Mark{one.at[from], one.at[from + many], "hit", {}});
    }

    return made;
}

// Whether the entry stays in sight: everything without text or with a fault; a folder when folders
// stay; else whether the filter finds its name, or, inverted, whether it does not.
bool Filter::admits(const tal::fs::Entry& one) const {
    if (wanted_.empty() || fault_ || (how_.folders && foldered(one))) return true;

    return found(one.where.name()).has_value() != how_.inverted;
}

// Whether the filter finds the name of `one` (or, inverted, does not), folders as any other entry:
// what a search in depth keeps (`Filtering::deep`); nothing without text or with a fault.
bool Filter::names(const tal::fs::Entry& one) const {
    if (wanted_.empty() || fault_) return false;

    return found(one.where.name()).has_value() != how_.inverted;
}

// The name as the filter compares it: each character `compared`, in units of a wide string, with
// where in the name each unit's character begins and, last, the name's end.
Filter::Seen Filter::seen(std::string_view name) const {
    Seen made;

    for (std::size_t at = 0; at < name.size();) {
        const std::size_t from = at;

        (void)tal::text::decoded(name, at);

        for (const wchar_t unit : tal::text::wide(compared(name.substr(from, at - from), how_))) {
            made.units += unit;
            made.at.push_back(from);
        }
    }

    made.at.push_back(name.size());

    return made;
}

}
