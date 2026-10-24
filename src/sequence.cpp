#include "sequence.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "names.hpp"
#include "titles.hpp"
#include "unicode.hpp"

// A sequence of names: the videos of one folder read together, not one by one. A name alone does
// not say whether "E05 - Pilot", "Odcinek 5" or "05 – Tytuł" is an episode; its siblings do. Names
// that have the same text before a number, compared as a search compares words (`keyed`: case and
// marks aside, each run of digits as one sign, separators and quotation marks dropped), and in
// which that number goes through distinct values, form a sequence: the number is the episode, the
// number before it, when there is one, the season, and what follows it the title. No list of words
// ("Episode", "Odcinek", "Folge") is needed, so the method does not depend on the language of the
// names.
//
// A sequence is a hypothesis, and it holds only on firm ground. At least three names make it
// (`least`), since two numbered files are as often two parts of one film, and it must take more
// than half of the videos in the folder, since a folder of films with a few numbered ones is not a
// series. A number after a word of a part ("cz. 2", "CD1", "Part 3") numbers a part of one film,
// a number glued to a letter after it ("720p", "10bit") is a release tag, and a number of four
// digits is a year; none of them numbers a sequence. Names that carry different years are films of
// a series of films ("Rambo (1982)", "Rambo II (1985)"), not episodes. The numbers of a season may
// skip some, as a season kept in part does, but not most: one to twenty in three names is not a
// sequence. A number that also stands in the folder's name belongs to the series' title ("24"),
// not its season. Of several sequences in the same names the one that takes the most of them wins,
// and among equals the one nearer the start: a title that repeats the number ("E05 - Odcinek 5")
// does not number the episodes. A number before the one of the sequence is its season: one that is
// the same in every name ("Seria 2 - 03") numbers nothing by itself, and neither do numbers that
// repeat across seasons kept in one folder ("Seria 1 - 01", "Seria 2 - 01").
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

// The fewest names that make a sequence.
constexpr std::size_t least = 3;

// The path as UTF-8 text.
std::string text(const stdfs::path& one) { return talcite::fs::to_string(one); }

// Whether the byte is an ASCII digit.
bool digit(char sign) { return sign >= '0' && sign <= '9'; }

// Whether the byte is an ASCII letter.
bool letter(char sign) { return (sign >= 'a' && sign <= 'z') || (sign >= 'A' && sign <= 'Z'); }

// A number in a name that may number a sequence: where its digits stand and its value.
struct Run {
    std::size_t from = 0;
    std::size_t upto = 0;
    int value = 0;
};

// A name as a sequence reads it: its text without the marks that stay (`unmarked`), the numbers in
// it that may number a sequence, and for each of them the key of what precedes it (`keyed`).
struct Read {
    std::string text;
    std::vector<Run> runs;
    std::vector<std::u32string> keys;
};

// The key of what precedes a number, so that names written alike have the same one: the letters as
// a search compares them (`unicode::bare`), each run of digits as one '#', and nothing else,
// neither separators nor quotation marks. "E01", "e 02" and "É.03" give the same key, and so do
// "Seria 2 - 03" and "Seria 1 - 05".
std::u32string keyed(std::string_view given) {
    std::u32string made;

    std::size_t at = 0;

    while (at < given.size()) {
        if (digit(given[at])) {
            made += U'#';

            while (at < given.size() && digit(given[at])) ++at;

            continue;
        }

        const char32_t one = talcite::utf8::decode(given, at);

        if (unicode::lettered(one)) made += unicode::bare(one);
    }

    return made;
}

// Reads a name: every run of one to three digits not glued to a letter after it and not following
// a word of a part (`pieced`), with the key of what precedes it.
Read read(std::string_view stem) {
    Read made;
    made.text = unmarked(stem);

    const std::string_view name{made.text};

    for (std::size_t at = 0; at < name.size();) {
        if (!digit(name[at])) {
            ++at;

            continue;
        }

        const std::size_t from = at;

        while (at < name.size() && digit(name[at])) ++at;

        if (at - from > 3 || (at < name.size() && letter(name[at])) || pieced(name.substr(0, from))) continue;

        made.runs.push_back(Run{from, at, std::stoi(std::string{name.substr(from, at - from)})});
        made.keys.push_back(keyed(name.substr(0, from)));
    }

    return made;
}

