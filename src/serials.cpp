#include "serials.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/ascii.hpp"
#include "talcite/fs.hpp"
#include "twa/clash.hpp"
#include "drafts.hpp"
#include "names.hpp"
#include "pictures.hpp"
#include "probes.hpp"
#include "sequence.hpp"
#include "titles.hpp"
#include "twa/convention.hpp"
#include "twa/places.hpp"
#include "unicode.hpp"
#include "text.hpp"

// Series in the plan: a series on disk is one plan item, even when it lies in several places. The
// series folder, season packs (Show.S02.1080p) and loose episodes (Show.S03E01.mkv) with the same
// title are gathered into one (`gathered`). The item carries its episodes (`Part`), and `shelved`
// computes the steps: the series folder under the name from the layout, seasons in season folders,
// episodes under a name with their code, together with subtitles and the other companions. Adding
// to a folder that already exists is not a clash; only an occupied file is, and then that one
// episode stays while the rest go. The plan reads the disk only on the pool, like the rest of the
// plan.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

// The identity of a season with the given number under the series.
Identity season_under(const Identity& show, std::optional<int> number) {
    Identity made;

    made.kind = Kind::season;
    made.number = number;
    made.parent = std::make_shared<const Identity>(show);

    return made;
}

// The same episode under the series the item follows; the season number stays.
Identity reparented(const Identity& episode, const Identity& show) {
    Identity made = episode;

    made.parent = std::make_shared<const Identity>(season_under(show, episode.parent->number));

    return made;
}

// The videos a series folder from outside the library leaves behind: those in it and in its
// folders at any depth that neither are its episodes (`parts`, whose clashes are told on their own)
// nor go along (`brought`). A sample is the litter of a release and stays unmentioned. A season
// folder that is no season by its name nor by its episodes would otherwise stay outside without a
// word, as would bonus material and a film in a series folder.
std::vector<stdfs::path> strays_in(const stdfs::path& folder, const std::vector<Part>& parts, const std::vector<Brought>& brought) {
    std::set<stdfs::path> going;

    for (const Part& one : parts) going.insert(one.from);
    for (const Brought& one : brought) going.insert(one.origin);

    std::vector<stdfs::path> made;
    std::vector<stdfs::path> pending{folder};

    while (!pending.empty()) {
        const stdfs::path at = std::move(pending.back());

        pending.pop_back();

        for (const Listed& one : listed(at).all) {
            if (unseen(one.path)) continue;

            if (one.folder) pending.push_back(one.path);
            else if (one.file && film(one.path) && !going.contains(one.path) && bonus(one.path) != Bonus::sample)
                made.push_back(one.path);
        }
    }

    std::sort(made.begin(), made.end());

    return made;
}

// The part of an episode in several files that a video holds, by its code (`Episodic::part`), or
// nothing.
std::optional<int> coded_part(const stdfs::path& video) {
    const std::optional<Episodic> coded = episodic(text(video.stem()));

    return coded ? coded->part : std::nullopt;
}

// The file name of an episode's video: the layout's name for the episode, and for an episode in
// several files the part the video holds, as the parts of a film are named: "Show S02E01 - Title -
// part1.mp4". Its NFO and companions take the same stem.
std::string filed(const Identity& episode, const Library& on, const Part& part) {
    const std::string piece = part.piece ? " - part" + std::to_string(*part.piece) : std::string{};

    return named(episode, on, piece + text(part.from.extension()));
}

// Collects the episodes in a folder into the series thing: video files with a code in the name,
// each under the season from its own code, and the others by their siblings' sequence
// (`sequenced`), under the folder's season (`season`: a season folder, a pack), else the one the
// names give. A season that neither a code nor a folder gave is a guess (`Part::guessed`); names
// that give no season at all number the episodes across the series (`Part::counted`), and until a
// source tells the seasons apart (`renumbered`) such an episode stands under the first. The folder
// comes through the listings of a visit (`listings`) when there are any.
void collected(const stdfs::path& folder, std::optional<int> season, Serial& into, Listings* listings) {
    std::vector<stdfs::path> videos;

    for (const Listed& one : listed(folder, listings).all)
        if (one.file && film(one.path)) videos.push_back(one.path);

    const std::map<stdfs::path, Sequenced> sequence = sequenced(videos, text(folder.filename()));

    for (const stdfs::path& video : videos) {
        Identity episode;

        episode.kind = Kind::episode;

        std::optional<int> placed_in;
        std::optional<int> counted;
        std::optional<int> piece;
        bool guessed = false;

        if (const std::optional<Episodic> coded = episodic(text(video.stem()))) {
            episode.title = coded->title;
            episode.number = coded->number;
            episode.through = coded->through;
            placed_in = coded->season;
            piece = coded->part;
        } else if (const auto found = sequence.find(video); found != sequence.end()) {
            episode.title = found->second.title;
            episode.number = found->second.number;
            episode.through = found->second.through;
            placed_in = season ? season : found->second.season.value_or(1);

            guessed = !season;

            if (guessed && !found->second.season) counted = found->second.number;
        } else {
            continue;
        }

        episode.parent = std::make_shared<const Identity>(season_under(into.show, placed_in));

        if (valid(episode))
            into.parts.push_back(Part{.from = video, .identity = std::move(episode), .counted = counted, .guessed = guessed, .piece = piece});
    }
}

// How many episodes a file holds past its first: the span to its last (`Identity::through`).
int spanned(const Identity& episode) { return episode.through ? *episode.through - *episode.number : 0; }

// The episodes an item holds, as a source's counts are compared with them (`Recognition::held`):
// the season when a code, a folder or the names give it, and the last number of each file; an
// episode counted across the series has no season.
std::vector<Held> held_in(const std::vector<Part>& parts) {
    std::vector<Held> made;

    for (const Part& part : parts) {
        if (part.counted) made.push_back(Held{std::nullopt, *part.counted + spanned(part.identity)});
        else made.push_back(Held{part.identity.parent->number, part.identity.through.value_or(*part.identity.number)});
    }

    return made;
}

// The words a number of an episode follows in a name, in the languages of twa, in small letters:
// "Odcinek 5", "Odc. 5", "E05", "Ep. 5", "Folge 5", "Díl 5", "Серия 5", "에피소드 5".
// The forms with a sign after the number (第5話, 第5集, 5화) are read apart (`numbered`).
constexpr auto episode_words = std::to_array<std::string_view>(
    {"episode", "ep", "e", "odcinek", "odc", "folge", "d\xC3\xADl", "epizoda", "episodio", "cap\xC3\xADtulo", "capitulo", "cap",
     "\xC3\xA9pisode", "puntata", "epis\xC3\xB3" "dio", "aflevering", "afl", "\xD1\x81\xD0\xB5\xD1\x80\xD0\xB8\xD1\x8F",
     "\xD1\x81\xD0\xB5\xD1\x80\xD1\x96\xD1\x8F", "\xD1\x8D\xD0\xBF\xD0\xB8\xD0\xB7\xD0\xBE\xD0\xB4",
     "\xD0\xB5\xD0\xBF\xD1\x96\xD0\xB7\xD0\xBE\xD0\xB4", "\xEC\x97\x90\xED\x94\xBC\xEC\x86\x8C\xEB\x93\x9C",
     "\xE3\x82\xA8\xE3\x83\x94\xE3\x82\xBD\xE3\x83\xBC\xE3\x83\x89"});

// Whether the byte separates the words of a name: a blank, a dot, an underscore or a dash.
bool separating(char sign) { return sign == ' ' || sign == '.' || sign == '_' || sign == '-'; }

// The run of ASCII digits at `at`, its end and value, when it has one to `most` digits.
std::optional<std::pair<std::size_t, int>> digits_at(std::string_view text, std::size_t at, std::size_t most) {
    std::size_t end = at;

    while (end < text.size() && std::isdigit(static_cast<unsigned char>(text[end])) != 0) ++end;

    if (end == at || end - at > most) return std::nullopt;

    return std::pair{end, std::stoi(std::string{text.substr(at, end - at)})};
}

// The text after the leading word, when it starts with it as a whole word: the word, then a dot,
// separators or a digit.
std::optional<std::string_view> after_word(std::string_view text, std::string_view word) {
    if (!text.starts_with(word)) return std::nullopt;

    std::string_view rest = text.substr(word.size());

    if (!rest.empty() && rest.front() == '.') rest.remove_prefix(1);

    const std::size_t was = rest.size();

    while (!rest.empty() && separating(rest.front())) rest.remove_prefix(1);

    if (rest.size() == was && (rest.empty() || std::isdigit(static_cast<unsigned char>(rest.front())) == 0)) return std::nullopt;

    return rest;
}

