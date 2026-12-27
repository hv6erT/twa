#include "shelving.hpp"

#include <algorithm>
#include <deque>
#include <map>
#include <regex>
#include <set>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/meta.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "bookshelf.hpp"
#include "comics.hpp"
#include "comicshelf.hpp"
#include "evidence.hpp"
#include "said.hpp"
#include "seen.hpp"

namespace twa {

namespace {

// How many films are asked of the sources between two writings of what they answered.
constexpr std::size_t kept_every = 25;

// How many letters of `text` are not plain ASCII: the more, the more of its marks it keeps.
std::size_t marked_letters(std::string_view text) {
    std::size_t made = 0;

    for (std::size_t at = 0; at < text.size();) {
        const std::optional<char32_t> one = tal::text::decoded(text, at);

        if (!one) break;

        if (*one >= 0x80) ++made;
    }

    return made;
}

// Whether `text` is written in the Latin script: no letter of it from another (digits, punctuation
// and symbols are of every script).
bool latin_written(std::string_view text) {
    for (std::size_t at = 0; at < text.size();) {
        const std::optional<char32_t> one = tal::text::decoded(text, at);

        if (!one) return false;

        if (*one >= 0x370 && !(*one >= 0x1E00 && *one < 0x1F00) && !(*one >= 0x2000 && *one < 0x2C00)) return false;
    }

    return true;
}

// The same text with no case and no marks: what two spellings of one title share.
std::string plain(std::string_view text) { return tal::text::folded(tal::text::unmarked(text)); }

}

// The title the candidate `best` gives a folder when the library titles as `titling` says: its
// original one (when in the Latin script, for `original_latin`) or else its title, the one in
// twa's language.
std::string ruled_title(const Candidate& best, Titling titling) {
    const bool original = !best.original.empty() && (titling == Titling::original || (titling == Titling::original_latin && latin_written(best.original)));

    return original ? best.original : best.title;
}

namespace {

// The title of an item named by the candidate `best`, the disk calling it `disk` and the two
// fitting as `fit` says, in a library titling as `titling` says: the title it rules
// (`ruled_title`), or of it the part before its subtitle when the disk has only that. The disk's
// own when the two differ only in the case of their letters and in their marks and the disk keeps
// more marks (its marks kept where the source leaves them out). One film is titled one way however
// its copies are named, so that two never land in two folders.
std::string spelled(const std::string& disk, const Candidate& best, NameFit fit, Titling titling) {
    std::string ruled = ruled_title(best, titling);

    if (disk.empty() || (fit != NameFit::same && fit != NameFit::shortened)) return ruled;

    const std::string_view part = fit == NameFit::same ? std::string_view{ruled} : main_part(ruled);

    if (part.empty() || plain(part) != plain(disk)) return ruled;

    return marked_letters(disk) > marked_letters(part) ? disk : std::string{part};
}

// Whether `one` is a folder or a link to one.
bool folder_like(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// Whether `one` is recognized at all in a library holding `holding`: a folder, or a film (sound in
// a library of music, a photo or a recording in one of memories), but not the folders of twa
// itself.
bool recognizable(const tal::fs::Entry& one, Holding holding) {
    const std::string_view name = one.where.name();

    if (name == den || name == aside) return false;

    if (folder_like(one)) return true;

    if (holding == Holding::memories) return photo(name) || recording(name);

    if (holding == Holding::audiobooks) return spoken(name);

    if (holding == Holding::ebooks) return ebook(name);

    if (holding == Holding::comics) return comic(name);

    return holding == Holding::music ? sound(name) : video(name);
}

// The length `length` of a recording to the second: "0:42", "1:02:03".
std::string seconds_clock(std::chrono::seconds length) {
    const long long all = length.count();
    const long long hours = all / 3600;
    const long long minutes = all / 60 % 60;
    const long long seconds = all % 60;
    const auto two = [](long long value) { return std::string{value < 10 ? "0" : ""} + std::to_string(value); };

    return hours > 0 ? std::to_string(hours) + ":" + two(minutes) + ":" + two(seconds) : std::to_string(minutes) + ":" + two(seconds);
}

// The moment `at` as a row shows it: "2024-07-14 18:32:05", or the day alone.
std::string moment_shown(const Moment& at) {
    const std::string text = moment_text(at);

    return at.timed ? text.substr(0, 10) + " " + text.substr(11, 8) : text;
}

// The formats `one` and `other` ("FLAC", "FLAC+MP3") together, each once, in the order met.
std::string joined_formats(const std::string& one, const std::string& other) {
    std::vector<std::string> made;

    for (const std::string& formats : {one, other}) {
        std::size_t at = 0;

        while (at < formats.size()) {
            const std::size_t plus = std::min(formats.find('+', at), formats.size());
            std::string format = formats.substr(at, plus - at);

            if (!format.empty() && std::find(made.begin(), made.end(), format) == made.end()) made.push_back(std::move(format));

            at = plus + 1;
        }
    }

    std::string text;

    for (const std::string& format : made) text += (text.empty() ? "" : "+") + format;

    return text;
}

// The format the ending `extension` names, in capitals: "FLAC", "JPG".
std::string format_of(std::string_view extension) {
    std::string made{extension};

    for (char& letter : made)
        if (letter >= 'a' && letter <= 'z') letter = static_cast<char>(letter - 'a' + 'A');

    return made;
}

// The formats of `tracks` by their endings, upper-case, each once ("FLAC", "MP3+M4A").
std::string formats_of(const std::vector<Track>& tracks) {
    std::string made;

    for (const Track& one : tracks) made = joined_formats(made, format_of(one.where.extension()));

    return made;
}

// The most common of `values` with how many hold it; empty values are passed.
std::pair<std::string, std::size_t> commonest(const std::vector<std::string>& values) {
    std::map<std::string, std::size_t> counted;

    for (const std::string& one : values)
        if (!one.empty()) ++counted[one];

    std::pair<std::string, std::size_t> made;

    for (const auto& [value, many] : counted)
        if (many > made.second) made = {value, many};

    return made;
}

// The film or the episode `name` that lies at `now` under the root, where the layout of `server`
// puts it: in place, to be moved, or to be decided where its name says no year, or of an episode
// not its season and its number (with nowhere to go); unknown where it is a snapshot of a camera
// or says no title. The numbers of the sources its name gives in brackets stay (`marks_kept`).
Recognized standing_of(Named name, std::string now, const tal::Path& file, Server server) {
    Recognized made;

    made.now = std::move(now);

    if (snapshot(file.name()) || name.title.empty()) {
        made.standing = Standing::unknown;

        return made;
    }

    made.target = marks_kept(placed(name, server, file.extension()), made.now);
    made.standing = made.target.empty() ? Standing::deciding : made.now == made.target ? Standing::placed : name.year ? Standing::moving : Standing::deciding;
    made.edition = edition_marked(name.edition);
    made.name = std::move(name);

    return made;
}

// The text between the first <`tag`> (or one with attributes) and its end in `nfo`, without the
// spaces around it; empty without one.
std::string element_of(std::string_view nfo, std::string_view tag) {
    const std::string open = "<" + std::string{tag};
    std::size_t at = 0;

    while ((at = nfo.find(open, at)) != std::string_view::npos) {
        const std::size_t after = at + open.size();

        if (after < nfo.size() && (nfo[after] == '>' || nfo[after] == ' ')) break;

        at = after;
    }

    if (at == std::string_view::npos) return {};

    const std::size_t from = nfo.find('>', at);
    const std::size_t to = from == std::string_view::npos ? from : nfo.find("</" + std::string{tag} + ">", from);

    if (to == std::string_view::npos) return {};

    std::string_view inside = nfo.substr(from + 1, to - from - 1);

    while (!inside.empty() && (inside.front() == ' ' || inside.front() == '\t' || inside.front() == '\n' || inside.front() == '\r')) inside.remove_prefix(1);

    while (!inside.empty() && (inside.back() == ' ' || inside.back() == '\t' || inside.back() == '\n' || inside.back() == '\r')) inside.remove_suffix(1);

    return std::string{inside};
}

// The extension of the file `relative` (a path parted by "/"), without its dot; empty without one.
std::string_view extension_in(std::string_view relative) {
    const std::size_t slash = relative.rfind('/');
    const std::size_t dot = relative.rfind('.');

    return dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash) ? std::string_view{} : relative.substr(dot + 1);
}

// Writes what the sources answered to `one`, which lives as long as the writing goes.
tal::Task<void> keep_answers(std::shared_ptr<Inquiry> one) { co_await one->keep(); }

}

// The sign of `one` in the column of the states: ⧗ waiting, ✔ in place, → to be moved, ? to be
// decided, · unknown.
std::string_view standing_sign(Standing one) {
    switch (one) {
        case Standing::waiting: return "⧗";
        case Standing::placed: return "✔";
        case Standing::moving: return "→";
        case Standing::deciding: return "?";
        case Standing::unknown: return "·";
    }

    return "·";
}

// Whether `name` is that of a snapshot of a camera or a telephone (VID_20240512, IMG_1234,
// DSC01234, PXL_…, 20240512_183000), whose name says nothing of a film.
bool snapshot(std::string_view name) {
    const std::string lowered = tal::text::lowered(name);

    for (const std::string_view start : {"vid_", "vid-", "img_", "img-", "dsc", "mov_", "pxl_", "dji_", "gopr", "wp_"})
        if (lowered.starts_with(start)) return true;

    if (lowered.size() >= 15 && lowered[8] == '_')
        return std::all_of(lowered.begin(), lowered.begin() + 8, [](char one) { return one >= '0' && one <= '9'; }) &&
               std::all_of(lowered.begin() + 9, lowered.begin() + 15, [](char one) { return one >= '0' && one <= '9'; });

    return false;
}

// The length a description of a film (.nfo) gives in <runtime>, in minutes, as "2:29"; nothing
// without one.
std::string runtime_of(std::string_view nfo) {
    const std::optional<std::chrono::minutes> minutes = minutes_of(nfo);

    return minutes ? clock_of(*minutes) : std::string{};
}

// The minutes a description of a film (.nfo) gives in <runtime>; none without them, for what is no
// number of minutes and for none at all.
std::optional<std::chrono::minutes> minutes_of(std::string_view nfo) {
    const std::string inside = element_of(nfo, "runtime");
    long long minutes = 0;

    if (inside.empty() || inside.size() > 6) return std::nullopt;

    for (const char one : inside) {
        if (one < '0' || one > '9') return std::nullopt;

        minutes = minutes * 10 + (one - '0');
    }

    if (minutes == 0) return std::nullopt;

    return std::chrono::minutes{minutes};
}

// The year a description of a film (.nfo) gives: <year>, else the year of <premiered> or of
// <releasedate>; none for a year a film on the disk `now` cannot have.
std::optional<int> year_of(std::string_view nfo, int now) {
    for (const std::string_view tag : {"year", "premiered", "releasedate"}) {
        const std::string inside = element_of(nfo, tag);
        int year = 0;

        if (inside.size() < 4 || !std::all_of(inside.begin(), inside.begin() + 4, [](char one) { return one >= '0' && one <= '9'; })) continue;

        for (std::size_t at = 0; at < 4; ++at) year = year * 10 + (inside[at] - '0');

        if (inside.size() > 4 && inside[4] >= '0' && inside[4] <= '9') continue;

        if (plausible_year(year, now)) return year;
    }

    return std::nullopt;
}

// `length` as hours and minutes, the seconds rounded: "2:49".
std::string clock_of(std::chrono::seconds length) {
    const long long minutes = (length.count() + 30) / 60;
    const long long rest = minutes % 60;

    return std::to_string(minutes / 60) + ":" + (rest < 10 ? "0" : "") + std::to_string(rest);
}

// Whether the sources are to be asked of `one`: one to be decided, or to be moved without a number
// of its film from its description, or whose description is of another film (`misdescribed`, so
// that the source gives its own), that has a title and was not asked yet.
bool Recognized::askable() const {
    if (consulted || name.title.empty()) return false;

    return standing == Standing::deciding || (standing == Standing::moving && known.empty()) || (standing == Standing::placed && !misdescribed.empty());
}

// What the disk says of the film, for weighing what the sources say: its title and the other titles
// of its name, its year (the one
// of its description before the one of its name, counted once), whether its name marks another cut,
// its length (the file's own, else the runtime of its description) and the size of its picture.
Clues Recognized::clues() const {
    Clues made;

    made.title = name.title;
    made.also = name.also;
    made.year = described_year ? described_year : name.year;
    made.edition = edition;
    made.length = duration;
    made.picture = picture;

    if (!made.length && runtime) made.length = std::chrono::duration_cast<std::chrono::seconds>(*runtime);

    return made;
}

// `one` with what the sources said of it (`said`): kept for the decision, and when one film is
// certain, named by it where the layout of `server` puts it. The title is the one the library's
// `titling` rules (`spelled`), whatever the disk calls it. The year stays when it is one of the
// source's years, else it is the first (the premiere). Its length is the source's when the disk
// knows none. An episode whose season or number is not known goes nowhere: it stays to be decided.
Recognized settled(Recognized one, Consulted said, Server server, Titling titling) {
    one.consulted = std::move(said);

    const Consulted& known = *one.consulted;
    const Candidate* best = known.best();

    if (best == nullptr || known.judged.verdict != Verdict::certain || known.judged.best >= known.judged.weighings.size()) return one;

    const Weighing& weighing = known.judged.weighings[known.judged.best];
    Named name = one.name;

    name.title = spelled(name.title, *best, weighing.name_fit, titling);

    if (!(name.year && weighing.year_fit == YearFit::same) && !best->years.empty()) name.year = best->years.front();

    if (name.title.empty()) return one;

    one.target = marks_kept(placed(name, server, extension_in(one.now)), one.now);
    one.standing = one.target.empty() ? Standing::deciding : one.now == one.target ? Standing::placed : Standing::moving;
    one.name = std::move(name);

    if (one.length.empty() && best->runtime) one.length = clock_of(*best->runtime);

    return one;
}

// `one` with the title its description `text` gives (an .nfo's <title> and <originaltitle>), as
// the library's `titling` rules it (`ruled_title`): when its own title is one of the description's
// (in any case and marks), or the ruled one spelled otherwise and keeping no more marks. Its
// target named anew where the layout of `server` puts it, out of place when it lies elsewhere. As
// it was for any other title, or one with no place yet.
Recognized nfo_spelled(Recognized one, std::string_view text, Server server, Titling titling) {
    Candidate told;

    told.title = element_of(text, "title");
    told.original = element_of(text, "originaltitle");

    if (told.title.empty()) told.title = told.original;

    const std::string ruled = ruled_title(told, titling);
    const bool placing = one.standing == Standing::placed || one.standing == Standing::moving;
    const std::string own = plain(one.name.title);

    if (!placing || ruled.empty() || ruled == one.name.title) return one;

    if (plain(ruled) == own ? marked_letters(ruled) < marked_letters(one.name.title) : own != plain(told.title) && own != plain(told.original)) return one;

    Named name = one.name;

    name.title = ruled;

    const std::string target = marks_kept(placed(name, server, extension_in(one.now)), one.now);

    if (target.empty()) return one;

    one.name = std::move(name);
    one.target = target;
    one.standing = one.now == one.target ? Standing::placed : Standing::moving;

    return one;
}

namespace {

// The seasons of `one`: those its episodes are of, else the one its name gives (an episode alone).
std::vector<int> seasons_of(const Recognized& one) {
    if (!one.seasons.empty()) return one.seasons;

    return one.name.season ? std::vector<int>{*one.name.season} : std::vector<int>{};
}

// Whether the seasons of `earlier` all come before those of `later`, the year of `earlier` before
// the year of `later`: the later seasons of one series, named by the years they came out.
bool seasons_follow(const Recognized& earlier, const Recognized& later) {
    const std::vector<int> before = seasons_of(earlier);
    const std::vector<int> after = seasons_of(later);

    if (before.empty() || after.empty() || !earlier.name.year || !later.name.year || *earlier.name.year >= *later.name.year) return false;

    return *std::max_element(before.begin(), before.end()) < *std::min_element(after.begin(), after.end());
}

}

// Whether `one` and `other` are of one series: known by the same number at a source; else, never
// when a source knows them by different numbers, of titles that differ only in the case of their
// letters and in their marks, and of the same year (or one of them of none), or of years that their
// seasons follow, the earlier seasons of the earlier year (a series whose seasons are named by the
// years they came out). A remake, which has its first season too, is another.
bool same_series(const Recognized& one, const Recognized& other) {
    const bool numbered = std::any_of(one.known.begin(), one.known.end(), [&other](const Identity& number) { return std::find(other.known.begin(), other.known.end(), number) != other.known.end(); });

    if (numbered) return true;

    const bool apart = std::any_of(one.known.begin(), one.known.end(), [&other](const Identity& number) {
        return std::any_of(other.known.begin(), other.known.end(), [&number](const Identity& theirs) { return theirs.kind == number.kind && theirs.id != number.id; });
    });

    if (apart || tal::text::folded(tal::text::unmarked(one.name.title)) != tal::text::folded(tal::text::unmarked(other.name.title))) return false;

    if (!one.name.year || !other.name.year || *one.name.year == *other.name.year) return true;

    return seasons_follow(one, other) || seasons_follow(other, one);
}

namespace {

// Whether, of two series of one, `one` is the one the other joins: the one known by a number, then
// the one of the earlier year (the premiere), then the one whose folder keeps the most marks, then
// the one of the most episodes.
bool joined_first(const Recognized& one, const Recognized& other) {
    const auto folder_of = [](const Recognized& series) { return series.now.substr(0, series.now.find('/')); };

    if (one.known.empty() != other.known.empty()) return !one.known.empty();

    if (one.name.year && other.name.year && *one.name.year != *other.name.year) return *one.name.year < *other.name.year;

    if (marked_letters(folder_of(one)) != marked_letters(folder_of(other))) return marked_letters(folder_of(one)) > marked_letters(folder_of(other));

    return one.episodes > other.episodes;
}

}

// Of the items `all`, those that are another folder of a series one of them is (each to join that
// one), by index: series in or out of place of one series (`same_series`). Of such twins the one
// joined is the first by `joined_first`, else the first of them. (Films known by one number in two
// folders are copies, `Suggestions`.)
std::vector<std::optional<std::size_t>> series_twins(const std::vector<Recognized>& all) {
    std::vector<std::optional<std::size_t>> made(all.size());
    std::vector<std::size_t> group(all.size());
    const auto series = [](const Recognized& one) {
        return one.episodes > 0 && (one.standing == Standing::placed || one.standing == Standing::moving) && !one.target.empty() && !one.name.title.empty();
    };
    const auto folder_of = [](const Recognized& one) { return one.now.substr(0, one.now.find('/')); };
    const auto before = [&](std::size_t one, std::size_t other) {
        if (joined_first(all[one], all[other])) return true;

        if (joined_first(all[other], all[one])) return false;

        return one < other;
    };

    for (std::size_t at = 0; at < all.size(); ++at) group[at] = at;

    const auto root = [&group](std::size_t at) {
        while (group[at] != at) at = group[at];

        return at;
    };

    for (std::size_t one = 0; one < all.size(); ++one)
        for (std::size_t other = one + 1; other < all.size(); ++other)
            if (series(all[one]) && series(all[other]) && folder_of(all[one]) != folder_of(all[other]) && same_series(all[one], all[other])) group[root(other)] = root(one);

    std::map<std::size_t, std::vector<std::size_t>> groups;

    for (std::size_t at = 0; at < all.size(); ++at)
        if (series(all[at])) groups[root(at)].push_back(at);

    for (const auto& [first, members] : groups) {
        if (members.size() < 2) continue;

        const std::size_t joined = *std::min_element(members.begin(), members.end(), before);

        for (const std::size_t at : members)
            if (at != joined) made[at] = joined;
    }

    return made;
}

// The series `one` as another folder of the series `joined` (`series_twins`): its episodes named by
// that one (its title and years), going into the folder that one goes to, where the layout of
// `server` puts them; known by its numbers when it knows none.
Recognized twin_joined(Recognized one, const Recognized& joined, Server server) {
    Named name = one.name;

    name.title = joined.name.title;
    name.year = joined.name.year;
    name.last_year = joined.name.last_year;

    const std::string placed_as = placed(name, server, extension_in(one.now));
    const std::size_t rest = placed_as.find('/');

    if (placed_as.empty() || rest == std::string::npos) return one;

    one.name = std::move(name);
    one.target = joined.target.substr(0, joined.target.find('/')) + placed_as.substr(rest);
    one.standing = one.now == one.target ? Standing::placed : Standing::moving;

    if (one.known.empty()) one.known = joined.known;

    return one;
}

// Of the series `there` in a library, the one the series `coming` belongs to (`same_series`), of
// another folder: the earliest of them (`joined_first`); none for one of no series there.
std::optional<std::size_t> series_home(const Recognized& coming, const std::vector<Recognized>& there) {
    std::optional<std::size_t> made;

    if (coming.form() != Form::series || coming.name.title.empty()) return made;

    const std::string own = coming.target.substr(0, coming.target.find('/'));

    for (std::size_t at = 0; at < there.size(); ++at) {
        const Recognized& one = there[at];

        if (one.now.substr(0, one.now.find('/')) == own || !same_series(coming, one)) continue;

        if (!made || joined_first(one, there[*made])) made = at;
    }

    return made;
}

// The series in the library at `root` of `files` whose folders' names give the title `title` (case
// and marks aside), `now` the year: each in its place, by its folder's name (its title and year),
// with the seasons its episodes are of (lying in it or in its folders), how many they are, and the
// numbers its tvshow.nfo gives. A folder that cannot be read is passed.
tal::Task<std::vector<Recognized>> series_there(tal::Port<tal::fs::Files> files, tal::Path root, std::string title, int now) {
    std::vector<Recognized> made;
    const std::string wanted = tal::text::folded(tal::text::unmarked(title));
    std::vector<tal::fs::Entry> all;

    try {
        all = co_await files->list(root);
    } catch (const tal::Trouble&) {
        co_return made;
    }

    for (const tal::fs::Entry& folder : all) {
        if (!folder_like(folder)) continue;

        Named name = named(folder.where, now);

        if (name.title.empty() || tal::text::folded(tal::text::unmarked(name.title)) != wanted) continue;

        std::set<int> seasons;
        std::size_t episodes = 0;
        std::vector<tal::fs::Entry> inside;

        try {
            inside = co_await files->list(folder.where);

            for (const tal::fs::Entry& one : std::vector<tal::fs::Entry>{inside}) {
                if (!folder_like(one)) continue;

                const std::vector<tal::fs::Entry> season = co_await files->list(one.where);

                inside.insert(inside.end(), season.begin(), season.end());
            }
        } catch (const tal::Trouble&) {
            continue;
        }

        for (const tal::fs::Entry& one : inside)
            if (!folder_like(one) && video(one.where.name()))
                if (const std::optional<int> season = named(one.where, now).season) {
                    seasons.insert(*season);
                    ++episodes;
                }

        if (seasons.empty()) continue;

        Recognized one;

        one.standing = Standing::placed;
        one.now = std::string{folder.where.name()};
        one.target = one.now + "/";
        name.season.reset();
        name.episode.reset();
        one.name = std::move(name);
        one.episodes = episodes;
        one.seasons.assign(seasons.begin(), seasons.end());

        try {
            if (const std::optional<tal::Bytes> shown = co_await files->read(folder.where / "tvshow.nfo")) one.known = identities_of(tal::text::of(*shown));
        } catch (const tal::Trouble&) {
        }

        made.push_back(std::move(one));
    }

    co_return made;
}

// The file `file` as the episode `episode` of the series `series` chose (`settled`): named by the
// series (its title, its years), what the sources said of it and the numbers they know it by, and
// the episode's season, number and title, where the layout of `server` puts it; what the file is
// (its length, its picture) stays its own.
Recognized episode_named(const Recognized& series, Recognized file, const Telecast& episode, Server server) {
    Named name = file.name;

    name.title = series.name.title;
    name.year = series.name.year;
    name.last_year = series.name.last_year;
    name.season = episode.season;
    name.episode = episode.number;
    name.episode_title = episode.title;
    name.episodic = false;

    file.consulted = series.consulted;
    file.known = series.known;
    file.target = marks_kept(placed(name, server, extension_in(file.now)), file.now);
    file.standing = file.target.empty() ? Standing::deciding : file.now == file.target ? Standing::placed : Standing::moving;
    file.name = std::move(name);

    return file;
}

namespace {

// A sound file that may be a track of an album: where it is, the disc its folder names, the folder
// it is in within the album's ("" for the album's own), and whether it is taken as a track (those
// of other folders only once a playlist lists them).
struct TrackFile {
    tal::Path where{};
    std::optional<int> disc{};
    std::string within{};
    bool taken = false;
};

// A playlist in the folder of an album, or in that of one of its discs (`within`).
struct ListFile {
    tal::Path where{};
    std::string within{};
};

// The sound files of an album by their paths within its folder in small letters, the other folders
// in it by their names in small letters, its playlists, and all but the sounds and the folders of
// its discs that lies in its folder and in those (`rest`), and in the other folders read for a
// playlist (`elsewhere`). `folders` are the folders in it that were read.
struct TrackFiles {
    std::map<std::string, TrackFile> sounds;
    std::map<std::string, tal::fs::Entry> others;
    std::vector<ListFile> playlists;
    std::vector<tal::fs::Entry> rest;
    std::vector<tal::fs::Entry> elsewhere;
    std::vector<tal::fs::Entry> folders;

