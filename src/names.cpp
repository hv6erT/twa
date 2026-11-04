#include "names.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/encoding.hpp"
#include "talcite/fs.hpp"
#include "twa/shelf.hpp"
#include "text.hpp"
#include "titles.hpp"
#include "unicode.hpp"

// Shelf names in both directions: parsing a file or directory name into season, episode, number
// and part (`seasoned`, `episodic`, `numbered`, `sliced`), and spelling an identity back into a
// place and a name (`placed`, `named`). Both directions live in one file because one is the inverse
// of the other: whatever `named` writes, the parsing must read back. The title and the year of a
// name are read in titles.cpp (`titled`, `readings`). No disk access; these are pure string
// functions.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

// The longest name every one of the three file systems accepts: 255 bytes, with a margin.
constexpr std::size_t name_most = 250;

// Whether the character is a space or a tab.
bool blank(char sign) { return sign == ' ' || sign == '\t'; }

// Whether the text consists of ASCII digits only, between `least` and `most` of them.
bool digits(std::string_view given, std::size_t least, std::size_t most) {
    if (given.size() < least || given.size() > most) return false;

    return std::all_of(given.begin(), given.end(),
                       [](char sign) { return std::isdigit(static_cast<unsigned char>(sign)); });
}

// The decimal number in the text, which the caller has already checked to be digits.
int number(std::string_view given) { return std::stoi(std::string{given}); }

// The text without the leading blanks, dashes, dots and underscores that separate it from what
// came before.
std::string after(std::string_view given) {
    while (!given.empty() && (blank(given.front()) || given.front() == '-' ||
                              given.front() == '.' || given.front() == '_'))
        given.remove_prefix(1);

    return trimmed(given);
}

// Whether the character is an ASCII letter or digit.
bool lettered(char sign) { return std::isalnum(static_cast<unsigned char>(sign)) != 0; }

// --- Spelling -------------------------------------------------------------------------------

// Device names Windows will not let a file have, also with an extension (con.txt) and with spaces
// before the dot. The list follows the documentation "Naming Files, Paths, and Namespaces": besides
// the classic ones also COM0, LPT0 and the ports with superscript digits (COM¹), plus CONIN$ and
// CONOUT$, under which the console opens.
constexpr std::array<std::string_view, 32> reserved{
    "con",  "prn",  "aux",  "nul",  "com0", "com1", "com2", "com3", "com4", "com5", "com6",
    "com7", "com8", "com9", "com\xC2\xB9", "com\xC2\xB2", "com\xC2\xB3", "lpt0", "lpt1", "lpt2", "lpt3", "lpt4",
    "lpt5", "lpt6", "lpt7", "lpt8", "lpt9", "lpt\xC2\xB9", "lpt\xC2\xB2", "lpt\xC2\xB3", "conin$", "conout$"};

// Shortens the name so that it and `spare` more bytes fit in `name_most`, cutting between
// characters as the screen shows them (clusters): neither a UTF-8 sequence nor a letter and its
// accent may be cut in two, or the name would end in garbage or in an accent on nothing.
std::string shortened(std::string made, std::size_t spare) {
    if (made.size() + spare <= name_most) return made;

    const std::size_t most = name_most > spare ? name_most - spare : 0;

    std::size_t at = 0;

    while (at < made.size()) {
        const std::size_t next = talcite::cluster_after(made, at);

        if (next > most) break;

        at = next;
    }

    made.resize(at);

    return trimmed(made);
}

// The years in a name: the year, or, in a layout with ranges, the range when the end is known. An
// open range ("Show (2001-)") is never written: a year in a file name does not tell whether a
// series is still running, and a running one gets the bare year anyway. Such names are still read
// (`titled`), and a directory named that way is kept (`homed`).
std::string ranged(const Years& years, bool wide) {
    if (!years.from) return {};

    std::string made = " (" + std::to_string(*years.from);

    if (wide && years.to) made += '-' + std::to_string(*years.to);

    return made + ')';
}

// The spelled title, shortened if needed, followed by its years; `spare` bytes are kept free for
// what the caller appends, such as an extension.
std::string decorated(std::string_view title, const Years& years, bool wide,
                      std::size_t spare = 0) {
    const std::string suffix = ranged(years, wide);

    return shortened(spelled(title), suffix.size() + spare) + suffix;
}

// The identity's parent; throws when there is none, since an episode, a track or a season cannot
// be placed without it.
const Identity& parent(const Identity& one) {
    if (one.parent == nullptr)
        throw std::invalid_argument("twa::shelf: the identity has no parent to be placed under");

    return *one.parent;
}

}