// The title key for gathering: letters and digits regardless of case, without the ASCII characters
// between them, so The.Office.US and The Office (US) are the same series. Beyond ASCII the key
// ignores case and Unicode normalization form (`unicode::caseless`), so Świat.według.Kiepskich from
// macOS meets świat według kiepskich written elsewhere.
std::string keyed(std::string_view title) {
    std::string made;

    for (const char sign : unicode::caseless(title)) {
        const auto byte = static_cast<unsigned char>(sign);

        if (byte >= 0x80) made += sign;
        else if (std::isalnum(byte) != 0) made += talcite::ascii::lowered(sign);
    }

    return made;
}

// The same series: the same title key, and the same year when both sides know it.
bool akin(const Identity& one, const Identity& two) {
    return keyed(one.title) == keyed(two.title) &&
           (!one.years.from || !two.years.from || *one.years.from == *two.years.from);
}

// The number of an episode from a name without a code, for a drop into a series whose season is
// known (`Frame::season`): the name may start with the series' title, then a word of an episode
// (`episode_words`) or 第, then the number of one to three digits, and after it nothing, a
// separator with anything (a title, which a drop does not keep), a second number of the same file
// ("05-06"), or the sign 話, 话, 集, 回, 화 or 회. "Odcinek 5", "05", "05 - Kraków", "1670 - 05", "E05"
// and "第5話" give 5; "Rambo 2" (another title), "Heat 1995" (a year), "720p" (a tag) and "CD1" (a
// disc) give nothing.
std::optional<std::pair<int, std::optional<int>>> numbered(std::string_view stem, const Identity& show) {
    std::string_view rest = stem;

    // The series' title in front, compared as gathering compares titles (`keyed`), ends at a
    // separator.
    if (const std::string title = keyed(show.title); !title.empty())
        for (std::size_t at = 1; at < stem.size(); ++at)
            if (!std::isalnum(static_cast<unsigned char>(stem[at])) && static_cast<unsigned char>(stem[at]) < 0x80 &&
                keyed(stem.substr(0, at)) == title) {
                rest = stem.substr(at);

                break;
            }

    const std::string low = unicode::caseless(rest);

    std::string_view text = low;

    while (!text.empty() && separating(text.front())) text.remove_prefix(1);

    // The words and signs are compared as the name is, through `unicode::caseless`, which also
    // brings Hangul to one form.
    if (const std::string ordinal = unicode::caseless("\xE7\xAC\xAC"); text.starts_with(ordinal)) {
        text.remove_prefix(ordinal.size());
    } else {
        for (const std::string_view word : episode_words)
            if (const std::optional<std::string_view> after = after_word(text, unicode::caseless(word))) {
                text = *after;

                break;
            }
    }

    const std::optional<std::pair<std::size_t, int>> first = digits_at(text, 0, 3);

    if (!first) return std::nullopt;

    std::optional<int> through;
    std::string_view tail = text.substr(first->first);

    if (tail.size() > 1 && tail.front() == '-')
        if (const std::optional<std::pair<std::size_t, int>> second = digits_at(tail, 1, 3); second && second->second > first->second) {
            const std::string_view beyond = tail.substr(second->first);

            if (beyond.empty() || separating(beyond.front()) || beyond.front() == '(' || beyond.front() == '[') {
                through = second->second;
                tail = beyond;
            }
        }

    for (const std::string_view sign : {"\xE8\xA9\xB1", "\xE8\xAF\x9D", "\xE9\x9B\x86", "\xE5\x9B\x9E", "\xED\x99\x94", "\xED\x9A\x8C"})
        if (tail.starts_with(unicode::caseless(sign))) return std::pair{first->second, through};

    if (!tail.empty() && !separating(tail.front()) && tail.front() != '(' && tail.front() != '[') return std::nullopt;

    return std::pair{first->second, through};
}

// The season number of a part. An episode in a part always has a numbered season: `collected` and
// the recognition build it that way, and `valid` enforces it.
int season_number(const Part& one) { return *one.identity.parent->number; }

// The parts in order of season, episode number and source path.
std::vector<const Part*> ordered(const std::vector<Part>& parts) {
    std::vector<const Part*> made;

    for (const Part& one : parts) made.push_back(&one);

    std::sort(made.begin(), made.end(), [](const Part* left, const Part* right) {
        return std::tuple{season_number(*left), left->identity.number, left->piece, left->from} <
               std::tuple{season_number(*right), right->identity.number, right->piece, right->from};
    });

    return made;
}

// Takes a path as it is at the moment of a step back to today's disk, undoing the folder moves
// planned before it, newest first. A moved folder itself comes out under its old name with nothing
// appended.
stdfs::path earlier(stdfs::path relative, const std::vector<Moved>& shifts) {
    for (auto one = shifts.rbegin(); one != shifts.rend(); ++one)
        if (const std::optional<stdfs::path> carried = twa::moved_along(relative, one->to, one->from)) relative = *carried;

    return relative;
}

// Carries today's path to where it is at the moment of a step, applying the folder moves planned
// before it. A moved folder itself comes out under its new name with nothing appended; that is how
// it is compared with the series folder.
stdfs::path later(stdfs::path relative, const std::vector<Moved>& shifts) {
    for (const Moved& one : shifts)
        if (const std::optional<stdfs::path> carried = twa::moved_along(relative, one.from, one.to)) relative = *carried;

    return relative;
}

// The kind of a folder in the library root according to the recognition.
std::optional<Kind> kind_at(const stdfs::path& folder, const Library& on) {
    const std::optional<Identity> known = guessed(folder, on);

    return known ? std::optional{known->kind} : std::nullopt;
}

// The series folder in the library. It is the name from the layout, unless a series stands under
// another spelling of the same years, and then it is that folder: the year alone in a layout with
// a range (Show (2008) for a finished Show (2008-2013)), the range in a layout without one, or the
// open range Show (2008-). They all name the same series, and a person has already chosen one, so
// the series is not renamed for the spelling of its years alone. A film under another spelling is
// not a series.
stdfs::path homed(const Identity& show, const Library& on) {
    const stdfs::path wanted = placed(show, on);

    std::error_code why;

    if (stdfs::is_directory(on.root / wanted, why)) return wanted;

    std::vector<std::string> spellings;

    for (const Layout other : {Layout::neutral, Layout::jellyfin}) {
        Library spelled = on;

        spelled.layout = other;

        spellings.push_back(text(placed(show, spelled)));
    }

    if (show.years.from) {
        std::string open = spellings.front();

        open.insert(open.size() - 1, "-");
        spellings.push_back(std::move(open));
    }

    for (const std::string& one : spellings) {
        const stdfs::path path = talcite::fs::from_string(one);

        if (path != wanted && kind_at(on.root / path, on) == Kind::series) return path;
    }

    // A series folder with tags (Show (2008) [tvdbid-81189]) is the same series under the same
    // name: the tags stay and the series is added to it. Names without brackets drop out before
    // anyone asks the disk for the kind.
    spellings.push_back(text(wanted));

    std::error_code trouble;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{on.root, trouble}) {
        const std::string name = text(one.path().filename());

        if (name.find_first_of("{[") == std::string::npos) continue;

        const std::string bare = unmarked(name);

        if (bare == name || std::find(spellings.begin(), spellings.end(), bare) == spellings.end()) continue;

        if (kind_at(one.path(), on) == Kind::series) return one.path().filename();
    }

    return wanted;
}

// The season folder under the series folder, named by the layout.
stdfs::path season_at(const stdfs::path& to, const Identity& show, std::optional<int> number, const Library& on) {
    return to / placed(season_under(show, number), on).filename();
}

// Whether the path is a series folder in the library: an item that starts at a folder recognized
// as a series.
bool home_at(const stdfs::path& folder, const Library& on) {
    std::error_code why;

    if (!stdfs::is_directory(folder, why)) return false;

    const std::optional<Identity> known = guessed(folder, on);

    return known && known->kind == Kind::series;
}

// A series being tidied up (`tidied`): the library, the moves of whole folders decided so far
// (`shifts`, through which `earlier` and `later` read a path), the targets already claimed, the
// folders that move whole, and the listings read once. Whether something stands, is a folder or
// is the same file is asked of the disk as it is before the shifts.
struct Shifting {
    // A tidy-up of a series in `given`, with nothing decided yet.
    explicit Shifting(const Library& given) : on(given), root(given.root) {}

    // Whether something stands at `at`.
    [[nodiscard]] bool stands(const stdfs::path& at) const {
        std::error_code why;

        return stdfs::exists(stdfs::symlink_status(root / earlier(at, shifts), why));
    }

    // Whether a folder stands at `at`.
    [[nodiscard]] bool folder_at(const stdfs::path& at) const {
        std::error_code why;

        return stdfs::is_directory(stdfs::symlink_status(root / earlier(at, shifts), why));
    }

    // Whether the two paths are one file.
    [[nodiscard]] bool same(const stdfs::path& left, const stdfs::path& right) const {
        std::error_code why;

        return stdfs::equivalent(root / earlier(left, shifts), root / earlier(right, shifts), why);
    }

