#include "sieve.hpp"

#include <algorithm>
#include <utility>

#include "tal/text.hpp"

// The filter of the card of media properties, and the sheet it leaves in sight. The filter's text
// is a list of terms parted by spaces: a word is found in the name, the value or the aside of a
// row, or in the name of its section or the title of its group (so "audio pl" keeps a whole
// Polish sound); text in quotes is one term with its spaces; a minus before a term leaves out the
// rows where it is found; "name=value" keeps the rows whose name begins with the one and value with
// the other. Letters are compared without their case and marks ("ł" is "l").
namespace twa {

namespace {

// A text as the filter compares it: each character without its marks and case, in units of a
// wide string, with where in the text each unit's character begins and, last, the text's end.
struct Seen {
    std::wstring units;
    std::vector<std::size_t> at;
};

// `text` as the filter compares it.
Seen seen(std::string_view text) {
    Seen made;

    for (std::size_t at = 0; at < text.size();) {
        const std::size_t from = at;

        (void)tal::text::decoded(text, at);

        for (const wchar_t unit : tal::text::wide(tal::text::folded(tal::text::unmarked(text.substr(from, at - from))))) {
            made.units += unit;
            made.at.push_back(from);
        }
    }

    made.at.push_back(text.size());

    return made;
}

// The terms of the filter's text: parted by spaces outside quotes, a quote opening and closing a
// run of text (to the end when it is not closed), the quotes themselves left out.
std::vector<std::pair<std::string, bool>> split(std::string_view text) {
    std::vector<std::pair<std::string, bool>> made;
    std::string current;
    bool quoted = false;
    bool inside = false;

    const auto ended = [&]() {
        if (!current.empty()) made.emplace_back(std::move(current), quoted);

        current.clear();
        quoted = false;
    };

    for (const char one : text) {
        if (one == '"') {
            inside = !inside;
            quoted = true;
        } else if (one == ' ' && !inside) {
            ended();
        } else {
            current += one;
        }
    }

    ended();

    return made;
}

}

// The filter of `text` (as the head of this file says).
PropertyFilter::PropertyFilter(std::string text) : text_(std::move(text)) {
    for (auto& [term, quoted] : split(text_)) {
        Term made;
        std::string_view rest = term;

        if (rest.size() > 1 && rest.front() == '-') {
            made.kind = Term::Kind::excluded;
            rest.remove_prefix(1);
        } else if (const std::size_t equal = rest.find('='); !quoted && equal != std::string_view::npos && equal > 0) {
            made.kind = Term::Kind::keyed;
            made.key = seen(rest.substr(0, equal)).units;
            rest.remove_prefix(equal + 1);
        }

        made.wanted = seen(rest).units;

        if (!made.wanted.empty() || made.kind == Term::Kind::keyed) terms_.push_back(std::move(made));
    }
}

// Whether the row `row`, in the section and group named by `context`, stays in sight: every word
// found in it or in its context, every "name=value" true of it, no term after a minus found.
bool PropertyFilter::admits(const std::vector<std::string_view>& context, const SheetRow& row) const {
    std::vector<std::wstring> parts;

    for (const std::string_view one : context) parts.push_back(seen(one).units);

    for (const std::string_view one : {std::string_view{row.label}, std::string_view{row.value}, std::string_view{row.aside}}) parts.push_back(seen(one).units);

    const auto anywhere = [&parts](const std::wstring& wanted) { return std::any_of(parts.begin(), parts.end(), [&wanted](const std::wstring& one) { return one.find(wanted) != std::wstring::npos; }); };

    for (const Term& term : terms_) {
        switch (term.kind) {
            case Term::Kind::word:
                if (!anywhere(term.wanted)) return false;

                break;
            case Term::Kind::excluded:
                if (anywhere(term.wanted)) return false;

                break;
            case Term::Kind::keyed:
                if (!seen(row.label).units.starts_with(term.key) || !seen(row.value).units.starts_with(term.wanted)) return false;

                break;
        }
    }

    return true;
}

// Where in `text` the words and the values of "name=value" are found, as marks of the part "hit"
// over its bytes, in order and not overlapping.
std::vector<tal::Mark> PropertyFilter::found(std::string_view text) const {
    const Seen one = seen(text);
    std::vector<std::pair<std::size_t, std::size_t>> spans;

    for (const Term& term : terms_) {
        if (term.kind == Term::Kind::excluded || term.wanted.empty()) continue;

        for (std::size_t at = one.units.find(term.wanted); at != std::wstring::npos; at = one.units.find(term.wanted, at + term.wanted.size()))
            spans.emplace_back(one.at[at], one.at[at + term.wanted.size()]);
    }

    std::sort(spans.begin(), spans.end());

    std::vector<tal::Mark> made;

    for (const auto& [from, upto] : spans) {
        if (!made.empty() && from < made.back().upto) {
            made.back().upto = std::max(made.back().upto, upto);

            continue;
        }

        made.push_back(tal::Mark{from, upto, "hit", {}});
    }

    return made;
}

// What of `sheet` stays in sight: the rows that `how` keeps (only those that change, only those
// changed, as `changed` names them by their keys, only those with a value, only those whose entries
// differ), of them those the filter admits, each with where the filter found its terms. A group
// with no row left goes to the folded ones, with how many rows it had; a section stays, with how
// many of its rows are left and how many it had.
SievedSheet sieved(const PropertySheet& sheet, const PropertyFilter& filter, const Sieving& how, const std::set<std::string>& changed) {
    SievedSheet made;

    for (const SheetSection& section : sheet.sections) {
        SievedSection kept{section.id, section.name, {}, {}, 0, 0};

        for (const SheetGroup& group : section.groups) {
            SievedGroup left{group.title, {}};

            for (const SheetRow& row : group.rows) {
                ++kept.total;

                if (how.editable && row.kind == RowKind::read) continue;

                if (how.changed && !changed.contains(row.key)) continue;

                if (how.filled && row.value.empty()) continue;

                if (how.differing && !differs(row)) continue;

                if (!filter.admits({section.name, group.title}, row)) continue;

                left.rows.push_back(SievedRow{row, filter.found(row.label), filter.found(row.value), filter.found(row.aside)});
            }

            kept.hits += left.rows.size();

            if (!left.rows.empty()) kept.groups.push_back(std::move(left));
            else kept.folded.push_back(FoldedGroup{group.title, group.rows.size()});
        }

        made.shown += kept.hits;
        made.total += kept.total;
        made.sections.push_back(std::move(kept));
    }

    return made;
}

}
