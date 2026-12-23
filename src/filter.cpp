#include "filter.hpp"

#include <ctime>
#include <utility>
#include <vector>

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

// The bytes `text` gives: a number (a decimal part after "," or "."), and after it, a space
// between or not, a unit of 1024 (B, KB, MB, GB, TB, or K, M, G, T, any case); no unit is bytes.
// None for anything else.
std::optional<std::uint64_t> size_given(std::string_view text) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);

    std::size_t at = 0;
    double value = 0;
    double scale = 0;
    bool digits = false;

    for (; at < text.size(); ++at) {
        const char one = text[at];

        if (one >= '0' && one <= '9') {
            digits = true;

            if (scale == 0) {
                value = value * 10 + (one - '0');
            } else {
                value += (one - '0') * scale;
                scale /= 10;
            }
        } else if ((one == ',' || one == '.') && scale == 0) {
            scale = 0.1;
        } else {
            break;
        }
    }

    if (!digits) return std::nullopt;

    std::string unit;

    for (const char one : text.substr(at))
        if (one != ' ') unit += static_cast<char>(one >= 'A' && one <= 'Z' ? one - 'A' + 'a' : one);

    if (unit.size() == 2 && unit.back() == 'b') unit.pop_back();

    constexpr std::string_view units = "bkmgt";
    const std::size_t power = unit.empty() ? 0 : unit.size() == 1 ? units.find(unit.front()) : std::string_view::npos;

    if (power == std::string_view::npos) return std::nullopt;

    for (std::size_t step = 0; step < power; ++step) value *= 1024;

    if (value >= 18446744073709551615.0) return std::nullopt;

    return static_cast<std::uint64_t>(value);
}