    // The listing of a folder of the library, read once.
    const Folder& around(const stdfs::path& folder) {
        auto found = listings.find(folder);

        if (found == listings.end()) found = listings.emplace(folder, listed(root / folder)).first;

        return found->second;
    }

    const Library& on;
    stdfs::path root;
    std::vector<Moved> shifts;
    std::set<stdfs::path> claimed;
    std::set<stdfs::path> whole;
    std::map<stdfs::path, Folder> listings;
};

// A folder with the episodes of one season (in the series, or a pack in the root) moves whole to
// the season's place when that place is free; otherwise its episodes move one by one. Only a
// folder whose name says it is a season moves whole; a second folder of the same series is not a
// season, even if it holds the episodes of one.
void seasons_shifted(Shifting& now, const Placement& one, const Identity& show, const std::optional<stdfs::path>& home, const stdfs::path& to) {
    std::map<stdfs::path, std::vector<const Part*>> held;

    for (const Part& part : one.parts) held[part.from.parent_path()].push_back(&part);

    for (const auto& [folder, parts] : held) {
        if (folder.empty() || (home && folder == *home) || folder == to) continue;

        const stdfs::path above = folder.parent_path();
        const bool fitting = ((home && above == *home) || above == to || above.empty()) && season_named(text(folder.filename())).has_value();
        const int season = season_number(*parts.front());
        const bool single = std::all_of(parts.begin(), parts.end(), [season](const Part* each) { return season_number(*each) == season; });

        if (!fitting || !single) continue;

        const stdfs::path target = season_at(to, show, season, now.on);
        const stdfs::path current = later(folder, now.shifts);

        if (current == target) continue;

        if (!now.stands(target) || now.same(current, target)) {
            now.shifts.push_back(Moved{current, target});
            now.whole.insert(folder);
        }
    }
}

// The name a new version of an episode takes beside the one there, in the same season folder:
// the episode's name with the label of the incoming file (`version_label`), " - 1080p", and a
// number after the label while the name is taken. Plex shows files with one episode code in one
// season folder as versions of the episode; the other layouts get no such answer (`Ruling::both`
// is refused there, see `fetched`).
stdfs::path episode_version(const stdfs::path& root, const stdfs::path& target, const stdfs::path& incoming) {
    Look look;

    look.name = incoming.filename();

    const std::string stem = text(target.stem()) + " - " + version_label(look);
    const std::string extension = text(target.extension());

    std::error_code why;

    stdfs::path made = target.parent_path() / talcite::fs::from_string(stem + extension);

    for (int count = 2; stdfs::exists(root / made, why); ++count)
        made = target.parent_path() / talcite::fs::from_string(stem + " " + std::to_string(count) + extension);

    return made;
}

// The moves of the episodes, one by one, for those whose folder does not move whole: the season
// folders they need, what goes to the trash or is renamed in place first to clear the way
// (`cleared`), the moves themselves (an episode takes its companions along), and every file that
// leaves its folder (`gone`). A target taken by something else, the episode's or one of its
// companions', is a clash of that episode.
struct Moving {
    std::vector<Step> cleared;
    std::vector<Step> moves;
    std::set<stdfs::path> needed;
    std::set<stdfs::path> gone;
};

// An episode the series keeps after the tidy-up: its season, its numbers and its piece, and where
// its video will stand.
struct Kept {
    int season = 0;
    int number = 0;
    int through = 0;
    std::optional<int> piece{};
    stdfs::path at{};
};

// What a part keeps of its episode at `at`, or nothing for a part without a number.
std::optional<Kept> kept_of(const Part& part, const stdfs::path& at) {
    if (!part.identity.number) return std::nullopt;

    const int number = *part.identity.number;

    return Kept{season_number(part), number, part.identity.through.value_or(number), part.piece, at};
}

// Whether two kept episodes overlap, as `holder` reads a season: the same season, numbers that
// meet, and the same piece or a whole on either side.
bool overlapping(const Kept& one, const Kept& other) {
    if (one.season != other.season || one.through < other.number || other.through < one.number) return false;

    return !(one.piece && other.piece && one.piece != other.piece);
}

// Whether two kept episodes are one and the same: the same season, numbers and piece. Only such
// files are versions of one episode, which one can take the place of the other without costing
// another episode.
bool twinned(const Kept& one, const Kept& other) {
    return one.season == other.season && one.number == other.number && one.through == other.through && one.piece == other.piece;
}

// One video of a series being tidied up: its part, where it stands now (after the folder moves),
// where it goes, and the episode it keeps.
struct Video {
    const Part* part = nullptr;
    stdfs::path current;
    stdfs::path target;
    std::optional<Kept> kept;
};

// The moves of the episodes of `one` into the series folder `to` (see `Moving`), the clashes and
// the contests into `laid`. Two videos of one episode under different names ("Show S01E03 -
// Pilot.mkv" in place and "Show.S01E03.720p.mkv" beside it) do not both stay as they are: the one
// in place keeps the episode, otherwise the first in order. The other one, of exactly that episode,
// is a contest for the person (`Laid::contests`, as in `fetched`), and its answer
// (`Placement::rulings`) gives the steps: To the trash sends it and the files named after it to the
// library's trash; Replace sends the keeper there instead, all but its NFO, which the other one
// takes with the keeper's name, unless it brings its own; Keep both, only in Plex, gives it the
// name given or proposed (`episode_version`), the keeper renamed first when asked; Skip, an answer
// still missing and Keep both elsewhere leave it as it is. A video that only overlaps a kept one
// (a file of two episodes) is a clash at the keeper's place.
Moving episodes_moved(Shifting& now, const Placement& one, const Identity& show, const stdfs::path& to, Laid& laid) {
    Moving made;

    std::vector<Video> shelves;

    for (const Part* part : ordered(one.parts)) {
        const Identity episode = reparented(part->identity, show);
        const stdfs::path season = season_at(to, show, season_number(*part), now.on);
        const stdfs::path target = season / talcite::fs::from_string(filed(episode, now.on, *part));

        shelves.push_back(Video{part, later(part->from, now.shifts), target, kept_of(*part, target)});
    }

    // The keepers: first those in place, then the rest in order, each that meets none kept before.
    // Each other one is the contest or the clash of the keeper it meets.
    std::vector<std::size_t> keepers;
    std::vector<std::pair<std::size_t, std::size_t>> others;

    for (std::size_t at = 0; at < shelves.size(); ++at)
        if (shelves[at].current == shelves[at].target && shelves[at].kept) keepers.push_back(at);

    for (std::size_t at = 0; at < shelves.size(); ++at) {
        const Video& each = shelves[at];

        if (each.current == each.target && each.kept) continue;

        const auto held = each.kept ? std::find_if(keepers.begin(), keepers.end(), [&](std::size_t kept) { return overlapping(*shelves[kept].kept, *each.kept); })
                                    : keepers.end();

        if (held == keepers.end()) keepers.push_back(at);
        else others.emplace_back(at, *held);
    }

    // What the steps clearing the way take away: the places they free for the moves after them.
    std::set<stdfs::path> vacated;

    const auto free = [&now, &vacated](const stdfs::path& from, const stdfs::path& at) {
        return !now.claimed.contains(at) && (!now.stands(at) || now.same(from, at) || vacated.contains(at));
    };

    // The files named after a video, where they stand now and where they stood before the moves.
    const auto riders = [&now](const Video& each) {
        std::vector<std::pair<stdfs::path, stdfs::path>> made;

        for (const stdfs::path& companion : companions(now.root / each.part->from, now.around(each.part->from.parent_path()))) {
            const stdfs::path origin = companion.lexically_relative(now.root);

            made.emplace_back(later(origin, now.shifts), origin);
        }

        return made;
    };

    // A video and the files named after it to the library's trash.
    const auto trashed = [&](const Video& each, bool keep_nfo, const stdfs::path& nfo) {
        made.cleared.push_back(Trashed{each.current});
        vacated.insert(each.current);
        made.gone.insert(each.part->from);

        for (const auto& [current, origin] : riders(each)) {
            const bool note = unicode::caseless(text(current.extension())) == ".nfo";

            if (note && keep_nfo) {
                if (current != nfo) {
                    made.cleared.push_back(Moved{current, nfo});
                    now.claimed.insert(nfo);
                    made.gone.insert(origin);
                }

                continue;
            }

            made.cleared.push_back(Trashed{current});
            vacated.insert(current);
            made.gone.insert(origin);
        }
    };

    std::set<std::size_t> replaced;

    for (const auto& [at, kept] : others) {
        Video& each = shelves[at];
        Video& keeper = shelves[kept];

        if (!twinned(*keeper.kept, *each.kept)) {
            laid.clashes.push_back(Clash{keeper.target, {each.part->from}});

            continue;
        }

        Contest contest;

        contest.incoming = now.root / each.part->from;
        contest.present = keeper.part->from;
        contest.at = keeper.target;
        contest.disc = each.kept->season;
        contest.number = each.kept->number;
        contest.suggested = now.on.layout == Layout::plex ? episode_version(now.root, keeper.target, now.root / each.part->from) : stdfs::path{};

        laid.contests.push_back(contest);

        const Ruling* ruling = ruling_of(one, contest);

        if (ruling == nullptr || ruling->way == Ruling::Way::skip || (ruling->way == Ruling::Way::both && now.on.layout != Layout::plex)) continue;

        if (ruling->way == Ruling::Way::trash) {
            trashed(each, false, {});

            continue;
        }

        if (ruling->way == Ruling::Way::replace) {
            if (replaced.contains(kept)) continue;

            const std::vector<std::pair<stdfs::path, stdfs::path>> own = riders(each);
            const bool noted = std::any_of(own.begin(), own.end(), [](const auto& rider) { return unicode::caseless(text(rider.first.extension())) == ".nfo"; });

            trashed(keeper, !noted, keeper.target.parent_path() / talcite::fs::from_string(text(keeper.target.stem()) + ".nfo"));
            replaced.insert(kept);

            each.target = keeper.target;
            std::replace(keepers.begin(), keepers.end(), kept, at);

            continue;
        }

        // Keep both: the second version under the name given or proposed, the keeper renamed in
        // place first when the person gave it a new name and it stands in its place.
        if (keeper.current == keeper.target)
            for (Step& step : displacing(now.root, ruling->displaced, keeper.current)) {
                if (const auto* moved = std::get_if<Moved>(&step)) {
                    vacated.insert(moved->from);
                    now.claimed.insert(moved->to);
                }

                made.cleared.push_back(std::move(step));
            }

        each.target = ruling->named.empty() ? contest.suggested : keeper.target.parent_path() / talcite::fs::from_string(ruling->named);
        keepers.push_back(at);
    }

    std::sort(keepers.begin(), keepers.end());

    for (const std::size_t at : keepers) {
        const Video& each = shelves[at];
        const Part* part = each.part;
        const stdfs::path& current = each.current;
        const stdfs::path& target = each.target;
        const stdfs::path season = target.parent_path();

        if (current == target) continue;

        bool clear = free(current, target) && (!now.stands(season) || now.folder_at(season));

        const std::string stem = text(target.stem());

        std::vector<Moved> riding;
        std::vector<stdfs::path> origins{part->from};

        for (const auto& [from, origin] : riders(each)) {
            const stdfs::path into = season / renamed(now.root / origin, now.root / part->from, stem);

            clear = clear && free(from, into);
            riding.push_back(Moved{from, into});
            origins.push_back(origin);
        }

        if (!clear) {
            laid.clashes.push_back(Clash{target, {part->from}});

            continue;
        }

        if (!now.stands(season)) made.needed.insert(season);

        now.claimed.insert(target);
        made.moves.push_back(Moved{current, target});

        for (Moved& rider : riding) {
            now.claimed.insert(rider.to);
            made.moves.push_back(std::move(rider));
        }

        if (target.parent_path() != current.parent_path())
            for (const stdfs::path& origin : origins) made.gone.insert(origin);
    }

    return made;
}