// A name all three file systems accept: no characters forbidden on Windows, no dot or space at the
// end, no device names. A colon followed by a blank marks a subtitle ("Star Wars: A New Hope") and
// becomes a dash with spaces, as Plex and Jellyfin write it: "Star Wars - A New Hope". Every other
// forbidden character is replaced by an underscore, so the name does not merge into something
// else.
std::string spelled(std::string_view given) {
    std::string made;

    for (std::size_t at = 0; at < given.size(); ++at) {
        const char sign = given[at];

        if (sign == ':' && at + 1 < given.size() && blank(given[at + 1])) {
            while (!made.empty() && blank(made.back())) made.pop_back();

            made += " -";
            continue;
        }

        const auto code = static_cast<unsigned char>(sign);
        const bool banned = sign == '\\' || sign == '/' || sign == ':' || sign == '*' || sign == '?' || sign == '"' ||
                            sign == '<' || sign == '>' || sign == '|' || code < 0x20 || code == 0x7f;

        made += banned ? '_' : sign;
    }

    made = trimmed(made);

    while (!made.empty() && (made.back() == '.' || blank(made.back()))) made.pop_back();

    if (made.empty()) return "_";

    // Windows recognizes a device by the part before the first dot, without the spaces at its end,
    // so con.txt and "nul .x" are devices too. The underscore goes right after the device name,
    // before the dot; at the end it would leave con.txt_, which is still a device.
    std::string low = lowered(made.substr(0, made.find('.')));

    while (!low.empty() && blank(low.back())) low.pop_back();

    if (std::find(reserved.begin(), reserved.end(), low) != reserved.end()) made.insert(low.size(), "_");

    return made;
}

// Whether a name, as it stands, is one all three file systems accept, as everything `spelled` makes
// is: no character Windows forbids or a control character, no dot or space at the end, no device
// name, even with an extension. A space at the start is allowed: every system keeps it.
bool portable(std::string_view name) {
    if (name.empty()) return false;

    for (const char sign : name) {
        const auto code = static_cast<unsigned char>(sign);

        if (code < 0x20 || code == 0x7f || sign == '\\' || sign == '/' || sign == ':' || sign == '*' || sign == '?' ||
            sign == '"' || sign == '<' || sign == '>' || sign == '|')
            return false;
    }

    if (name.back() == '.' || blank(name.back())) return false;

    std::string low = lowered(std::string{name.substr(0, name.find('.'))});

    while (!low.empty() && blank(low.back())) low.pop_back();

    return std::find(reserved.begin(), reserved.end(), low) == reserved.end();
}

// A piece of a file name taken from elsewhere (a version label from an old name), spelled so that
// every system keeps it (`spelled`) and shortened so that, with `spare` bytes of the rest of the
// name, the whole stays within the limit of a name.
std::string fitted(std::string_view given, std::size_t spare) { return shortened(spelled(given), spare); }

// Whether a version label is an edition in Plex's sense ({edition-Director's Cut}): a cut of its
// own, which Plex shows apart. A resolution (1080p, also "1080p HDR"), another release tag (BluRay,
// WEB-DL; the tags of an edition, such as Extended, are editions) or a bare number ("2", as twa
// numbers a second copy) is not: Plex takes such a file, "Heat (1995) - 1080p.mkv", as another
// version of the same film.
bool edition(std::string_view label) {
    const std::string_view first = label.substr(0, label.find(' '));

    if (first.empty()) return false;

    if (std::all_of(first.begin(), first.end(), [](char sign) { return sign >= '0' && sign <= '9'; }) && first == label)
        return false;

    const std::optional<Tag> tag = tag_of(first);

    return !tag || tag->role == Role::edition;
}

namespace {

// The words that name a season in the languages of twa, in a folder's name: the Czech "série" and
// "řada", the Russian and Ukrainian "сезон", the Japanese "シーズン" and the Korean "시즌" among
// them. The Chinese name has a form of its own, 第2季 (`seasoned`).
constexpr auto season_words = std::to_array<std::string_view>(
    {"season", "sezon", "staffel", "saison", "temporada", "stagione", "seizoen", "s\xC3\xA9rie", "\xC5\x99" "ada",
     "\xD1\x81\xD0\xB5\xD0\xB7\xD0\xBE\xD0\xBD", "\xE3\x82\xB7\xE3\x83\xBC\xE3\x82\xBA\xE3\x83\xB3", "\xEC\x8B\x9C\xEC\xA6\x8C"});

// Whether the character separates a season's word from its number: a blank, a dot, an underscore
// or a dash.
bool spacing(char sign) { return blank(sign) || sign == '.' || sign == '_' || sign == '-'; }

// The text without the separators (`spacing`) at both ends.
std::string_view unspaced(std::string_view given) {
    while (!given.empty() && spacing(given.front())) given.remove_prefix(1);
    while (!given.empty() && spacing(given.back())) given.remove_suffix(1);

    return given;
}

}

