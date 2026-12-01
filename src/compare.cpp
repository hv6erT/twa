#include "compare.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "incoming.hpp"
#include "mediasaid.hpp"
#include "said.hpp"

// The comparison of two files (W5b): the rows of the card of each side by side by their keys, A the
// first, B the second; for two films first the rules a film coming into a library is weighed by
// (`compared`, A as the one coming), the better side of each marked, and what the rules make of
// them.
namespace twa {

namespace {

// `text`, or "—" for nothing.
std::string sided(std::string text) { return text.empty() ? std::string{"—"} : text; }

// Whether `told` holds a picture: a stream of video.
bool pictured(const tal::meta::Description* told) {
    return told != nullptr && std::any_of(told->streams.begin(), told->streams.end(), [](const tal::meta::Stream& one) { return one.kind == tal::meta::Stream::Kind::video; });
}

// Whether `merits` holds `one`.
bool held(const std::vector<Merit>& merits, Merit one) { return std::find(merits.begin(), merits.end(), one) != merits.end(); }

// A row of the rules, `key` named `label`: what A has (`one`) and B (`other`), the side better by
// `merit` as `made` weighed it (none for a row the rules do not weigh).
SheetRow rule_row(std::string key, std::string label, std::string one, std::string other, const Comparison& made, std::optional<Merit> merit) {
    SheetRow row{std::move(key), std::move(label), sided(one), sided(other), RowKind::read};

    row.raw = row.value;
    row.values = {std::move(one), std::move(other)};

    if (merit) row.better = held(made.better, *merit) ? 1 : held(made.worse, *merit) ? -1 : 0;

    return row;
}

// The resolution of `one` as the rules see it, its tier and its size: "2160p · 3840 × 1600".
std::string resolution_of(const Release& one) {
    const std::string tier = resolution_said(one);
    const std::string size = one.wide > 0 && one.high > 0 ? std::to_string(one.wide) + " × " + std::to_string(one.high) : std::string{};

    return tier.empty() || size.empty() ? tier + size : tier + " · " + size;
}

// Whether `languages` holds Polish.
std::string polish_of(const std::vector<std::string>& languages) { return std::find(languages.begin(), languages.end(), "pl") != languages.end() ? said::info::yes() : said::info::no(); }

// The section of the rules for the films A (`one`) and B (`other`) as `made` weighed them.
SheetSection rules_section(const Release& one, const Release& other, const Comparison& made) {
    namespace compare = said::sheet::compare;
    const auto depth = [](const Release& film) { return film.depth > 0 ? compare::bits(film.depth, std::to_string(film.depth)) : std::string{}; };
    const auto bitrate = [](const Release& film) { return film.bitrate > 0 ? bitrate_said(film.bitrate) : std::string{}; };
    const auto length = [](const Release& film) { return film.length ? clocked(std::chrono::duration_cast<std::chrono::milliseconds>(*film.length)) : std::string{}; };
    SheetGroup group{compare::rules_group(), {}};

    group.rows.push_back(rule_row("rules.resolution", compare::resolution(), resolution_of(one), resolution_of(other), made, Merit::resolution));
    group.rows.push_back(rule_row("rules.hdr", compare::hdr(), one.hdr ? "HDR" : "SDR", other.hdr ? "HDR" : "SDR", made, Merit::hdr));
    group.rows.push_back(rule_row("rules.depth", compare::depth(), depth(one), depth(other), made, Merit::depth));
    group.rows.push_back(rule_row("rules.codec", compare::codec(), one.codec.empty() ? std::string{} : codec_named(one.codec), other.codec.empty() ? std::string{} : codec_named(other.codec), made, Merit::codec));
    group.rows.push_back(rule_row("rules.bitrate", compare::bitrate(), bitrate(one), bitrate(other), made, Merit::bitrate));
    group.rows.push_back(rule_row("rules.polish-sound", compare::polish_sound(), polish_of(one.sounds), polish_of(other.sounds), made, Merit::polish_sound));
    group.rows.push_back(rule_row("rules.polish-subtitles", compare::polish_subtitles(), polish_of(one.subtitles), polish_of(other.subtitles), made, Merit::polish_subtitles));
    group.rows.push_back(rule_row("rules.sounds", compare::sounds(), std::to_string(one.sounds.size()), std::to_string(other.sounds.size()), made, Merit::sounds));
    group.rows.push_back(rule_row("rules.length", compare::length(), length(one), length(other), made, std::nullopt));

    return SheetSection{"rules", compare::rules(), {std::move(group)}};
}

// What the rules make of the films as `made` weighed them: the same bytes; else in how many rules
// each is better and which stays (both, when they are another version of the film or even). While
// the bytes of two of one size are not known yet (`same_bytes`), that they are being compared.
std::string verdict_of(const Comparison& made, std::optional<bool> same_bytes, bool one_size) {
    namespace compare = said::sheet::compare;

    if (made.same) return compare::same();

    std::string text = compare::tally(std::to_string(made.better.size()), std::to_string(made.worse.size())) + " · ";

    if (made.version) text += compare::version();
    else if (made.score > 0) text += compare::keeps_a();
    else if (made.score < 0) text += compare::keeps_b();
    else text += compare::even();

    if (one_size && !same_bytes) text += " · " + compare::sampling();

    return text;
}

// A group of rows being gathered from two sheets: the keys of the rows of each group gathered into
// it, kept or not.
struct Gathered {
    SheetGroup group;
    std::vector<std::string> keys;
};

// A section being gathered from two sheets.
struct Gathering {
    std::string id;
    std::string name;
    std::vector<Gathered> groups;
};

// The sections of the sheets `one` and `other` as one: each section of either by its id, each group
// of either by its title or a row it shares with one gathered (the tracks of A and B numbered
// alike, whatever they are), "A ⇄ B" for two titles; each row by its key, in the order of the first
// and then of what only the second has, with the value of the first as its value and of the second
// as its aside, "—" for none. A row without a value on either side is left out (as the field to
// paste a sum into, which a comparison does not take), and so is a group or a section left with no
// row.
std::vector<SheetSection> side_by_side(const PropertySheet& one, const PropertySheet& other) {
    std::vector<Gathering> gathered;

    for (const PropertySheet* sheet : {&one, &other})
        for (const SheetSection& section : sheet->sections) {
            auto there = std::find_if(gathered.begin(), gathered.end(), [&section](const Gathering& held) { return held.id == section.id; });

            if (there == gathered.end()) {
                gathered.push_back(Gathering{section.id, section.name, {}});
                there = std::prev(gathered.end());
            }

            for (const SheetGroup& group : section.groups) {
                const auto sharing = [&group](const Gathered& held) {
                    return held.group.title == group.title || std::any_of(group.rows.begin(), group.rows.end(), [&held](const SheetRow& row) { return std::ranges::find(held.keys, row.key) != held.keys.end(); });
                };
                auto kept = std::find_if(there->groups.begin(), there->groups.end(), sharing);

                if (kept == there->groups.end()) {
                    there->groups.push_back(Gathered{SheetGroup{group.title, {}}, {}});
                    kept = std::prev(there->groups.end());
                } else if (kept->group.title != group.title) {
                    kept->group.title += " ⇄ " + group.title;
                }

                for (const SheetRow& row : group.rows) {
                    if (std::ranges::find(kept->keys, row.key) != kept->keys.end()) continue;

                    kept->keys.push_back(row.key);

                    const SheetRow* first = row_in(one, row.key);
                    const SheetRow* second = row_in(other, row.key);
                    const std::string mine = first != nullptr ? first->value : std::string{};
                    const std::string theirs = second != nullptr ? second->value : std::string{};

                    if (mine.empty() && theirs.empty()) continue;

                    SheetRow shown{row.key, row.label, sided(mine), sided(theirs), RowKind::read};

                    shown.raw = shown.value;
                    shown.values = {mine, theirs};
                    kept->group.rows.push_back(std::move(shown));
                }
            }
        }

    std::vector<SheetSection> made;

    for (Gathering& section : gathered) {
        SheetSection done{std::move(section.id), std::move(section.name), {}};

        for (Gathered& group : section.groups)
            if (!group.group.rows.empty()) done.groups.push_back(std::move(group.group));

        if (!done.groups.empty()) made.push_back(std::move(done));
    }

    return made;
}

}

// The comparison of the file of `one` (A) with that of `other` (B): the rows of the card of each
// side by side (`side_by_side`); for two films first the rules (`rules_section`, `compared` with A
// as the one coming and `same_bytes` as known so far). The head names A and B and says what the
// rules make of them (`verdict_of`) and how many rows differ and how many are the same.
PropertySheet comparison_of(const SheetSource& one, const SheetSource& other, std::optional<bool> same_bytes) {
    namespace compare = said::sheet::compare;
    PropertySheet made;

    made.sections = side_by_side(sheet_of(one), sheet_of(other));

    std::size_t different = 0;
    std::size_t same = 0;

    for (const SheetSection& section : made.sections)
        for (const SheetGroup& group : section.groups)
            for (const SheetRow& row : group.rows) ++(differs(row) ? different : same);

    made.head.title = compare::title();
    made.head.line = compare::line(std::string{one.entry.where.name()}, std::string{other.entry.where.name()});
    made.head.standing = compare::counted(std::to_string(different), std::to_string(same));

    if (!pictured(one.described) || !pictured(other.described)) return made;

    const Release first = release_from(one.entry, *one.described);
    const Release second = release_from(other.entry, *other.described);
    const Comparison weighed = compared(first, second, same_bytes.value_or(false), false);

    made.sections.insert(made.sections.begin(), rules_section(first, second, weighed));
    made.head.standing = verdict_of(weighed, same_bytes, one.entry.size == other.entry.size) + " · " + made.head.standing;

    return made;
}

}