// Whether the folder empties completely: every file in it leaves (`gone`), and every subfolder
// moves whole or empties too. The empty subfolders go into `trash`, deepest first. A link stays,
// so a folder holding one will not become empty.
bool emptied(const Shifting& now, const stdfs::path& folder, const std::set<stdfs::path>& gone, std::vector<stdfs::path>& trash) {
    std::error_code why;

    for (const stdfs::directory_entry& each : stdfs::directory_iterator{now.root / folder, why}) {
        const stdfs::path relative = each.path().lexically_relative(now.root);

        if (each.is_symlink(why)) return false;

        if (each.is_directory(why)) {
            if (now.whole.contains(relative)) continue;
            if (!emptied(now, relative, gone, trash)) return false;
        } else if (!gone.contains(relative)) {
            return false;
        }
    }

    trash.push_back(folder);

    return true;
}

// The folders everything has left, for the trash, with their empty subfolders, deepest first. The
// candidates are the folders something left and the folders in the root that hold episodes: a
// second folder of the same series goes to the trash whole when nothing stays in it. The series
// folder `to`, where everything happens, is not a candidate.
std::vector<stdfs::path> swept_out(const Shifting& now, const Placement& one, const stdfs::path& to, const std::set<stdfs::path>& gone) {
    std::set<stdfs::path> sources;

    for (const stdfs::path& each : gone)
        if (const stdfs::path folder = each.parent_path(); !folder.empty()) sources.insert(folder);

    for (const Part& part : one.parts)
        if (const stdfs::path top = *part.from.begin(); top != part.from) sources.insert(top);

    std::vector<stdfs::path> trash;

    for (const stdfs::path& folder : sources) {
        if (later(folder, now.shifts) == to) continue;

        std::vector<stdfs::path> some;

        if (emptied(now, folder, gone, some))
            for (const stdfs::path& each : some)
                if (std::find(trash.begin(), trash.end(), each) == trash.end()) trash.push_back(each);
    }

    return trash;
}

// A series in the library. A series folder that does not stand under the name from the layout is
// renamed, unless that name is taken, and then its content is added to that folder; a file or a
// film in its place blocks the whole series, since seasons are not added to a film. Then the season
// folders move whole where they can (`seasons_shifted`), the other episodes one by one
// (`episodes_moved`), and a folder everything has left goes to the trash, together with its empty
// subfolders, deepest first (`swept_out`).
Laid tidied(const Library& on, const Placement& one, const Identity& show) {
    Shifting now{on};

    Laid made;
    made.to = homed(show, on);

    const stdfs::path& to = made.to;

    const bool standing = now.stands(to);

    std::optional<stdfs::path> home;

    if (!one.from.empty() && home_at(now.root / one.from, on)) home = one.from;

    if (home && *home != to && (!standing || now.same(*home, to))) {
        now.shifts.push_back(Moved{*home, to});
        now.whole.insert(*home);
    }

    const bool renamed_home = !now.shifts.empty();

    if (standing && !renamed_home && (!now.folder_at(to) || kind_at(now.root / to, on) == Kind::movie)) {
        made.clashes.push_back(Clash{to, {one.from}});

        return made;
    }

    seasons_shifted(now, one, show, home, to);

    Moving moving = episodes_moved(now, one, show, to, made);

    const std::vector<stdfs::path> trash = swept_out(now, one, to, moving.gone);

    if (!standing && !renamed_home) made.steps.push_back(Made{to});

    for (const Moved& each : now.shifts) made.steps.push_back(each);

    for (const stdfs::path& each : moving.needed) made.steps.push_back(Made{each});

    for (Step& each : moving.cleared) made.steps.push_back(std::move(each));

    for (Step& each : moving.moves) made.steps.push_back(std::move(each));

    for (const stdfs::path& each : trash) made.steps.push_back(Trashed{later(each, now.shifts)});

    return made;
}

// What a season folder already holds of the episode a part brings. `covered`: a video whose code
// names the same season and covers its number, the same part of it or the whole. `same`: of those,
// one that is this episode exactly, no more and no less (not a file of episodes 4 and 5 for
// episode 5, nor a part of it for the whole), the first by name: only such a one is another version
// of the episode, which replacing could not cost another episode.
struct Holding {
    bool covered = false;
    std::optional<stdfs::path> same{};
};

// What the season folder holds of the part's episode (`Holding`).
Holding holder(const Folder& season, const Part& part) {
    const int number = *part.identity.number;
    const int through = part.identity.through.value_or(number);

    Holding made;

    for (const Listed& one : season.all) {
        if (!one.file || !film(one.path)) continue;

        const std::optional<Episodic> coded = episodic(text(one.path.stem()));

        if (!coded || coded->season != season_number(part) || coded->number > number || number > coded->through.value_or(coded->number) ||
            (coded->part && part.piece && coded->part != part.piece))
            continue;

        made.covered = true;

        const bool exact = coded->number == number && coded->through.value_or(coded->number) == through && coded->part == part.piece;

        if (exact && (!made.same || one.path < *made.same)) made.same = one.path;
    }

    return made;
}

// A series from outside on its way into the library (`fetched`): what it claims there (`claimed`),
// the episodes and companions it has taken care of (`handled`), the files it brings and the steps
// that clear the way for them, and the folder listings, each read once.
struct Fetching {
    const Library& on;
    stdfs::path root;
    std::map<stdfs::path, Folder> listings{};
    std::set<stdfs::path> claimed{};
    std::set<stdfs::path> handled{};
    std::vector<Brought> files{};
    std::vector<Step> cleared{};

    // Whether anything stands at `at` in the library, a broken link too.
    [[nodiscard]] bool stands(const stdfs::path& at) const {
        std::error_code why;

        return stdfs::exists(stdfs::symlink_status(root / at, why));
    }