// The season number of a directory name, in any of the languages of twa (`season_words`) and with
// the word before the number or after it: "Season 02", "Sezon 2", "Staffel.3", "2. Sezon",
// "1 сезон", the Chinese "第2季", and "Specials" as zero. A note in parentheses or brackets at the
// end does not count: "Sezon 2 (1990)" and "Season 1 [1080p]" are seasons too. The layout does not
// matter: it says how twa names a season ("Season 02"), not which names it understands, and a
// season it did not understand it could not rename to the layout's form.
std::optional<int> seasoned(std::string_view given) {
    const std::string whole = trimmed(given);

    std::string_view bare = whole;

    while (!bare.empty() && (bare.back() == ')' || bare.back() == ']')) {
        const std::size_t open = bare.rfind(bare.back() == ')' ? '(' : '[');

        if (open == std::string_view::npos || open == 0) break;

        bare = bare.substr(0, open);

        while (!bare.empty() && blank(bare.back())) bare.remove_suffix(1);
    }

    const std::string low = unicode::caseless(bare);

    if (low == "specials") return 0;

    // 第 (U+7B2C), the number, 季 (U+5B63).
    if (low.starts_with("\xE7\xAC\xAC") && low.ends_with("\xE5\xAD\xA3")) {
        const std::string_view inner = std::string_view{low}.substr(3, low.size() - 6);

        if (digits(inner, 1, 3)) return number(inner);
    }

    for (const std::string_view word : season_words) {
        const std::string mine = unicode::caseless(word);

        if (low.starts_with(mine)) {
            const std::string_view rest = unspaced(std::string_view{low}.substr(mine.size()));

            if (digits(rest, 1, 3)) return number(rest);
        }

        if (low.ends_with(mine)) {
            const std::string_view rest = unspaced(std::string_view{low}.substr(0, low.size() - mine.size()));

            if (digits(rest, 1, 3)) return number(rest);
        }
    }

    return std::nullopt;
}

namespace {

// The position after the digits starting at `on`, when there are one to `most` of them and no letter
// or digit follows; otherwise nothing.
std::optional<std::size_t> counted(std::string_view given, std::size_t on, std::size_t most) {
    const std::size_t from = on;

    while (on < given.size() && std::isdigit(static_cast<unsigned char>(given[on]))) ++on;

    if (on == from || on - from > most) return std::nullopt;
    if (on < given.size() && lettered(given[on])) return std::nullopt;

    return on;
}

// The part of an episode in several files at the end of a title in the spaced form, as twa writes
// it (" - part2", `filed`), taken off the title; a title that is only the part ("part1") had none.
// Nothing when the title does not end so.
std::optional<int> part_ending(std::string& title) {
    constexpr std::string_view word = "part";
    constexpr std::string_view joint = " - ";

    const std::size_t at = title.rfind(word);

    if (at == std::string::npos) return std::nullopt;

    const std::string_view count = std::string_view{title}.substr(at + word.size());
    const std::string_view head = std::string_view{title}.substr(0, at);

    if (!digits(count, 1, 2) || (!head.empty() && !head.ends_with(joint))) return std::nullopt;

    const int piece = number(count);

    if (piece < 1) return std::nullopt;

    title = head.empty() ? std::string{} : trimmed(head.substr(0, head.size() - joint.size()));

    return piece;
}

// The title, and the part of an episode in several files, from what follows an episode's code. A
// name in the spaced form, as a person or twa writes it ("Show S01E03 - Title", `named`), has its
// title after the " - " as it stands (`spaced_title`), and a " - part2" at its end is the file's
// part (`part_ending`), so that what twa wrote reads back as it was written. Anything else is a
// release name, whose separators are dots and dashes (`untailed`).
void entitled(std::string_view rest, Episodic& made) {
    constexpr std::string_view spaced = " - ";

    if (!rest.starts_with(spaced)) {
        made.title = untailed(rest);

        return;
    }

    std::string title = trimmed(rest.substr(spaced.size()));

    if (!made.part && !made.through)
        if (const std::optional<int> piece = part_ending(title)) made.part = piece;

    made.title = spaced_title(title);
}

}

// Finds S02E05 or 2x05 anywhere in the stem. The title is what follows (`entitled`), and what
// precedes stays in `before`, where a scene-style name carries the series. A file with several
// episodes has more after the code: S01E01E02, S01E01-E02, S01E01-02; the last of them is
// `through`. A letter from a to d right after the number names a part of one episode in several
// files: S02E01a and S02E01b are its first and second (`Episodic::part`), as " - part2" at the end
// of a name in the spaced form does. A code glued to the series before it ("1670S03E02",
// "PoirotS03E02") counts only in capitals, S and E, since in small letters it may as well close a
// word; the 2x05 form never glues, since "1920x1080" is no episode.
std::optional<Episodic> episodic(std::string_view stem) {
    for (std::size_t at = 0; at < stem.size(); ++at) {
        const bool glued = at > 0 && lettered(stem[at - 1]);

        if (glued && stem[at] != 'S') continue;

        std::size_t on = at;

        const bool coded = stem[on] == 'S' || stem[on] == 's';

        if (coded) ++on;

        const std::size_t season = on;

        while (on < stem.size() && std::isdigit(static_cast<unsigned char>(stem[on]))) ++on;

        if (on == season || on - season > 2) continue;

        const char joint = on < stem.size() ? stem[on] : '\0';

        if (coded ? (joint != 'E' && (glued || joint != 'e')) : (joint != 'x' && joint != 'X')) continue;

        const std::size_t start = ++on;

        while (on < stem.size() && std::isdigit(static_cast<unsigned char>(stem[on]))) ++on;

        if (on == start || on - start > 3) continue;

        Episodic made;

        made.season = number(stem.substr(season, start - 1 - season));
        made.number = number(stem.substr(start, on - start));

        for (;;) {
            std::size_t next = on;

            if (next < stem.size() && stem[next] == '-') ++next;
            if (next < stem.size() && (stem[next] == 'E' || stem[next] == 'e')) ++next;

            const std::optional<std::size_t> end = counted(stem, next, 3);

            if (!end) break;

            const int one = number(stem.substr(next, *end - next));

            if (one <= made.through.value_or(made.number)) break;

            made.through = one;
            on = *end;
        }

        if (!made.through && on < stem.size()) {
            const char letter = static_cast<char>(std::tolower(static_cast<unsigned char>(stem[on])));

            if (letter >= 'a' && letter <= 'd' && (on + 1 == stem.size() || !lettered(stem[on + 1]))) {
                made.part = letter - 'a' + 1;
                ++on;
            }
        }

        if (on < stem.size() && lettered(stem[on])) continue;

        entitled(stem.substr(on), made);
        made.before = std::string{stem.substr(0, at)};

        return made;
    }

    return std::nullopt;
}

