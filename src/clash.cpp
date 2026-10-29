#include "twa/clash.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
#include <fstream>
#include <system_error>
#include <cstddef>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "clocks.hpp"
#include "names.hpp"
#include "probes.hpp"
#include "text.hpp"
#include "titles.hpp"
#include "unicode.hpp"
#include "unwanted.hpp"

// A clash: a file is to go where another one already stands. Before the person decides, the two are
// weighed (`judged`): which is better and why, by the measures of their kind. A video is weighed by
// its picture (rung of resolution, HDR, depth), its bitrate (only against the same codec at the
// same rung), its sound (lossless, channels) and its languages; a sound file by losslessness,
// depth, sampling, bitrate (the same codec only), channels and cover. Running times that differ
// (more than a minute for a video, three seconds for a sound) mean other material, a cut or a
// recording of its own, and so do the title or the artist of a sound when they differ: no quality
// is judged then. Other files have only facts, newer and larger.
//
// When both stay, the new one needs a name: beside its old one "(2)", as Windows Explorer makes it,
// and in a library a version label (`version_label`): an edition when the name says one, otherwise
// the rung of its picture, otherwise the release tag of its name, otherwise "2". A name the person
// types is checked as it is typed (`flaws`).
namespace twa::shelf {

namespace {

namespace meta = talcite::meta;

// The rungs of resolution from the highest, with the equivalent width a picture needs to stand on
// one: the larger of the width and the height at 16:9, so that a letterboxed 1920×800 and a 4:3
// 1440×1080 are both 1080p.
constexpr std::array<std::pair<std::string_view, std::uint32_t>, 4> rungs{
    {{"2160p", 3200}, {"1440p", 2300}, {"1080p", 1800}, {"720p", 1200}}};

// A bitrate counts only when it is this much higher: encoders of the same codec differ by a few
// percent for the same quality.
constexpr double paced = 1.15;

// The gap in running time from which two files are other material, not two copies.
constexpr std::chrono::seconds apart_video{60};
constexpr std::chrono::seconds apart_audio{3};

// Editions as the words of a name give them (lower case, separators as spaces, without
// apostrophes), and as a label spells them.
constexpr std::array<std::pair<std::string_view, std::string_view>, 15> editions{{
    {"directors cut", "Director's Cut"},
    {"director cut", "Director's Cut"},
    {"final cut", "Final Cut"},
    {"extended cut", "Extended"},
    {"extended edition", "Extended"},
    {"extended", "Extended"},
    {"theatrical cut", "Theatrical"},
    {"theatrical", "Theatrical"},
    {"special edition", "Special Edition"},
    {"ultimate cut", "Ultimate"},
    {"ultimate edition", "Ultimate"},
    {"unrated", "Unrated"},
    {"uncut", "Uncut"},
    {"remastered", "Remastered"},
    {"imax", "IMAX"},
}};

// The position of a rung on the ladder, the highest first; the last place is below every rung.
[[nodiscard]] std::size_t step_of(const std::string& one) {
    for (std::size_t at = 0; at < rungs.size(); ++at)
        if (rungs[at].first == one) return at;

    return one == "576p" ? rungs.size() : rungs.size() + 1;
}

// Which side has the larger value, when both have one; equal values are nobody's lead.
template <typename Value>
[[nodiscard]] Side larger_of(const std::optional<Value>& incoming, const std::optional<Value>& present) {
    if (!incoming || !present || *incoming == *present) return Side::neither;

    return *incoming > *present ? Side::incoming : Side::present;
}

// Which side wins by a flag that only one of them has.
[[nodiscard]] Side only(bool incoming, bool present) {
    if (incoming == present) return Side::neither;

    return incoming ? Side::incoming : Side::present;
}

// Which side holds a set that holds all of the other one and more; two sets that differ both ways
// are nobody's lead.
[[nodiscard]] Side wider(const std::vector<std::string>& incoming, const std::vector<std::string>& present) {
    const std::set<std::string> mine(incoming.begin(), incoming.end());
    const std::set<std::string> theirs(present.begin(), present.end());

    if (mine == theirs) return Side::neither;

    if (std::includes(mine.begin(), mine.end(), theirs.begin(), theirs.end())) return Side::incoming;

    if (std::includes(theirs.begin(), theirs.end(), mine.begin(), mine.end())) return Side::present;

    return Side::neither;
}


// The languages by their two letters (ISO 639-1) and by the three of 639-2/B, which Matroska and
// MP4 write: "pl" and "pol" are one language to a comparison.
constexpr std::array<std::pair<std::string_view, std::string_view>, 67> two_letters{{
    {"af", "afr"}, {"ar", "ara"}, {"az", "aze"}, {"be", "bel"}, {"bg", "bul"}, {"bn", "ben"}, {"bo", "tib"}, {"bs", "bos"},
    {"ca", "cat"}, {"cs", "cze"}, {"cy", "wel"}, {"da", "dan"}, {"de", "ger"}, {"el", "gre"}, {"en", "eng"}, {"eo", "epo"},
    {"es", "spa"}, {"et", "est"}, {"eu", "baq"}, {"fa", "per"}, {"fi", "fin"}, {"fr", "fre"}, {"ga", "gle"}, {"gl", "glg"},
    {"he", "heb"}, {"hi", "hin"}, {"hr", "hrv"}, {"hu", "hun"}, {"hy", "arm"}, {"id", "ind"}, {"is", "ice"}, {"it", "ita"},
    {"ja", "jpn"}, {"ka", "geo"}, {"kk", "kaz"}, {"ko", "kor"}, {"la", "lat"}, {"lb", "ltz"}, {"lt", "lit"}, {"lv", "lav"},
    {"mk", "mac"}, {"ms", "may"}, {"mt", "mlt"}, {"my", "bur"}, {"nb", "nob"}, {"nl", "dut"}, {"nn", "nno"}, {"no", "nor"},
    {"pl", "pol"}, {"pt", "por"}, {"ro", "rum"}, {"ru", "rus"}, {"sk", "slo"}, {"sl", "slv"}, {"sq", "alb"}, {"sr", "srp"},
    {"sv", "swe"}, {"sw", "swa"}, {"ta", "tam"}, {"te", "tel"}, {"th", "tha"}, {"tl", "tgl"}, {"tr", "tur"}, {"uk", "ukr"},
    {"ur", "urd"}, {"vi", "vie"}, {"zh", "chi"},
}};

// The terminological codes of 639-2/T, which some writers use, by the bibliographic ones.
constexpr std::array<std::pair<std::string_view, std::string_view>, 19> terminological{{
    {"bod", "tib"}, {"ces", "cze"}, {"cym", "wel"}, {"deu", "ger"}, {"ell", "gre"}, {"eus", "baq"}, {"fas", "per"},
    {"fra", "fre"}, {"hye", "arm"}, {"isl", "ice"}, {"kat", "geo"}, {"mkd", "mac"}, {"msa", "may"}, {"mya", "bur"},
    {"nld", "dut"}, {"ron", "rum"}, {"slk", "slo"}, {"sqi", "alb"}, {"zho", "chi"},
}};

// The code of a language when it is one of the tables, by any of its spellings; empty otherwise.
[[nodiscard]] std::string known_tongue(const std::string& code) {
    for (const auto& [two, three] : two_letters)
        if (code == two || code == three) return std::string{three};

    for (const auto& [term, three] : terminological)
        if (code == term) return std::string{three};

    return {};
}

// The languages of the voices, each once, without the unknown.
[[nodiscard]] std::vector<std::string> tongues(const Look& one) {
    std::vector<std::string> made;

    for (const meta::Stream* voice : voices_of(one))
        if (std::string language = tongue(voice->language); !language.empty()) made.push_back(std::move(language));

    return made;
}

// The first voice, or none.
[[nodiscard]] const meta::Stream* first_voice(const Look& one) {
    const std::vector<const meta::Stream*> all = voices_of(one);

    return all.empty() ? nullptr : all.front();
}

// A field of a sound file's tags by any of its spellings (ID3, Vorbis, MP4), as text; empty when it
// is not there.
[[nodiscard]] std::string field_of(const Look& one, std::span<const std::string_view> keys) {
    if (!one.told) return {};

    for (const meta::Field& field : one.told->fields)
        if (std::find(keys.begin(), keys.end(), field.key) != keys.end())
            if (const auto* said = std::get_if<std::string>(&field.value)) return trimmed(*said);

    return {};
}

// The spellings of the title and of the artist in ID3, Vorbis comments and MP4.
constexpr std::array<std::string_view, 4> titles{"TIT2", "TITLE", "\xC2\xA9nam", "title"};
constexpr std::array<std::string_view, 4> artists{"TPE1", "ARTIST", "\xC2\xA9" "ART", "artist"};

// Whether the title or the artist of two sound files differ, when both have it: another recording,
// not another copy.
[[nodiscard]] bool retagged(const Look& incoming, const Look& present) {
    for (const auto& [mine, theirs] : {std::pair{title_of(incoming), title_of(present)}, std::pair{artist_of(incoming), artist_of(present)}})
        if (!mine.empty() && !theirs.empty() && unicode::caseless(mine) != unicode::caseless(theirs)) return true;

    return false;
}

// Whether the sound file has a front cover, or any picture at all when none says it is the front.
[[nodiscard]] bool covered(const Look& one) { return one.told && !one.told->pictures.empty(); }

// The words of a name, for finding an edition: lower case, dots, underscores and hyphens as spaces,
// apostrophes dropped, with a space at both ends so that a phrase is found as whole words.
[[nodiscard]] std::string worded(const std::filesystem::path& name) {
    std::string made = " ";

    for (const char sign : lowered(talcite::fs::to_string(name.stem()))) {
        if (sign == '\'') continue;

        made += sign == '.' || sign == '_' || sign == '-' || sign == '(' || sign == ')' || sign == '[' || sign == ']' ? ' ' : sign;
    }

    return made + " ";
}

// The resolution a name gives (1080p, 2160p, 4K), otherwise its first release tag that never
// stands in a title (BluRay, WEB-DL, x264…), or nothing: "Web" in "The Web (2013)" is no label.
[[nodiscard]] std::optional<std::string> tag_in(const std::filesystem::path& name) {
    std::string stem = talcite::fs::to_string(name.stem());

    for (char& sign : stem)
        if (sign == '.' || sign == '_') sign = ' ';

    const std::vector<std::string> tokens = split(stem, ' ');

    for (const std::string& token : tokens)
        if (const std::optional<Tag> tag = tag_of(token); tag && tag->role == Role::resolution) return token;

    for (const std::string& token : tokens)
        if (const std::optional<Tag> tag = tag_of(token); tag && !tag->weak) return token.substr(0, token.find('-'));

    return std::nullopt;
}

// The weighing of two videos: the grounds in their order of weight.
constexpr std::array<Ground, 8> seen_grounds{Ground::resolution, Ground::light,    Ground::depth, Ground::pace,
                                             Ground::lossless,   Ground::channels, Ground::voices, Ground::subtitles};

// The weighing of two sound files.
constexpr std::array<Ground, 6> heard_grounds{Ground::lossless, Ground::depth, Ground::sampling, Ground::pace, Ground::channels, Ground::cover};

// The extension of a name as written, with its dot: from the last dot on, unless that dot begins
// the name, as `path` counts it. Taken from the text, because on Windows `path` reads a colon in a
// typed name as the start of a stream name, and the name would lose its extension.
std::string_view ending_of(std::string_view name) {
    const std::size_t dot = name.rfind('.');

    return dot == std::string_view::npos || dot == 0 ? std::string_view{} : name.substr(dot);
}

}

// What the file is to the weighing: a video when it has a picture, a sound when it has only voices,
// otherwise any other file.
Medium medium_of(const Look& one) {
    if (picture_of(one) != nullptr) return Medium::video;

    if (!voices_of(one).empty()) return Medium::audio;

    return Medium::other;
}

// The running time the file says.
std::optional<std::chrono::milliseconds> lasting(const Look& one) {
    if (!one.told || !one.told->properties.duration || one.told->properties.duration->count() <= 0) return std::nullopt;

    return one.told->properties.duration;
}

// The bits a second of the whole file: what a sound file says of its stream, otherwise the size
// over the running time.
std::optional<std::uint64_t> pace_of(const Look& one) {
    if (medium_of(one) == Medium::audio && one.told->properties.bitrate) return *one.told->properties.bitrate;

    const std::optional<std::chrono::milliseconds> time = lasting(one);

    if (!time) return std::nullopt;

    return static_cast<std::uint64_t>(one.size) * 8 * 1000 / static_cast<std::uint64_t>(time->count());
}

// The main picture: the largest video stream, or none.
const meta::Stream* picture_of(const Look& one) {
    if (!one.told) return nullptr;

    const meta::Stream* made = nullptr;

    for (const meta::Stream& each : one.told->streams) {
        if (each.kind != meta::Stream::Kind::video) continue;

        const auto area = [](const meta::Stream& of) { return static_cast<std::uint64_t>(of.width.value_or(0)) * of.height.value_or(0); };

        if (made == nullptr || area(each) > area(*made)) made = &each;
    }

    return made;
}

// The sound streams, in the order of the file.
std::vector<const meta::Stream*> voices_of(const Look& one) {
    std::vector<const meta::Stream*> made;

    if (one.told)
        for (const meta::Stream& each : one.told->streams)
            if (each.kind == meta::Stream::Kind::audio) made.push_back(&each);

    return made;
}

// The languages of the subtitles, in the file and in the files beside it, each once, without the
// unknown.
std::vector<std::string> subtitles_of(const Look& one) {
    std::vector<std::string> made;

    const auto add = [&made](const std::string& said) {
        const std::string language = tongue(said);

        if (!language.empty() && std::find(made.begin(), made.end(), language) == made.end()) made.push_back(language);
    };

    if (one.told)
        for (const meta::Stream& each : one.told->streams)
            if (each.kind == meta::Stream::Kind::subtitle) add(each.language);

    for (const std::string& each : one.beside) add(each);

    return made;
}

// Whether the codec keeps every sample as it was.
bool lossless(std::string_view codec) {
    static constexpr std::array<std::string_view, 7> kept{"pcm", "flac", "alac", "wavpack", "truehd", "ape", "mlp"};

    return std::find(kept.begin(), kept.end(), codec) != kept.end();
}

// The rung of a picture's resolution ("2160p", "1080p", "576p"…), or nothing without its size.
std::optional<std::string> rung(const meta::Stream& picture) {
    if (!picture.width || !picture.height) return std::nullopt;

    const std::uint32_t wide = std::max(*picture.width, *picture.height * 16 / 9);

    for (const auto& [name, least] : rungs)
        if (wide >= least) return std::string{name};

    return std::string{*picture.height > 480 ? "576p" : "480p"};
}

// Which side leads by one ground. Each ground needs its measure on both sides; a bitrate counts
// only between the same codec (and, for pictures, the same rung), and only when clearly higher.
Side ahead(Ground ground, const Look& incoming, const Look& present) {
    const meta::Stream* mine = picture_of(incoming);
    const meta::Stream* theirs = picture_of(present);
    const meta::Stream* heard = first_voice(incoming);
    const meta::Stream* other = first_voice(present);
    const bool pictured = mine != nullptr && theirs != nullptr;

    switch (ground) {
        case Ground::resolution: {
            if (!pictured) return Side::neither;

            const std::optional<std::string> one = rung(*mine);
            const std::optional<std::string> two = rung(*theirs);

            if (!one || !two || *one == *two) return Side::neither;

            return step_of(*one) < step_of(*two) ? Side::incoming : Side::present;
        }
        case Ground::light: {
            if (!pictured) return Side::neither;

            const auto bright = [](const meta::Stream& of) { return of.transfer && *of.transfer != meta::Transfer::standard; };

            return only(bright(*mine), bright(*theirs));
        }
        case Ground::depth:
            if (pictured) return larger_of(mine->depth, theirs->depth);

            if (heard == nullptr || other == nullptr || !lossless(heard->codec) || !lossless(other->codec)) return Side::neither;

            return larger_of(heard->depth, other->depth);
        case Ground::pace: {
            if (pictured && (mine->codec != theirs->codec || rung(*mine) != rung(*theirs))) return Side::neither;

            if (!pictured && (heard == nullptr || other == nullptr || heard->codec != other->codec || lossless(heard->codec)))
                return Side::neither;

            const std::optional<std::uint64_t> one = pace_of(incoming);
            const std::optional<std::uint64_t> two = pace_of(present);

            if (!one || !two) return Side::neither;

            if (static_cast<double>(*one) > static_cast<double>(*two) * paced) return Side::incoming;

            if (static_cast<double>(*two) > static_cast<double>(*one) * paced) return Side::present;

            return Side::neither;
        }
        case Ground::lossless: {
            const auto kept = [](const Look& of) {
                const std::vector<const meta::Stream*> all = voices_of(of);

                return std::any_of(all.begin(), all.end(), [](const meta::Stream* each) { return lossless(each->codec); });
            };

            if (voices_of(incoming).empty() || voices_of(present).empty()) return Side::neither;

            return only(kept(incoming), kept(present));
        }
        case Ground::sampling:
            if (heard == nullptr || other == nullptr || !lossless(heard->codec) || !lossless(other->codec)) return Side::neither;

            return larger_of(heard->rate, other->rate);
        case Ground::channels: {
            const auto most = [](const Look& of) {
                std::optional<std::uint16_t> made;

                for (const meta::Stream* each : voices_of(of))
                    if (each->channels && (!made || *each->channels > *made)) made = each->channels;

                return made;
            };

            return larger_of(most(incoming), most(present));
        }
        case Ground::voices: return wider(tongues(incoming), tongues(present));
        case Ground::subtitles: return wider(subtitles_of(incoming), subtitles_of(present));
        case Ground::cover:
            if (heard == nullptr || other == nullptr) return Side::neither;

            return only(covered(incoming), covered(present));
        case Ground::newer:
            return larger_of(std::optional{incoming.changed.time_since_epoch().count()}, std::optional{present.changed.time_since_epoch().count()});
        case Ground::larger: return larger_of(std::optional{incoming.size}, std::optional{present.size});
    }

    return Side::neither;
}

// Weighs the incoming file against the present one. The same bytes (`same`, when it is known) are
// one file twice. Two videos or two sound files of other material (another running time, for sound
// also another title or artist) are apart; otherwise the first ground on which one leads decides,
// and the verdict keeps every ground it leads on and every ground the other one leads on. No lead
// is equal quality. Files of other kinds, or of two kinds, have only facts.
Weighing judged(const Look& incoming, const Look& present, std::optional<bool> same) {
    Weighing made;

    if (same == true) {
        made.way = Weighing::Way::identical;

        return made;
    }

    const Medium kind = medium_of(incoming);

    if (kind == Medium::other || kind != medium_of(present)) return made;

    const std::optional<std::chrono::milliseconds> one = lasting(incoming);
    const std::optional<std::chrono::milliseconds> two = lasting(present);

    if (one && two) {
        const auto gap = std::chrono::duration_cast<std::chrono::seconds>(*one > *two ? *one - *two : *two - *one);

        if (gap > (kind == Medium::video ? apart_video : apart_audio)) {
            made.way = Weighing::Way::apart;
            made.gap = gap;

            return made;
        }
    }

    if (kind == Medium::audio && retagged(incoming, present)) {
        made.way = Weighing::Way::apart;
        made.retagged = true;

        return made;
    }

    const std::span<const Ground> order = kind == Medium::video ? std::span<const Ground>{seen_grounds} : std::span<const Ground>{heard_grounds};

    for (const Ground ground : order) {
        const Side side = ahead(ground, incoming, present);

        if (side == Side::neither) continue;

        if (made.side == Side::neither) made.side = side;

        (side == made.side ? made.grounds : made.against).push_back(ground);
    }

    made.way = made.side == Side::neither ? Weighing::Way::equal : Weighing::Way::better;

    return made;
}

// The name a file gets beside another of its name, as Windows Explorer gives it: " (2)" before the
// extension, or the next number while that is taken too. Letter case does not tell names apart,
// since Windows and most NAS shares do not.
std::string numbered_aside(std::string_view name, std::span<const std::string> taken) {
    const std::filesystem::path given = talcite::fs::from_string(std::string{name});
    const std::string stem = talcite::fs::to_string(given.stem());
    const std::string ending = talcite::fs::to_string(given.extension());

    std::set<std::string> busy;

    for (const std::string& each : taken) busy.insert(unicode::caseless(each));

    for (int count = 2;; ++count) {
        std::string made = stem + " (" + std::to_string(count) + ")" + ending;

        if (!busy.contains(unicode::caseless(made))) return made;
    }
}

// The edition a name says, spelled as a label, or nothing.
std::optional<std::string> edition_of(const std::filesystem::path& name) {
    const std::string words = worded(name);

    for (const auto& [phrase, label] : editions)
        if (words.find(" " + std::string{phrase} + " ") != std::string::npos) return std::string{label};

    return std::nullopt;
}

// The label of the incoming file as another version in a library: the edition its name says, else
// the rung of its picture, else the release tag of its name, else "2". The caller adds a number
// when the name it makes is taken.
std::string version_label(const Look& incoming) {
    if (std::optional<std::string> found = edition_of(incoming.name)) return *found;

    if (const meta::Stream* picture = picture_of(incoming))
        if (std::optional<std::string> found = rung(*picture)) return *found;

    if (std::optional<std::string> found = tag_in(incoming.name)) return *found;

    return "2";
}

// What is wrong with a name typed for one of the two files, the worst first. In any folder: an
// empty name, one some system refuses (`portable`), one taken by another file, another extension.
// In a library, for a film: a name its server takes for an extra (`bonus`) or for a part of the
// film, one that does not start with the folder's name (Jellyfin and Emby then show a film of its
// own); and the present film under another name in Plex, which loses its watch history.
std::vector<Flaw> flaws(std::string_view name, const Naming& how, std::span<const std::string> taken) {
    std::vector<Flaw> made;

    const std::string given = trimmed(name);

    if (given.empty()) return {Flaw::empty};

    if (!portable(name)) made.push_back(Flaw::unportable);

    const std::string looked = unicode::caseless(name);

    if (std::any_of(taken.begin(), taken.end(), [&looked](const std::string& each) { return unicode::caseless(each) == looked; }))
        made.push_back(Flaw::taken);

    const std::string_view ending = ending_of(name);

    if (unicode::caseless(ending) != unicode::caseless(ending_of(how.original))) made.push_back(Flaw::ending);

    if (how.library && how.film) {
        if (bonus(talcite::fs::from_string(std::string{name}))) made.push_back(Flaw::extra);

        const Sliced parts = sliced(std::string{name.substr(0, name.size() - ending.size())}, how.folder);

        if (parts.part) made.push_back(Flaw::part);

        if (!parts.told) made.push_back(Flaw::unprefixed);

        if (how.present && how.layout == Layout::plex && std::string_view{name} != how.original) made.push_back(Flaw::forgetful);
    }

    return made;
}

// Whether the flaw keeps the name from being used; the others are warnings.
bool blocking(Flaw one) {
    switch (one) {
        case Flaw::empty:
        case Flaw::unportable:
        case Flaw::taken:
        case Flaw::extra:
        case Flaw::part: return true;
        case Flaw::ending:
        case Flaw::unprefixed:
        case Flaw::forgetful: return false;
    }

    return true;
}


// A language as two files can compare it: the three letters of ISO 639-2/B for a known one in any
// spelling ("pl", "pol", "pl-PL"), otherwise lower case as written; nothing for an unknown one
// ("und", empty).
std::string tongue(std::string_view said) {
    std::string made = lowered(std::string{said.substr(0, said.find_first_of("-_"))});

    if (made.empty() || made == "und") return {};

    if (std::string known = known_tongue(made); !known.empty()) return known;

    return made;
}

// The languages of the subtitle files beside the file among the names of its folder: those with
// the file's stem, a dot and a known language among the words before the extension
// ("Film.pl.srt", "Film.eng.forced.srt"). A subtitle without a language says nothing here.
std::vector<std::string> beside_of(const std::filesystem::path& file, std::span<const std::filesystem::path> around) {
    const std::string stem = unicode::caseless(talcite::fs::to_string(file.stem())) + ".";

    std::vector<std::string> made;

    for (const std::filesystem::path& one : around) {
        if (media(one) != Media::subtitle) continue;

        const std::string name = unicode::caseless(talcite::fs::to_string(one.stem()));

        if (!name.starts_with(stem)) continue;

        for (const std::string& word : split(name.substr(stem.size()), '.')) {
            if (word.size() < 2 || word.size() > 3) continue;

            if (std::string known = known_tongue(word); !known.empty()) {
                if (std::find(made.begin(), made.end(), known) == made.end()) made.push_back(std::move(known));

                break;
            }
        }
    }

    return made;
}

// The title of a sound file from its tags, or empty.
std::string title_of(const Look& one) { return field_of(one, titles); }

// The artist of a sound file from its tags, or empty.
std::string artist_of(const Look& one) { return field_of(one, artists); }

// Whether two files hold the same bytes, as far as a clash or a plan can afford to read. The sizes
// come first, and different sizes settle it. A file up to `whole` is compared in full; a larger
// one, a film of gigabytes, by `samples` blocks spread evenly from its first byte to its last, the
// first and the last among them. Two encodings of a film are never of one size to the byte, and a
// change of tags inside a container shows at its head, so the samples tell a copy from another
// file, and neither the plan nor the window of a clash reads two films through before it can be
// shown. A file that cannot be read is not the same as anything.
bool same_bytes(const std::filesystem::path& one, const std::filesystem::path& two) {
    constexpr std::uintmax_t whole = 64ULL << 20;
    constexpr std::uintmax_t block = 1ULL << 20;
    constexpr std::uintmax_t samples = 16;

    std::error_code why;

    const std::uintmax_t size = std::filesystem::file_size(one, why);

    if (why || std::filesystem::file_size(two, why) != size || why) return false;

    std::ifstream left{one, std::ios::binary};
    std::ifstream right{two, std::ios::binary};

    if (!left || !right) return false;

    std::vector<char> mine(block);
    std::vector<char> theirs(block);

    // Compares `much` bytes at `at` in both files.
    const auto alike = [&](std::uintmax_t at, std::uintmax_t much) {
        left.seekg(static_cast<std::streamoff>(at));
        right.seekg(static_cast<std::streamoff>(at));

        left.read(mine.data(), static_cast<std::streamsize>(much));
        right.read(theirs.data(), static_cast<std::streamsize>(much));

        return left.gcount() == static_cast<std::streamsize>(much) && right.gcount() == static_cast<std::streamsize>(much) &&
               std::equal(mine.begin(), mine.begin() + static_cast<std::ptrdiff_t>(much), theirs.begin());
    };

    // A cancelled plan stops between blocks; its answer no longer matters.
    if (size <= whole) {
        for (std::uintmax_t at = 0; at < size; at += block)
            if (unwanted() || !alike(at, std::min(block, size - at))) return false;

        return true;
    }

    for (std::uintmax_t at = 0; at < samples; ++at)
        if (unwanted() || !alike((size - block) * at / (samples - 1), block)) return false;

    return true;
}

// One side of a clash as the weighing sees it: the entry's name, size and date, what talcite reads
// in a video or a sound when a reader is bound, and for a video the languages of the subtitles
// beside it among `around`. A file the reader cannot read is weighed by its facts.
talcite::Promise<Look> looked(talcite::fs::Entry one, std::vector<std::filesystem::path> around, codecs::Meta meta) {
    Look made;

    made.name = one.where;
    made.size = one.size;
    made.changed = one.modified;
    made.folder = one.kind == talcite::fs::Kind::folder;

    if (made.folder) co_return made;

    const Media kind = media(one.where);

    if (meta.bound() && (kind == Media::video || kind == Media::audio)) {
        try {
            made.told = co_await meta.described(one.where);
        } catch (const talcite::Cancelled&) {
            throw;
        } catch (const std::exception&) {
        }
    }

    if (kind == Media::video) made.beside = beside_of(one.where, around);

    co_return made;
}

// One side of a clash by its path alone: the entry and the listing of its folder are read first.
// A folder that cannot be listed gives no subtitles beside.
talcite::Promise<Look> looked(std::filesystem::path file, codecs::Meta meta) {
    const talcite::fs::Entry one = co_await talcite::fs::entry(file);

    std::vector<std::filesystem::path> around;

    try {
        for (const talcite::fs::Entry& each : co_await talcite::fs::list(file.parent_path())) around.push_back(each.where);
    } catch (const talcite::Cancelled&) {
        throw;
    } catch (const std::exception&) {
    }

    co_return co_await looked(one, std::move(around), std::move(meta));
}

namespace {

// A file the metadata provider reads on the caller's thread, by offsets, as the provider wants: a
// read past the end gives fewer bytes or none, and a file that cannot be opened is empty.
class Opened final : public talcite::meta::Reader {
public:
    // The file opened for reading, with its size at that moment.
    explicit Opened(const std::filesystem::path& file) : in_(file, std::ios::binary) {
        std::error_code why;

        size_ = std::filesystem::file_size(file, why);

        if (why || !in_) size_ = 0;
    }