    // Adds the sound files among `entries`, in the folder `within`, of the disc `disc`, and of the
    // album's own folders (`taken`) the playlists and the rest.
    void add(const std::vector<tal::fs::Entry>& entries, std::optional<int> disc, const std::string& within, bool taken) {
        for (const tal::fs::Entry& one : entries) {
            const bool disc_folder = folder_like(one) && within.empty() && disc_named(one.where.name());

            if (!taken) elsewhere.push_back(one);
            else if (!disc_folder && !sound(one.where.name())) rest.push_back(one);

            if (folder_like(one)) continue;

            if (taken && playlist_named(one.where.name())) playlists.push_back(ListFile{one.where, within});

            if (sound(one.where.name()))
                sounds.emplace(tal::text::lowered((within.empty() ? std::string{} : within + "/") + std::string{one.where.name()}), TrackFile{one.where, disc, within, taken});
        }
    }
};

// A playlist of an album read: its file, the folder it is in within the album's, and its lines,
// their paths relative to the album's folder.
struct ReadList {
    tal::Path where;
    std::string within;
    std::vector<Listed> lines;
};

// The lines of the playlists of an album that list its tracks, what the name of the one in its own
// folder says, and the playlists that list none of them by its path, kept for the tracks to be
// known by their titles.
struct ChosenList {
    std::vector<Listed> lines;
    std::string name;
    std::string file;
    std::vector<ReadList> others;
};

// The sound files in the folder `folder` of `files` and in the folders of its discs ("Disc 2",
// "CD2"), the other folders and the playlists in it; none when the folder cannot be read.
tal::Task<std::optional<TrackFiles>> track_files(tal::Port<tal::fs::Files> files, tal::Path folder) {
    std::vector<tal::fs::Entry> inside;

    try {
        inside = co_await files->list(folder);
    } catch (const tal::Trouble&) {
        co_return std::nullopt;
    }

    TrackFiles made;

    made.add(inside, std::nullopt, {}, true);

    for (const tal::fs::Entry& one : inside) {
        const std::string name{one.where.name()};

        if (!folder_like(one)) continue;

        const std::optional<int> disc = disc_named(name);

        if (!disc) {
            made.others.emplace(tal::text::lowered(name), one);

            continue;
        }

        made.folders.push_back(one);

        try {
            made.add(co_await files->list(one.where), disc, name, true);
        } catch (const tal::Trouble&) {
        }
    }

    std::sort(made.playlists.begin(), made.playlists.end(), [](const ListFile& one, const ListFile& other) { return one.where.text() < other.where.text(); });

    co_return made;
}

// The playlists of `found` (`playlist_read`) read through `files`: of those in the album's folder
// the one that lists most of its tracks, then of each disc that one does not list the one in the
// disc's folder that does. The other folders a playlist lists tracks in are read into `found` as it
// goes (their files not taken).
tal::Task<ChosenList> playlist_chosen(tal::Port<tal::fs::Files> files, TrackFiles& found) {
    ChosenList made;
    std::map<std::string, std::pair<std::size_t, ReadList>> best;

    // `add` grows the playlists of the album's own folders alone, so none come meanwhile.
    for (const ListFile& one : found.playlists) {
        std::optional<tal::Bytes> bytes;

        try {
            bytes = co_await files->read(one.where);
        } catch (const tal::Trouble&) {
        }

        if (!bytes) continue;

        ReadList read{one.where, one.within, listed_in_playlist(playlist_read(tal::text::of(*bytes), tal::text::lowered(one.where.extension()) == "m3u8"))};
        std::size_t covered = 0;

        for (Listed& entry : read.lines) {
            if (!one.within.empty()) entry.path = one.within + "/" + entry.path;

            const std::string path = tal::text::lowered(entry.path);
            const std::size_t slash = path.find('/');

            if (slash != std::string::npos && path.find('/', slash + 1) == std::string::npos && !found.sounds.contains(path)) {
                const auto other = found.others.find(path.substr(0, slash));

                if (other != found.others.end()) {
                    found.folders.push_back(other->second);

                    try {
                        found.add(co_await files->list(other->second.where), std::nullopt, std::string{other->second.where.name()}, false);
                    } catch (const tal::Trouble&) {
                    }

                    found.others.erase(other);
                }
            }

            if (found.sounds.contains(path)) ++covered;
        }

        if (covered == 0) {
            made.others.push_back(std::move(read));

            continue;
        }

        auto& [most, kept] = best[one.within];

        if (covered > most) {
            most = covered;
            kept = std::move(read);
        }
    }

    std::set<std::string> listed;

    // The album's own folder ("") comes first.
    for (auto& [within, chosen] : best) {
        if (!within.empty() && listed.contains(tal::text::lowered(within))) continue;

        if (within.empty()) made.name = listing_named(chosen.second.where.stem());

        if (made.file.empty()) made.file = std::string{chosen.second.where.name()};

        for (Listed& entry : chosen.second.lines) {
            if (const std::size_t slash = entry.path.find('/'); within.empty() && slash != std::string::npos) listed.insert(tal::text::lowered(entry.path.substr(0, slash)));

            made.lines.push_back(std::move(entry));
        }
    }

    co_return made;
}

// Takes the files of `found` that `lines` of a playlist list, each with its number on its disc
// and its line; the other folders it lists are discs after the tracks of the album's folder itself,
// which are disc 1, in the order it lists them.
std::map<std::string, std::pair<int, Listed>> number_listed(TrackFiles& found, std::vector<Listed> lines) {
    const bool loose = std::any_of(found.sounds.begin(), found.sounds.end(), [](const auto& one) { return one.second.taken && one.second.within.empty(); });
    std::map<std::string, std::pair<int, Listed>> made;
    std::map<std::string, int> on_disc;
    std::vector<std::string> other_discs;

    for (Listed& entry : lines) {
        const auto file = found.sounds.find(tal::text::lowered(entry.path));

        if (file == found.sounds.end() || made.contains(file->first)) continue;

        TrackFile& one = file->second;

        if (!one.taken) {
            if (std::find(other_discs.begin(), other_discs.end(), one.within) == other_discs.end()) other_discs.push_back(one.within);

            one.disc = static_cast<int>(std::find(other_discs.begin(), other_discs.end(), one.within) - other_discs.begin()) + (loose ? 2 : 1);
            one.taken = true;
        }

        made.emplace(file->first, std::pair{++on_disc[one.within], std::move(entry)});
    }

    return made;
}

}

// The tracks in the folder `folder` of `files` and in the folders of its discs (`track_files`), as
// their tags say them (`now` the year), the disc of a folder taken where the tags say none; in
// order of their paths. What cannot be read is a track of its name alone. A playlist in the folder,
// the one of them that lists most of its tracks (`playlist_chosen`), adds (W10b): the tracks in
// other folders within it that it lists, each such folder a disc in the order it lists them
// (`number_listed`); a number by its order on its disc where the tags give none; the artist and
// the title of its "#EXTINF" where the tags give no title; and its name, which may name the album
// (`Track::listed`, `listing_named`). With them, how the playlist lists the album
// (`album_listed`): that one, else, when its files have other names since, the first of the others
// that lists them by their titles. And the folders in it that were read (`folders`).
tal::Task<AlbumRead> album_read(tal::Port<tal::fs::Files> files, tal::Path folder, int now) {
    AlbumRead made;
    tal::Task<std::optional<TrackFiles>> finding = track_files(files, folder);
    std::optional<TrackFiles> found = co_await std::move(finding);

    if (!found) co_return made;

    tal::Task<ChosenList> choosing = playlist_chosen(files, *found);
    ChosenList listing = co_await std::move(choosing);

    made.folders = std::move(found->folders);

    const std::vector<Listed> lines = listing.lines;
    const std::map<std::string, std::pair<int, Listed>> listed_as = number_listed(*found, std::move(listing.lines));
    std::vector<const std::pair<const std::string, TrackFile>*> ordered;

    for (const auto& one : found->sounds)
        if (one.second.taken) ordered.push_back(&one);

    std::sort(ordered.begin(), ordered.end(), [](const auto* one, const auto* other) { return one->second.where.text() < other->second.where.text(); });

    std::vector<std::string> places;

    for (const auto* entry : ordered) {
        const TrackFile& sounded = entry->second;
        Track one;

        one.where = sounded.where;

        try {
            const tal::meta::Description told = co_await tal::meta::described(sounded.where, files);

            one = track_of(sounded.where, told, now);
        } catch (const tal::Trouble&) {
        }

        if (!one.disc && sounded.disc) one.disc = sounded.disc;

        if (const auto listed = listed_as.find(entry->first); listed != listed_as.end()) {
            const Listed& line = listed->second.second;

            if (!one.number) one.number = listed->second.first;

            if (one.title.empty() && !line.title.empty()) {
                one.title = line.title;

                if (one.artist.empty()) one.artist = line.artist;
            }

            one.listed = listing.name;
        }

        made.tracks.push_back(track_tidied(std::move(one)));
        places.push_back(entry->first);
    }

    // A folder whose tracks the playlist lists is a disc: what else lies in it goes on its own, not
    // the folder whole with the tracks in it.
    const auto track_there = [&made](const tal::fs::Entry& one) { return std::any_of(made.tracks.begin(), made.tracks.end(), [&one](const Track& track) { return track.where.same(one.where); }); };
    const auto listed_folder = [&made](const tal::Path& folder_of) { return std::any_of(made.tracks.begin(), made.tracks.end(), [&folder_of](const Track& track) { return track.where.parent().same(folder_of); }); };

    made.rest = std::move(found->rest);

    if (!found->elsewhere.empty()) {
        std::erase_if(made.rest, [&listed_folder](const tal::fs::Entry& one) { return folder_like(one) && listed_folder(one.where); });

        for (tal::fs::Entry& one : found->elsewhere)
            if (listed_folder(one.where.parent()) && !track_there(one)) made.rest.push_back(std::move(one));
    }

    if (!lines.empty()) {
        made.listing = album_listed(listing.file, lines, made.tracks, places);

        co_return made;
    }

    for (const ReadList& other : listing.others) {
        made.listing = album_listed(std::string{other.where.name()}, other.lines, made.tracks, places);

        if (!made.listing.tracks.empty()) co_return made;
    }

    made.listing = AlbumListing{};

    co_return made;
}

// The tracks of the album in `folder` alone (`album_read`).
tal::Task<std::vector<Track>> album_tracks(tal::Port<tal::fs::Files> files, tal::Path folder, int now) {
    tal::Task<AlbumRead> reading = album_read(std::move(files), std::move(folder), now);

    co_return (co_await std::move(reading)).tracks;
}

// The album in `folder` of `tracks`, under the root `root` (`now` the year), as the layout of the
// servers wants it: its artist, title and year the commonest of its tracks' (Various Artists when
// no artist holds three in five of them; else what the name of its playlist says when it names an
// artist and an album, else the name of its folder: "Artist - Album (Year)", "Artist - Year -
// Album", or "Album (Year)" and "Year - Album" in the folder of its artist within the library),
// every file of it with its place under that one artist: the tracks named by their numbers and
// titles, in folders of discs when it has many; `rest`, what else lies in the folder and in those
// of its discs (`album_read`), beside them, that of a disc with its tracks (after the name of the
// disc where the folders of discs become one and the names meet). In place when nothing moves; to
// be decided when its tracks disagree on the album or two of its files would come to one name (any
// case); unknown without an album. How its tracks keep their order goes with it (`track_order`,
// `AlbumOrder`: gaps, numbers held twice, a track in two formats).
Recognized album_named(const tal::Path& root, const tal::Path& folder, std::vector<Track> tracks, const std::vector<tal::fs::Entry>& rest, int now) {
    std::vector<std::string> artists;
    std::vector<std::string> albums;
    std::vector<std::string> years;
    bool many_discs = false;

    for (const Track& one : tracks) {
        artists.push_back(one.credited());
        albums.push_back(one.album);
        years.push_back(one.year ? std::to_string(*one.year) : std::string{});
        many_discs = many_discs || one.disc.value_or(1) > 1 || one.discs.value_or(1) > 1;
    }

    auto [album, agreeing] = commonest(albums);
    auto [artist, credited] = commonest(artists);

    if (credited > 0 && credited * 10 < tracks.size() * 6) artist = std::string{various_artists};
    const std::string year_text = commonest(years).first;
    std::optional<int> year = year_text.empty() ? std::nullopt : year_said(year_text, now);

    if (album.empty()) {
        static const std::regex dated{R"(^(?:(.+?)\s+-\s+)?(\d{4})\s+-\s+(.+)$)"};
        std::vector<std::string> listings;

        for (const Track& one : tracks) listings.push_back(one.listed);

        const std::string listing = commonest(listings).first;
        const std::string folder_name = listing.find(" - ") != std::string::npos ? listing : std::string{folder.name()};
        std::smatch found;
        Named name = named(tal::Path{folder_name + ".flac"}, now);

        if (std::regex_match(folder_name, found, dated) && plausible_year(std::stoi(found.str(2)), now)) {
            const Named album_name = named(tal::Path{found.str(3) + ".flac"}, now);

            name.title = (found[1].matched ? found.str(1) + " - " : std::string{}) + album_name.title;
            name.year = std::stoi(found.str(2));
        }

        const std::string title = name.title;
        const std::size_t dash = title.find(" - ");

        if (dash != std::string::npos) {
            artist = artist.empty() ? title.substr(0, dash) : artist;
            album = title.substr(dash + 3);
        } else {
            album = title;

            if (artist.empty() && folder.within(root) && !folder.parent().same(root)) artist = std::string{folder.parent().name()};
        }

        if (!year) year = name.year;

        agreeing = tracks.size();
    }

    if (album.empty()) return Recognized{Standing::unknown};

    Recognized made;
    const std::string target = album_folder(artist, album, year);
    bool still = under(root, folder) == target;

    made.name.title = album;
    made.name.year = year;
    made.artist = artist.empty() ? std::string{various_artists} : artist;
    made.format = formats_of(tracks);
    made.now = under(root, folder);
    made.target = target;
    made.length = said::shelf::tracks(tracks.size(), std::to_string(tracks.size()));

    for (Track one : tracks) {
        one.album = album;
        one.year = year;

        one.album_artist = artist;

        const std::string from = under(root, one.where);
        const std::string to = track_placed(one, many_discs, one.where.extension());

        still = still && from == to;
        made.inside.emplace_back(from, to);
    }

    std::set<std::string> taken;

    for (const auto& pair : made.inside) taken.insert(tal::text::lowered(pair.second));

    for (const tal::fs::Entry& one : rest) {
        const tal::Path within = one.where.parent();
        const std::string from = under(root, one.where);
        const std::string name{one.where.name()};
        std::string place = target;

        // What lies in the folder of a disc goes where its tracks go, or stays in a folder of that
        // name when it holds none.
        if (!within.same(folder)) {
            const auto beside = std::find_if(tracks.begin(), tracks.end(), [&within](const Track& track) { return track.where.parent().same(within); });

            if (beside == tracks.end()) {
                place += "/" + std::string{within.name()};
            } else {
                const std::string& sounded = made.inside[static_cast<std::size_t>(beside - tracks.begin())].second;

                place = sounded.substr(0, sounded.rfind('/'));
            }
        }

        std::string to = place + "/" + name;

        // The covers of discs that come into one folder must not meet: the name of the disc before
        // its own keeps one a cover for the sieve ("CD1-cover.jpg").
        while (!within.same(folder) && taken.contains(tal::text::lowered(to))) to.insert(to.rfind('/') + 1, std::string{within.name()} + "-");

        taken.insert(tal::text::lowered(to));

        still = still && from == to;
        made.inside.emplace_back(from, to);
    }

    const TrackOrder order = track_order(tracks);

    made.order.missing = order.missing;
    made.order.repeated = order.repeated;
    made.order.discs = many_discs ? std::max(1, std::max_element(tracks.begin(), tracks.end(), [](const Track& one, const Track& other) { return one.disc.value_or(1) < other.disc.value_or(1); })->disc.value_or(1)) : 1;

    for (std::size_t at = 0; at < order.twins.size(); ++at) {
        const auto [better, worse] = order.twins[at];

        made.order.twins.push_back(TrackTwin{tracks[better].title, under(root, tracks[better].where), under(root, tracks[worse].where), order.lossless[at]});
    }

    std::set<std::string> aims;
    bool clashing = false;

    for (const auto& pair : made.inside) clashing = !aims.insert(tal::text::lowered(pair.second)).second || clashing;

    if (still) made.standing = Standing::placed;
    else if (clashing || agreeing * 10 < tracks.size() * 6) made.standing = Standing::deciding;
    else made.standing = Standing::moving;

    return made;
}

// The recognition of the entries of folders of the library at `root` of `files`, which holds as
// `library` says, from what the disk says: each film or folder of one by its name, where the layout
// of its server puts it, and its length from its description or the file; the year of `clock`
// bounds the years a name can have. Then the sources given (`consult`) are asked of those the disk
// does not settle (`Recognized::askable`, `Inquiry`). It goes in the background and tells
// `Recognizing` as it goes and when it ends.
Recognition::Recognition(tal::Port<tal::fs::Files> files, tal::Path root, Library library, tal::Port<tal::Clock> clock)
    : files_(std::move(files)), root_(std::move(root)), library_(library), clock_(std::move(clock)), now_(this_year(clock_)), places_(files_, root_) {}

namespace {

// Writes what was seen of the disk so far, in the background; a write that fails is passed (what
// is seen is a cache of what the disk says).
tal::Task<void> write_seen(std::shared_ptr<Seen> seen) {
    try {
        co_await seen->write();
    } catch (const tal::Trouble&) {
    }
}

}

// Recognizes the entries of `folder`, `entries` as they stand: what was recognized of them before
// stays while they stay as they were (the same size and time of change; another folder starts
// anew), those gone go, and the rest wait for their turn, which comes in the background (with
// `again`, every one: "Refresh" reads the disk anew past what was seen of it). In a library of
// memories the places those staying go to are claimed again, the folders listed anew. In the same
// folder, while the disk is read, what is under way goes on: only the entries that came meanwhile
// are read, by a pass of their own beside it (`runs_`), and while the sources are asked with
// nothing new to read, the asking goes on too.
void Recognition::start(const tal::Path& folder, const std::vector<tal::fs::Entry>& entries, bool again) {
    const bool same = folder.same(folder_);

    if (!same) {
        results_.clear();
        stamps_.clear();
    }

    folder_ = folder;

    if (running_ && seen_ != nullptr) saving_.run(write_seen(seen_));

    std::map<std::string, Recognized> kept;
    std::map<std::string, std::pair<std::uint64_t, std::chrono::system_clock::time_point>> stamped;
    std::vector<tal::fs::Entry> waiting;

    for (const tal::fs::Entry& one : entries) {
        if (!recognizable(one, library_.holding)) continue;

        const std::string name{one.where.name()};
        const auto found = results_.find(name);
        const auto stamp = stamps_.find(name);
        const std::pair<std::uint64_t, std::chrono::system_clock::time_point> now{one.size, one.modified};
        const bool known = !again && found != results_.end() && found->second.standing != Standing::waiting && stamp != stamps_.end() && stamp->second == now;

        kept[name] = known ? found->second : Recognized{};
        stamped[name] = now;

        if (!known) waiting.push_back(one);
    }

    results_ = std::move(kept);
    stamps_ = std::move(stamped);
    places_.forget();

    for (const auto& [name, one] : results_) claim(one);

    if (same && !again && (running_ || asking_)) {
        std::erase_if(waiting, [this](const tal::fs::Entry& one) { return pending_.contains(std::string{one.where.name()}); });

        if (waiting.empty() || running_) {
            for (const tal::fs::Entry& one : waiting) pending_.insert(std::string{one.where.name()});

            if (!waiting.empty()) {
                ++runs_;
                works_.run(recognize(std::move(waiting), generation_, false));
            }

            tell_recognizing();

            return;
        }
    }

    keep_replies();
    ++generation_;
    works_.cancel();
    asking_ = false;
    running_ = !waiting.empty();
    runs_ = running_ ? 1 : 0;
    pending_.clear();

    for (const tal::fs::Entry& one : waiting) pending_.insert(std::string{one.where.name()});

    if (running_) works_.run(recognize(std::move(waiting), generation_, again));
    else begin_asking(false);

    tell_recognizing();
}

// The sources not asked while `held`, the disk read alone; let go, they are asked of what the disk
// does not settle in the folder recognized now, once the disk is read.
void Recognition::hold_sources(bool held) {
    if (held == sources_held_) return;

    sources_held_ = held;

    if (!held && !running_ && !asking_) {
        begin_asking(false);
        tell_recognizing();
    }
}

// Gives up recognizing or asking the sources: what waits stays waiting, what the sources answered
// stays and is kept in the library.
void Recognition::stop() {
    if (!running_ && !asking_) return;

    if (running_ && seen_ != nullptr) saving_.run(write_seen(seen_));

    keep_replies();
    ++generation_;
    works_.cancel();
    running_ = false;
    runs_ = 0;
    pending_.clear();
    asking_ = false;
    tell_recognizing();
}

// Whether the sources were asked and none answered: no network, or no key, or every one refused.
bool Recognition::silent() const {
    if (inquiry_ == nullptr || asking_) return false;

    bool any = false;

    for (const auto& [name, one] : results_) {
        if (!one.consulted) continue;

        if (!one.consulted->answered.empty() || one.consulted->silent.empty()) return false;

        any = true;
    }

    return any;
}

// The sources to ask, in their order (the first the most trusted), those turned off left out; an
// inquiry anew when they changed, which asks of what the disk does not settle once the disk is
// read. None asks nothing.
void Recognition::consult(std::vector<std::shared_ptr<Source>> sources) {
    if (sources == sources_) return;

    if (asking_) stop();

    sources_ = std::move(sources);
    inquiry_ = sources_.empty() ? nullptr : std::make_shared<Inquiry>(files_, root_, sources_, clock_);

    if (!running_) begin_asking(false);

    tell_recognizing();
}

// "Ask the sources again": what is not certain yet asked again of every source, past the answers
// kept.
void Recognition::ask_again() {
    if (running_ || inquiry_ == nullptr) return;

    if (asking_) stop();

    begin_asking(true);
    tell_recognizing();
}

// Asks the sources, in the background, of what the disk does not settle (`again`: of what is not
// certain, anew); nothing without sources, while they are held (`hold_sources`), or with nothing to
// ask.
void Recognition::begin_asking(bool again) {
    if (inquiry_ == nullptr || sources_held_) return;

    ++generation_;
    asking_ = true;
    works_.run(consult_sources(generation_, again));
}

// Writes what the sources answered so far, in the background, past an end of the asking.
void Recognition::keep_replies() {
    if (inquiry_ != nullptr && asking_) saving_.run(keep_answers(inquiry_));
}

// What was recognized of the entry `name` of the folder, or nothing for one that is not recognized.
const Recognized* Recognition::of(std::string_view name) const {
    const auto found = results_.find(std::string{name});

    return found == results_.end() ? nullptr : &found->second;
}

// How many entries stand as `one`.
std::size_t Recognition::counted(Standing one) const {
    return static_cast<std::size_t>(std::count_if(results_.begin(), results_.end(), [one](const auto& held) { return held.second.standing == one; }));
}

// How many entries are recognized already.
std::size_t Recognition::done() const { return results_.size() - counted(Standing::waiting); }

// What waits to be read from the disk, shared by those reading it: the entries, the next to read
// and how many readers have not ended yet.
struct Recognition::Batch {
    std::vector<tal::fs::Entry> entries;
    std::size_t next = 0;
    std::size_t left = 0;
    bool again = false;
};

// Recognizes `waiting`: first from what was seen of the disk before (`Seen`, unless `again`), for
// the entries still as they were then (those whose folders beneath are to be checked go to the
// disk: `set_checks_beneath`, `recalled`), the prints of the library read anew, the places of
// memories claimed; the rest from the disk, several at once (`Reads`: more on the network, where
// every operation waits on the server), each told as it is recognized. Nothing once another start
// or a stop came (`generation`).
tal::Task<void> Recognition::recognize(std::vector<tal::fs::Entry> waiting, std::uint64_t generation, bool again) {
    if (seen_ == nullptr) seen_ = std::make_shared<Seen>(files_, root_, library_);

    const std::shared_ptr<Seen> seen = seen_;

    try {
        co_await seen->read();
    } catch (const tal::Trouble&) {
    }

    if (library_.holding == Holding::films) {
        const auto prints = std::make_shared<Prints>(files_, root_);

        try {
            co_await prints->read();
        } catch (const tal::Trouble&) {
        }

        prints_ = prints;
    }

    if (of_books(library_.holding)) {
        try {
            tal::Task<AuthorFolders> reading = author_folders(files_, root_);

            authors_ = co_await std::move(reading);
        } catch (const tal::Trouble&) {
        }

        try {
            if (const std::optional<tal::Bytes> kept = co_await files_->read(root_ / den / decisions_file)) decisions_ = decisions_read(tal::text::of(*kept));
        } catch (const tal::Trouble&) {
        }
    }

    if (library_.holding == Holding::comics) {
        try {
            SeriesFolders there = co_await series_folders(files_, root_, now_);

            series_ = std::make_shared<SeriesFolders>(std::move(there));
        } catch (const tal::Trouble&) {
        }
    }

    if (generation != generation_) co_return;

    const auto batch = std::make_shared<Batch>();

    batch->again = again;

    for (const tal::fs::Entry& one : waiting) {
        const Glimpse* kept = again ? nullptr : seen->of(glimpsed(root_, one));
        const bool doubted = kept != nullptr && checks_beneath_ && folder_like(one) && (!kept->beneath || !kept->beneath->empty());

        if (kept == nullptr || doubted) {
            batch->entries.push_back(one);

            continue;
        }

        Recognized made = kept->recognized;

        try {
            (void)co_await reprinted(one, made, kept->inner);
        } catch (const tal::Trouble&) {
        }

        if (generation != generation_) co_return;

        rename_decided(made, one.where);
        claim(made);
        put(std::string{one.where.name()}, std::move(made));
    }

    tell_recognizing();

    if (batch->entries.empty()) {
        co_await finish(generation);

        co_return;
    }

    bool remote = false;

    try {
        const tal::fs::Volume volume = co_await files_->volume(root_);

        remote = volume.remote;
    } catch (const tal::Trouble&) {
    }

    if (generation != generation_) co_return;

    const int wanted = remote ? reads_.network : reads_.local;
    const std::size_t many = std::min(batch->entries.size(), static_cast<std::size_t>(std::max(wanted, 1)));

    batch->left = many;

    for (std::size_t at = 0; at < many; ++at) works_.run(read_batch(batch, generation));
}

// Reads from the disk the entries of `batch` one after another, the next one not taken yet each
// time, telling each and keeping what the disk said of it (`Seen`; not of an entry that could not
// be read, which is unknown for now), or what was seen of it when the folders beneath it are to be
// checked and stand as they did (`recalled`); the last reader to end ends the recognition
// (`finish`). Each entry waits at the gate first (`gate`). Nothing once another start or a stop
// came (`generation`).
tal::Task<void> Recognition::read_batch(std::shared_ptr<Batch> batch, std::uint64_t generation) {
    while (true) {
        co_await gate_->pass();

        if (generation != generation_) co_return;

        if (batch->next >= batch->entries.size()) break;

        const tal::fs::Entry one = batch->entries[batch->next++];

        if (checks_beneath_ && !batch->again) {
            std::optional<Recognized> kept = co_await recalled(one);

            if (generation != generation_) co_return;

            if (kept) {
                claim(*kept);
                put(std::string{one.where.name()}, std::move(*kept));
                tell_recognizing();

                continue;
            }
        }

        Recognized made;
        std::vector<tal::fs::Entry> folders;
        bool failed = false;

        try {
            made = co_await examined(one, folders);
        } catch (const tal::Trouble&) {
            made = Recognized{Standing::unknown};
            failed = true;
        }

        Glimpse glimpse = glimpsed(root_, one);

        glimpse.recognized = made;

        // The folders of memories are read whole and not checked beneath, so theirs are not kept.
        if (library_.holding != Holding::memories) {
            glimpse.beneath.emplace();

            for (const tal::fs::Entry& folder : folders) glimpse.beneath->push_back(folder_stamp(root_, folder));
        }

        try {
            glimpse.inner = co_await reprinted(one, made, std::nullopt);
        } catch (const tal::Trouble&) {
        }

        if (generation != generation_) co_return;

        // Where a book or a comic from outside goes depends on what the library holds then.
        const bool lasting = (!of_books(library_.holding) && library_.holding != Holding::comics) || one.where.within(root_);

        if (!failed && lasting && seen_ != nullptr) seen_->keep(std::move(glimpse));

        put(std::string{one.where.name()}, std::move(made));
        tell_recognizing();
    }

    if (--batch->left > 0) co_return;

    co_await finish(generation);
}

// Ends a pass of the recognition from the disk; once the last of them ends (`runs_`), in a library
// of films runs of numbered names taken as episodes (`number_runs`), told, what was seen written to
// the library, then the sources asked of what the disk does not settle (said to be asked at once,
// so that nobody takes the recognition for done before they answer). Nothing once another start or
// a stop came (`generation`).
tal::Task<void> Recognition::finish(std::uint64_t generation) {
    if (runs_ > 0 && --runs_ > 0) co_return;

    const bool asking = inquiry_ != nullptr && !sources_held_;

    running_ = false;
    asking_ = asking_ || asking;

    if (library_.holding == Holding::films) number_runs();

    tell_recognizing();

    if (seen_ != nullptr) {
        const std::shared_ptr<Seen> seen = seen_;

        try {
            co_await seen->write();
        } catch (const tal::Trouble&) {
        }
    }

    if (generation != generation_) co_return;

    if (asking) co_await consult_sources(generation, false);
}

// The entries named as films whose titles end in a number after a separator (" - 05", ".05",
// "_05", or " 05" with a leading zero), two or more of one title with different numbers: each is
// the episode of its number, its season unknown, with nowhere to go yet, to be decided. A title
// with such a number alone stays a film ("Rambo - 2"), and so does "Rambo 2" with others.
void Recognition::number_runs() {
    static const std::regex ending{R"(^(.*?)(?:\s*-\s*|[._]|\s+(?=0))(\d{1,3})$)"};
    std::map<std::string, std::vector<std::pair<Recognized*, int>>> runs;

    for (auto& [name, one] : results_) {
        std::smatch found;

        if (one.standing == Standing::waiting || one.standing == Standing::unknown || one.episodes > 0 || one.name.serial()) continue;

        if (!std::regex_match(one.name.title, found, ending)) continue;

        const std::string base = found.str(1);

        if (base.empty()) continue;

        runs[tal::text::folded(base)].emplace_back(&one, std::stoi(found.str(2)));
    }

    for (auto& [title, run] : runs) {
        std::vector<int> numbers;

        for (const auto& [one, number] : run) numbers.push_back(number);

        std::sort(numbers.begin(), numbers.end());

        if (std::unique(numbers.begin(), numbers.end()) - numbers.begin() < 2) continue;

        for (auto& [one, number] : run) {
            std::smatch found;
            const std::string title_was = one->name.title;

            (void)std::regex_match(title_was, found, ending);
            one->name.title = found.str(1);
            one->name.episode = number;
            one->target.clear();
            one->standing = Standing::deciding;
        }
    }
}

// Puts `made` as what is recognized of the entry `name`, when it is still one of the folder; it
// waits to be read no more (`pending_`).
void Recognition::put(const std::string& name, Recognized made) {
    pending_.erase(name);

    if (const auto at = results_.find(name); at != results_.end()) at->second = std::move(made);
}

// What the sources are asked of, shared by those asking: the entries by name, the next to ask and
// how many askers have not ended yet.
struct Recognition::Questions {
    std::shared_ptr<Inquiry> inquiry;
    std::vector<std::string> names;
    std::size_t next = 0;
    std::size_t left = 0;
};

// Asks the sources of every entry the disk does not settle (`Recognized::askable`; `again`: of
// every one not certain, past the answers kept), several entries at once (`ask_some`): each source
// keeps its own pace, so its rules hold however many ask. Nothing without sources or with nothing
// to ask.
tal::Task<void> Recognition::consult_sources(std::uint64_t generation, bool again) {
    constexpr std::size_t at_once = 4;
    const auto questions = std::make_shared<Questions>();

    questions->inquiry = inquiry_;

    for (const auto& [name, one] : results_) {
        const bool unsure = one.consulted && one.consulted->judged.verdict != Verdict::certain && one.standing != Standing::placed;

        if (one.askable() || (again && unsure)) questions->names.push_back(name);
    }

    if (questions->inquiry == nullptr || questions->names.empty()) {
        if (generation == generation_ && asking_) {
            asking_ = false;
            tell_recognizing();
        }

        co_return;
    }

    asking_ = true;
    to_ask_ = questions->names.size();
    asked_ = 0;
    questions->left = std::min(at_once, questions->names.size());
    tell_recognizing();

    for (std::size_t one = 0; one < questions->left; ++one) works_.run(ask_some(questions, generation, again));
}

// Asks the sources of the entries of `questions` one after another, the next one not asked yet each
// time, each waiting at the gate first, settled by what they said (`settled`) and told; what was
// answered is written to the library now and then, and by the last asker to end at the end, which
// ends the asking. Nothing once another start or a stop came (`generation`).
tal::Task<void> Recognition::ask_some(std::shared_ptr<Questions> questions, std::uint64_t generation, bool again) {
    const std::shared_ptr<Inquiry> inquiry = questions->inquiry;

    while (true) {
        co_await gate_->pass();

        if (generation != generation_) co_return;

        if (questions->next >= questions->names.size()) break;

        const std::string name = questions->names[questions->next++];
        const auto found = results_.find(name);

        if (found == results_.end()) continue;

        const Recognized before = found->second;
        Consulted said;

        try {
            said = co_await inquiry->consulted(before.clues(), before.form(), before.known, again);
        } catch (const tal::Trouble&) {
        }

        if (generation != generation_) co_return;

        if (const auto still = results_.find(name); still != results_.end()) still->second = settled(before, std::move(said), library_.server, library_.titling);

        ++asked_;

        if (asked_ % kept_every == 0) co_await inquiry->keep();

        if (generation != generation_) co_return;

        tell_recognizing();
    }

    if (--questions->left > 0) co_return;

    co_await inquiry->keep();

    if (generation != generation_) co_return;

    asking_ = false;
    tell_recognizing();
}

// What was seen of `one` before, when the folders read beneath it are still as they were then
// (`same_beneath`), so that a disc or a season that got more files since is read anew; else none.
tal::Task<std::optional<Recognized>> Recognition::recalled(tal::fs::Entry one) const {
    if (seen_ == nullptr) co_return std::nullopt;

    const Glimpse* found = seen_->of(glimpsed(root_, one));

    if (found == nullptr || !found->beneath) co_return std::nullopt;

    // Another write may take the place of what was found while the disk answers.
    const Glimpse kept = *found;

    if (!co_await same_beneath(files_, root_, *kept.beneath)) co_return std::nullopt;

    Recognized made = kept.recognized;

    try {
        (void)co_await reprinted(one, made, kept.inner);
    } catch (const tal::Trouble&) {
    }

    rename_decided(made, one.where);

    co_return made;
}

// What the disk says of `one`: in a library of music its album or artist (`sounded`), in one of
// memories when they were taken (`remembered`); else a folder by the film or the series in it, a
// film by its name. The folders in it that it reads come into `folders`.
tal::Task<Recognized> Recognition::examined(tal::fs::Entry one, std::vector<tal::fs::Entry>& folders) {
    if (library_.holding == Holding::music) co_return co_await sounded(std::move(one), folders);

    if (library_.holding == Holding::memories) co_return co_await remembered(std::move(one));

    if (of_books(library_.holding)) co_return co_await booked(std::move(one), folders);

    if (library_.holding == Holding::comics) co_return co_await strung(std::move(one), folders);

    if (folder_like(one)) co_return co_await foldered(one.where, folders);

    Recognized made = standing_of(named(one.where, now_), under(root_, one.where), one.where, library_.server);

    std::vector<tal::Path> parts{one.where};

    if (made.standing != Standing::unknown) co_await describe(made, one.where, std::move(parts));

    co_return made;
}

// What the disk says of the folder `folder`: the largest film in it, by its name and its folder's,
// unless the films in it are two or more episodes (a season lying in it); else the episodes in it
// and in the folders in it (its seasons), counted, the seasons their names give, the first by its
// name, the numbers of the series those its tvshow.nfo gives (over those of the episode's
// description); else nothing known. The folders it reads for that come into `folders`.
tal::Task<Recognized> Recognition::foldered(tal::Path folder, std::vector<tal::fs::Entry>& folders) {
    const std::vector<tal::fs::Entry> inside = co_await files_->list(folder);
    std::optional<tal::fs::Entry> largest;
    std::vector<tal::Path> loose;

    for (const tal::fs::Entry& one : inside)
        if (!folder_like(one) && video(one.where.name())) {
            loose.push_back(one.where);

            if (!largest || one.size > largest->size) largest = one;
        }

    const bool episodic = loose.size() >= 2 && std::all_of(loose.begin(), loose.end(), [this](const tal::Path& one) {
        const Named name = named(one, now_);

        return name.season.has_value() && name.episode.has_value();
    });

    if (largest && !episodic) {
        Recognized made = standing_of(named(largest->where, now_), under(root_, largest->where), largest->where, library_.server);
        std::vector<tal::Path> parts{largest->where};

        if (made.name.part) {
            parts.clear();

            for (const tal::fs::Entry& one : inside)
                if (!folder_like(one) && video(one.where.name()))
                    if (const Named other = named(one.where, now_); other.part && other.title == made.name.title) parts.push_back(one.where);
        }

        if (made.standing != Standing::unknown) co_await describe(made, largest->where, std::move(parts));

        co_return made;
    }

    std::vector<tal::Path> seasons;

    for (const tal::fs::Entry& one : inside)
        if (folder_like(one)) {
            seasons.push_back(one.where);
            folders.push_back(one);
        }

    std::sort(seasons.begin(), seasons.end(), [](const tal::Path& one, const tal::Path& other) { return one.text() < other.text(); });

    std::optional<tal::Path> first;
    std::size_t episodes = 0;
    std::set<int> numbers;
    const auto seasoned = [this, &numbers](const std::vector<tal::Path>& files) {
        for (const tal::Path& one : files)
            if (const std::optional<int> season = named(one, now_).season) numbers.insert(*season);
    };

    if (episodic) {
        std::sort(loose.begin(), loose.end(), [](const tal::Path& one, const tal::Path& other) { return one.text() < other.text(); });
        first = loose.front();
        episodes = loose.size();
        seasoned(loose);
    }

    for (const tal::Path& season : seasons) {
        const std::vector<tal::fs::Entry> found = co_await files_->list(season);
        std::vector<tal::Path> films;

        for (const tal::fs::Entry& one : found)
            if (!folder_like(one) && video(one.where.name())) films.push_back(one.where);

        std::sort(films.begin(), films.end(), [](const tal::Path& one, const tal::Path& other) { return one.text() < other.text(); });
        episodes += films.size();
        seasoned(films);

        if (!first && !films.empty()) first = films.front();
    }

    if (!first) co_return Recognized{Standing::unknown};

    Named name = named(*first, now_);

    if (!name.season) co_return Recognized{Standing::unknown};

    Recognized made = standing_of(std::move(name), under(root_, *first), *first, library_.server);

    made.episodes = episodes;
    made.seasons.assign(numbers.begin(), numbers.end());

    if (made.standing != Standing::unknown) {
        std::vector<tal::Path> parts{*first};

        co_await describe(made, *first, std::move(parts));
        made.length = said::shelf::episodes(episodes, std::to_string(episodes));

        std::optional<tal::Bytes> shown;

        try {
            shown = co_await files_->read(folder / "tvshow.nfo");
        } catch (const tal::Trouble&) {
        }

        if (shown) {
            const std::string text = tal::text::of(*shown);

            if (std::vector<Identity> known = identities_of(text); !known.empty()) made.known = std::move(known);

            made = nfo_spelled(std::move(made), text, library_.server, library_.titling);
        }
    }

    co_return made;
}

// Whether the description `text` (an .nfo) can be of the film `one`, as the sources are weighed
// against the disk (`weighed`, the year `now`): its title or original title and its year against
// the name, its runtime against the length of the files. Not when the length is another (or that
// of a sample), nor when two of these speak against it: another title, another year, a length of
// another cut; what either does not say counts for it.
bool described_fits(const Recognized& one, std::string_view text, int now) {
    Candidate told;
    Clues clues;

    told.title = element_of(text, "title");
    told.original = element_of(text, "originaltitle");
    told.runtime = minutes_of(text);

    if (const std::optional<int> year = year_of(text, now)) told.years.push_back(*year);

    clues.title = one.name.title;
    clues.year = one.name.year;
    clues.edition = one.edition;
    clues.length = one.duration;

    const Weighing weighing = weighed(clues, told, now);
    const bool length_other = weighing.length_fit == LengthFit::other || weighing.length_fit == LengthFit::sample;
    const int against = static_cast<int>(weighing.name_fit == NameFit::far || weighing.name_fit == NameFit::numbered) + static_cast<int>(weighing.year_fit == YearFit::other) +
                        static_cast<int>(weighing.length_fit == LengthFit::cut);

    return !length_other && against < 2;
}

// What `one`, the film `video` (of the parts `parts`, a film cut onto several files), learns of
// the files themselves, their length summed, and of its description beside it (the one of its
// name, else movie.nfo): its runtime, its year and the numbers of its film at the sources; without
// a description that gives them, the numbers the names of its folder and file give
// (`identities_named`, "[tmdbid-4780]"). A description of a film that cannot be of this one
// (`described_fits`) says nothing of it: its name is kept as `misdescribed`, its numbers do not
// name the film. Its length is the description's, else the files'. What cannot be read says
// nothing.
tal::Task<void> Recognition::describe(Recognized& one, tal::Path video, std::vector<tal::Path> parts) {
    std::chrono::milliseconds summed{0};
    bool whole = !parts.empty();

    for (const tal::Path& part : parts) {
        std::optional<std::chrono::milliseconds> length;

        try {
            const tal::meta::Description told = co_await tal::meta::described(part, files_);

            length = told.properties.duration;
        } catch (const tal::Trouble&) {
        }

        if (!length) {
            whole = false;

            break;
        }

        summed += *length;
    }

    if (whole && summed.count() > 0) one.duration = std::chrono::duration_cast<std::chrono::seconds>(summed);

    for (const tal::Path& nfo : {video.parent() / (std::string{video.stem()} + ".nfo"), video.parent() / "movie.nfo"}) {
        std::string text;

        try {
            const std::optional<tal::Bytes> bytes = co_await files_->read(nfo);

            if (!bytes) continue;

            text = tal::text::of(*bytes);
        } catch (const tal::Trouble&) {
            continue;
        }

        if (one.episodes == 0 && !described_fits(one, text, now_)) {
            one.misdescribed = std::string{nfo.name()};

            break;
        }

        one.runtime = minutes_of(text);
        one.described_year = year_of(text, now_);
        one.known = identities_of(text);

        if (one.episodes == 0 && !one.name.season) one = nfo_spelled(std::move(one), text, library_.server, library_.titling);

        break;
    }

    if (one.known.empty() && one.misdescribed.empty()) {
        one.known = identities_named(video.parent().name());

        for (Identity& number : identities_named(video.name()))
            if (std::find(one.known.begin(), one.known.end(), number) == one.known.end()) one.known.push_back(std::move(number));
    }

    if (one.runtime) one.length = clock_of(*one.runtime);
    else if (one.duration) one.length = clock_of(*one.duration);
}

// `one`, the book at `where` in the library, under the name the person gave it there before
// (`book_decided`).
void Recognition::rename_decided(Recognized& one, const tal::Path& where) const {
    one = book_decided(std::move(one), root_, where, library_, decisions_, authors_, now_);
}

// What the disk says of `one` in a library of books: a file or a folder that is one book
// (`books_read`, `book_recognized`), or a folder that holds more of them (`books_recognized`). One
// in the library goes by the name the person gave it there before (`rename_decided`). One coming in
// goes where it is already (`book_home`), whatever the year it says. Where the server names no
// narrator, a recording that would meet another one's, read by somebody else, is told apart by
// hers. The folders read come into `folders`.
tal::Task<Recognized> Recognition::booked(tal::fs::Entry one, std::vector<tal::fs::Entry>& folders) const {
    const bool shelved = one.where.within(root_) && !one.where.same(root_);
    std::vector<std::string> above;

    if (shelved)
        for (tal::Path up = one.where.parent(); up.within(root_) && !up.same(root_); up = up.parent()) above.insert(above.begin(), std::string{up.name()});

    const std::vector<BookFound> found = co_await books_read(files_, one, library_.holding, above, shelved, now_, folders);
    std::vector<Recognized> all;

    for (const BookFound& book : found) {
        Recognized made = book_recognized(root_, book, library_, authors_, false);

        rename_decided(made, book.where);

        if (!shelved && made.standing != Standing::unknown) {
            tal::Task<std::optional<BookPlace>> looking = book_home(files_, root_, made, library_);
            const std::optional<BookPlace> home = co_await std::move(looking);

            if (home && (home->folder != made.book->folder || home->stem != made.book->stem)) {
                const Standing standing = made.standing;

                made = book_settled(std::move(made), *home);

                if (standing == Standing::deciding) made.standing = standing;
            }
        }

        if (library_.holding == Holding::audiobooks && library_.server != Server::audiobookshelf && made.standing != Standing::placed && !made.target.empty() && !book.book.narrator.empty()) {
            const std::optional<std::string> there = co_await narrator_there(files_, root_ / made.book->folder, now_);

            if (there && !there->empty() && author_key(*there) != author_key(book.book.narrator)) made = book_recognized(root_, book, library_, authors_, true);
        }

        all.push_back(std::move(made));
    }

    if (all.empty()) co_return Recognized{Standing::unknown};

    if (all.size() == 1 && found.front().where.same(one.where)) co_return std::move(all.front());

    co_return books_recognized(root_, one.where, all);
}

// What the disk says of `one` in a library of comics: a comic, or the folder of a series or of more
// of them (`comics_read`, `comics_recognized`), named as the person named it there before
// (`comics_decided`). The folders read come into `folders`.
tal::Task<Recognized> Recognition::strung(tal::fs::Entry one, std::vector<tal::fs::Entry>& folders) const {
    std::vector<std::string> above;

    if (one.where.within(root_) && !one.where.same(root_))
        for (tal::Path up = one.where.parent(); up.within(root_) && !up.same(root_); up = up.parent()) above.insert(above.begin(), std::string{up.name()});

    const std::shared_ptr<SeriesFolders> series = series_ != nullptr ? series_ : std::make_shared<SeriesFolders>();
    ComicsFound found = comics_decided(co_await comics_read(files_, one, std::move(above), now_, folders), root_, decisions_, now_);

    co_return co_await comics_recognized(files_, root_, one, std::move(found), series, library_.convert, now_);
}

// What the disk says of `one` in a library of music: a folder of tracks is an album
// (`album_named`); a folder of folders of albums is their artist, in place when every album is
// and to be moved with them all; a track alone, by the album its tags name, its own item; the rest
// unknown. The folders in it that it reads come into `folders`.
tal::Task<Recognized> Recognition::sounded(tal::fs::Entry one, std::vector<tal::fs::Entry>& folders) const {
    if (!folder_like(one)) {
        if (!sound(one.where.name())) co_return Recognized{Standing::unknown};

        std::vector<Track> alone;
        Track track;

        track.where = one.where;

        try {
            const tal::meta::Description told = co_await tal::meta::described(one.where, files_);

            track = track_of(one.where, told, now_);
        } catch (const tal::Trouble&) {
        }

        track = track_tidied(std::move(track));

        if (track.album.empty()) co_return Recognized{Standing::unknown};

        alone.push_back(std::move(track));

        Recognized made = album_named(root_, one.where.parent(), std::move(alone), {}, now_);
        const std::string now = under(root_, one.where);

        made.now = now;

        if (made.inside.empty() || made.inside.front().first == made.inside.front().second) made.standing = Standing::placed;
        else if (made.standing == Standing::placed) made.standing = Standing::moving;

        co_return made;
    }

    AlbumRead read = co_await album_read(files_, one.where, now_);

    folders = std::move(read.folders);

    if (!read.tracks.empty()) {
        Recognized made = album_named(root_, one.where, std::move(read.tracks), read.rest, now_);

        made.order.absent = read.listing.missing();

        co_return made;
    }

    std::vector<tal::fs::Entry> inside;

    try {
        inside = co_await files_->list(one.where);
    } catch (const tal::Trouble&) {
        co_return Recognized{Standing::unknown};
    }

    Recognized made;
    bool all_placed = true;

    made.name.title = std::string{one.where.name()};
    made.artist = made.name.title;
    made.now = under(root_, one.where);

    for (const tal::fs::Entry& sub : inside) {
        if (!folder_like(sub)) continue;

        folders.push_back(sub);

        AlbumRead album = co_await album_read(files_, sub.where, now_);

        folders.insert(folders.end(), album.folders.begin(), album.folders.end());

        if (album.tracks.empty()) continue;

        const Recognized known = album_named(root_, sub.where, std::move(album.tracks), album.rest, now_);

        if (known.standing == Standing::unknown) continue;

        ++made.albums;
        made.format = joined_formats(made.format, known.format);
        all_placed = all_placed && known.standing == Standing::placed;

        if (known.standing != Standing::placed) made.inside.insert(made.inside.end(), known.inside.begin(), known.inside.end());
    }

    if (made.albums == 0) co_return Recognized{Standing::unknown};

    made.standing = all_placed ? Standing::placed : Standing::moving;
    made.length = said::shelf::albums(made.albums, std::to_string(made.albums));

    co_return made;
}

// What the disk says of `one` in a library of memories: of a photo or a recording, when it was
// taken and where its layout and names put it (`memory_recognized`); of a folder, every memory in
// it and in its folders, each with where it goes (`inside`), the days they were taken, how many
// they are and their formats; in place when all that say when they were taken are, unknown when
// none says it. What is hidden and the folders of twa are passed by.
tal::Task<Recognized> Recognition::remembered(tal::fs::Entry one) {
    if (!folder_like(one)) co_return co_await memory_recognized(one.where);

    Recognized made;
    std::deque<tal::Path> waiting{one.where};
    std::optional<Moment> first;
    std::optional<Moment> last;
    std::size_t counted = 0;
    bool moving = false;

    made.now = under(root_, one.where);

    while (!waiting.empty()) {
        const tal::Path here = std::move(waiting.front());

        waiting.pop_front();

        std::vector<tal::fs::Entry> inside = co_await files_->list(here);

        std::sort(inside.begin(), inside.end(), [](const tal::fs::Entry& left, const tal::fs::Entry& right) { return left.where.text() < right.where.text(); });

        for (const tal::fs::Entry& sub : inside) {
            const std::string_view name = sub.where.name();

            if (name.starts_with(".") || name == den || name == aside) continue;

            if (folder_like(sub)) {
                waiting.push_back(sub.where);

                continue;
            }

            if (!photo(name) && !recording(name)) continue;

            const Recognized file = co_await memory_recognized(sub.where);

            ++counted;
            made.format = joined_formats(made.format, file.format);

            if (file.target.empty()) continue;

            const Moment day = *moment_written(file.name.title.substr(0, 10));

            if (!first || day < *first) first = day;

            if (!last || *last < day) last = day;

            moving = moving || file.standing == Standing::moving;
            made.inside.emplace_back(file.now, file.target);
        }
    }

    if (!first) co_return Recognized{Standing::unknown, {}, made.now};

    made.standing = moving ? Standing::moving : Standing::placed;
    made.name.title = moment_text(*first) + (*last == *first ? std::string{} : " – " + moment_text(*last));
    made.name.year = first->year;
    made.length = said::shelf::memories(counted, std::to_string(counted));

    co_return made;
}

// What the disk says of the photo or the recording at `file`: when it was taken, by its metadata
// (of a recording, on the clock it writes or of the system's zone then), else by its name
// (`witnesses_local`, `taken_from`), shown as its title, with its year, the length of a recording
// and its format; where its layout and names put it (by days into the folder of its day that has an
// event), a number after the name where another memory is there or goes there (`MemoryPlaces`), in
// place when that is where it lies. Unknown, with no target, when nothing says when it was taken.
tal::Task<Recognized> Recognition::memory_recognized(tal::Path file) {
    Recognized made;
    tal::meta::Description told;

    made.now = under(root_, file);
    made.format = format_of(file.extension());

    try {
        told = co_await tal::meta::described(file, files_);
    } catch (const tal::Trouble&) {
    }

    if (told.properties.duration && recording(file.name())) made.length = seconds_clock(std::chrono::duration_cast<std::chrono::seconds>(*told.properties.duration));

    const std::optional<Taken> taken = taken_from(witnesses_local(told, file.stem()));

    if (!taken) {
        made.standing = Standing::unknown;

        co_return made;
    }

    made.name.title = moment_shown(taken->at);
    made.name.year = taken->at.year;
    std::string wanted = memory_placed(made.now, taken->at, library_.layout, library_.dated_names);

    if (library_.layout == MemoryLayout::days) wanted = co_await places_.evented(std::move(wanted));

    made.target = co_await places_.reserve_place(made.now, std::move(wanted));
    made.standing = made.target == made.now ? Standing::placed : Standing::moving;

    co_return made;
}

// The places the memories `one` recognized go to claimed, so no other memory of this recognition
// goes there (`MemoryPlaces::reserve_place`): its target, or those of the memories in it.
void Recognition::claim(const Recognized& one) {
    if (library_.holding != Holding::memories) return;

    places_.claim(one.target);

    for (const auto& [from, to] : one.inside) places_.claim(to);
}

// What the prints of the library (`Prints`) say of the film `made` recognized of `one`, in a
// library of films: its samples read only when some print is of its size. A print of it at another
// place that is still there makes it the twin of that file (`twin`); one whose place is gone is
// the file moved or renamed outside twa, recognized as that place names it (`printed`) unless its
// own name puts it in place already. Nothing for a series, or what has no film, or in a library
// without prints (no look at the disk then, which on a share is a trip to the server). Gives the
// size of the film of a folder, looked at unless `inner` gives it (what was seen of it), or none.
tal::Task<std::optional<std::uint64_t>> Recognition::reprinted(tal::fs::Entry one, Recognized& made, std::optional<std::uint64_t> inner) const {
    if (library_.holding != Holding::films || made.episodes > 0 || made.now.empty() || prints_ == nullptr || prints_->all().empty()) co_return std::nullopt;

    const tal::Path file = folder_like(one) ? root_ / made.now : one.where;

    if (!video(file.name())) co_return std::nullopt;

    std::uint64_t size = one.size;

    if (folder_like(one) && inner) {
        size = *inner;
    } else if (folder_like(one)) {
        const std::optional<tal::fs::Entry> entry = co_await files_->look(file);

        if (!entry) throw tal::Trouble{tal::Kind::missing, "There is no " + file.text() + ".", file.text()};

        size = entry->size;
    }

    const std::optional<std::uint64_t> sized = folder_like(one) ? std::optional<std::uint64_t>{size} : std::nullopt;

    std::vector<const Printed*> alike = prints_->sized(size);

    std::erase_if(alike, [&made](const Printed* other) { return other->place == made.now; });

    if (alike.empty()) co_return sized;

    const Print print = co_await print_of(files_, file);
    const Printed* found = prints_->of(print);

    if (found == nullptr || found->place == made.now) co_return sized;

    const std::string place = found->place;
    tal::Path there_now = root_;
    std::size_t at = 0;

    while (at <= place.size()) {
        const std::size_t slash = std::min(place.find('/', at), place.size());

        if (slash > at) there_now = there_now / place.substr(at, slash - at);

        at = slash + 1;
    }

    bool standing = false;

    try {
        const std::optional<tal::fs::Entry> twin = co_await files_->look(there_now);

        standing = twin.has_value();
    } catch (const tal::Trouble&) {
    }

    if (standing) {
        made.twin = place;

        co_return sized;
    }

    if (made.standing == Standing::placed) co_return sized;

    Recognized again = standing_of(named(there_now, now_), made.now, file, library_.server);

    again.printed = place;
    made = std::move(again);

    co_return sized;
}

// Tells `Recognizing`.
void Recognition::tell_recognizing() {
    Recognizing told;

    bell_.ring(told);
}

}