// A pack of one season, such as "Show.S02.1080p.WEB", "Show Season 2" or "S02": what precedes the
// tag, and the number. A tag followed by an episode (S02E05) is not a pack, and neither is a range
// (S01-S05), which holds several seasons at once.
std::optional<Packed> packed(std::string_view name) {
    const std::string low = lowered(std::string{name});

    for (std::size_t at = 0; at < low.size(); ++at) {
        if (at > 0 && lettered(low[at - 1])) continue;

        std::size_t on = at;

        if (low.compare(at, 6, "season") == 0) {
            on += 6;

            while (on < low.size() && (blank(low[on]) || low[on] == '.' || low[on] == '_')) ++on;
        } else if (low[at] == 's') {
            ++on;
        } else {
            continue;
        }

        const std::optional<std::size_t> end = counted(low, on, 2);

        if (!end) continue;

        if (*end + 2 < low.size() && low[*end] == '-' && low[*end + 1] == 's' &&
            std::isdigit(static_cast<unsigned char>(low[*end + 2])))
            return std::nullopt;

        return Packed{std::string{name.substr(0, at)}, number(std::string_view{low}.substr(on, *end - on))};
    }

    return std::nullopt;
}

// The season number a folder's name gives inside a series: a season's name in any language
// (`seasoned`), or a mark of a pack, "S02" or a pack put into the series as it came,
// "Show.S02.1080p" (`packed`).
std::optional<int> season_named(std::string_view name) {
    if (const std::optional<int> count = seasoned(name)) return count;

    if (const std::optional<Packed> pack = packed(name)) return pack->season;

    return std::nullopt;
}

// The episode code in a name: S01E05, or S01E05-E06 for a file with several episodes. The episode
// must have a season with a number, as every valid one does (`valid`); the panel's status line
// checks this itself before calling.
std::string coded(const Identity& episode) {
    std::string made = "S" + padded(*episode.parent->number) + "E" + padded(*episode.number);

    if (episode.through) made += "-E" + padded(*episode.through);

    return made;
}

// Parses "05 - Title", "05. Title" and "05 Title": the number in front, the title after it.
std::optional<Numbered> numbered(std::string_view stem) {
    std::size_t on = 0;

    while (on < stem.size() && std::isdigit(static_cast<unsigned char>(stem[on]))) ++on;

    if (on == 0 || on > 3 || on == stem.size()) return std::nullopt;
    if (!blank(stem[on]) && stem[on] != '-' && stem[on] != '.' && stem[on] != '_') return std::nullopt;

    const std::string title = after(stem.substr(on));

    if (title.empty()) return std::nullopt;

    return Numbered{number(stem.substr(0, on)), title};
}

namespace {

// Whether a bracketed mark is one that stays: an identifier for Plex ({tmdb-949}, {imdb-tt0113277},
// {tvdb-81189}) or for Jellyfin and Emby ([tmdbid-949], [imdbid=tt0113277]), or a Plex edition
// ({edition-Director's Cut}). Someone wrote it so that the server does not have to guess, and a name
// made by the layout must not lose it.
bool lasting(std::string_view inside) {
    std::string low;

    for (const char sign : inside) low += static_cast<char>(std::tolower(static_cast<unsigned char>(sign)));

    if (low.starts_with("edition-") && low.size() > 8) return true;

    for (const std::string_view site : {"tmdb", "tvdb", "imdb"}) {
        if (!low.starts_with(site)) continue;

        std::size_t at = site.size();

        if (low.compare(at, 2, "id") == 0) at += 2;

        return at + 1 < low.size() && (low[at] == '-' || low[at] == '=');
    }

    return false;
}

// Calls `take(from, to)` for every mark that stays, in the order of the name.
template <typename Take>
void scanned_marks(std::string_view name, Take take) {
    for (std::size_t at = 0; at < name.size(); ++at) {
        const char open = name[at];

        if (open != '{' && open != '[') continue;

        const std::size_t shut = name.find(open == '{' ? '}' : ']', at + 1);

        if (shut == std::string_view::npos) return;

        if (lasting(name.substr(at + 1, shut - at - 1))) take(at, shut + 1);

        at = shut;
    }
}

}

