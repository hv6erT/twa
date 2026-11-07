#include "titles.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "text.hpp"
#include "unicode.hpp"

// What a name says of a work's title and year. Two forms are read: the tidy one a person or a
// layout writes, "Heat (1995)" (`titled`), and the names of releases, which carry the title among
// tags of picture, sound and source, "Heat.1995.1080p.BluRay.x264-GRP" (`readings`).
//
// A tag is known by the lexicon (`lexicon`, `edition_pairs`) or by its shape (`shapes`): adding a
// tag is adding a line to one of the tables, and nothing else changes. A strong tag never stands
// in a title, so the title ends before it. A weak tag is a word of titles as well ("Web",
// "Proper", "Extended", "PL"): it ends the title only where the tokens around it say so, and the
// other choice is kept as another reading, for the sources to decide.
//
// A release name is read in three steps. The shell goes first: brackets with marks, groups and
// tags, and the addresses of sites. Then the tokens: words, years, tags and dashes, with the groups
// in parentheses remembered. Last the spans: which tokens make the title, and which year is the
// work's. Pure string functions, without the disk.
namespace twa::shelf {

namespace {

// Whether the character is a space or a tab.
bool blank(char sign) { return sign == ' ' || sign == '\t'; }

// Whether the character is an ASCII digit.
bool digit(char sign) { return std::isdigit(static_cast<unsigned char>(sign)) != 0; }

// Whether the text consists of ASCII digits only, between `least` and `most` of them.
bool digits(std::string_view given, std::size_t least, std::size_t most) {
    if (given.size() < least || given.size() > most) return false;

    return std::all_of(given.begin(), given.end(), digit);
}

// The decimal number in the text, which the caller has already checked to be digits.
int number(std::string_view given) { return std::stoi(std::string{given}); }

// Whether the text is a plausible year of a work: four digits, 1900 to 2099.
bool yearlike(std::string_view given) {
    if (!digits(given, 4, 4)) return false;

    const int one = number(given);

    return one >= 1900 && one <= 2099;
}

// --- The lexicon ----------------------------------------------------------------------------

// A word of the lexicon, in lower case: what it tells of the release, and whether titles use it
// too.
struct Lexeme {
    std::string_view word;
    Role role;
    bool weak;
};

// The tags known by their words. Those marked weak are words of titles as well ("The Web", "Cam",
// "Lektor"), or are written in the name of a release only sometimes after its title.
constexpr auto lexicon = std::to_array<Lexeme>({
    {"4k", Role::resolution, false},        {"8k", Role::resolution, false},
    {"uhd", Role::resolution, false},

    {"hdr", Role::picture, false},          {"hdr10", Role::picture, false},
    {"hdr10+", Role::picture, false},       {"hdr10plus", Role::picture, false},
    {"dovi", Role::picture, false},         {"dv", Role::picture, true},
    {"sdr", Role::picture, false},          {"hlg", Role::picture, false},
    {"3d", Role::picture, true},            {"hsbs", Role::picture, false},
    {"hou", Role::picture, false},          {"sbs", Role::picture, false},
    {"half-sbs", Role::picture, false},     {"half-ou", Role::picture, false},

    {"hevc", Role::codec, false},           {"avc", Role::codec, false},
    {"xvid", Role::codec, false},           {"divx", Role::codec, false},
    {"av1", Role::codec, false},            {"vp9", Role::codec, false},
    {"mpeg2", Role::codec, false},          {"vc1", Role::codec, false},
    {"vc-1", Role::codec, false},

    {"atmos", Role::sound, true},           {"dts-hd", Role::sound, false},
    {"dtshd", Role::sound, false},          {"dts-x", Role::sound, false},
    {"dtsx", Role::sound, false},

    {"bluray", Role::source, false},        {"blu-ray", Role::source, false},
    {"bdrip", Role::source, false},         {"brrip", Role::source, false},
    {"bdremux", Role::source, false},       {"remux", Role::source, false},
    {"bd", Role::source, true},             {"bdmv", Role::source, false},
    {"webrip", Role::source, false},        {"web-dl", Role::source, false},
    {"webdl", Role::source, false},         {"web", Role::source, true},
    {"hdtv", Role::source, false},          {"hdtvrip", Role::source, false},
    {"pdtv", Role::source, false},          {"dvdrip", Role::source, false},
    {"dvd", Role::source, false},           {"dvd5", Role::source, false},
    {"dvd9", Role::source, false},          {"dvdr", Role::source, false},
    {"hdrip", Role::source, false},         {"hdcam", Role::source, false},
    {"cam", Role::source, true},            {"hdts", Role::source, false},
    {"telesync", Role::source, false},      {"telecine", Role::source, false},
    {"dvdscr", Role::source, false},        {"screener", Role::source, false},
    {"r5", Role::source, false},            {"vhsrip", Role::source, false},
    {"satrip", Role::source, false},        {"tvrip", Role::source, false},

    {"amzn", Role::service, false},         {"nf", Role::service, false},
    {"dsnp", Role::service, false},         {"hmax", Role::service, false},
    {"atvp", Role::service, false},         {"pcok", Role::service, false},
    {"pmtp", Role::service, false},         {"hulu", Role::service, false},
    {"itunes", Role::service, false},

    {"pl", Role::language, true},           {"plsub", Role::language, false},
    {"plsubbed", Role::language, false},    {"pldub", Role::language, false},
    {"dubpl", Role::language, false},       {"napisy", Role::language, true},
    {"napisypl", Role::language, false},    {"lektor", Role::language, true},
    {"lektorpl", Role::language, false},    {"dubbing", Role::language, true},
    {"multi", Role::language, true},        {"multisub", Role::language, false},
    {"multi-subs", Role::language, false},  {"dual", Role::language, true},
    {"dl", Role::language, true},           {"subbed", Role::language, false},
    {"dubbed", Role::language, true},       {"vostfr", Role::language, false},
    {"truefrench", Role::language, false},  {"german", Role::language, true},
    {"french", Role::language, true},       {"spanish", Role::language, true},
    {"castellano", Role::language, true},   {"latino", Role::language, true},
    {"ita", Role::language, true},          {"eng", Role::language, true},
    {"rus", Role::language, true},

    {"extended", Role::edition, true},      {"unrated", Role::edition, true},
    {"remastered", Role::edition, true},    {"uncut", Role::edition, true},
    {"uncensored", Role::edition, true},    {"film-edited", Role::edition, false},
    {"imax", Role::edition, true},          {"criterion", Role::edition, true},
    {"restored", Role::edition, true},      {"theatrical", Role::edition, true},

    {"proper", Role::flag, true},           {"repack", Role::flag, false},
    {"rerip", Role::flag, false},           {"internal", Role::flag, true},
    {"limited", Role::flag, true},          {"readnfo", Role::flag, false},
    {"nfofix", Role::flag, false},          {"dirfix", Role::flag, false},
    {"hybrid", Role::flag, true},           {"retail", Role::flag, true},
});

// Editions written in two words, "Directors Cut", "Open Matte": neither word is a tag alone ("Cut"
// and "Special" are words of titles), only the pair, and the pair is weak, since a title may hold
// it.
constexpr auto edition_firsts = std::to_array<std::string_view>(
    {"directors", "director's", "theatrical", "ultimate", "special", "collectors", "collector's", "anniversary"});
constexpr auto edition_seconds = std::to_array<std::string_view>({"cut", "edition", "version"});
constexpr auto edition_pairs = std::to_array<std::pair<std::string_view, std::string_view>>(
    {{"open", "matte"}, {"criterion", "collection"}});

// The words of a version's label in the languages of twa, for labels only (`descriptive`): the
// lexicon reads titles, where "Final", "Special" or "Version" are words of the title, and a label
// is no title. Each is a word as a label writes it, "Wersja reżyserska", "Version longue"; the
// languages without spaces (Japanese, Korean, Chinese) give the whole name of the version.
constexpr auto version_words = std::to_array<std::string_view>({
    "director's", "directors", "director\xE2\x80\x99s", "cut", "edition", "version", "special", "ultimate", "collector's",
    "collectors", "collector\xE2\x80\x99s", "anniversary", "final", "remaster", "open", "matte", "extended", "theatrical",
    "uncut", "unrated", "uncensored", "remastered", "restored", "imax", "criterion", "collection",

    "wersja", "re\xC5\xBCyserska", "re\xC5\xBCyserski", "rozszerzona", "rozszerzone", "kinowa", "kinowe", "pe\xC5\x82na",
    "nieocenzurowana", "odnowiona", "zremasterowana", "specjalna", "kolekcjonerska", "jubileuszowa", "rocznicowa",
    "ostateczna", "wydanie", "edycja",

    "fassung", "langfassung", "kinofassung", "kinoversion", "erweiterte", "ungeschnitten", "ungeschnittene", "unzensiert",
    "unzensierte", "restauriert", "restaurierte", "ausgabe", "sammleredition", "sammlerausgabe", "jubil\xC3\xA4umsausgabe",
    "endg\xC3\xBCltige", "synchronisiert", "untertitelt", "deutsch",

    "verze", "re\xC5\xBEis\xC3\xA9rsk\xC3\xA1", "re\xC5\xBEis\xC3\xA9rsk\xC3\xBD", "prodlou\xC5\xBE" "en\xC3\xA1",
    "roz\xC5\xA1\xC3\xAD\xC5\x99" "en\xC3\xA1", "kinov\xC3\xA1", "nest\xC5\x99\xC3\xADhan\xC3\xA1",
    "necenzurovan\xC3\xA1", "remasterovan\xC3\xA1", "speci\xC3\xA1ln\xC3\xAD", "sb\xC4\x9Bratelsk\xC3\xA1", "edice",
    "v\xC3\xBDro\xC4\x8Dn\xC3\xAD", "fin\xC3\xA1ln\xC3\xAD", "st\xC5\x99ih", "dabing", "titulky", "cz",

    "versi\xC3\xB3n", "director", "extendida", "montaje", "cine", "cines", "cortes", "censura", "remasterizada", "especial",
    "edici\xC3\xB3n", "coleccionista", "aniversario", "definitiva", "doblaje", "subtitulada", "doblada",

    "longue", "int\xC3\xA9grale", "r\xC3\xA9" "alisateur", "cin\xC3\xA9ma", "salles", "censur\xC3\xA9" "e",
    "restaur\xC3\xA9" "e", "remast\xC3\xA9ris\xC3\xA9" "e", "\xC3\xA9" "dition", "sp\xC3\xA9" "ciale", "collector",
    "anniversaire", "d\xC3\xA9" "finitive", "finale", "vf", "vo", "vost",

    "versione", "estesa", "integrale", "regista", "cinematografica", "cinema", "restaurata", "rimasterizzata", "edizione",
    "speciale", "collezione", "anniversario", "doppiato", "sottotitoli", "sottotitolato",

    "vers\xC3\xA3o", "estendida", "diretor", "restaurada", "edi\xC3\xA7\xC3\xA3o", "colecionador",
    "anivers\xC3\xA1rio", "dublado", "legendado",

    "versie", "uitgebreide", "uitgebreid", "regisseursversie", "bioscoopversie", "ongecensureerd", "ongecensureerde",
    "ongesneden", "geremasterd", "gerestaureerd", "editie", "verzameleditie", "jubileumeditie", "ondertiteld", "nl",

    "\xD0\xB2\xD0\xB5\xD1\x80\xD1\x81\xD0\xB8\xD1\x8F",
    "\xD1\x80\xD0\xB5\xD0\xB6\xD0\xB8\xD1\x81\xD1\x81\xD1\x91\xD1\x80\xD1\x81\xD0\xBA\xD0\xB0\xD1\x8F",
    "\xD1\x80\xD0\xB5\xD0\xB6\xD0\xB8\xD1\x81\xD1\x81\xD0\xB5\xD1\x80\xD1\x81\xD0\xBA\xD0\xB0\xD1\x8F",
    "\xD1\x80\xD0\xB0\xD1\x81\xD1\x88\xD0\xB8\xD1\x80\xD0\xB5\xD0\xBD\xD0\xBD\xD0\xB0\xD1\x8F",
    "\xD1\x82\xD0\xB5\xD0\xB0\xD1\x82\xD1\x80\xD0\xB0\xD0\xBB\xD1\x8C\xD0\xBD\xD0\xB0\xD1\x8F",
    "\xD0\xBF\xD1\x80\xD0\xBE\xD0\xBA\xD0\xB0\xD1\x82\xD0\xBD\xD0\xB0\xD1\x8F",
    "\xD1\x86\xD0\xB5\xD0\xBD\xD0\xB7\xD1\x83\xD1\x80\xD1\x8B", "\xD0\xBA\xD1\x83\xD0\xBF\xD1\x8E\xD1\x80",
    "\xD0\xBF\xD0\xBE\xD0\xBB\xD0\xBD\xD0\xB0\xD1\x8F", "\xD1\x80\xD0\xB5\xD0\xBC\xD0\xB0\xD1\x81\xD1\x82\xD0\xB5\xD1\x80",
    "\xD0\xB8\xD0\xB7\xD0\xB4\xD0\xB0\xD0\xBD\xD0\xB8\xD0\xB5",
    "\xD1\x81\xD0\xBF\xD0\xB5\xD1\x86\xD0\xB8\xD0\xB0\xD0\xBB\xD1\x8C\xD0\xBD\xD0\xBE\xD0\xB5",
    "\xD0\xBA\xD0\xBE\xD0\xBB\xD0\xBB\xD0\xB5\xD0\xBA\xD1\x86\xD0\xB8\xD0\xBE\xD0\xBD\xD0\xBD\xD0\xBE\xD0\xB5",
    "\xD1\x84\xD0\xB8\xD0\xBD\xD0\xB0\xD0\xBB\xD1\x8C\xD0\xBD\xD0\xB0\xD1\x8F", "\xD0\xB4\xD1\x83\xD0\xB1\xD0\xBB\xD1\x8F\xD0\xB6",
    "\xD1\x81\xD1\x83\xD0\xB1\xD1\x82\xD0\xB8\xD1\x82\xD1\x80\xD1\x8B", "\xD0\xBE\xD0\xB7\xD0\xB2\xD1\x83\xD1\x87\xD0\xBA\xD0\xB0",

    "\xD0\xB2\xD0\xB5\xD1\x80\xD1\x81\xD1\x96\xD1\x8F",
    "\xD1\x80\xD0\xB5\xD0\xB6\xD0\xB8\xD1\x81\xD0\xB5\xD1\x80\xD1\x81\xD1\x8C\xD0\xBA\xD0\xB0",
    "\xD1\x80\xD0\xBE\xD0\xB7\xD1\x88\xD0\xB8\xD1\x80\xD0\xB5\xD0\xBD\xD0\xB0",
    "\xD1\x82\xD0\xB5\xD0\xB0\xD1\x82\xD1\x80\xD0\xB0\xD0\xBB\xD1\x8C\xD0\xBD\xD0\xB0",
    "\xD0\xBF\xD1\x80\xD0\xBE\xD0\xBA\xD0\xB0\xD1\x82\xD0\xBD\xD0\xB0", "\xD1\x86\xD0\xB5\xD0\xBD\xD0\xB7\xD1\x83\xD1\x80\xD0\xB8",
    "\xD0\xBF\xD0\xBE\xD0\xB2\xD0\xBD\xD0\xB0", "\xD0\xB2\xD0\xB8\xD0\xB4\xD0\xB0\xD0\xBD\xD0\xBD\xD1\x8F",
    "\xD1\x81\xD0\xBF\xD0\xB5\xD1\x86\xD1\x96\xD0\xB0\xD0\xBB\xD1\x8C\xD0\xBD\xD0\xB5",
    "\xD0\xBA\xD0\xBE\xD0\xBB\xD0\xB5\xD0\xBA\xD1\x86\xD1\x96\xD0\xB9\xD0\xBD\xD0\xB5",
    "\xD1\x84\xD1\x96\xD0\xBD\xD0\xB0\xD0\xBB\xD1\x8C\xD0\xBD\xD0\xB0", "\xD1\x81\xD1\x83\xD0\xB1\xD1\x82\xD0\xB8\xD1\x82\xD1\x80\xD0\xB8",
    "\xD0\xBE\xD0\xB7\xD0\xB2\xD1\x83\xD1\x87\xD0\xB5\xD0\xBD\xD0\xBD\xD1\x8F",

    "\xE3\x83\x87\xE3\x82\xA3\xE3\x83\xAC\xE3\x82\xAF\xE3\x82\xBF\xE3\x83\xBC\xE3\x82\xBA\xE3\x82\xAB\xE3\x83\x83\xE3\x83\x88",
    "\xE5\xAE\x8C\xE5\x85\xA8\xE7\x89\x88", "\xE5\x8A\x87\xE5\xA0\xB4\xE7\x89\x88", "\xE7\x89\xB9\xE5\x88\xA5\xE7\x89\x88",
    "\xE6\x8B\xA1\xE5\xA4\xA7\xE7\x89\x88", "\xE7\x84\xA1\xE4\xBF\xAE\xE6\xAD\xA3\xE7\x89\x88",
    "\xE3\x83\xAA\xE3\x83\x9E\xE3\x82\xB9\xE3\x82\xBF\xE3\x83\xBC\xE7\x89\x88", "\xE5\x90\xB9\xE6\x9B\xBF\xE7\x89\x88",
    "\xE5\xAD\x97\xE5\xB9\x95\xE7\x89\x88",

    "\xEA\xB0\x90\xEB\x8F\x85\xED\x8C\x90", "\xED\x99\x95\xEC\x9E\xA5\xED\x8C\x90", "\xEA\xB7\xB9\xEC\x9E\xA5\xED\x8C\x90",
    "\xEB\xAC\xB4\xEC\x82\xAD\xEC\xA0\x9C\xED\x8C\x90", "\xEB\xA6\xAC\xEB\xA7\x88\xEC\x8A\xA4\xED\x84\xB0\xED\x8C\x90",
    "\xED\x8A\xB9\xEB\xB3\x84\xED\x8C\x90", "\xEC\x99\x84\xEC\xA0\x84\xED\x8C\x90", "\xEB\x8D\x94\xEB\xB9\x99\xED\x8C\x90",
    "\xEC\x9E\x90\xEB\xA7\x89\xED\x8C\x90",

    "\xE5\xAF\xBC\xE6\xBC\x94\xE5\x89\xAA\xE8\xBE\x91\xE7\x89\x88", "\xE5\x8A\xA0\xE9\x95\xBF\xE7\x89\x88",
    "\xE6\x9C\xAA\xE5\x88\xA0\xE5\x87\x8F\xE7\x89\x88", "\xE5\x89\xA7\xE5\x9C\xBA\xE7\x89\x88", "\xE7\x89\xB9\xE5\x88\xAB\xE7\x89\x88",
    "\xE5\xAE\x8C\xE6\x95\xB4\xE7\x89\x88", "\xE9\x87\x8D\xE5\x88\xB6\xE7\x89\x88", "\xE6\x94\xB6\xE8\x97\x8F\xE7\x89\x88",
    "\xE7\xBA\xAA\xE5\xBF\xB5\xE7\x89\x88", "\xE5\x9B\xBD\xE8\xAF\xAD\xE7\x89\x88",
});

// The small words between the words of a version's label, "Versión del director", "Version du
// réalisateur", "Uncut Edition of the Film": they belong to a label, but say nothing by themselves.
constexpr auto version_joints = std::to_array<std::string_view>({
    "the", "of", "de", "del", "du", "des", "di", "da", "do", "dos", "der", "die", "das", "la", "le", "el", "il", "van", "het",
    "sin", "sans", "sem", "non", "senza", "ohne", "bez", "\xD0\xB1\xD0\xB5\xD0\xB7",
});

// A resolution by its shape: three or four digits, then p or i (720p, 1080i, 2160p).
bool resolved(std::string_view low) {
    if (low.size() < 4 || (low.back() != 'p' && low.back() != 'i')) return false;

    return digits(low.substr(0, low.size() - 1), 3, 4);
}

// A video codec by its shape: x264, x265, h264, H.265.
bool encoded(std::string_view low) {
    if (low.empty() || (low.front() != 'x' && low.front() != 'h')) return false;

    low.remove_prefix(1);

    if (!low.empty() && low.front() == '.') low.remove_prefix(1);

    return low == "264" || low == "265";
}

// Channels of sound: a digit, a dot and a digit (5.1, 7.1, 2.0).
bool channeled(std::string_view low) { return low.size() == 3 && digit(low[0]) && low[1] == '.' && digit(low[2]); }

// Sound by its shape: a format, with or without its channels after it (AAC, AAC2.0, DDP5.1, DD+7.1,
// DD5, TrueHD).
bool voiced(std::string_view low) {
    static constexpr auto formats = std::to_array<std::string_view>(
        {"truehd", "eac3", "ddp", "dd+", "ac3", "aac", "dts", "flac", "opus", "lpcm", "pcm", "mp3", "dd"});

    for (const std::string_view one : formats) {
        if (!low.starts_with(one)) continue;

        const std::string_view rest = low.substr(one.size());

        return rest.empty() || digits(rest, 1, 1) || channeled(rest);
    }

    return false;
}

// The depth of colour: 8bit, 10bit, 10-bit.
bool deep(std::string_view low) {
    if (!low.ends_with("bit")) return false;

    low.remove_suffix(3);

    if (low.ends_with('-')) low.remove_suffix(1);

    return digits(low, 1, 2);
}

// The size of a file: 700MB, 4.37GB, 1.4GiB.
bool weighed(std::string_view low) {
    static constexpr auto units = std::to_array<std::string_view>({"gib", "mib", "gb", "mb"});

    for (const std::string_view unit : units) {
        if (!low.ends_with(unit)) continue;

        const std::string_view amount = low.substr(0, low.size() - unit.size());
        const std::size_t dot = amount.find('.');

        if (dot == std::string_view::npos) return digits(amount, 1, 5);

        return digits(amount.substr(0, dot), 1, 5) && digits(amount.substr(dot + 1), 1, 3);
    }

    return false;
}

// A tag known by its shape: the test of the shape, what the tag tells, and whether titles use it.
struct Shape {
    bool (*fits)(std::string_view low);
    Role role;
    bool weak;
};

// The tags known by their shapes. Bare channels are weak: "Ghost in the Shell 2.0" is a title.
constexpr auto shapes = std::to_array<Shape>({
    {resolved, Role::resolution, false},
    {encoded, Role::codec, false},
    {voiced, Role::sound, false},
    {channeled, Role::sound, true},
    {deep, Role::picture, false},
    {weighed, Role::size, false},
});

// The tag a word in lower case is, by the lexicon or by its shape, or nothing.
std::optional<Tag> known(std::string_view low) {
    for (const Lexeme& one : lexicon)
        if (one.word == low) return Tag{one.role, one.weak};

    for (const Shape& one : shapes)
        if (one.fits(low)) return Tag{one.role, one.weak};

    return std::nullopt;
}

// Whether the two words make an edition (`edition_firsts`, `edition_seconds`, `edition_pairs`),
// ignoring case.
bool paired(std::string_view first, std::string_view second) {
    const std::string one = lowered(std::string{first});
    const std::string two = lowered(std::string{second});

    if (std::find(edition_firsts.begin(), edition_firsts.end(), one) != edition_firsts.end() &&
        std::find(edition_seconds.begin(), edition_seconds.end(), two) != edition_seconds.end())
        return true;

    return std::find(edition_pairs.begin(), edition_pairs.end(), std::pair<std::string_view, std::string_view>{one, two}) !=
           edition_pairs.end();
}

// --- The shell ------------------------------------------------------------------------------

// The brackets around marks that are not a part of a title: identifiers ({tmdb-1396},
// [tmdbid=1396]), release groups and tags ([YTS], [1080p]), and the lenticular brackets of Chinese
// releases (【高清】, 〖HD〗).
constexpr auto brackets = std::to_array<std::pair<std::string_view, std::string_view>>(
    {{"{", "}"}, {"[", "]"}, {"\xE3\x80\x90", "\xE3\x80\x91"}, {"\xE3\x80\x96", "\xE3\x80\x97"}});

// How a year in brackets is kept: as a plain word, or in parentheses, which tell a reading that the
// year was set apart, so it is the year and not a word of the title.
enum class Kept { plain, enclosed };

// The text without its brackets (`brackets`) and what they hold. A year in brackets ("Dyrygent
// [1979]") is the work's year, not a mark, so it stays, as `year` says.
std::string opened(std::string_view given, Kept year) {
    std::string made;
    std::size_t at = 0;

    while (at < given.size()) {
        const auto pair = std::find_if(brackets.begin(), brackets.end(),
                                       [&](const auto& one) { return given.substr(at).starts_with(one.first); });

        if (pair == brackets.end()) {
            made += given[at++];

            continue;
        }

        const std::size_t inner = at + pair->first.size();
        const std::size_t shut = given.find(pair->second, inner);

        if (shut == std::string_view::npos) {
            made += given.substr(at, pair->first.size());
            at = inner;

            continue;
        }

        while (!made.empty() && blank(made.back())) made.pop_back();

        if (const std::string inside = trimmed(given.substr(inner, shut - inner)); yearlike(inside))
            made += year == Kept::enclosed ? " (" + inside + ")" : " " + inside;

        at = shut + pair->second.size();

        if (at < given.size() && !blank(given[at])) made += ' ';
    }

    return trimmed(made);
}

// The domains at the end of the addresses of sites that put themselves into the names of files.
constexpr auto domains = std::to_array<std::string_view>(
    {"com", "net", "org", "info", "biz", "pl", "to", "xyz", "me", "cc", "tv", "io", "ru", "eu", "uk", "co", "de", "fr", "nl", "it",
     "es", "ws", "su", "se", "in", "site", "club", "online", "top", "vip", "lol", "link", "one", "is", "am", "ag", "li", "mx", "cz",
     "sk", "ua", "ch"});

// Whether the word in lower case is a domain from `domains`.
bool domain(std::string_view low) { return std::find(domains.begin(), domains.end(), low) != domains.end(); }

// Whether a word of a name with spaces is the address of a site: "www.site.xyz", or "site.com",
// whose domain is not also a tag ("Seksmisja.PL" is a film in Polish), whose pieces are not tags or
// years ("1080p.BluRay.PL" are tags), and whose name has three characters at least.
bool sited(std::string_view word) {
    const std::string low = lowered(std::string{word});

    if (low.starts_with("www.") && low.size() > 4) return true;

    const std::vector<std::string> pieces = split(low, '.');

    if (pieces.size() < 2 || pieces.front().size() < 3 || !domain(pieces.back()) || known(pieces.back())) return false;

    return std::all_of(pieces.begin(), pieces.end(), [](const std::string& one) {
        return !yearlike(one) && !known(one) &&
               std::all_of(one.begin(), one.end(), [](char sign) { return std::isalnum(static_cast<unsigned char>(sign)) != 0 || sign == '-'; });
    });
}

// The name without the addresses of sites among its words (`sited`), also in parentheses:
// "www.site.xyz - Heat (1995)" and "Heat 1995 (www.filmy.pl)" are both Heat. Only a name with
// spaces has such words; in one with dots for spaces the site is found among its pieces
// (`pieces_of`).
std::string unsited(std::string_view given) {
    if (std::none_of(given.begin(), given.end(), blank)) return std::string{given};

    std::string made;
    std::size_t at = 0;

    while (at < given.size()) {
        if (blank(given[at])) {
            made += given[at++];

            continue;
        }

        std::size_t end = at;

        while (end < given.size() && !blank(given[end])) ++end;

        std::string_view word = given.substr(at, end - at);

        if (word.size() > 2 && word.front() == '(' && word.back() == ')') word = word.substr(1, word.size() - 2);

        if (!sited(word)) made += given.substr(at, end - at);

        at = end;
    }

    return trimmed(made);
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

// Whether the dashes of a name are its spaces: a name without spaces or underscores whose words
// are joined by dashes, at least two of them and more than its dots
// ("The-Dark-Knight-2008-1080p-BluRay-x264"). A name with dots for spaces keeps its dashes in
// tags and groups ("The.Dark.Knight.2008.WEB-DL-GRP"), and a single dash is a word's own
// ("Spider-Man.2002").
bool dashed(std::string_view name) {
    if (std::any_of(name.begin(), name.end(), [](char sign) { return blank(sign) || sign == '_'; })) return false;

    const auto dashes = std::count(name.begin(), name.end(), '-');

    return dashes >= 2 && dashes > std::count(name.begin(), name.end(), '.');
}

// --- The tokens -----------------------------------------------------------------------------

// What a token of a name is: a word of a title, a dash between words, a year, or a tag.
enum class Sense { word, dash, year, tag };

// A token of a release name: as written, what it is, the year it gives, whether that year stands
// alone in parentheses or brackets (`enclosed`) or is written as four digits (`plain`, not a date),
// and the parentheses it lies in, numbered from 1 (0 outside any).
struct Token {
    std::string text;
    Sense sense = Sense::word;
    Tag tag;
    int year = 0;
    bool enclosed = false;
    bool plain = false;
    int group = 0;
};

// The year of a date written in a name: 1999-03-31 or 1999.03.31, or nothing.
std::optional<int> dated(std::string_view word) {
    if (word.size() != 10 || (word[4] != '-' && word[4] != '.') || word[7] != word[4]) return std::nullopt;

    if (!yearlike(word.substr(0, 4)) || !digits(word.substr(5, 2), 2, 2) || !digits(word.substr(8, 2), 2, 2)) return std::nullopt;

    const int month = number(word.substr(5, 2));
    const int day = number(word.substr(8, 2));

    if (month < 1 || month > 12 || day < 1 || day > 31) return std::nullopt;

    return number(word.substr(0, 4));
}

// The first year of a range of years written in a name: 1989-2013, or nothing.
std::optional<int> spanned(std::string_view word) {
    const std::size_t dash = word.find('-');

    if (dash == std::string_view::npos || !yearlike(word.substr(0, dash)) || !yearlike(word.substr(dash + 1))) return std::nullopt;

    return number(word.substr(0, dash));
}

// The token a word is, standing in the parentheses `group`. A comma or a semicolon after the word
// only separates it from the next ("(Better Call Saul, 2015, serial)"), so the word is known
// without it.
Token token_of(std::string word, int group) {
    Token made;

    made.group = group;

    std::string_view core = word;

    while (core.size() > 1 && (core.back() == ',' || core.back() == ';')) core.remove_suffix(1);

    if (word == "-" || word == "\xE2\x80\x93" || word == "\xE2\x80\x94") {
        made.sense = Sense::dash;
    } else if (yearlike(core)) {
        made.sense = Sense::year;
        made.year = number(core);
        made.plain = core.size() == word.size();
    } else if (const std::optional<int> year = dated(core)) {
        made.sense = Sense::year;
        made.year = *year;
    } else if (const std::optional<int> first = spanned(core)) {
        made.sense = Sense::year;
        made.year = *first;
    } else if (const std::optional<Tag> tag = tag_of(core)) {
        made.sense = Sense::tag;
        made.tag = *tag;
    }

    made.text = std::move(word);

    return made;
}

// The pieces of a word whose dots are spaces: split at the dots, and joined again where a dot
// belongs to a tag (H.264, DDP5.1, AAC2.0, 4.37GB) or to a date (1999.03.31). The address of a site
// ("www.site.com") is left out.
std::vector<std::string> pieces_of(std::string_view word) {
    const std::vector<std::string> parts = split(word, '.');

    std::vector<std::string> made;

    for (std::size_t at = 0; at < parts.size();) {
        if (lowered(parts[at]) == "www") {
            std::size_t end = at + 1;

            while (end < parts.size() && end <= at + 3 && !domain(lowered(parts[end]))) ++end;

            if (end < parts.size() && end <= at + 3 && end > at + 1) {
                at = end + 1;

                continue;
            }
        }

        if (at + 2 < parts.size()) {
            const std::string date = parts[at] + "." + parts[at + 1] + "." + parts[at + 2];

            if (dated(date)) {
                made.push_back(date);
                at += 3;

                continue;
            }
        }

        if (at + 1 < parts.size()) {
            const std::string joined = parts[at] + "." + parts[at + 1];

            if (tag_of(joined) && !(tag_of(parts[at]) && tag_of(parts[at + 1]))) {
                made.push_back(joined);
                at += 2;

                continue;
            }
        }

        made.push_back(parts[at++]);
    }

    return made;
}

// The pieces of a word whose dashes are spaces (`dashed`): split at the dashes, and joined again
// where a dash belongs to a tag (WEB-DL, DTS-HD), to a date (1999-03-31) or to a range of years
// (1989-2013, the first not later than the second). A real hyphen of a title is lost with them:
// "Spider-Man-2002" is Spider Man, which the sources find as well.
std::vector<std::string> dash_pieces(std::string_view word) {
    const std::vector<std::string> parts = split(word, '-');

    std::vector<std::string> made;

    for (std::size_t at = 0; at < parts.size();) {
        if (at + 2 < parts.size()) {
            const std::string date = parts[at] + "-" + parts[at + 1] + "-" + parts[at + 2];

            if (dated(date)) {
                made.push_back(date);
                at += 3;

                continue;
            }
        }

        if (at + 1 < parts.size()) {
            const std::string joined = parts[at] + "-" + parts[at + 1];
            const bool range = yearlike(parts[at]) && yearlike(parts[at + 1]) && number(parts[at]) <= number(parts[at + 1]);

            if (range || (tag_of(joined) && !(tag_of(parts[at]) && tag_of(parts[at + 1])))) {
                made.push_back(joined);
                at += 2;

                continue;
            }
        }

        if (!parts[at].empty()) made.push_back(parts[at]);

        ++at;
    }

    return made;
}

// The pieces of a word with dots in a name with spaces: the word whole ("Mr.", "E.T.", "5.1"),
// unless every piece of it is a tag or a year, which a dot only joins ("1080p.BluRay",
// "1999.1080p").
std::vector<std::string> kept_whole(std::string word) {
    if (word.find('.') == std::string::npos || tag_of(word)) return {std::move(word)};

    std::vector<std::string> pieces = pieces_of(word);

    if (pieces.empty()) return {};

    if (std::all_of(pieces.begin(), pieces.end(), [](const std::string& one) { return yearlike(one) || dated(one) || tag_of(one); }))
        return pieces;

    return {std::move(word)};
}

// The tokens of a release name, in order, after its shell (`opened`, `unsited`). Underscores are
// spaces, and dots too when they separate (`dotted`), or dashes in a name joined by them
// (`dashed`). A pair of parentheses makes a group, which
// its tokens remember: a group starting with a year or a tag is a part of the tail ("(1080p
// BluRay x265 Tigole)"), and a year starting it is enclosed. Two words of an edition become weak
// tags ("Directors Cut"), except at the start, where the title is.
std::vector<Token> tokenized(std::string_view name) {
    const std::string bare = unsited(opened(name, Kept::enclosed));
    const bool separating = dotted(bare);
    const bool dashing = dashed(bare);

    std::vector<Token> made;
    std::string word;
    int groups = 0;
    int group = 0;

    const auto flush = [&] {
        if (word.empty()) return;

        for (std::string& one : dashing ? dash_pieces(word) : separating ? pieces_of(word) : kept_whole(word))
            made.push_back(token_of(std::move(one), group));

        word.clear();
    };

    for (std::size_t at = 0; at < bare.size(); ++at) {
        const char sign = bare[at];

        if (blank(sign) || sign == '_') {
            flush();
        } else if (sign == '(' && group == 0 && bare.find(')', at) != std::string::npos) {
            flush();
            group = ++groups;
        } else if (sign == ')' && group != 0) {
            flush();
            group = 0;
        } else {
            word += sign;
        }
    }

    flush();

    for (int one = 1; one <= groups; ++one) {
        const auto first = std::find_if(made.begin(), made.end(), [one](const Token& each) { return each.group == one; });

        if (first == made.end()) continue;

        const auto last = std::find_if(made.rbegin(), made.rend(), [one](const Token& each) { return each.group == one; });

        first->text = "(" + first->text;
        last->text += ")";

        if (first->sense == Sense::year) first->enclosed = true;

        if (first->sense != Sense::year && first->sense != Sense::tag) continue;

        for (auto each = first; each != made.end() && each->group == one; ++each)
            if (each->sense != Sense::year) {
                each->sense = Sense::tag;
                each->tag.weak = false;
            }
    }

    for (std::size_t at = 1; at + 1 < made.size(); ++at)
        if (made[at].sense == Sense::word && made[at + 1].sense == Sense::word && paired(made[at].text, made[at + 1].text)) {
            made[at].sense = made[at + 1].sense = Sense::tag;
            made[at].tag = made[at + 1].tag = Tag{Role::edition, true};
        }

    return made;
}

// --- The spans ------------------------------------------------------------------------------

// A way of reading a release name: the title is the tokens in [from, to), with the year when one is
// read.
struct Span {
    std::size_t from = 0;
    std::size_t to = 0;
    std::optional<int> year;
};

// Whether the token is a strong tag, which never stands in a title.
bool strong(const Token& one) { return one.sense == Sense::tag && !one.tag.weak; }

// Where the tail of a name certainly starts: at its first strong tag from `first` on, or at its
// end.
std::size_t limit_of(const std::vector<Token>& tokens, std::size_t first) {
    for (std::size_t at = first; at < tokens.size(); ++at)
        if (strong(tokens[at])) return at;

    return tokens.size();
}

// Where a title without a year ends, before `limit`: at the first tag from `first` on that only
// tags and dashes follow up to the limit ("Heat.Lektor.PL", "Heat.CAM"); a weak tag among words is
// a word of the title ("The.Extended.Family.1080p").
std::size_t tail_of(const std::vector<Token>& tokens, std::size_t first, std::size_t limit) {
    for (std::size_t at = first; at < limit; ++at) {
        if (tokens[at].sense != Sense::tag) continue;

        const bool tailing = std::all_of(tokens.begin() + static_cast<std::ptrdiff_t>(at) + 1,
                                         tokens.begin() + static_cast<std::ptrdiff_t>(limit),
                                         [](const Token& one) { return one.sense == Sense::tag || one.sense == Sense::dash; });

        if (tailing) return at;
    }

    return limit;
}

// Where a title ends before its year `anchor`: before an edition that stands right before the year
// with the weak tags around it ("Alien Directors Cut 1979", "Heat Extended 1995"), otherwise at
// the year. Other weak tags before the year are words of the title ("The.Web.2013").
std::size_t edition_before(const std::vector<Token>& tokens, std::size_t from, std::size_t anchor) {
    std::size_t at = anchor;
    bool edition = false;

    while (at > from + 1 && (tokens[at - 1].sense == Sense::tag || tokens[at - 1].sense == Sense::dash)) {
        --at;

        if (tokens[at].sense == Sense::tag && tokens[at].tag.role == Role::edition) edition = true;
    }

    return edition ? at : anchor;
}

// The spans a release name may be read as, the likeliest first. The title starts at the first token
// that is not a dash. The year is the last one before the first strong tag, never the first token:
// "1917.2019" is the film "1917" from 2019; a year set apart in parentheses or brackets goes before
// the bare ones, which may be the year of a remaster ("Heat (1995) - 2009 Remaster"); a year among
// other words in a parenthesis ends the title where the parenthesis opens. With no year
// there, a year in front of the title counts when parentheses or a dash set it apart ("(1999) The
// Matrix", "1999 - The Matrix"). Other readings follow, from what was a choice: the title with the
// edition or the weak tags that ended it, the first of several years, and a bare year read as the
// end of the title ("Blade Runner 2049").
std::vector<Span> spans(const std::vector<Token>& tokens) {
    std::size_t from = 0;

    while (from < tokens.size() && tokens[from].sense == Sense::dash) ++from;

    if (from == tokens.size()) return {};

    const std::size_t limit = limit_of(tokens, from + 1);

    std::optional<std::size_t> first;
    std::optional<std::size_t> last;
    std::optional<std::size_t> enclosed;

    for (std::size_t at = from + 1; at < limit; ++at)
        if (tokens[at].sense == Sense::year) {
            if (!first) first = at;

            last = at;

            if (tokens[at].enclosed) enclosed = at;
        }

    if (enclosed) last = enclosed;

    std::vector<Span> made;

    if (last) {
        const Token& year = tokens[*last];

        // A year among other words in a parenthesis describes the work there ("Zadzwoń do Saula
        // (Better Call Saul, 2015, serial)"): the title ends where the parenthesis opens, and the
        // words before the year in it are another title of the work.
        if (year.group != 0) {
            std::size_t opened = *last;

            while (opened > from && tokens[opened - 1].group == year.group) --opened;

            if (opened > from && opened < *last) {
                made.push_back({from, opened, year.year});
                made.push_back({opened, *last, year.year});

                return made;
            }
        }

        const std::size_t end = edition_before(tokens, from, *last);

        made.push_back({from, end, year.year});

        if (end != *last) made.push_back({from, *last, year.year});

        if (*first != *last) made.push_back({from, edition_before(tokens, from, *first), tokens[*first].year});

        const bool ending = *last + 1 == tokens.size() || tokens[*last + 1].sense != Sense::word;

        if (end == *last && year.plain && !year.enclosed && ending) made.push_back({from, *last + 1, std::nullopt});

        return made;
    }

    const Token& head = tokens[from];

    if (head.sense == Sense::year && (head.enclosed || (from + 1 < tokens.size() && tokens[from + 1].sense == Sense::dash))) {
        std::size_t start = from + 1;

        while (start < tokens.size() && tokens[start].sense == Sense::dash) ++start;

        if (start < limit) made.push_back({start, tail_of(tokens, start + 1, limit), head.year});

        if (head.enclosed) return made;
    }

    const std::size_t end = tail_of(tokens, from + 1, limit);

    made.push_back({from, end, std::nullopt});

    if (end != limit) made.push_back({from, limit, std::nullopt});

    return made;
}

// The tokens in [from, to) as the words of a title, with spaces between them.
std::string spoken(const std::vector<Token>& tokens, std::size_t from, std::size_t to) {
    std::string made;

    for (std::size_t at = from; at < to; ++at) {
        if (!made.empty()) made += ' ';

        made += tokens[at].text;
    }

    return made;
}

// Articles that catalogues write after the title, behind a comma ("Matrix, The").
constexpr auto articles = std::to_array<std::string_view>(
    {"the", "a", "an", "der", "die", "das", "le", "la", "les", "el", "los", "las", "il", "lo", "gli", "het"});

// A title as a reading gives it: without the dashes, commas and blanks at its ends, nor a
// parenthesis or a square bracket left open or closed by a cut ("(Better Call Saul,", "720p]"), and
// with an article that a catalogue put behind a comma put back in front: "Matrix, The" is "The
// Matrix".
std::string tidied(std::string_view title) {
    const auto loose = [](char sign) { return blank(sign) || sign == '-' || sign == ',' || sign == ':'; };

    for (bool cut = true; cut;) {
        cut = false;

        while (!title.empty() && loose(title.front())) title.remove_prefix(1);
        while (!title.empty() && loose(title.back())) title.remove_suffix(1);

        if (!title.empty() && title.front() == '(' && title.find(')') == std::string_view::npos) {
            title.remove_prefix(1);
            cut = true;
        }

        if (!title.empty() && title.back() == ')' && title.find('(') == std::string_view::npos) {
            title.remove_suffix(1);
            cut = true;
        }

        if (!title.empty() && title.front() == '[' && title.find(']') == std::string_view::npos) {
            title.remove_prefix(1);
            cut = true;
        }

        if (!title.empty() && title.back() == ']' && title.find('[') == std::string_view::npos) {
            title.remove_suffix(1);
            cut = true;
        }
    }

    const std::size_t comma = title.rfind(", ");

    if (comma == std::string_view::npos) return std::string{title};

    const std::string_view article = title.substr(comma + 2);

    if (std::find(articles.begin(), articles.end(), lowered(std::string{article})) == articles.end()) return std::string{title};

    return std::string{article} + " " + std::string{title.substr(0, comma)};
}

// The titles a title names: both sides of an "aka" ("Ringu aka The Ring"), or the title alone.
std::vector<std::string> akas(const std::string& title) {
    const std::string low = lowered(title);
    const std::size_t at = low.find(" aka ");

    if (at == std::string::npos) return {title};

    std::vector<std::string> made;

    for (const std::string& one : {tidied(std::string_view{title}.substr(0, at)), tidied(std::string_view{title}.substr(at + 5))})
        if (!one.empty()) made.push_back(one);

    return made;
}

// Adds a reading to the list: its title tidied (`tidied`) and split at an "aka" (`akas`), each
// title once, an empty one never.
void added(std::vector<Named>& readings, std::string_view title, const Years& years) {
    for (std::string& one : akas(tidied(title))) {
        if (one.empty()) continue;

        Named made{std::move(one), years};

        if (std::find_if(readings.begin(), readings.end(),
                         [&made](const Named& each) { return each.title == made.title && each.years == made.years; }) ==
            readings.end())
            readings.push_back(std::move(made));
    }
}

// --- Names without content -----------------------------------------------------------------

// Whether the name is one a ripping tool makes up when the disc gave it none: MakeMKV's "title_t00"
// (and the older "title00"), a Blu-ray playlist's "B1_t00", a DVD's title set "VTS_01_1", a
// stream's number "00001". A number that may be a year is a title ("1984").
bool ripped(std::string_view name) {
    const std::string low = lowered(std::string{name});
    std::string_view rest = low;

    if (digits(rest, 1, rest.size()) && !yearlike(rest)) return true;

    if (rest.starts_with("title")) {
        rest.remove_prefix(5);

        if (rest.starts_with('_')) rest.remove_prefix(1);

        if (rest.starts_with('t')) rest.remove_prefix(1);

        return digits(rest, 2, 3);
    }

    if (rest.starts_with("vts_")) {
        rest.remove_prefix(4);

        const std::size_t cut = rest.find('_');

        return cut != std::string_view::npos && digits(rest.substr(0, cut), 2, 2) && digits(rest.substr(cut + 1), 1, 2);
    }

    const std::size_t cut = rest.find("_t");

    return cut != std::string_view::npos && cut >= 2 && std::isalpha(static_cast<unsigned char>(rest.front())) != 0 &&
           digits(rest.substr(1, cut - 1), 1, 2) && digits(rest.substr(cut + 2), 2, 3);
}

// The text without the leading blanks, dashes, dots and underscores that separate it from what
// came before.
std::string after(std::string_view given) {
    while (!given.empty() && (blank(given.front()) || given.front() == '-' || given.front() == '.' || given.front() == '_'))
        given.remove_prefix(1);

    return trimmed(given);
}

}

// The release tag a word of a name is (1080p, BluRay, DDP5.1, x264-GRP), or nothing. A tag with
// a release group after a dash is known by the part before the dash, unless the whole is a tag of
// its own (WEB-DL, Film-edited).
std::optional<Tag> tag_of(std::string_view token) {
    const std::string low = lowered(std::string{token});

    if (const std::optional<Tag> whole = known(low)) return whole;

    for (std::size_t dash = low.rfind('-'); dash != std::string::npos && dash > 0; dash = low.rfind('-', dash - 1))
        if (const std::optional<Tag> head = known(std::string_view{low}.substr(0, dash))) return head;

    return std::nullopt;
}

// The text without its brackets and what they hold (`brackets`): identifiers, groups and tags. A
// year in brackets is the work's year and stays as a plain word.
std::string unbracketed(std::string_view given) { return opened(given, Kept::plain); }

// Parses "Title (1995)", "Title (2001-2004)" and "Title (2001-)": the year comes from the last
// parenthesis, the rest is the title. A parenthesis without a year stays in the title.
Named titled(std::string_view given) {
    const std::string bare = unbracketed(given);

    const std::size_t open = bare.rfind('(');
    const std::size_t shut = bare.find(')', open == std::string::npos ? 0 : open);

    if (open == std::string::npos || shut == std::string::npos || trimmed(std::string_view{bare}.substr(shut + 1)) != "")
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

// The readings of a work's name, the likeliest first, or none when it gives no title. A tidy name
// ("Heat (1995)") has the one its writer meant. A release name has the readings of its spans
// (`spans`), which the sources decide between.
std::vector<Named> readings(std::string_view name) {
    std::vector<Named> made;

    if (const Named tidy = titled(unsited(name)); tidy.years.from) {
        added(made, tidy.title, tidy.years);

        return made;
    }

    const std::vector<Token> tokens = tokenized(name);

    for (const Span& one : spans(tokens)) added(made, spoken(tokens, one.from, one.to), Years{one.year, std::nullopt});

    return made;
}

// The likeliest reading of a work's name (`readings`), or an empty title when it gives none.
Named reading(std::string_view name) {
    std::vector<Named> all = readings(name);

    return all.empty() ? Named{} : std::move(all.front());
}

// Whether a name carries no title of a work: a ripping tool's name (`ripped`), or tokens that are
// all strong tags, dashes and numbers that are no year ("1080p", "[GRP] 1080p x264", "01"). A
// weak tag may be a title ("Web"), and a year as well ("1984"). For such a name the title comes
// from the video's own tags, when it has any.
bool contentless(std::string_view name) {
    const std::string bare = trimmed(name);

    if (ripped(bare)) return true;

    const std::vector<Token> tokens = tokenized(bare);

    return std::all_of(tokens.begin(), tokens.end(), [](const Token& one) {
        return strong(one) || one.sense == Sense::dash || (one.sense == Sense::word && digits(one.text, 1, one.text.size()));
    });
}

// Whether a title is only the tags of a release: every word a tag or a dash, and at least one
// strong tag ("720p", "1080p WEB", "x264 - DTS"), a bracket left by a cut aside (`tidied`:
// "720p]"). Such a "title" is what is left of a release name whose tags a cut has torn from their
// brackets, and it names nothing. A weak tag alone may be a title ("Web", "Extended"), and so may a
// number ("100"), so neither makes a title tags only.
bool release_only(std::string_view title) {
    const std::vector<Token> tokens = tokenized(tidied(title));

    return std::any_of(tokens.begin(), tokens.end(), [](const Token& one) { return strong(one); }) &&
           std::all_of(tokens.begin(), tokens.end(), [](const Token& one) { return one.sense == Sense::tag || one.sense == Sense::dash; });
}

// Whether a version's label says what the version is: every token a tag, a year, a dash, a word of
// a version (`version_words`) or a small word between them (`version_joints`), and at least one tag
// or word of a version: "1080p", "Director's Cut", "Wersja reżyserska", "2009 Remaster". A label
// that names nothing ("Bajeczki24, oglądaj za darmo", "copy", "2") is what a site or a copy left in
// the name.
bool descriptive(std::string_view label) {
    static const std::set<std::string> words = [] {
        std::set<std::string> made;

        for (const std::string_view one : version_words) made.insert(unicode::caseless(one));

        return made;
    }();
    static const std::set<std::string> joints = [] {
        std::set<std::string> made;

        for (const std::string_view one : version_joints) made.insert(unicode::caseless(one));

        return made;
    }();

    bool said = false;

    for (const Token& one : tokenized(tidied(label))) {
        if (one.sense == Sense::dash || one.sense == Sense::year) continue;

        if (one.sense == Sense::tag) {
            said = true;

            continue;
        }

        std::string_view core = one.text;

        while (!core.empty() && (core.front() == '(' || core.front() == '[')) core.remove_prefix(1);
        while (!core.empty() && (core.back() == ')' || core.back() == ']' || core.back() == ',' || core.back() == ';')) core.remove_suffix(1);

        const std::string low = unicode::caseless(core);

        if (words.contains(low)) said = true;
        else if (!joints.contains(low)) return false;
    }

    return said;
}

namespace {

// An episode's title as it is left after a reading (`untailed`, `spaced_title`), or none when it is
// only the tags of a release (`release_only`).
std::string unreleased(std::string made) {
    if (release_only(made)) made.clear();

    return made;
}

// An episode's title without the parentheses at its end that hold only the tags of a release:
// "Chrzciny (1080p)" is "Chrzciny", as "Chrzciny [1080p]" is (`unbracketed`), while a parenthesis
// with words ("Samotny Dom (część I)") or a year stays, since it may belong to the title.
std::string untagged(std::string_view given) {
    std::string made = trimmed(given);

    while (!made.empty() && made.back() == ')') {
        const std::size_t open = made.rfind('(');

        if (open == std::string::npos || !release_only(std::string_view{made}.substr(open + 1, made.size() - open - 2))) break;

        made = trimmed(std::string_view{made}.substr(0, open));
    }

    return made;
}

}

// The episode title from what follows the code. A scene-style name (no spaces, with dots or
// underscores) gets spaces and loses its release tail ("Pilot.720p.HDTV" becomes "Pilot"), as a
// title without a year loses it (`tail_of`); a tidy name keeps its words, because "Into the Web" is
// a title, not a tail, and loses only its brackets with marks and tags (`unbracketed`) and the
// parentheses at its end with tags alone (`untagged`): "Dama w woalce [720p]" and "Chrzciny
// (1080p)" lose them. What is left of either is no title when it is only the tags of a release
// ("720p]" of a torn "[720p]", `release_only`). A sequence of names (`sequenced`) takes the title
// after its number the same way.
std::string untailed(std::string_view given) {
    std::string made = after(given);

    if (made.find(' ') != std::string::npos) return unreleased(tidied(untagged(unbracketed(made))));

    const std::vector<Token> tokens = tokenized(made);

    return unreleased(tidied(spoken(tokens, 0, tail_of(tokens, 0, limit_of(tokens, 0)))));
}

// The episode title of a name in the spaced form, "Show S01E03 - Title", from what follows
// its " - ": the words as they stand, dots included ("I.F.T", "...And the Bag's in the River"),
// since the separators of such a name are spaces; only the brackets with marks and tags go (with
// the parentheses of tags at its end, `untagged`), and the loose signs at its ends, as in a tidy
// name (`untailed`), and a title that is only the tags of a release (`release_only`) is none. This
// is how a name twa wrote reads back as it was written, and how a name it once made of a release's
// tags ("Show S01E04 - 720p]") reads as having no title, so that tidying names it anew.
std::string spaced_title(std::string_view given) { return unreleased(tidied(untagged(unbracketed(trimmed(given))))); }

}