// The numbers in a folder's name, of any length.
std::set<int> numbers_in(std::string_view folder) {
    std::set<int> made;

    for (std::size_t at = 0; at < folder.size();) {
        if (!digit(folder[at])) {
            ++at;

            continue;
        }

        const std::size_t from = at;

        while (at < folder.size() && digit(folder[at])) ++at;

        if (at - from <= 9) made.insert(std::stoi(std::string{folder.substr(from, at - from)}));
    }

    return made;
}

// How far a number reaches in its name: the last episode of a file holding several, written right
// after it ("E01-E02", "01-02"), and where the name goes on.
struct Reach {
    std::optional<int> through;
    std::size_t end = 0;
};

// The reach of a number: a dash right after it, up to three letters, and a larger number of one to
// three digits not glued to a letter make the last episode; otherwise the name goes on after the
// number itself.
Reach reached(std::string_view name, const Run& run) {
    std::size_t at = run.upto;

    if (at >= name.size() || name[at] != '-') return Reach{std::nullopt, run.upto};

    ++at;

    for (std::size_t letters = 0; at < name.size() && letter(name[at]) && letters < 3; ++letters) ++at;

    const std::size_t from = at;

    while (at < name.size() && digit(name[at])) ++at;

    if (at == from || at - from > 3 || (at < name.size() && letter(name[at]))) return Reach{std::nullopt, run.upto};

    const int last = std::stoi(std::string{name.substr(from, at - from)});

    if (last <= run.value) return Reach{std::nullopt, run.upto};

    return Reach{last, at};
}

// Whether the character is a quotation mark of the languages names are written in: straight ones,
// the Polish and German „”, the English “” and ‘’, and the French «».
bool quoting(char32_t one) {
    return one == U'"' || one == U'\'' || one == 0x201E || one == 0x201C || one == 0x201D || one == 0x00AB || one == 0x00BB ||
           one == 0x2018 || one == 0x2019 || one == 0x201A;
}

// The title from what follows the number: without the separators before it (" - ", " – ", ". ")
// and the quotation mark that opens it, with the quotation mark that closes it gone too when one
// opened it; a scene-style rest loses its release tail (`untailed`). A square bracket stops the
// separators, so that `untailed` gets the whole of what it holds: "E04 [720p]" has no title, not
// "720p]".
std::string title_of(std::string_view rest) {
    std::size_t at = 0;
    bool quoted = false;

    while (at < rest.size()) {
        std::size_t next = at;
        const char32_t one = talcite::utf8::decode(rest, next);

        if (unicode::lettered(one) || one == U'[') break;

        if (quoting(one)) quoted = true;

        at = next;
    }

    std::string made = untailed(rest.substr(at));

    while (quoted && !made.empty()) {
        std::size_t last = made.size() - 1;

        while (last > 0 && (static_cast<unsigned char>(made[last]) & 0xC0) == 0x80) --last;

        std::size_t next = last;
        const char32_t one = talcite::utf8::decode(made, next);

        if (!quoting(one) && one != U' ') break;

        made.resize(last);
    }

    return made;
}

// The year a name carries, by its likeliest reading (`reading`), or nothing.
std::optional<int> year_of(std::string_view name) { return reading(name).years.from; }

// Whether the numbers of each season are close enough to be one run: the span of a season at most
// twice as long as the count of its episodes.
bool dense(const std::vector<Sequenced>& told) {
    std::map<int, std::pair<int, int>> spans;
    std::map<int, std::size_t> counts;

    for (const Sequenced& one : told) {
        const int season = one.season.value_or(-1);
        const auto [at, fresh] = spans.try_emplace(season, one.number, one.number);

        if (!fresh) {
            at->second.first = std::min(at->second.first, one.number);
            at->second.second = std::max(at->second.second, one.number);
        }

        ++counts[season];
    }

    for (const auto& [season, span] : spans)
        if (static_cast<std::size_t>(span.second - span.first + 1) > 2 * counts[season]) return false;

    return true;
}

}