// The marks that stay, in the order of the name, each after a space, ready to be appended to a name
// made by the layout: "Heat {tmdb-949}" gives " {tmdb-949}".
std::string marks(std::string_view name) {
    std::string made;

    scanned_marks(name, [&](std::size_t from, std::size_t to) { made += " " + std::string{name.substr(from, to - from)}; });

    return made;
}

// The name without the marks that stay and without the blanks that stood before them.
std::string unmarked(std::string_view name) {
    std::string made;
    std::size_t kept = 0;

    scanned_marks(name, [&](std::size_t from, std::size_t to) {
        made += name.substr(kept, from - kept);

        while (!made.empty() && blank(made.back())) made.pop_back();

        kept = to;
    });

    made += name.substr(kept);

    return trimmed(made);
}

// Only the identifiers among the marks that stay, without the Plex edition. The plan writes the
// version label according to the layout ({edition-…} under Plex, after a dash elsewhere), so the
// edition must not be carried over in the name a second time.
std::string identifiers(std::string_view name) {
    std::string made;

    scanned_marks(name, [&](std::size_t from, std::size_t to) {
        const std::string_view one = name.substr(from, to - from);

        if (!lowered(std::string{one.substr(1, 8)}).starts_with("edition-")) made += " " + std::string{one};
    });

    return made;
}