    // Whether `at` is free: nothing stands there and nothing of this series is going there.
    [[nodiscard]] bool free(const stdfs::path& at) const { return !claimed.contains(at) && !stands(at); }

    // The listing of a folder, read the first time it is asked for.
    [[nodiscard]] const Folder& around(const stdfs::path& folder) {
        auto found = listings.find(folder);

        if (found == listings.end()) found = listings.emplace(folder, listed(folder)).first;

        return found->second;
    }

    // A file brought to its place, which it claims.
    void taken(Brought each) {
        claimed.insert(each.at);
        files.push_back(std::move(each));
    }

    // One episode with its companions (`riding`, the video first), against the version the
    // season holds (`rival`, with its companions `theirs`), if any; a clash or a contest goes to
    // `made`.
    void episode(const Placement& one, const Part& part, const stdfs::path& season, const stdfs::path& target, Laid& made) {
        std::error_code why;

        const std::string stem = text(target.stem());
        const bool folder = !stands(season) || stdfs::is_directory(root / season, why);

        // The version the season holds: at the target, or under another name with exactly this
        // code. A video that holds the episode among others, or a part of it, is a clash.
        std::optional<stdfs::path> rival;
        bool overlapped = false;

        if (folder && stands(target) && stdfs::is_regular_file(root / target, why) && film(target)) {
            rival = target;
        } else if (folder && free(target)) {
            const Holding holding = holder(around(root / season), part);

            if (holding.same) rival = holding.same->lexically_relative(root);
            else overlapped = holding.covered;
        }

        const std::vector<stdfs::path> theirs = rival ? companions(root / *rival, around(root / season)) : std::vector<stdfs::path>{};

        // What the old version takes away with it when replaced, by its path in the library.
        const auto leaving = [&](const stdfs::path& at) {
            return std::any_of(theirs.begin(), theirs.end(), [&](const stdfs::path& each) { return each.lexically_relative(root) == at; });
        };

        std::vector<Brought> riding{Brought{part.from, target, false}};

        for (const stdfs::path& companion : companions(part.from, around(part.from.parent_path())))
            riding.push_back(Brought{companion, season / renamed(companion, part.from, stem), false});

        for (const Brought& each : riding) handled.insert(each.origin);

        const bool clear = folder && !overlapped && (rival || free(target)) && std::all_of(riding.begin() + 1, riding.end(), [&](const Brought& each) {
                               return free(each.at) || (rival && leaving(each.at)) || (rival && stands(each.at) && same_bytes(each.origin, root / each.at));
                           });

        if (!clear) {
            made.clashes.push_back(Clash{target, {part.from}});

            return;
        }

        if (!rival) {
            for (Brought& each : riding) taken(std::move(each));

            return;
        }

        // The same episode byte for byte: there already, and only what is new of it comes.
        if (same_bytes(part.from, root / *rival)) {
            for (std::size_t at = 1; at < riding.size(); ++at)
                if (free(riding[at].at)) taken(std::move(riding[at]));

            return;
        }

        Contest contest;

        contest.incoming = part.from;
        contest.present = *rival;
        contest.at = target;
        contest.disc = season_number(part);
        contest.number = *part.identity.number;
        contest.suggested = on.layout == Layout::plex ? episode_version(root, target, part.from) : stdfs::path{};

        made.contests.push_back(contest);

        const Ruling* ruling = ruling_of(one, contest);

        if (ruling == nullptr || ruling->way == Ruling::Way::skip || ruling->way == Ruling::Way::trash ||
            (ruling->way == Ruling::Way::both && on.layout != Layout::plex))
            return;

        if (ruling->way == Ruling::Way::replace) {
            const bool noted = std::any_of(riding.begin(), riding.end(), [](const Brought& each) { return unicode::caseless(text(each.at.extension())) == ".nfo"; });
            const stdfs::path nfo = season / talcite::fs::from_string(stem + ".nfo");

            cleared.push_back(Trashed{*rival});

            for (const stdfs::path& each : theirs) {
                const stdfs::path from = each.lexically_relative(root);

                if (!noted && unicode::caseless(text(from.extension())) == ".nfo" && from != nfo && free(nfo)) {
                    cleared.push_back(Moved{from, nfo});
                    claimed.insert(nfo);
                } else if (from != nfo || noted) {
                    cleared.push_back(Trashed{from});
                }
            }

            for (Brought& each : riding)
                if (!(stands(each.at) && !leaving(each.at) && each.at != *rival)) taken(std::move(each));

            return;
        }

        // Keep both: the new one under the name given or proposed, its companions after it, the old
        // one renamed first when the person gave it a new name.
        const stdfs::path named = ruling->named.empty() ? contest.suggested : season / talcite::fs::from_string(ruling->named);
        const std::string fresh = text(named.stem());

        for (Step& each : displacing(root, ruling->displaced, *rival)) cleared.push_back(std::move(each));

        riding.front().at = named;

        for (std::size_t at = 1; at < riding.size(); ++at) riding[at].at = season / renamed(riding[at].origin, part.from, fresh);

        for (Brought& each : riding)
            if (free(each.at)) taken(std::move(each));
    }

    // The files of a folder of the series that no episode took (tvshow.nfo, posters), into `into`,
    // where nothing stands yet.
    void extras(const stdfs::path& folder, const stdfs::path& into) {
        for (const Listed& each : around(folder).all) {
            if (!each.file || unseen(each.path) || handled.contains(each.path)) continue;

            const stdfs::path at = into / each.path.filename();

            if (claimed.contains(at) || stands(at)) continue;

            taken(Brought{each.path, at, false});
        }
    }
};

// A series from outside the library: each episode is brought to its place (`Brought`) with its
// companions; a series folder also brings its own files (tvshow.nfo, posters) and the files of its
// season folders. Folders missing from the library are created; those that exist take the new
// files, while another file already in place simply stays. The videos that stay outside are told
// (`Laid::strays`).
//
// An episode the season already holds, at its target or under another name ("1670 S02E01 -
// Al-Inkluziw.mkv" for a dropped 01.mkv), is the same episode in another version, as a track at
// its seat is for an album (albums.cpp, `met`): of the same bytes it is there already and only its
// new companions come; otherwise it is a clash for the person (`Laid::contests`, the season and
// the number as the seat), and the answer (`Placement::rulings`) gives the steps. Replace sends
// the old video and the files named after it to the library's trash first, all but its NFO, which
// takes the new video's name, unless the new one brings its own, and is completed like any; Keep
// both, only in Plex, which alone shows versions of an episode, brings the new one under the name
// given (the proposal when empty, `episode_version`), the old one renamed first when asked
// (`displacing`); Skip, an answer still missing and Keep both elsewhere bring nothing of the
// episode. A target taken by anything else is the episode's clash, as before.
Laid fetched(const Library& on, const Placement& one, const Identity& show) {
    Laid made;
    made.to = homed(show, on);

    Fetching fetching{on, on.root};

    if (kind_at(on.root / made.to, on) == Kind::movie) {
        made.clashes.push_back(Clash{made.to, {one.from}});

        return made;
    }

    for (const Part* part : ordered(one.parts)) {
        const Identity episode = reparented(part->identity, show);
        const stdfs::path season = season_at(made.to, show, season_number(*part), on);
        const stdfs::path target = season / talcite::fs::from_string(filed(episode, on, *part));

        fetching.episode(one, *part, season, target, made);
    }

    Library beside = on;

    beside.root = one.from.parent_path();

    if (home_at(one.from, beside)) {
        fetching.extras(one.from, made.to);

        for (const Listed& each : fetching.around(one.from).all)
            if (each.folder && !unseen(each.path))
                if (const std::optional<int> season = season_of(each.path)) fetching.extras(each.path, season_at(made.to, show, season, on));
    }

    std::set<stdfs::path> needed;

    for (const Brought& each : fetching.files)
        for (stdfs::path up = each.at.parent_path(); !up.empty() && !fetching.stands(up); up = up.parent_path()) needed.insert(up);

    std::error_code why;

    if (stdfs::is_directory(one.from, why)) made.strays = strays_in(one.from, one.parts, fetching.files);

    for (const stdfs::path& each : needed) made.steps.push_back(Made{each});

    for (Step& each : fetching.cleared) made.steps.push_back(std::move(each));

    for (Brought& each : fetching.files) made.steps.push_back(std::move(each));

    return made;
}

}

// Whether the folder with this listing is worth asking about a series, by the one rule of the scan
// and the drop (`serieslike`): a cheap sieve before the recognition, which reads the folder a
// second time; a film does not pass it, and a pack without episodes is not an item anyway.
bool serialish(const stdfs::path& folder, const Folder& inner) {
    std::vector<stdfs::path> files;
    std::vector<stdfs::path> folders;

    for (const Listed& one : inner.all) {
        if (one.folder) folders.push_back(one.path);
        else if (one.file) files.push_back(one.path);
    }

    return serieslike(folder, files, folders);
}