// The sequence in the names of one folder's videos (their stems), as the description above says:
// for each name its place in the sequence, or nothing for a name outside it; all nothing when the
// names make no sequence. `folder` is the folder's name.
std::vector<std::optional<Sequenced>> sequenced(std::span<const std::string> stems, std::string_view folder) {
    std::vector<std::optional<Sequenced>> made(stems.size());

    if (stems.size() < least) return made;

    std::vector<Read> names;

    names.reserve(stems.size());

    for (const std::string& one : stems) names.push_back(read(one));

    struct Member {
        std::size_t name = 0;
        std::size_t run = 0;
    };

    struct Group {
        std::u32string key;
        std::vector<Member> members;
    };

    std::vector<Group> groups;

    for (std::size_t name = 0; name < names.size(); ++name)
        for (std::size_t run = 0; run < names[name].runs.size(); ++run) {
            const std::u32string& key = names[name].keys[run];

            auto at = std::find_if(groups.begin(), groups.end(), [&key](const Group& one) { return one.key == key; });

            if (at == groups.end()) at = groups.insert(groups.end(), Group{key, {}});

            at->members.push_back(Member{name, run});
        }

    const std::set<int> titled_numbers = numbers_in(folder);

    const Group* best = nullptr;
    std::size_t best_depth = 0;
    std::vector<Sequenced> best_told;

    for (const Group& group : groups) {
        if (group.members.size() < least || group.members.size() * 2 <= stems.size()) continue;

        std::vector<Sequenced> told;
        std::set<std::pair<int, int>> seen;
        std::set<int> numbers;
        std::set<int> years;
        bool distinct = true;

        for (const Member& member : group.members) {
            const Read& one = names[member.name];
            const Run& run = one.runs[member.run];

            Sequenced each;
            each.number = run.value;

            if (member.run > 0) {
                const Run& before = one.runs[member.run - 1];

                if (before.upto - before.from <= 2 && !titled_numbers.contains(before.value)) each.season = before.value;
            }

            const Reach reach = reached(one.text, run);

            each.through = reach.through;
            each.title = title_of(std::string_view{one.text}.substr(reach.end));

            distinct = seen.insert({each.season.value_or(-1), each.number}).second && distinct;

            numbers.insert(each.number);

            if (const std::optional<int> year = year_of(one.text)) years.insert(*year);

            told.push_back(std::move(each));
        }

        if (!distinct || numbers.size() < 2 || years.size() >= 2 || !dense(told)) continue;

        const auto depth = static_cast<std::size_t>(std::count(group.key.begin(), group.key.end(), U'#'));

        if (best != nullptr && (group.members.size() < best->members.size() ||
                                (group.members.size() == best->members.size() && depth >= best_depth)))
            continue;

        best = &group;
        best_depth = depth;
        best_told = std::move(told);
    }

    if (best == nullptr) return made;

    for (std::size_t at = 0; at < best->members.size(); ++at) made[best->members[at].name] = std::move(best_told[at]);

    return made;
}

// The sequence among a folder's videos, by path: the videos whose names carry an episode code
// (`episodic`) say their place themselves and take no part in it.
std::map<stdfs::path, Sequenced> sequenced(std::span<const stdfs::path> videos, std::string_view folder) {
    std::vector<stdfs::path> plain;
    std::vector<std::string> stems;

    for (const stdfs::path& one : videos) {
        const std::string stem = text(one.stem());

        if (episodic(stem)) continue;

        plain.push_back(one);
        stems.push_back(stem);
    }

    const std::vector<std::optional<Sequenced>> found = sequenced(stems, folder);

    std::map<stdfs::path, Sequenced> made;

    for (std::size_t at = 0; at < plain.size(); ++at)
        if (found[at]) made.emplace(plain[at], *found[at]);

    return made;
}

}