namespace {

// A word that a number of a part or of a disc follows in a name. A work's part ("Część 2") may be
// a film of its own; a medium ("CD1", "Płyta 2") never is. A `filed` word is read in a video's file
// name too ("Heat.cd1.mkv", "- part2"); the others only as a whole folder's name.
struct Piece {
    std::string_view word;
    bool work = false;
    bool filed = false;
};

// All the words of parts and discs, in one table. Filed: the words Jellyfin, Plex, Emby and Kodi
// all read, and the work words rips are named with in the languages of twa ("Część 1", "cz. 2",
// "Teil 2", "Parte 1", "Часть 1"). The plan writes every part the servers' way, " - partN", so the
// other words are only read, never written. The rest name a disc a person copied a film, an album
// or episodes from, as a folder's whole name: "Płyta 1", "BD1", "Disque 2", "Диск 1", "ディスク2".
constexpr auto pieces = std::to_array<Piece>({
    {"part", true, true},     {"pt", true, true},      {"część", true, true},    {"cz", true, true},
    {"teil", true, true},     {"partie", true, true},  {"parte", true, true},    {"deel", true, true},
    {"díl", true, true},      {"část", true, true},    {"часть", true, true},    {"частина", true, true},
    {"disc", false, true},    {"disk", false, true},   {"dvd", false, true},     {"cd", false, true},
    {"płyta", false, false},  {"plyta", false, false}, {"bd", false, false},     {"disque", false, false},
    {"disco", false, false},  {"schijf", false, false}, {"диск", false, false},  {"ディスク", false, false},
    {"디스크", false, false}, {"光盘", false, false},
});

// Whether the character separates a part tag from what precedes it.
bool parted(char sign) { return blank(sign) || sign == '.' || sign == '-' || sign == '_'; }

// A part tag found at the end of a name: the part's number, the count of all parts when the tag
// names it ("1 z 2"), where the tag starts (with the separators before it), whether a word from
// `pieces` stands in it, and whether that word names a work's part rather than a medium.
struct PartTag {
    int number = 0;
    std::optional<int> total;
    std::size_t from = 0;
    bool worded = false;
    bool work = false;
};

// A word from `pieces` found before a number: where it starts, with the separators before it, and
// whether it names a work's part.
struct Worded {
    std::size_t from = 0;
    bool work = false;
};

// Whether the byte may stand in a word: a letter, a digit, or a byte of a character beyond ASCII.
bool wordlike(char sign) {
    const auto one = static_cast<unsigned char>(sign);

    return one >= 0x80 || std::isalnum(one) != 0;
}

// The number of a Roman numeral from I to XXXIX, in either case and only in its canonical form
// (IV, not IIII), or nothing.
std::optional<int> roman(std::string_view given) {
    static constexpr std::array<std::string_view, 10> ones{"", "i", "ii", "iii", "iv", "v", "vi", "vii", "viii", "ix"};
    static constexpr std::array<std::string_view, 4> tens{"", "x", "xx", "xxx"};

    const std::string low = lowered(std::string{given});

    for (std::size_t ten = 0; ten < tens.size(); ++ten)
        for (std::size_t one = 0; one < ones.size(); ++one)
            if (ten + one > 0 && low == std::string{tens[ten]} + std::string{ones[one]}) return static_cast<int>(ten * 10 + one);

    return std::nullopt;
}

// The word from `pieces` that ends at `at`, with the separators before it, when the byte before the
// word is not one of a word, or nothing. Only `filed` words count, unless the tag is a `whole`
// folder's name.
std::optional<Worded> word_before(std::string_view given, std::size_t at, bool whole) {
    // Case is folded on the word's own length of bytes: a Polish capital takes as many bytes as its
    // small letter, so "CZĘŚĆ" is "część" too.
    for (const Piece& one : pieces) {
        const std::string_view word = one.word;

        if (!one.filed && !whole) continue;

        if (at < word.size() || unicode::caseless(given.substr(at - word.size(), word.size())) != unicode::caseless(word))
            continue;

        std::size_t from = at - word.size();

        if (from > 0 && wordlike(given[from - 1])) return std::nullopt;

        while (from > 0 && parted(given[from - 1])) --from;

        return Worded{from, one.work};
    }

    return std::nullopt;
}

// A count of parts at the end of the text: "1 z 2", "1z2", "1.z.2", "1 of 2", or in brackets also
// "[1-2]" and "(1-2)", the number not past the count and the count from 2 to 99, so that years and
// ranges of years are never read as parts. A word from `pieces` may stand before it ("cz. 1 z 2"); without
// one, the count alone says it is a part. The text before the tag must end in a separator or be
// empty. `whole` as at `word_before`.
std::optional<PartTag> counted_at(std::string_view given, bool whole) {
    std::size_t end = given.size();

    const char closing = end > 0 ? given[end - 1] : '\0';
    const bool bracketed = closing == ']' || closing == ')';

    if (bracketed) --end;

    const auto number_before = [&given](std::size_t& at) -> std::optional<int> {
        const std::size_t stop = at;

        while (at > 0 && std::isdigit(static_cast<unsigned char>(given[at - 1])) != 0 && stop - at < 2) --at;

        if (at == stop || (at > 0 && std::isdigit(static_cast<unsigned char>(given[at - 1])) != 0)) return std::nullopt;

        return std::stoi(std::string{given.substr(at, stop - at)});
    };

    std::size_t at = end;

    const std::optional<int> total = number_before(at);

    if (!total) return std::nullopt;

    // Between the numbers and the word that joins them: spaces, or the dots and underscores that
    // stand for spaces in the names of rips.
    const auto spaced = [&given](std::size_t& on) {
        while (on > 0 && (blank(given[on - 1]) || given[on - 1] == '.' || given[on - 1] == '_')) --on;
    };

    spaced(at);

    bool linked = false;

    for (const std::string_view link : {std::string_view{"z"}, std::string_view{"of"}, std::string_view{"-"}}) {
        if (link == "-" && !bracketed) continue;

        if (at >= link.size() && unicode::caseless(given.substr(at - link.size(), link.size())) == link) {
            at -= link.size();
            linked = true;

            break;
        }
    }

    if (!linked) return std::nullopt;

    spaced(at);

    const std::optional<int> number = number_before(at);

    if (!number || *number < 1 || *number > *total || *total < 2) return std::nullopt;

    if (bracketed) {
        const char opening = closing == ']' ? '[' : '(';

        if (at == 0 || given[at - 1] != opening) return std::nullopt;

        --at;
    }

    if (at > 0 && wordlike(given[at - 1])) {
        return std::nullopt;
    }

    std::size_t from = at;

    while (from > 0 && parted(given[from - 1])) --from;

    PartTag made{*number, *total, from, false};

    if (!bracketed)
        if (const std::optional<Worded> word = word_before(given, from, whole)) {
            made.from = word->from;
            made.worded = true;
            made.work = word->work;
        }

    return made;
}

// A part tag at the end of the text: a count of parts (`counted_at`), or a word from `pieces`, a
// separator or nothing, then a number or a letter a–d, or, after a separator, a Roman numeral
// ("Część II", "cz. III", "Part IV"). Before the word there must be something that is not a letter
// or digit, or nothing: Concept1 is not a part, but CD1.avi alone is (with an empty base, the file
// speaks only by its part number). A Roman numeral needs the word, so "Rocky II" stays a title. A
// part number zero never makes a sequence 1…n, so it needs no separate guard. A `whole` folder's
// name may also take the words that name only a folder (`word_before`).
std::optional<PartTag> part_at(std::string_view given, bool whole) {
    if (const std::optional<PartTag> found = counted_at(given, whole)) return found;

    std::size_t end = given.size();
    std::size_t at = end;

    while (at > 0 && std::isdigit(static_cast<unsigned char>(given[at - 1])) != 0 && end - at < 3) --at;

    int number = 0;

    if (at < end) {
        number = std::stoi(std::string{given.substr(at)});
    } else {
        while (at > 0 && std::isalpha(static_cast<unsigned char>(given[at - 1])) != 0 && end - at < 7) --at;

        const std::optional<int> numeral = at < end && at > 0 && parted(given[at - 1]) ? roman(given.substr(at)) : std::nullopt;

        if (numeral) {
            number = *numeral;
        } else {
            at = end;

            if (at == 0) return std::nullopt;

            const char letter = static_cast<char>(std::tolower(static_cast<unsigned char>(given[at - 1])));

            if (letter < 'a' || letter > 'd') return std::nullopt;

            number = letter - 'a' + 1;
            --at;
        }
    }

    while (at > 0 && parted(given[at - 1])) --at;

    const std::optional<Worded> word = word_before(given, at, whole);

    if (!word) return std::nullopt;

    return PartTag{number, std::nullopt, word->from, true, word->work};
}

// The label from what follows the base. It must start with a separator: a dash, a dot, an
// underscore or a square bracket; a space alone does not split. An empty tail gives an empty label,
// a tail without a separator gives no split at all.
std::optional<std::string> labeled(std::string_view tail) {
    std::size_t at = 0;

    while (at < tail.size() && blank(tail[at])) ++at;

    if (at == tail.size()) return std::string{};

    if (tail[at] != '-' && tail[at] != '.' && tail[at] != '_' && tail[at] != '[') return std::nullopt;

    std::string made = after(tail.substr(at));

    if (made.size() >= 2 && made.front() == '[' && made.back() == ']') made = trimmed(made.substr(1, made.size() - 2));

    return made;
}

}