// The series thing at the path: a series folder with the episodes in it and in its season folders,
// a season pack with episodes, or a loose episode. Each names the series by its own name; the
// gathering comes in `gathered`. The recognition is the same as in a scan; for a thing from outside
// the library the caller gives the root above it. A series folder is also described by its
// tvshow.nfo, as a film by its NFO (`described_by`): the series is named by it, and what it says
// stays with the thing (`Serial::noted`), the ids that approve it included. A caller that only asks
// whether the path is a series thing gives a codec without a provider, and no NFO is read. With the
// library's memory (`kept`) a tvshow.nfo it knows unchanged is not read again, and the folders come
// through the listings of a visit (`listings`) when there are any. Nothing when the path is none of
// these.
std::optional<Serial> serial(const stdfs::path& path, const Library& on, const codecs::Xml& codec, const Recall* kept,
                             Listings* listings) {
    const std::optional<Identity> found = guessed(path, on, listings);

    if (!found) return std::nullopt;

    Serial made;
    made.path = path;

    switch (found->kind) {
        case Kind::series: {
            Recognition named;
            named.identity = *found;

            const Recognition told = described_by(named, path / "tvshow.nfo", codec, kept, on.root);

            made.show = told.identity;
            made.home = true;

            if (std::find(told.evidence.begin(), told.evidence.end(), Evidence::nfo) != told.evidence.end() ||
                std::find(told.evidence.begin(), told.evidence.end(), Evidence::ids) != told.evidence.end())
                made.noted = told;

            collected(path, std::nullopt, made, listings);

            for (const Listed& one : listed(path, listings).all)
                if (one.folder && !unseen(one.path))
                    if (const std::optional<int> season = season_of(one.path)) collected(one.path, season, made, listings);

            return made;
        }
        case Kind::season:
            made.show = *found->parent;

            collected(path, found->number, made, listings);

            if (made.parts.empty()) return std::nullopt;

            return made;
        case Kind::episode:
            made.show = *found->parent->parent;
            made.parts.push_back(Part{.from = path, .identity = *found, .piece = coded_part(path)});

            return made;
        default:
            return std::nullopt;
    }
}

namespace {

// Things about one series (`akin`): the series as they name it, whether its folder is among them
// (`homed`), and the things themselves.
struct Bunch {
    Identity show;
    bool homed = false;
    std::vector<Serial> members;
};

// The things in bunches by series, in the order of their paths. The title comes from the series
// folder when there is one, since a person has already named it, and the year from whoever knows
// it. The bunches are found by the key of their title (`keyed`), in the order they formed: what
// `akin` asks of the title is asked once for each thing, not again for every bunch. A bunch keeps
// its key, since the title a folder gives it is akin to the one it had.
std::vector<Bunch> bunched(std::vector<Serial> found) {
    std::sort(found.begin(), found.end(), [](const Serial& left, const Serial& right) { return left.path < right.path; });

    std::vector<Bunch> groups;
    std::map<std::string, std::vector<std::size_t>> keys;

    for (Serial& one : found) {
        std::vector<std::size_t>& same = keys[keyed(one.show.title)];

        const auto known = std::find_if(same.begin(), same.end(), [&groups, &one](std::size_t each) {
            const std::optional<int>& year = groups[each].show.years.from;

            return !year || !one.show.years.from || *year == *one.show.years.from;
        });

        auto at = groups.end();

        if (known != same.end()) at = groups.begin() + static_cast<std::ptrdiff_t>(*known);

        if (at == groups.end()) {
            same.push_back(groups.size());
            groups.push_back(Bunch{one.show, one.home, {}});
            at = std::prev(groups.end());
        } else if (one.home && !at->homed) {
            at->show.title = one.show.title;
            at->homed = true;

            if (one.show.years.from) at->show.years = one.show.years;
        } else if (!at->show.years.from) {
            at->show.years = one.show.years;
        }

        at->members.push_back(std::move(one));
    }

    return groups;
}

// A bunch from outside the library takes the series that stands among the root's folders under the
// name from the layout, when it is akin to one.
void shelved_joined(std::vector<Bunch>& groups, const Library& on) {
    std::vector<Identity> shelved;

    for (const Listed& one : listed(on.root).all) {
        if (!one.folder) continue;

        const std::optional<Identity> known = guessed(one.path, on);

        if (known && known->kind == Kind::series && homed(*known, on) == one.path.filename()) shelved.push_back(*known);
    }

    for (Bunch& group : groups)
        for (const Identity& one : shelved)
            if (akin(group.show, one)) {
                group.show = one;

                break;
            }
}

// A path as the placement gives it: as it is for a drop from outside, relative to the root else.
stdfs::path seen_from(const stdfs::path& one, const stdfs::path& root, bool outside) {
    return outside ? one : one.lexically_relative(root);
}

// The recognition of a bunch: certain when we know the year or the series already has its folder
// under the name from the layout (`to`), awaiting confirmation otherwise. What the series folder's
// tvshow.nfo says (`home`, when there is one) goes with it: its ids approve it, as an NFO's ids
// approve a film.
Recognition recognized_bunch(const Bunch& group, const Serial* home, const stdfs::path& root, const stdfs::path& to) {
    std::error_code why;

    Recognition known;
    known.identity = group.show;
    known.certainty = group.show.years.from || stdfs::is_directory(root / to, why) ? Certainty::high : Certainty::fair;

    if (home != nullptr && home->noted) {
        known.ids = home->noted->ids;

        for (const Evidence one : home->noted->evidence)
            if (one == Evidence::nfo || one == Evidence::ids) known.evidence.push_back(one);

        if (home->noted->certainty == Certainty::high) known.certainty = Certainty::high;
    }

    return known;
}

// One item of a bunch (`show`), starting at `first`, with the parts of the members under the
// bunch's series. The series is named by the folder name when the item starts at a folder, of a
// series or of a pack. The item knows the episodes it holds (`held_in`), and a season guessed from
// a sequence of names is its doubt.
Placement placed_bunch(const Serial& first, std::span<const Serial> members, const Recognition& known,
                       const Identity& show, const stdfs::path& root, bool outside) {
    std::error_code why;

    Placement one;
    one.from = seen_from(first.path, root, outside);
    one.recognition = known;
    one.recognition->evidence.insert(one.recognition->evidence.begin(), stdfs::is_directory(first.path, why) ? Evidence::folder : Evidence::name);

    for (const Serial& member : members)
        for (const Part& part : member.parts) {
            Part kept = part;

            kept.from = seen_from(part.from, root, outside);
            kept.identity = reparented(part.identity, show);

            one.parts.push_back(std::move(kept));
        }

    one.recognition->held = held_in(one.parts);

    if (std::any_of(one.parts.begin(), one.parts.end(), [](const Part& part) { return part.guessed; }))
        one.doubts.push_back(Doubt::season_guessed);

    return one;
}

}

// Gathering into items. Things about the same series (`akin`) form one item; the title comes from
// the series folder when there is one, since a person has already named it, and the year from
// whoever knows it. Things from outside the library also look for a series that stands in it under
// the name from the layout and join it. An item starts at the series folder (first the one that
// already stands in its place), and without one at the first thing. The recognition is certain when
// we know the year or the series already has a folder under the name from the layout; otherwise it
// awaits confirmation. What the series folder's tvshow.nfo says (`Serial::noted`) goes with the
// item: its ids, which approve it, and the certainty. An uncertain drop-in goes thing by thing,
// because each lands as it is. The recognition knows the episodes the item holds (`held_in`), for
// comparing with the counts of a source. An item with a season guessed from a sequence of names has
// that doubt (`Doubt::season_guessed`), and so waits for confirmation however certain its series
// is.
std::vector<Placement> gathered(std::vector<Serial> found, const Library& on, bool outside) {
    std::vector<Bunch> groups = bunched(std::move(found));

    const stdfs::path root = on.root;

    // Only a drop that brings a series looks among the root's folders: each costs a recognition.
    if (outside && !groups.empty()) shelved_joined(groups, on);

    std::vector<Placement> made;

    for (const Bunch& group : groups) {
        const stdfs::path to = homed(group.show, on);

        auto home = std::find_if(group.members.begin(), group.members.end(), [&](const Serial& one) {
            return one.home && seen_from(one.path, root, outside) == to;
        });

        if (home == group.members.end())
            home = std::find_if(group.members.begin(), group.members.end(), [](const Serial& one) { return one.home; });

        const Serial* const house = home != group.members.end() ? &*home : nullptr;
        const Recognition known = recognized_bunch(group, house, root, to);

        if (outside && known.certainty != Certainty::high) {
            for (const Serial& member : group.members)
                made.push_back(placed_bunch(member, std::span{&member, 1}, known, group.show, root, outside));

            continue;
        }

        made.push_back(placed_bunch(house != nullptr ? *house : group.members.front(), group.members, known,
                                    group.show, root, outside));
    }

    return made;
}