// The moment `text` gives, for the bound of a change: a day ("1.12.2026" or "2026-12-01", this
// computer's midnight, or with `through` the last moment of that day), or days back from `now`
// ("7 days", "7 dni", "7 d"). None for anything else.
std::optional<std::chrono::system_clock::time_point> moment_given(std::string_view text, std::chrono::system_clock::time_point now, bool through) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);

    std::vector<int> numbers;
    std::vector<char> between;
    std::string word;

    for (std::size_t at = 0; at < text.size();) {
        if (text[at] >= '0' && text[at] <= '9') {
            if (!word.empty()) return std::nullopt;

            int made = 0;
            std::size_t digits = 0;

            for (; at < text.size() && text[at] >= '0' && text[at] <= '9' && digits < 6; ++at, ++digits) made = made * 10 + (text[at] - '0');

            numbers.push_back(made);
        } else if ((text[at] == '.' || text[at] == '-') && word.empty()) {
            between.push_back(text[at++]);
        } else if (text[at] == ' ') {
            ++at;
        } else {
            word += text[at++];
        }
    }

    if (numbers.size() == 1 && between.empty()) {
        const std::string folded = tal::text::folded(word);

        if (folded != "d" && folded != "dni" && folded != "dzień" && folded != "day" && folded != "days") return std::nullopt;

        return now - std::chrono::days{numbers.front()};
    }

    if (numbers.size() != 3 || between.size() != 2 || between[0] != between[1] || !word.empty()) return std::nullopt;

    const bool iso = between[0] == '-';
    const std::chrono::year_month_day day{std::chrono::year{iso ? numbers[0] : numbers[2]}, std::chrono::month{static_cast<unsigned>(numbers[1])},
                                          std::chrono::day{static_cast<unsigned>(iso ? numbers[2] : numbers[0])}};

    if (!day.ok()) return std::nullopt;

    std::tm fields{};

    fields.tm_year = static_cast<int>(day.year()) - 1900;
    fields.tm_mon = static_cast<int>(static_cast<unsigned>(day.month())) - 1;
    fields.tm_mday = static_cast<int>(static_cast<unsigned>(day.day())) + (through ? 1 : 0);
    fields.tm_isdst = -1;

    const std::time_t midnight = std::mktime(&fields);

    if (midnight == static_cast<std::time_t>(-1)) return std::nullopt;

    const auto made = std::chrono::system_clock::from_time_t(midnight);

    return through ? made - std::chrono::milliseconds{1} : made;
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
// filter with its fault, admitting everything. The `conditions` bound what it admits further: the
// size of a file (`size_given`) and the day of the change (`moment_given`, "7 days" counted back
// from `now`); a bound that cannot be read leaves the filter `unreadable`, admitting everything.
// The content of files is found as the text is (case, marks and an expression alike, a mask as
// text), by a filter of its own (`found_in`).
Filter::Filter(std::string text, Filtering how, Conditions conditions, std::chrono::system_clock::time_point now) : text_(std::move(text)), how_(how), conditions_(std::move(conditions)) {
    const auto bound = [this](const std::string& given, Unreadable which, auto read) {
        if (given.empty() || unreadable_ != Unreadable::none) return decltype(read(given)){};

        auto made = read(given);

        if (!made) unreadable_ = which;

        return made;
    };

    least_ = bound(conditions_.least, Unreadable::least, [](const std::string& one) { return size_given(one); });
    most_ = bound(conditions_.most, Unreadable::most, [](const std::string& one) { return size_given(one); });
    since_ = bound(conditions_.since, Unreadable::since, [now](const std::string& one) { return moment_given(one, now, false); });
    until_ = bound(conditions_.until, Unreadable::until, [now](const std::string& one) { return moment_given(one, now, true); });

    if (!conditions_.content.empty()) {
        Filtering searched = how_;

        searched.matching = how_.matching == Matching::pattern ? Matching::pattern : Matching::text;
        searched.inverted = false;
        searched.folders = false;
        content_ = std::make_shared<const Filter>(conditions_.content, searched);
    }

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

// Every find in `name` in turn, as bytes of it: the whole find first, then each group of the
// expression (empty where it took no part). None for a mask, and none with a fault or without text.
std::vector<std::vector<Filter::Reach>> Filter::matches(std::string_view name) const {
    std::vector<std::vector<Reach>> made;

    if (wanted_.empty() || fault_ || how_.matching == Matching::mask) return made;

    const Seen one = seen(name);

    if (how_.matching == Matching::text) {
        for (std::size_t at = one.units.find(wanted_); at != std::wstring::npos; at = one.units.find(wanted_, at + wanted_.size())) made.push_back({Reach{one.at[at], one.at[at + wanted_.size()]}});

        return made;
    }

    for (auto at = std::wsregex_iterator{one.units.begin(), one.units.end(), *pattern_}; at != std::wsregex_iterator{}; ++at) {
        std::vector<Reach> groups;

        for (std::size_t group = 0; group < at->size(); ++group) {
            const auto from = static_cast<std::size_t>((*at)[group].matched ? at->position(group) : at->position());
            const auto many = static_cast<std::size_t>(at->length(group));

            groups.push_back(Reach{one.at[from], one.at[from + many]});
        }

        made.push_back(std::move(groups));
    }

    return made;
}

// Whether the entry stays in sight: everything with a fault or a bound that cannot be read; a
// folder when folders stay; else whether the filter finds its name (any without text), or,
// inverted, whether it does not, and it fits the bounds of the conditions (`fits`).
bool Filter::admits(const tal::fs::Entry& one) const {
    if (!sound() || (how_.folders && foldered(one))) return true;

    return (wanted_.empty() || found(one.where.name()).has_value() != how_.inverted) && fits(one);
}

// Whether a search keeps `one` (`Filtering::deep`, `searches_contents`): the filter finds its name
// (or, inverted, does not; any name without text), folders as any other entry but for a bound of
// size, which only files have, and it fits the conditions (`fits`); nothing for a filter that is
// not sound.
bool Filter::keeps(const tal::fs::Entry& one) const {
    if (!sound()) return false;

    if (foldered(one) && (least_ || most_)) return false;

    return (wanted_.empty() || found(one.where.name()).has_value() != how_.inverted) && fits(one);
}

// Whether `one` fits the bounds of the conditions: a file's size (a folder has none to bound) and
// the day of its change.
bool Filter::fits(const tal::fs::Entry& one) const {
    if (!foldered(one) && ((least_ && one.size < *least_) || (most_ && one.size > *most_))) return false;

    return !(since_ && one.modified < *since_) && !(until_ && one.modified > *until_);
}

// Where in `line`, a line of a file's content, the condition of content finds its text
// (`Filter::found`); nothing without that condition.
std::optional<std::vector<tal::Mark>> Filter::found_in(std::string_view line) const {
    if (content_ == nullptr) return std::nullopt;

    return content_->found(line);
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