// Whether the text ends with a word that a part number follows ("cz.", "Part", "CD"), with the
// separators after it: a number standing there numbers a part of one film, not an item of a
// sequence (`sequenced`).
bool pieced(std::string_view given) {
    std::size_t at = given.size();

    while (at > 0 && parted(given[at - 1])) --at;

    return word_before(given, at, false).has_value();
}

// Splits a video name into a base, a version label and a part. From the end: a Plex edition
// {edition-…} is the label; a part tag (cd1, "- part2", .pt3, "disc a") is the part; then come the
// base and what follows it. The base is explicit (`told`) when it is the name of the directory the
// file lies in (as Jellyfin and Emby require: every version starts with the directory's name) or a
// title with a year in parentheses; the tail after a separator is then the label. Otherwise the
// base is all the rest: "Alien - Resurrection" without a year has no label. A part found by parsing
// alone is only a candidate; the siblings make it real (`grouped`), because "…Part 2 (2011)" is a
// title.
Sliced sliced(std::string_view stem, std::string_view folder) {
    Sliced made;

    scanned_marks(stem, [&](std::size_t from, std::size_t to) {
        const std::string_view one = stem.substr(from + 1, to - from - 2);

        if (lowered(std::string{one.substr(0, 8)}) == "edition-") {
            made.label = trimmed(one.substr(8));
            made.edition = true;
        }
    });

    std::string rest = unmarked(stem);

    made.whole = rest;

    if (const std::optional<PartTag> found = part_at(rest, false)) {
        made.part = found->number;
        made.parts = found->total;
        made.piece = after(std::string_view{rest}.substr(found->from));
        rest = trimmed(std::string_view{rest}.substr(0, found->from));
    }

    const auto split = [&](std::size_t at) {
        const std::optional<std::string> tail = labeled(std::string_view{rest}.substr(at));

        if (!tail) return false;

        made.base = rest.substr(0, at);
        made.told = true;

        if (made.label.empty()) made.label = *tail;

        return true;
    };

    const std::string place = unmarked(folder);

    if (!place.empty() && rest.size() >= place.size() &&
        unicode::caseless(std::string_view{rest}.substr(0, place.size())) == unicode::caseless(place) && split(place.size()))
        return made;

    for (std::size_t at = rest.rfind(')'); at != std::string::npos; at = at == 0 ? std::string::npos : rest.rfind(')', at - 1))
        if (titled(std::string_view{rest}.substr(0, at + 1)).years.from && split(at + 1)) return made;

    made.base = rest;

    return made;
}

// The item's directory relative to the library root, following the convention. A container
// (series, season, album, cycle) has only a directory; a film gets its own too, as in Jellyfin and
// Kodi; an episode, a track and a book in a cycle lie in their parent's directory. The author or
// artist, when known, is a directory above the title.
stdfs::path placed(const Identity& one, const Library& on) {
    const Convention& how = convention(on.layout);

    const auto named = [](std::string_view what) { return talcite::fs::from_string(std::string{what}); };
    const auto byline = [&](const Identity& of) {
        return of.by.empty() ? stdfs::path{} : named(spelled(of.by));
    };

    switch (one.kind) {
        case Kind::movie:
            return named(decorated(one.title, one.years, false));
        case Kind::series:
            return named(decorated(one.title, one.years, how.ranged));
        case Kind::season:
            // Season zero is named as the shelf's media server wants it (`Convention::specials`):
            // "Season 00" in Plex, Jellyfin and Emby, "Specials" in Kodi and without a server.
            return placed(parent(one), on) /
                   named(*one.number == 0 ? std::string{convention(on.layout).specials} : "Season " + padded(*one.number));
        case Kind::episode:
        case Kind::track:
            return placed(parent(one), on);
        case Kind::album:
            return byline(one) / named(decorated(one.title, one.years, false));
        case Kind::cycle:
            return byline(one) / named(decorated(one.title, one.years, true));
        case Kind::book:
            return one.parent != nullptr ? placed(parent(one), on) : byline(one);
    }

    return {};
}

