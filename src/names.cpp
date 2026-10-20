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
#include "unicode.hpp"

// Shelf names in both directions: parsing a file or directory name into title, year, season and
// number (`titled`, `seasoned`, `episodic`, `numbered`), and spelling an identity back into a place
// and a name (`placed`, `named`). Both directions live in one file because one is the inverse of
// the other: whatever `named` writes, the parsing must read back. No disk access; these are pure
// string functions.
namespace twa::shelf {

namespace {

namespace stdfs = std::filesystem;

// The longest name every one of the three file systems accepts: 255 bytes, with a margin.
constexpr std::size_t name_most = 250;

// The path as UTF-8 text.
std::string text(const stdfs::path& one) { return talcite::fs::to_string(one); }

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

// Whether the content of square brackets is a plausible year: four digits, 1900 to 2099.
bool bracketed_year(std::string_view inside) {
    if (!digits(inside, 4, 4)) return false;

    const int one = number(inside);

    return one >= 1900 && one <= 2099;
}

// Removes brackets with foreign identifiers, such as `{tmdb-1396}` and `[tmdbid=1396]`, from the
// name before it is read. They are not part of the identity, and not only our program writes them.
// A year in square brackets ("Dyrygent [1979]") is the film's year, not an identifier, so it stays
// as a plain word, and the scene reading finds it.
std::string stripped(std::string_view given) {
    std::string made;

    for (std::size_t at = 0; at < given.size(); ++at) {
        const char open = given[at];

        if (open != '{' && open != '[') {
            made += open;

            continue;
        }

        const std::size_t shut = given.find(open == '{' ? '}' : ']', at);

        if (shut == std::string_view::npos) {
            made += open;

            continue;
        }

        while (!made.empty() && blank(made.back())) made.pop_back();

        if (const std::string inside = trimmed(given.substr(at + 1, shut - at - 1)); open == '[' && bracketed_year(inside))
            made += " " + inside;

        at = shut;
    }

    return trimmed(made);
}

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

// Parses "Title (1995)", "Title (2001-2004)" and "Title (2001-)": the year comes from the last
// parenthesis, the rest is the title. A parenthesis without a year stays in the title.
Named titled(std::string_view given) {
    const std::string bare = stripped(given);

    const std::size_t open = bare.rfind('(');
    const std::size_t shut = bare.find(')', open == std::string::npos ? 0 : open);

    if (open == std::string::npos || shut == std::string::npos ||
        trimmed(std::string_view{bare}.substr(shut + 1)) != "")
        return {bare, {}};

    const std::string_view inside{bare.data() + open + 1, shut - open - 1};
    const std::size_t dash = inside.find('-');

    Years years;

    if (dash == std::string_view::npos) {
        if (!digits(inside, 4, 4)) return {bare, {}};

        years.from = number(inside);
    } else {
        const std::string_view from = inside.substr(0, dash);
        const std::string_view to = inside.substr(dash + 1);

        if (!digits(from, 4, 4) || (!to.empty() && !digits(to, 4, 4))) return {bare, {}};

        years.from = number(from);

        if (!to.empty()) years.to = number(to);
    }

    return {trimmed(std::string_view{bare}.substr(0, open)), years};
}

namespace {

// Release tags that start the tail of a scene-style name: resolution, source, codec, audio, picture
// and edition. The comparison ignores case; for a tag with a group (x264-GRP) the part before the
// dash counts, so a tag written with a dash of its own ("film-edited") is matched whole.
constexpr std::array<std::string_view, 65> released{{
    "480p",   "576p",    "720p",   "1080p",  "1080i", "2160p",   "4k",      "uhd",     "bluray",   "blu-ray",
    "bdrip",  "brrip",   "bdremux", "remux", "webrip", "web-dl", "webdl",   "web",     "hdtv",     "dvdrip",
    "dvd",    "hdrip",   "hdtvrip", "x264",  "x265",  "h264",    "h265",    "hevc",    "avc",      "xvid",
    "divx",   "10bit",   "8bit",   "aac",    "ac3",   "dts",     "dd5",     "ddp5",    "eac3",     "atmos",
    "truehd", "flac",    "mp3",    "hdr",    "hdr10", "dv",      "sdr",     "extended", "unrated", "remastered",
    "proper", "repack",  "internal", "limited", "multi", "dual", "lektor",  "dubbing",
    "film-edited", "hdcam", "dvdscr", "telesync", "uncut", "uncensored", "rerip",
}};

// Editions written in two words, "Directors Cut", "Collector's Edition": the first word says which,
// the second that it is an edition. Neither is a tag alone ("Cut" and "Special" are words of
// titles), so only the pair starts the tail.
constexpr std::array<std::string_view, 8> editions{
    {"directors", "director's", "theatrical", "ultimate", "special", "collectors", "collector's", "anniversary"}};
constexpr std::array<std::string_view, 3> editioned{{"cut", "edition", "version"}};

// The release tags that name a cut of the film, not its picture, sound or source: these make an
// edition in Plex's sense.
constexpr std::array<std::string_view, 6> cuts{{"extended", "unrated", "remastered", "uncut", "uncensored", "film-edited"}};

// Whether the token is a release tag from `released`, alone or with a group after a dash.
bool tailing(std::string_view token) {
    const std::string low = lowered(std::string{token});
    const std::string head = low.substr(0, low.find('-'));

    for (const std::string_view one : released)
        if (low == one || head == one) return true;

    return false;
}

// Whether the two words make an edition (`editions`, `editioned`), ignoring case.
bool edition(std::string_view first, std::string_view second) {
    const std::string one = lowered(std::string{first});
    const std::string two = lowered(std::string{second});

    return std::find(editions.begin(), editions.end(), one) != editions.end() &&
           std::find(editioned.begin(), editioned.end(), two) != editioned.end();
}

// Whether the token is a plausible year, 1900 to 2099, bare or in parentheses.
bool yearly(std::string_view token) {
    if (token.size() == 6 && token.front() == '(' && token.back() == ')') token = token.substr(1, 4);

    if (!digits(token, 4, 4)) return false;

    const int one = number(token);

    return one >= 1900 && one <= 2099;
}

// Whether the dots of a name are separators: when it has no spaces at all
// ("The.Matrix.1999.1080p"), or when every run of spaces follows a dot, as some ripping tools write
// it ("Dyrygent. 1979. Film-edited"). A title with an abbreviation among plain words
// ("Mr. Smith Goes to Washington 1939") keeps its dot.
bool dotted(std::string_view name) {
    for (std::size_t at = 0; at < name.size(); ++at) {
        if (!blank(name[at]) || (at > 0 && blank(name[at - 1]))) continue;

        if (at == 0 || name[at - 1] != '.') return false;
    }

    return true;
}

}

// Whether the token is a release tag (1080p, x264, BluRay), the word where the tail of a scene-style
// name starts. It is exported because a suffix after a dash (-short) following such a tag is the
// release group.
bool tagged(std::string_view token) { return tailing(token); }

// A piece of a file name taken from elsewhere (a version label from an old name), spelled so that
// every system keeps it (`spelled`) and shortened so that, with `spare` bytes of the rest of the
// name, the whole stays within the limit of a name.
std::string fitted(std::string_view given, std::size_t spare) { return shortened(spelled(given), spare); }

// Whether the token names a picture resolution (1080p, 2160p, 4K), the usual mark of a version.
bool resolution(std::string_view token) {
    static constexpr std::array<std::string_view, 8> resolutions{"480p",  "576p",  "720p", "1080p",
                                                                 "1080i", "2160p", "4k",   "uhd"};

    const std::string low = lowered(std::string{token});

    return std::find(resolutions.begin(), resolutions.end(), low) != resolutions.end();
}

// Whether a version label is an edition in Plex's sense ({edition-Director's Cut}): a cut of its
// own, which Plex shows apart. A resolution (1080p, also "1080p HDR"), another release tag (BluRay,
// WEB-DL; `cuts` are editions) or a bare number ("2", as twa numbers a second copy) is not: Plex
// takes such a file, "Heat (1995) - 1080p.mkv", as another version of the same film.
bool edition(std::string_view label) {
    const std::string_view first = label.substr(0, label.find(' '));

    if (first.empty()) return false;

    if (std::all_of(first.begin(), first.end(), [](char sign) { return sign >= '0' && sign <= '9'; }) && first == label)
        return false;

    if (resolution(first)) return false;

    const std::string low = lowered(std::string{first});

    return !tailing(first) || std::find(cuts.begin(), cuts.end(), low) != cuts.end();
}

// Parses a scene-style name: "The.Matrix.1999.1080p.BluRay.x264-GRP", "Heat_1995_DVDRip",
// "Alien 1979 Directors Cut 720p", "Dyrygent. 1979. Film-edited". Dots are spaces when they are
// separators (`dotted`); underscores always are. The year is the last four-digit word from 1900 to
// 2099 followed only by the tail or nothing, and never the first word: "1917 2019 1080p" is the film
// "1917" from 2019, while "1917" alone is a title without a year. Without a year the title ends at
// the first release tag or two-word edition ("Dyrygent.Film-edited", "Alien Directors Cut"). Nor
// does the tail start at the first word: a name starts with its title, so "Uncut Gems" keeps it. An
// empty title gives nothing.
std::optional<Named> scened(std::string_view given) {
    std::string bare = stripped(given);

    const bool separating = dotted(bare);

    for (char& sign : bare)
        if (sign == '_' || (separating && sign == '.')) sign = ' ';

    std::vector<std::string> tokens;

    for (std::size_t at = 0; at < bare.size();) {
        while (at < bare.size() && blank(bare[at])) ++at;

        const std::size_t from = at;

        while (at < bare.size() && !blank(bare[at])) ++at;

        if (at > from) tokens.emplace_back(bare.substr(from, at - from));
    }

    std::size_t cut = tokens.size();

    for (std::size_t at = 1; at < tokens.size(); ++at)
        if (tailing(tokens[at])) {
            cut = at;

            break;
        }

    // An edition ends the title but not the search for the year, which may stand after it
    // ("Alien Directors Cut 1979 1080p").
    std::size_t edited = cut;

    for (std::size_t at = 1; at + 1 < cut; ++at)
        if (edition(tokens[at], tokens[at + 1])) {
            edited = at;

            break;
        }

    std::optional<std::size_t> year;

    for (std::size_t at = cut; at-- > 1;)
        if (yearly(tokens[at])) {
            year = at;

            break;
        }

    const std::size_t end = std::min(year ? *year : cut, edited);

    std::string title;

    for (std::size_t at = 0; at < end; ++at) {
        if (!title.empty()) title += ' ';

        title += tokens[at];
    }

    while (!title.empty() && (blank(title.back()) || title.back() == '-')) title.pop_back();

    title = trimmed(title);

    if (title.empty()) return std::nullopt;

    Named made{std::move(title), {}};

    if (year) {
        std::string_view token = tokens[*year];

        if (token.front() == '(') token = token.substr(1, 4);

        made.years.from = number(token);
    }

    return made;
}

// The season number of a directory name: "Season 02", the Polish "Sezon 2" (when the layout allows
// localized names), and "Specials" as zero.
std::optional<int> seasoned(std::string_view given, const Convention& how) {
    const std::string low = lowered(std::string{given});

    if (low == "specials") return 0;

    for (const std::string_view word : {std::string_view{"season"}, std::string_view{"sezon"}}) {
        if (word == "sezon" && !how.localized) continue;
        if (!low.starts_with(word)) continue;

        const std::string rest = trimmed(std::string_view{low}.substr(word.size()));

        if (digits(rest, 1, 3)) return number(rest);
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

}

// The episode title from what follows the code. A scene-style name (no spaces, with dots or
// underscores) gets spaces and loses its release tail ("Pilot.720p.HDTV" becomes "Pilot"); a tidy
// name stays as it is, because "Into the Web" is a title, not a tail. A sequence of names
// (`sequenced`) takes the title after its number the same way.
std::string untailed(std::string_view given) {
    std::string made = after(given);

    if (made.find(' ') != std::string::npos) return made;

    for (char& sign : made)
        if (sign == '.' || sign == '_') sign = ' ';

    std::string kept;

    for (std::size_t at = 0; at < made.size();) {
        while (at < made.size() && made[at] == ' ') ++at;

        const std::size_t from = at;

        while (at < made.size() && made[at] != ' ') ++at;

        if (at == from) break;

        const std::string_view token{made.data() + from, at - from};

        if (tailing(token)) break;

        if (!kept.empty()) kept += ' ';

        kept += token;
    }

    while (!kept.empty() && (kept.back() == '-' || blank(kept.back()))) kept.pop_back();

    return kept;
}

// Finds S02E05 or 2x05 anywhere in the stem. The title is what follows, without separators, and
// what precedes stays in `before`, where a scene-style name carries the series. A file with several
// episodes has more after the code: S01E01E02, S01E01-E02, S01E01-02; the last of them is
// `through`.
std::optional<Episodic> episodic(std::string_view stem) {
    for (std::size_t at = 0; at < stem.size(); ++at) {
        if (at > 0 && lettered(stem[at - 1])) continue;

        std::size_t on = at;

        const bool coded = stem[on] == 'S' || stem[on] == 's';

        if (coded) ++on;

        const std::size_t season = on;

        while (on < stem.size() && std::isdigit(static_cast<unsigned char>(stem[on]))) ++on;

        if (on == season || on - season > 2) continue;

        const char joint = on < stem.size() ? stem[on] : '\0';

        if (coded ? (joint != 'E' && joint != 'e') : (joint != 'x' && joint != 'X')) continue;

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

        if (on < stem.size() && lettered(stem[on])) continue;

        made.title = untailed(stem.substr(on));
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

// Words followed by a part number in a video name: those Jellyfin, Plex, Emby and Kodi all read, and
// those that rips are named with in the languages of twa ("Część 1", "cz. 2", "Teil 2", "Parte 1",
// "Часть 1"). The plan writes every part the servers' way, " - partN", so the other words are only
// read, never written.
constexpr std::array<std::string_view, 16> pieces{"part", "disc", "disk", "dvd", "cd", "pt", "część", "cz",
                                                  "teil", "partie", "parte", "deel", "díl", "část", "часть", "частина"};

// The words of `pieces` that name a part of a work, not the medium it lies on: "Część 2" or "Teil 2"
// may be a film of its own, "CD1" or "DVD 2" never is.
constexpr std::array<std::string_view, 12> works{"part", "pt", "część", "cz", "teil", "partie", "parte", "deel", "díl", "část", "часть", "частина"};

// Whether the character separates a part tag from what precedes it.
bool parted(char sign) { return blank(sign) || sign == '.' || sign == '-' || sign == '_'; }

// A part tag found at the end of a name: the part's number, the count of all parts when the tag
// names it ("1 z 2"), where the tag starts (with the separators before it), and whether a word from
// `pieces` stands in it.
struct Tag {
    int number = 0;
    std::optional<int> total;
    std::size_t from = 0;
    bool worded = false;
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
// word is not one of a word; the position where it starts, or nothing.
std::optional<std::size_t> word_before(std::string_view given, std::size_t at) {
    // Case is folded on the word's own length of bytes: a Polish capital takes as many bytes as its
    // small letter, so "CZĘŚĆ" is "część" too.
    for (const std::string_view word : pieces) {
        if (at < word.size() || unicode::caseless(given.substr(at - word.size(), word.size())) != unicode::caseless(word))
            continue;

        std::size_t from = at - word.size();

        if (from > 0 && wordlike(given[from - 1])) return std::nullopt;

        while (from > 0 && parted(given[from - 1])) --from;

        return from;
    }

    return std::nullopt;
}

// A count of parts at the end of the text: "1 z 2", "1z2", "1.z.2", "1 of 2", or in brackets also
// "[1-2]" and "(1-2)", the number not past the count and the count from 2 to 99, so that years and
// ranges of years are never read as parts. A word from `pieces` may stand before it ("cz. 1 z 2"); without
// one, the count alone says it is a part. The text before the tag must end in a separator or be
// empty.
std::optional<Tag> counted_at(std::string_view given) {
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

    Tag made{*number, *total, from, false};

    if (!bracketed)
        if (const std::optional<std::size_t> word = word_before(given, from)) {
            made.from = *word;
            made.worded = true;
        }

    return made;
}

// A part tag at the end of the text: a count of parts (`counted_at`), or a word from `pieces`, a
// separator or nothing, then a number or a letter a–d, or, after a separator, a Roman numeral
// ("Część II", "cz. III", "Part IV"). Before the word there must be something that is not a letter
// or digit, or nothing: Concept1 is not a part, but CD1.avi alone is (with an empty base, the file
// speaks only by its part number). A Roman numeral needs the word, so "Rocky II" stays a title. A
// part number zero never makes a sequence 1…n, so it needs no separate guard.
std::optional<Tag> part_at(std::string_view given) {
    if (const std::optional<Tag> found = counted_at(given)) return found;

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

    const std::optional<std::size_t> from = word_before(given, at);

    if (!from) return std::nullopt;

    return Tag{number, std::nullopt, *from, true};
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

    return word_before(given, at).has_value();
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

    if (const std::optional<Tag> found = part_at(rest)) {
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
// (`works`), followed by a number or a Roman numeral; a count ("1 z 2"), a letter ("Part B") or a
// disc ("CD1") is not a title. Nothing when the base has no title or does not end with its year.
// Dots between the word and its number, and underscores, become spaces; a dot after an
// abbreviation ("cz. 2") stays.
std::optional<Parting> parting(std::string_view folder) {
    const std::string bare = stripped(folder);
    const std::optional<Tag> found = part_at(bare);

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

    if (std::none_of(works.begin(), works.end(), [&word](std::string_view one) { return unicode::caseless(word) == unicode::caseless(one); }))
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

    const std::optional<Named> scene = scened(base);

    if (!scene || !scene->years.from || base.size() < 4 || !digits(std::string_view{base}.substr(base.size() - 4), 4, 4) ||
        number(std::string_view{base}.substr(base.size() - 4)) != *scene->years.from)
        return std::nullopt;

    return Parting{base, part};
}

// The disc number from a whole directory name: CD1, "cd 2", "Disc 1", "Part 2", DVD-A, a part tag
// from the first character to the last. "Heat CD1" is not a disc (it is a name with a note), and
// neither is a bare 1, nor a bare "1 z 2", which without the word are just numbers.
std::optional<int> disc_of(std::string_view name) {
    const std::optional<Tag> found = part_at(name);

    if (!found || found->from != 0 || !found->worded) return std::nullopt;

    return found->number;
}

}