    // The size of the file when it was opened.
    [[nodiscard]] std::uintmax_t size() const override { return size_; }

    // Up to `much` bytes from offset `at`, cut at the end of the file.
    [[nodiscard]] talcite::Bytes read(std::uintmax_t at, std::size_t much) override {
        if (at >= size_ || much == 0) return {};

        talcite::Bytes made(static_cast<std::size_t>(std::min<std::uintmax_t>(much, size_ - at)));

        in_.clear();
        in_.seekg(static_cast<std::streamoff>(at));
        in_.read(reinterpret_cast<char*>(made.data()), static_cast<std::streamsize>(made.size()));

        made.resize(static_cast<std::size_t>(std::max<std::streamsize>(in_.gcount(), 0)));

        return made;
    }

private:
    std::ifstream in_;
    std::uintmax_t size_ = 0;
};

}

// One side of a clash read at once, on the caller's thread, for the plan, which already runs on the
// pool and has to know which of the versions of a film that come to one place is the better before
// it shows them (`judged`): the file's size and time, what the metadata provider reads in a video
// or a sound file, and for a video the subtitles beside it. What cannot be read stays unknown.
Look looked_here(const std::filesystem::path& file, const codecs::Meta& meta) {
    Look made;

    std::error_code why;

    made.name = file;
    made.size = std::filesystem::file_size(file, why);

    if (why) made.size = 0;

    if (const std::filesystem::file_time_type written = std::filesystem::last_write_time(file, why); !why) made.changed = clocked(written);

    const Media kind = media(file);

    if (meta.bound() && (kind == Media::video || kind == Media::audio)) {
        Opened from{file};
        talcite::meta::Description told;

        try {
            if (meta.provider().describe(from, told).empty()) made.told = std::move(told);
        } catch (const std::exception&) {
        }
    }

    if (kind == Media::video) {
        std::vector<std::filesystem::path> around;

        for (const std::filesystem::directory_entry& one : std::filesystem::directory_iterator{file.parent_path(), why}) around.push_back(one.path());

        made.beside = beside_of(file, around);
    }

    return made;
}

}