// The file name inside the directory from `placed`; a container gives an empty one, since it has
// no file. An episode carries the series and the code so that it can be recognized outside its
// directory too; a track and a volume carry their number.
std::string named(const Identity& one, const Library& on, std::string_view extension) {
    (void)on;

    const std::string ending{extension};

    switch (one.kind) {
        case Kind::movie:
            return decorated(one.title, one.years, false, ending.size()) + ending;
        case Kind::episode: {
            const Identity& season = parent(one);
            const std::string code = " " + coded(one);
            const std::string title = one.title.empty() ? "" : " - " + spelled(one.title);
            const std::string tail = code + title + ending;

            return shortened(spelled(parent(season).title), tail.size()) + tail;
        }
        case Kind::track: {
            // An album on several discs: the disc number before the track number, as Plex requires
            // ("102 - Title" is the second track of the first disc); servers that read discs from the
            // tags do not look at the name.
            const std::string number = (one.disc ? std::to_string(*one.disc) : std::string{}) + padded(*one.number);

            return number + " - " + shortened(spelled(one.title), number.size() + 3 + ending.size()) + ending;
        }
        case Kind::book:
            if (one.parent != nullptr)
                return padded(*one.number) + " - " + shortened(spelled(one.title), 5 + ending.size()) +
                       ending;

            return decorated(one.title, one.years, false, ending.size()) + ending;
        default:
            return {};
    }
}

// A folder name that ends with a work's part right after its year, split there: "Nazwa filmu (2010)
// Część 2" is the base "Nazwa filmu (2010)" and the part "Część 2", and so is the release name
// "Nazwa.filmu.2010.Część.2" ("Nazwa.filmu.2010" and "Część 2"). A film's folder holds one film, so
// the part it names is a film of its own, as "Nazwa filmu Część 2 (2010)" is: the pieces of one
// film lie in it as files side by side or as disc folders. Only a word of a work's part counts
// (`Piece::work`), followed by a number or a Roman numeral; a count ("1 z 2"), a letter ("Part B")
// or a disc ("CD1") is not a title. Nothing when the base has no title or does not end with its
// year. Dots between the word and its number, and underscores, become spaces; a dot after an
// abbreviation ("cz. 2") stays.
std::optional<Parting> parting(std::string_view folder) {
    const std::string bare = unbracketed(folder);
    const std::optional<PartTag> found = part_at(bare, false);

    if (!found || !found->worded || found->total) return std::nullopt;

    std::string part = after(std::string_view{bare}.substr(found->from));
    const std::string base = trimmed(std::string_view{bare}.substr(0, found->from));

    for (std::size_t at = 0; at < part.size(); ++at)
        if (part[at] == '_' || (part[at] == '.' && at + 1 < part.size() && !blank(part[at + 1]))) part[at] = ' ';

    std::size_t end = 0;

    while (end < part.size() && !blank(part[end]) && part[end] != '.' && part[end] != '-' &&
           std::isdigit(static_cast<unsigned char>(part[end])) == 0)
        ++end;

    const std::string word = part.substr(0, end);
    std::string_view rest{part};

    rest.remove_prefix(end);

    while (!rest.empty() && (blank(rest.front()) || rest.front() == '.' || rest.front() == '-')) rest.remove_prefix(1);

    if (std::none_of(pieces.begin(), pieces.end(),
                     [&word](const Piece& one) { return one.work && unicode::caseless(word) == unicode::caseless(one.word); }))
        return std::nullopt;

    if (!digits(rest, 1, 3) && !roman(rest)) return std::nullopt;

    std::string spaced;

    for (const char sign : part)
        if (!blank(sign) || (!spaced.empty() && !blank(spaced.back()))) spaced += sign;

    part = trimmed(spaced);

    if (const Named tidy = titled(base); tidy.years.from) {
        if (tidy.title.empty()) return std::nullopt;

        return Parting{base, part};
    }

    const Named release = reading(base);

    if (!release.years.from || base.size() < 4 || !digits(std::string_view{base}.substr(base.size() - 4), 4, 4) ||
        number(std::string_view{base}.substr(base.size() - 4)) != *release.years.from)
        return std::nullopt;

    return Parting{base, part};
}

// The disc number from a whole directory name: CD1, "cd 2", "Disc 1", "Płyta 1", "BD1", "Part 2",
// DVD-A, a part tag from the first character to the last. "Heat CD1" is not a disc (it is a name
// with a note), and neither is a bare 1, nor a bare "1 z 2", which without the word are just
// numbers.
std::optional<int> disc_of(std::string_view name) {
    const std::optional<PartTag> found = part_at(name, true);

    if (!found || found->from != 0 || !found->worded) return std::nullopt;

    return found->number;
}

// The disc number from a whole directory name whose word names a medium, not a work's part: a disc
// of a series. "Płyta 1" and "DVD2" are, "Part 2" is not, since a series' part is a half of a
// season.
std::optional<int> medium_of(std::string_view name) {
    const std::optional<PartTag> found = part_at(name, true);

    if (!found || found->from != 0 || !found->worded || found->work) return std::nullopt;

    return found->number;
}

}