// The series folder a drop goes into, when the folder pointed at (`into`, relative to the root)
// lies in one: its folder in the root, the series as the library knows it (`serial`), what its
// tvshow.nfo says, and the season the drop goes into, when it is known: the season folder the
// drop goes into, or, into the series folder itself, the one season the series has. A drop into
// the root or into a film's folder has no frame.
std::optional<Frame> frame_of(const Library& on, const stdfs::path& into, const codecs::Xml& codec) {
    if (into.empty()) return std::nullopt;

    const stdfs::path folder = *into.begin();

    if (!home_at(on.root / folder, on)) return std::nullopt;

    std::optional<Serial> found = serial(on.root / folder, on, codec);

    if (!found) return std::nullopt;

    Frame made{folder, std::move(found->show), std::move(found->noted)};

    if (auto deeper = std::next(into.begin()); deeper != into.end()) {
        made.season = season_of(on.root / folder / *deeper);
    } else {
        std::set<int> seasons;

        for (const Listed& one : listed(on.root / folder).all)
            if (one.folder && !unseen(one.path))
                if (const std::optional<int> season = season_of(one.path)) seasons.insert(*season);

        if (seasons.size() == 1) made.season = *seasons.begin();
    }

    return made;
}

// An episode of the frame's series, framed: in a season, its number and the file's part.
std::optional<Part> framed_part(const stdfs::path& video, const Frame& frame, int season, int number, std::optional<int> through,
                                std::optional<int> piece) {
    Identity episode;

    episode.kind = Kind::episode;
    episode.number = number;
    episode.through = through;
    episode.parent = std::make_shared<const Identity>(season_under(frame.show, season));

    if (!valid(episode)) return std::nullopt;

    return Part{.from = video, .identity = std::move(episode), .piece = piece, .framed = true};
}

// The episode a video dropped into a series names by itself: by the code in its name (S02E05,
// 2x05), and without one by a number (`numbered`) under the season given, when there is one. A code
// that names another series is the caller's to refuse: `serial` takes a loose one first, and
// `framed_folder` refuses its folder.
std::optional<Part> episode_named(const stdfs::path& video, const Frame& frame, std::optional<int> season) {
    const std::string stem = text(video.stem());

    if (const std::optional<Episodic> coded = episodic(stem)) return framed_part(video, frame, coded->season, coded->number, coded->through, coded->part);

    if (!season) return std::nullopt;

    const std::optional<std::pair<int, std::optional<int>>> found = numbered(stem, frame.show);

    if (!found) return std::nullopt;

    return framed_part(video, frame, *season, found->first, found->second, std::nullopt);
}

// The thing at the path as a series thing of the frame, holding the parts given; nothing without
// parts.
std::optional<Serial> framed_thing(const stdfs::path& path, const Frame& frame, std::vector<Part> parts) {
    if (parts.empty()) return std::nullopt;

    Serial made;
    made.path = path;
    made.show = frame.show;
    made.parts = std::move(parts);

    return made;
}

// A dropped video that names no series of its own (the caller asks `serial` first), as an episode
// of the series its frame is (`episode_named`): by its code, or by its number in the season the
// drop goes into. The part is marked as framed, since only the folder says which series it belongs
// to. Nothing for a name that gives no episode.
std::optional<Serial> framed(const stdfs::path& video, const Frame& frame) {
    std::optional<Part> part = episode_named(video, frame, frame.season);

    if (!part) return std::nullopt;

    return framed_thing(video, frame, {std::move(*part)});
}

// A folder dropped into a series, named as a season ("Sezon 2", "Season 02") or as a disc ("Płyta
// 1", "DVD2"), as that season of the frame's series: the season from its name, a disc's from the
// season the drop goes into. Each video gives its episode by its code, by its number
// (`episode_named`), and the rest by their sequence (`sequenced`); the nearer to the file, the
// stronger, so a code's season wins over the folder's. Nothing for another name, for a disc without
// a known season, for a folder whose codes name another series, and for one that gives no episode:
// such a folder goes as before.
std::optional<Serial> framed_folder(const stdfs::path& folder, const Frame& frame) {
    const std::string name = text(folder.filename());

    std::optional<int> season = seasoned(name);

    if (!season && medium_of(name)) season = frame.season;

    if (!season) return std::nullopt;

    std::vector<Part> parts;
    std::vector<stdfs::path> rest;

    for (const Listed& one : listed(folder).all) {
        if (!one.file || !film(one.path)) continue;

        if (const std::optional<Episodic> coded = episodic(text(one.path.stem())))
            if (const std::string before = keyed(reading(coded->before).title); !before.empty() && before != keyed(frame.show.title))
                return std::nullopt;

        if (std::optional<Part> part = episode_named(one.path, frame, season)) parts.push_back(std::move(*part));
        else rest.push_back(one.path);
    }

    for (const auto& [video, found] : sequenced(rest, name))
        if (std::optional<Part> part = framed_part(video, frame, found.season.value_or(*season), found.number, found.through, std::nullopt))
            parts.push_back(std::move(*part));

    return framed_thing(folder, frame, std::move(parts));
}

// Loose videos dropped together into a series, that gave no episode one by one: those of one folder
// whose names make a sequence (`sequenced`) are episodes of the season the drop goes into, or of
// the one the names give. Nothing without a known season or without a sequence.
std::optional<Serial> sequence_framed(const std::vector<stdfs::path>& videos, const Frame& frame) {
    if (!frame.season || videos.empty()) return std::nullopt;

    std::vector<Part> parts;

    for (const auto& [video, found] : sequenced(videos, text(frame.folder)))
        if (std::optional<Part> part = framed_part(video, frame, found.season.value_or(*frame.season), found.number, found.through, std::nullopt))
            parts.push_back(std::move(*part));

    return framed_thing(videos.front(), frame, std::move(parts));
}

// Whether a series is the one the frame holds: the same title key, and the same year when both know
// it (`akin`).
bool framing(const Identity& show, const Frame& frame) { return akin(show, frame.show); }

// The framed episodes of an item that the source's counts of the seasons (`seasons`) do not hold:
// a season it does not have, or a number past the season's count. Each leaves the item as an item
// of its own, as it would stand under the series, so that the person may still keep it there; the
// item keeps the rest, starts at its first remaining part when it started at a released one, and
// gets its place and steps anew. Without counts nothing is released, since nothing then says the
// source lacks an episode.
std::vector<Placement> released(const Library& on, Placement& one, const std::map<int, int>& seasons) {
    std::vector<Placement> made;

    if (seasons.empty()) return made;

    const auto held = [&seasons](const Part& part) {
        const auto found = seasons.find(season_number(part));

        return found != seasons.end() && part.identity.through.value_or(*part.identity.number) <= found->second;
    };

    if (std::all_of(one.parts.begin(), one.parts.end(), [&held](const Part& part) { return !part.framed || held(part); })) return made;

    Placement shell = one;

    shell.parts.clear();
    shell.otherwise.reset();

    std::vector<Part> kept;

    for (Part& part : one.parts) {
        if (!part.framed || held(part)) {
            kept.push_back(std::move(part));

            continue;
        }

        Placement single = shell;

        single.from = part.from;
        single.parts = {std::move(part)};

        if (single.recognition) single.recognition->held = held_in(single.parts);

        made.push_back(redrawn(on, std::move(single)));
    }

    const bool started = std::any_of(made.begin(), made.end(), [&one](const Placement& each) { return each.from == one.from; });

    one.parts = std::move(kept);

    if (one.parts.empty()) return made;

    if (started) one.from = one.parts.front().from;

    if (one.recognition) one.recognition->held = held_in(one.parts);

    one = redrawn(on, std::move(one));

    return made;
}

// Places the episodes numbered across the series (`Part::counted`) by the seasons of the source the
// item follows (`seasons`, the count of each): the 25th episode of a series of two seasons of
// thirteen is the twelfth of the second. Without the counts, or for a number past them, an episode
// stands under the first season with its own number; the place comes from the count every time, so
// following another candidate, or none, places the episodes anew. The season stays a guess
// (`Doubt::season_guessed`) unless the counts settle it: every guessed episode has its place in
// them, and the episodes counted across the series meet a series of a single season or are the
// whole of it, since in a series of several only the person knows where files numbered from one
// begin.
void renumbered(Placement& one, const std::map<int, int>& seasons) {
    std::map<int, int> counts;
    int whole = 0;

    for (const auto& [season, count] : seasons)
        if (season > 0 && count > 0) {
            counts.emplace(season, count);
            whole += count;
        }

    bool fitting = !counts.empty();
    bool guessed = false;
    std::set<int> across;

    for (Part& part : one.parts) {
        guessed = guessed || part.guessed;

        if (!part.counted) {
            if (part.guessed) {
                const auto found = counts.find(*part.identity.parent->number);

                fitting = fitting && found != counts.end() && part.identity.through.value_or(*part.identity.number) <= found->second;
            }

            continue;
        }

        const int span = spanned(part.identity);

        for (int number = *part.counted; number <= *part.counted + span; ++number) across.insert(number);

        int season = 1;
        int number = *part.counted;

        if (*part.counted + span <= whole) {
            for (const auto& [which, count] : counts) {
                season = which;

                if (number <= count) break;

                number -= count;
            }
        } else {
            fitting = false;
        }

        Identity placed = *part.identity.parent;

        placed.number = season;

        part.identity.parent = std::make_shared<const Identity>(std::move(placed));
        part.identity.number = number;

        if (span > 0) part.identity.through = number + span;
    }

    const bool whole_series = !across.empty() && static_cast<int>(across.size()) == whole && *across.begin() == 1 && *across.rbegin() == whole;

    if (!across.empty() && counts.size() > 1 && !whole_series) fitting = false;

    std::erase(one.doubts, Doubt::season_guessed);

    if (guessed && !fitting) one.doubts.push_back(Doubt::season_guessed);
}

// The steps of a series item for the series it follows: moves within the library, bringing from
// outside it.
Laid shelved(const Library& on, const Placement& one, const Identity& show) {
    return one.from.is_absolute() ? fetched(on, one, show) : tidied(on, one, show);
}

// The steps of a series item as `shelved` gives them, worked out once for what they depend on: the
// library and its layout, the series followed, the item's folder and its episodes with their
// descriptions (an episode's title names its file), and the answers about the episodes a season
// already holds (`Placement::rulings`). The plan lays itself out again after every
// choice, and a series looks at the disk for each of its episodes. The memory travels with the item
// for as long as the plan lives, and the disk counts as standing still meanwhile, as it does for the
// whole plan. Anything else works the steps out anew.
const Laid& remembered(const Library& on, Placement& one, const Identity& show) {
    const Shelving* had = one.shelving.get();

    if (had == nullptr || had->root != on.root || had->layout != on.layout || had->realm != on.realm || !(had->show == show) ||
        had->from != one.from || had->parts != one.parts || had->rulings != one.rulings)
        one.shelving = std::make_shared<const Shelving>(
            Shelving{on.root, on.layout, on.realm, show, one.from, one.parts, one.rulings, shelved(on, one, show)});

    return one.shelving->laid;
}

// The series descriptions for NFO: the files and the cards that go into them. tvshow.nfo in the
// series folder with the series card; season.nfo in the folder of each season, only in layouts that
// keep a season's things in its folder (Jellyfin, Emby, neutral; Kodi and Plex describe seasons in
// the series NFO); and the NFO of each episode next to its video, under the same stem. A file with
// several episodes gets a card for each episode from the details (`Part::described`), because Kodi
// reads them as consecutive roots of one file; an episode without details gets a card with the
// identity alone. The paths are computed by the same code as the steps: the plan builds NFO steps
// from them, and the execution finds the cards by them.
std::vector<Caption> captions(const Library& on, const Placement& one, const Identity& show, const Card& card) {
    std::vector<Caption> made;

    const stdfs::path to = homed(show, on);

    Card whole = card;
    whole.identity = show;

    made.push_back(Caption{to / "tvshow.nfo", {std::move(whole)}});

    if (convention(on.layout).seasons == Seasoned::inside) {
        std::set<int> seasons;

        for (const Part& part : one.parts) seasons.insert(season_number(part));

        for (const int season : seasons) {
            Card made_season;
            made_season.identity = season_under(show, season);
            made_season.identity.title = season == 0 ? "Specials" : "Season " + std::to_string(season);

            made.push_back(Caption{season_at(to, show, season, on) / "season.nfo", {std::move(made_season)}});
        }
    }

    for (const Part& part : one.parts) {
        const Identity episode = reparented(part.identity, show);

        stdfs::path at = season_at(to, show, season_number(part), on) /
                         talcite::fs::from_string(filed(episode, on, part));

        at.replace_extension(".nfo");

        std::vector<Card> cards;

        for (const Card& each : part.described) {
            Card mine = each;

            mine.identity = episode;
            mine.identity.number = each.identity.number;

            if (!each.identity.title.empty()) mine.identity.title = each.identity.title;

            cards.push_back(std::move(mine));
        }

        if (cards.empty()) {
            Card bare;

            bare.identity = episode;

            cards.push_back(std::move(bare));
        }

        made.push_back(Caption{std::move(at), std::move(cards)});
    }

    return made;
}

// Where the posters of a series' seasons lie, by season, as paths without their extensions under
// the root (`season_poster_of`): one for each season the item's episodes are in, in the series
// folder the item goes to (or the one the layout names, when the plan has not set it).
std::map<int, stdfs::path> season_posters_of(const Library& on, const Placement& one, const Identity& show) {
    std::map<int, stdfs::path> made;

    const stdfs::path to = one.to.empty() ? homed(show, on) : one.to;
    const Seasoned how = convention(on.layout).seasons;

    for (const Part& part : one.parts) {
        const int season = season_number(part);

        made.emplace(season, season_poster_of(how, to, season_at(to, show, season, on), season));
    }

    return made;
}

// Where a path after the steps stood before them: a folder moved by a step carries what lies in it,
// so a path inside the folder's target was inside its source; the steps are followed back from the
// last one.
stdfs::path before_steps(const std::vector<Step>& steps, stdfs::path at) {
    for (auto step = steps.rbegin(); step != steps.rend(); ++step)
        if (const auto* moved = std::get_if<Moved>(&*step)) {
            const stdfs::path inner = at.lexically_relative(moved->to);

            if (!inner.empty() && *inner.begin() != ".." && inner != ".") at = moved->from / inner;
        }

    return at;
}

// The NFO steps of a series. A series blocked as a whole (a file or a film in the place of its
// folder) has none; an episode that stays because of a clash has no NFO of its own, and neither
// does a season when none of its episodes goes. A second file of an episode in the library
// (`Laid::contests`) has none either: the episode's NFO is the keeper's, at its name, which passes
// to the second file with that name on Replace. Each NFO comes once. An NFO is new
// (`Wrote::fresh`) when nothing lies at its path and no step brings anything there. For a path
// inside a folder being moved, the disk is asked at the place before the move.
std::vector<Wrote> described(const Library& on, const Placement& one, const Identity& show, const Laid& laid) {
    std::vector<Wrote> made;

    for (const Clash& clash : laid.clashes)
        if (clash.at == laid.to) return made;

    std::set<stdfs::path> stuck;

    for (const Clash& clash : laid.clashes) {
        stdfs::path nfo = clash.at;

        nfo.replace_extension(".nfo");
        stuck.insert(nfo);
    }

    for (const Contest& contest : laid.contests) {
        stdfs::path kept = contest.at;

        kept.replace_extension(".nfo");

        for (const Part& part : one.parts) {
            if (part.from.is_absolute() || on.root / part.from != contest.incoming) continue;

            stdfs::path own = season_at(laid.to, show, season_number(part), on) / talcite::fs::from_string(filed(reparented(part.identity, show), on, part));

            own.replace_extension(".nfo");

            if (own != kept) stuck.insert(own);
        }
    }

    const auto arrives = [&laid](const stdfs::path& at) {
        for (const Step& step : laid.steps) {
            if (const auto* moved = std::get_if<Moved>(&step); moved != nullptr && moved->to == at) return true;
            if (const auto* brought = std::get_if<Brought>(&step); brought != nullptr && brought->at == at) return true;
        }

        return false;
    };

    const auto stands = [&on, &laid](const stdfs::path& at) {
        std::error_code why;

        return stdfs::exists(stdfs::symlink_status(on.root / before_steps(laid.steps, at), why));
    };

    const std::vector<Caption> all = captions(on, one, show, Card{});

    std::set<stdfs::path> going;

    for (const Caption& each : all)
        if (each.cards.front().identity.kind == Kind::episode && !stuck.contains(each.at)) going.insert(each.at.parent_path());

    std::set<stdfs::path> written;

    for (const Caption& each : all) {
        const Kind kind = each.cards.front().identity.kind;

        if (kind == Kind::episode && stuck.contains(each.at)) continue;
        if (kind == Kind::season && !going.contains(each.at.parent_path())) continue;
        if (!written.insert(each.at).second) continue;

        made.push_back(Wrote{each.at, !arrives(each.at) && !stands(each.at)});
    }

    return made;
}

// Whether the item's parts are episodes of a series, not tracks of an album, which are parts too
// but have no seasons, no episode memory and no NFO of their own.
bool episodic(const Placement& one) { return !one.parts.empty() && one.parts.front().identity.kind == Kind::episode; }

}
