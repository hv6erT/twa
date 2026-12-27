#include "incoming.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iterator>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/meta.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "bookshelf.hpp"
#include "comics.hpp"
#include "comicshelf.hpp"
#include "booktags.hpp"
#include "evidence.hpp"
#include "item.hpp"

// What comes into a library against what is there already: the facts of a release of a film (its
// picture, its sound, its subtitles, its length), whether two files hold the same bytes, and the
// comparison of two releases from many factors at once, which proposes how to settle.
namespace twa {

namespace {

// The endings that go into a library of books beside those the options keep: recordings with
// chapters, e-books and the descriptions Calibre writes; and the files beside an audiobook that say
// who reads it and what it is about.
constexpr std::array<std::string_view, 6> book_endings{"m4b", "epub", "mobi", "azw3", "pdf", "opf"};
constexpr std::array<std::string_view, 2> book_notes{"reader.txt", "desc.txt"};

// How much the factors weigh in the comparison: a tier of resolution most, then HDR and the
// Polish sound and subtitles, then the rest.
constexpr int tier_weight = 3;
constexpr int hdr_weight = 2;
constexpr int polish_weight = 2;
constexpr int small_weight = 1;

// How much more one bitrate must be than the other to count, in hundredths.
constexpr std::uint64_t bitrate_margin = 125;

// How good the codec `codec` is for its size: AV1, then HEVC, then AVC, then the rest; none for
// one unknown.
std::optional<int> codec_rank(std::string_view codec) {
    if (codec.empty()) return std::nullopt;

    const std::string lowered = tal::text::lowered(codec);
    const auto has = [&lowered](std::string_view part) { return lowered.find(part) != std::string::npos; };

    if (has("av1") || has("av01")) return 3;

    if (has("hevc") || has("265")) return 2;

    if (has("avc") || has("264")) return 1;

    return 0;
}

// Whether `all` holds the language `language`.
bool speaks(const std::vector<std::string>& all, std::string_view language) { return std::find(all.begin(), all.end(), language) != all.end(); }

// Notes the factor `merit` weighing `weight` for the release coming (`difference` above nothing)
// or for the one present (below).
void note_merit(Comparison& made, Merit merit, int difference, int weight) {
    if (difference == 0) return;

    made.score += difference > 0 ? weight : -weight;
    (difference > 0 ? made.better : made.worse).push_back(merit);
}

// Whether `one` is a folder or a link to one.
bool folder_like(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// The parts of the path `relative` under a root, parted by "/".
std::vector<std::string> parts_of(std::string_view relative) {
    std::vector<std::string> made;
    std::size_t from = 0;

    while (from <= relative.size()) {
        const std::size_t slash = relative.find('/', from);
        const std::string_view one = relative.substr(from, slash == std::string_view::npos ? std::string_view::npos : slash - from);

        if (!one.empty()) made.emplace_back(one);

        if (slash == std::string_view::npos) break;

        from = slash + 1;
    }

    return made;
}

// Whether `where` is on `files`.
tal::Task<bool> there(tal::Port<tal::fs::Files> files, tal::Path where) {
    try {
        const std::optional<tal::fs::Entry> found = co_await files->look(where);

        co_return found.has_value();
    } catch (const tal::Trouble&) {
        co_return false;
    }
}

// What lies in `folder` of `files`; nothing for a folder that cannot be listed.
tal::Task<std::vector<tal::fs::Entry>> listed_in(tal::Port<tal::fs::Files> files, tal::Path folder) {
    std::vector<tal::fs::Entry> made;

    try {
        const std::optional<tal::fs::Entry> there = co_await files->look(folder);

        if (there) made = co_await files->list(folder);
    } catch (const tal::Trouble&) {
    }

    co_return made;
}

// The largest film in `folder` of `files`, or none.
tal::Task<std::optional<tal::Path>> largest_in(tal::Port<tal::fs::Files> files, tal::Path folder) {
    const std::vector<tal::fs::Entry> inside = co_await listed_in(files, folder);
    std::optional<tal::fs::Entry> largest;

    for (const tal::fs::Entry& one : inside)
        if (!folder_like(one) && video(one.where.name()) && (!largest || one.size > largest->size)) largest = one;

    co_return largest ? std::optional<tal::Path>{largest->where} : std::nullopt;
}

// The names of the files lying in `folder` itself (`inside`, from a walk or a list), in small
// letters.
std::set<std::string> names_in(const tal::Path& folder, const std::vector<tal::fs::Entry>& inside) {
    std::set<std::string> made;

    for (const tal::fs::Entry& one : inside)
        if (!folder_like(one) && one.where.parent().same(folder)) made.insert(tal::text::lowered(std::string{one.where.name()}));

    return made;
}

// The subtitles that go with the film `video` (its own, by its name) on `files`.
tal::Task<std::vector<tal::Path>> subtitles_of(tal::Port<tal::fs::Files> files, tal::Path video_file) {
    const std::vector<tal::fs::Entry> beside = co_await listed_in(files, video_file.parent());
    std::vector<tal::Path> made;

    for (const Companion& one : companions(video_file, beside, false))
        if (one.belonging == Belonging::subtitles) made.push_back(one.where);

    co_return made;
}

// The name `name` of a file that goes with a film named `old_stem`, for the film named `new_stem`
// ("Heat.1995.pl.srt" for "Heat (1995)": "Heat (1995).pl.srt"); as it is when it is not of that
// name.
std::string renamed_with(std::string_view name, std::string_view old_stem, std::string_view new_stem) {
    if (name.size() <= old_stem.size() || name.substr(0, old_stem.size()) != old_stem) return std::string{name};

    const char after = name[old_stem.size()];

    if (after != '.' && after != '-' && after != ' ') return std::string{name};

    return std::string{new_stem} + std::string{name.substr(old_stem.size())};
}

// Notes `what` of the library at `root` as put aside into its trash, before the rest, once, under a
// name of its own there (`free_aside`).
tal::Task<void> put_aside_step(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path what, tal::Port<tal::Clock> clock, std::vector<Operation::Trace>& before, std::set<std::string>& noted) {
    if (!noted.insert("aside of " + what.text()).second) co_return;

    co_await note_folders_made(files, root, library_trash(root), before, noted);
    before.push_back(Operation::Trace{Operation::Deed::moved, what, free_aside(root, what.name(), clock, noted), {}, {}, {}});
}

// Notes the film `present` of the library at `root` put aside with the files of its name.
tal::Task<void> note_film_aside(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path present, tal::Port<tal::Clock> clock, std::vector<Operation::Trace>& before, std::set<std::string>& noted) {
    const std::vector<tal::fs::Entry> beside = co_await listed_in(files, present.parent());

    for (const Companion& one : companions(present, beside, false)) co_await put_aside_step(files, root, one.where, clock, before, noted);
}

// The bytes `much` from `from` of the file `where` on `files`; missing when the file went.
tal::Task<tal::Bytes> sampled(tal::Port<tal::fs::Files> files, tal::Path where, std::uint64_t from, std::uint64_t much) {
    const tal::fs::Range part{from, much};
    std::optional<tal::Bytes> made = co_await files->read(where, part);

    if (!made) throw tal::Trouble{tal::Kind::missing, "There is no " + where.text() + ".", where.text()};

    co_return std::move(*made);
}

}

// The rules `rules` of the sieve for a library that holds `holding`: into one of books go what
// books are made of too, into one of comics what comics are.
Vetting vetting_of(Vetting rules, Holding holding) {
    if (holding == Holding::comics) {
        for (const std::string_view one : comic_endings)
            if (std::find(rules.kept.begin(), rules.kept.end(), one) == rules.kept.end()) rules.kept.emplace_back(one);

        return rules;
    }

    if (!of_books(holding)) return rules;

    for (const std::string_view one : book_endings)
        if (std::find(rules.kept.begin(), rules.kept.end(), one) == rules.kept.end()) rules.kept.emplace_back(one);

    rules.notes.assign(book_notes.begin(), book_notes.end());

    return rules;
}

// Notes the folders from `root` down to `folder` that are not on `files` as made, before the
// rest, each once (`noted`).
tal::Task<void> note_folders_made(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path folder, std::vector<Operation::Trace>& before, std::set<std::string>& noted) {
    std::vector<tal::Path> chain;

    for (tal::Path at = folder; at.within(root) && !at.same(root); at = at.parent()) chain.push_back(at);

    for (auto at = chain.rbegin(); at != chain.rend(); ++at) {
        if (noted.contains(at->text())) continue;

        const bool standing = co_await there(files, *at);

        noted.insert(at->text());

        if (!standing) before.push_back(Operation::Trace{Operation::Deed::made, {}, *at, {}, {}, {}});
    }
}

// The language `said` names, as a code of two letters where twa knows it ("pol", "Polish", "pl-PL":
// "pl"); else as it is, in small letters.
std::string language_of(std::string_view said) {
    const std::string lowered = tal::text::lowered(said);
    constexpr std::array<std::pair<std::string_view, std::string_view>, 12> known{{{"pl", "pl"}, {"pol", "pl"}, {"polish", "pl"}, {"polski", "pl"}, {"pl-pl", "pl"}, {"en", "en"},
                                                                                   {"eng", "en"}, {"english", "en"}, {"en-us", "en"}, {"en-gb", "en"}, {"de", "de"}, {"ger", "de"}}};

    for (const auto& [name, code] : known)
        if (lowered == name) return std::string{code};

    return lowered;
}

// The language of the subtitles `name` by the word before its extension ("Heat (1995).pl.srt":
// "pl"); empty without one.
std::string subtitle_language(std::string_view name) {
    const std::size_t last = name.rfind('.');

    if (last == std::string_view::npos || last == 0) return {};

    const std::size_t before = name.rfind('.', last - 1);

    if (before == std::string_view::npos) return {};

    const std::string_view word = name.substr(before + 1, last - before - 1);

    if (word.size() < 2 || word.size() > 7) return {};

    return language_of(word);
}

// The tier of the picture of `one`: 3 for 2160p, 2 for 1080p, 1 for 720p, 0 below; -1 unknown. A
// picture wider than high (Cinemascope, 1920×800) is of the tier of its width.
int resolution_tier(const Release& one) {
    if (one.wide == 0 || one.high == 0) return -1;

    const int by_width = one.wide >= 3200 ? 3 : one.wide >= 1700 ? 2 : one.wide >= 1200 ? 1 : 0;
    const int by_height = one.high >= 2000 ? 3 : one.high >= 1000 ? 2 : one.high >= 700 ? 1 : 0;

    return std::max(by_width, by_height);
}

// The tier of the picture of `one` as people say it ("1080p"); empty unknown.
std::string resolution_said(const Release& one) {
    switch (resolution_tier(one)) {
        case 3: return "2160p";
        case 2: return "1080p";
        case 1: return "720p";
        case 0: return "SD";
        default: return {};
    }
}

// The release `coming` into a library against the one `present` there, each factor weighed: the
// tier of the picture, HDR, the depth of colour, the codec and the bitrate at one tier, the Polish
// sound and subtitles, the number of sounds. `same` bytes settle at once: the one coming goes to
// the trash when it was moving, else it is skipped. A length apart by more than `version_gap` is
// another version of the film (a director's cut): both stay. Otherwise the better one stays: the
// one coming replaces a worse one, a worse one coming is skipped, and both stay when neither wins.
Comparison compared(const Release& coming, const Release& present, bool same, bool moving) {
    Comparison made;

    if (same) {
        made.same = true;
        made.proposed = moving ? Settling::discard : Settling::skip;

        return made;
    }

    const int tier = resolution_tier(coming);
    const int tier_there = resolution_tier(present);

    if (tier >= 0 && tier_there >= 0 && tier != tier_there) note_merit(made, Merit::resolution, tier - tier_there, tier_weight * std::abs(tier - tier_there));

    note_merit(made, Merit::hdr, static_cast<int>(coming.hdr) - static_cast<int>(present.hdr), hdr_weight);

    if (coming.depth > 0 && present.depth > 0) note_merit(made, Merit::depth, static_cast<int>(coming.depth >= 10) - static_cast<int>(present.depth >= 10), small_weight);

    const std::optional<int> rank = codec_rank(coming.codec);
    const std::optional<int> rank_there = codec_rank(present.codec);

    if (tier == tier_there && rank && rank_there) {
        note_merit(made, Merit::codec, *rank - *rank_there, small_weight);

        if (*rank == *rank_there && coming.bitrate > 0 && present.bitrate > 0) {
            const std::uint64_t ours = std::uint64_t{coming.bitrate} * 100;
            const std::uint64_t theirs = std::uint64_t{present.bitrate} * 100;
            const int difference = ours >= std::uint64_t{present.bitrate} * bitrate_margin ? 1 : theirs >= std::uint64_t{coming.bitrate} * bitrate_margin ? -1 : 0;

            note_merit(made, Merit::bitrate, difference, small_weight);
        }
    }

    note_merit(made, Merit::polish_sound, static_cast<int>(speaks(coming.sounds, "pl")) - static_cast<int>(speaks(present.sounds, "pl")), polish_weight);
    note_merit(made, Merit::polish_subtitles, static_cast<int>(speaks(coming.subtitles, "pl")) - static_cast<int>(speaks(present.subtitles, "pl")), polish_weight);

    if (!coming.sounds.empty() && !present.sounds.empty())
        note_merit(made, Merit::sounds, static_cast<int>(coming.sounds.size()) - static_cast<int>(present.sounds.size()), small_weight);

    if (coming.length && present.length) {
        const std::chrono::seconds apart = *coming.length > *present.length ? *coming.length - *present.length : *present.length - *coming.length;

        made.version = apart > version_gap;
    }

    made.proposed = made.version ? Settling::both : made.score > 0 ? Settling::replace : made.score < 0 ? Settling::skip : Settling::both;

    return made;
}

// Whether the name `name` (without its ending) marks a recording made in a cinema or a copy for the
// press: a word of it CAM, HDCAM, CAMRIP, TS, HDTS, TELESYNC, TC, HDTC, TELECINE, SCR, SCREENER or
// DVDSCR, of any case.
bool bootleg_named(std::string_view name) {
    static constexpr std::array<std::string_view, 12> marks{"cam", "hdcam", "camrip", "ts", "hdts", "telesync", "tc", "hdtc", "telecine", "scr", "screener", "dvdscr"};
    std::string word;

    for (std::size_t at = 0; at <= name.size(); ++at) {
        const char one = at < name.size() ? name[at] : ' ';

        if ((one >= 'a' && one <= 'z') || (one >= 'A' && one <= 'Z') || (one >= '0' && one <= '9')) {
            word += static_cast<char>(one >= 'A' && one <= 'Z' ? one - 'A' + 'a' : one);

            continue;
        }

        if (std::find(marks.begin(), marks.end(), word) != marks.end()) return true;

        word.clear();
    }

    return false;
}

// Whether the sound `one` keeps all it was made of: as its file says, else by its codec (TrueHD,
// FLAC, ALAC, PCM, WavPack).
bool lossless_stream(const tal::meta::Stream& one) {
    if (one.lossless) return *one.lossless;

    return one.codec == "truehd" || one.codec == "flac" || one.codec == "alac" || one.codec == "pcm" || one.codec == "wavpack";
}

// The release that the film `entry` is by what `told` says of it: its size and last change, its
// picture (the first stream of video: its frames a second, its bitrate, else the whole's less the
// sounds', guessed), its sounds and subtitles by language and its best sound (lossless first, then
// more channels, then more bits), its length, its origin (`origin_of`) and whether its name marks
// it a bootleg (`bootleg_named`). What is not told stays unknown.
Release release_from(const tal::fs::Entry& entry, const std::optional<tal::meta::Description>& told) {
    Release made;

    made.where = entry.where;
    made.size = entry.size;
    made.modified = entry.modified;
    made.bootleg = bootleg_named(entry.where.stem());

    if (!told) return made;

    bool pictured = false;
    std::uint32_t pictured_bitrate = 0;

    for (const tal::meta::Stream& one : told->streams) {
        switch (one.kind) {
            case tal::meta::Stream::Kind::video:
                if (pictured) break;

                pictured = true;
                made.wide = one.width.value_or(0);
                made.high = one.height.value_or(0);
                made.depth = one.depth.value_or(0);
                made.hdr = one.transfer && *one.transfer != tal::meta::Transfer::standard;
                made.codec = one.codec;
                made.bitrate = one.bitrate.value_or(0);
                pictured_bitrate = made.bitrate;

                if (one.frame_rate && one.frame_rate->denominator != 0) made.frames = static_cast<double>(one.frame_rate->numerator) / static_cast<double>(one.frame_rate->denominator);

                break;
            case tal::meta::Stream::Kind::audio: {
                made.sounds.push_back(language_of(one.language));

                const Sound heard{one.codec, one.channels.value_or(0), lossless_stream(one), one.bitrate.value_or(0)};

                made.sounds_bitrate += heard.bitrate;

                if (!made.sound || std::tie(heard.lossless, heard.channels, heard.bitrate) > std::tie(made.sound->lossless, made.sound->channels, made.sound->bitrate)) made.sound = heard;

                break;
            }
            case tal::meta::Stream::Kind::subtitle: made.subtitles.push_back(language_of(one.language)); break;
        }
    }

    if (made.bitrate == 0) made.bitrate = told->properties.bitrate.value_or(0);

    if (told->properties.duration) made.length = std::chrono::duration_cast<std::chrono::seconds>(*told->properties.duration);

    made.origin = origin_of(*told);
    made.picture_bitrate = pictured_bitrate;

    if (made.picture_bitrate == 0) {
        std::uint64_t whole = told->properties.bitrate.value_or(0);

        if (whole == 0 && made.length && made.length->count() > 0) whole = entry.size * 8 / static_cast<std::uint64_t>(made.length->count());

        if (whole > made.sounds_bitrate) {
            made.picture_bitrate = static_cast<std::uint32_t>(std::min<std::uint64_t>(whole - made.sounds_bitrate, 0xFFFFFFFFU));
            made.picture_guessed = true;
        }
    }

    return made;
}

// The release that the film `video` on `files` is (`release_from`), by its entry and what it holds
// as they are read; the subtitles `beside` it count by the languages of their names. What cannot be
// read stays unknown.
tal::Task<Release> release_of(tal::Port<tal::fs::Files> files, tal::Path video, std::vector<tal::Path> beside) {
    tal::fs::Entry entry;

    entry.where = video;

    try {
        if (std::optional<tal::fs::Entry> found = co_await files->look(video)) entry = std::move(*found);
    } catch (const tal::Trouble&) {
    }

    co_return co_await release_of(std::move(files), std::move(entry), std::move(beside));
}

// The release that the film of the entry `video` on `files` is, its entry known already (from a
// listing or a walk), so that only what it holds is read.
tal::Task<Release> release_of(tal::Port<tal::fs::Files> files, tal::fs::Entry video, std::vector<tal::Path> beside) {
    std::optional<tal::meta::Description> told;

    try {
        told = co_await tal::meta::described(video.where, files);
    } catch (const tal::Trouble&) {
    }

    Release made = release_from(video, told);

    for (const tal::Path& one : beside)
        if (std::string language = subtitle_language(one.name()); !language.empty()) made.subtitles.push_back(std::move(language));

    co_return made;
}

// Whether the files `one` and `other` on `files` hold the same bytes, by their size and then by
// samples of `sample_bytes` from their start, their middle and their end (the whole of a file too
// small for three). What cannot be read is not the same.
tal::Task<bool> same_bytes(tal::Port<tal::fs::Files> files, tal::Path one, tal::Path other) {
    std::uint64_t size = 0;

    try {
        const std::optional<tal::fs::Entry> first = co_await files->look(one);
        const std::optional<tal::fs::Entry> second = co_await files->look(other);

        if (!first || !second || first->size != second->size) co_return false;

        size = first->size;
    } catch (const tal::Trouble&) {
        co_return false;
    }

    std::vector<std::pair<std::uint64_t, std::uint64_t>> pieces;

    if (size <= 3 * sample_bytes) pieces.emplace_back(0, size);
    else pieces = {{0, sample_bytes}, {size / 2 - sample_bytes / 2, sample_bytes}, {size - sample_bytes, sample_bytes}};

    try {
        for (const auto& [from, much] : pieces) {
            const tal::Bytes mine = co_await sampled(files, one, from, much);
            const tal::Bytes theirs = co_await sampled(files, other, from, much);

            if (mine != theirs) co_return false;
        }
    } catch (const tal::Trouble&) {
        co_return false;
    }

    co_return true;
}

// Whether `one` holds the same bytes as `there`, the film in the library at `root` of `files`: by
// the print of `there` the library keeps (`Prints`), so that only `one` is read, when its size is
// that of the print; else, or when `one` cannot be printed (no digests), by their samples
// (`same_bytes`).
tal::Task<bool> same_as_there(tal::Port<tal::fs::Files> files, tal::Path root, tal::Path one, tal::Path there) {
    Prints prints{files, root};

    co_await prints.read();

    const Printed* kept = prints.at(under(root, there));
    std::optional<tal::fs::Entry> present;

    if (kept != nullptr) {
        try {
            present = co_await files->look(there);
        } catch (const tal::Trouble&) {
        }
    }

    if (kept == nullptr || !present || present->size != kept->print.size) co_return co_await same_bytes(files, one, there);

    std::optional<Print> coming;

    try {
        coming = co_await print_of(files, one);
    } catch (const tal::Trouble&) {
    }

    if (!coming) co_return co_await same_bytes(files, one, there);

    co_return same_print(*coming, kept->print);
}

// The words that tell a second version of a film from the first, for its name ("Solaris (1972) -
// 1080p"): what the name `stem` of the one coming says after its last " - ", else the edition its
// name names ("Director's Cut", `edition_of`), else the tier of its picture where that differs
// from the one there, else "2".
std::string version_label(const Clash& clash, std::string_view stem) {
    if (const std::size_t dash = stem.rfind(" - "); dash != std::string_view::npos && dash + 3 < stem.size()) return std::string{stem.substr(dash + 3)};

    if (std::string edition = edition_of(stem); !edition.empty()) return edition;

    const std::string coming = resolution_said(clash.coming);

    if (!coming.empty() && coming != resolution_said(clash.there)) return coming;

    return "2";
}

namespace {

// The folder the places of `one`, an entry recognized, are under: that of the library it was
// recognized in, which its place `now` there tells.
tal::Path base_of(const Arrival& one) {
    tal::Path made = one.entry.where;

    for (std::size_t at = 0; at < parts_of(one.known.now).size(); ++at) made = made.parent();

    return made;
}

// The file `place` of an entry recognized under `base` (`base_of`) says: under it, or a whole path.
tal::Path placed_under(const tal::Path& base, const std::string& place) {
    const tal::Path whole{place};

    return whole.absolute() ? whole : joined_under(base, place);
}

// The recordings in the folder `folder` of `files` and in those of its discs.
tal::Task<std::vector<tal::fs::Entry>> recordings_in(tal::Port<tal::fs::Files> files, tal::Path folder) {
    std::vector<tal::fs::Entry> made;

    for (const tal::fs::Entry& one : co_await listed_in(files, folder)) {
        if (!folder_like(one)) {
            if (spoken(one.where.name())) made.push_back(one);
        } else if (disc_named(one.where.name())) {
            for (const tal::fs::Entry& inner : co_await listed_in(files, one.where))
                if (!folder_like(inner) && spoken(inner.where.name())) made.push_back(inner);
        }
    }

    co_return made;
}

// The recording in the files `all` as a release: its formats, its bitrate and its length together.
tal::Task<Release> recording_release(tal::Port<tal::fs::Files> files, tal::Path folder, std::vector<tal::fs::Entry> all) {
    Release made;
    std::chrono::milliseconds length{0};
    std::set<std::string> formats;

    made.where = folder;

    for (const tal::fs::Entry& one : all) {
        made.size += one.size;

        if (formats.insert(tal::text::lowered(one.where.extension())).second) made.codec += (made.codec.empty() ? "" : ", ") + tal::text::lowered(one.where.extension());

        try {
            const tal::meta::Description told = co_await tal::meta::described(one.where, files);

            length += told.properties.duration.value_or(std::chrono::milliseconds{0});
        } catch (const tal::Trouble&) {
        }
    }

    if (length.count() > 0) {
        made.length = std::chrono::duration_cast<std::chrono::seconds>(length);
        made.bitrate = static_cast<std::uint32_t>(made.size * 8 * 1000 / static_cast<std::uint64_t>(length.count()));
    }

    co_return made;
}

// The files among `pairs` (from, to) as they lie at their sources, those `wanted` takes by name.
tal::Task<std::vector<tal::fs::Entry>> sources_of(tal::Port<tal::fs::Files> files, std::vector<std::pair<tal::Path, tal::Path>> pairs, bool (*wanted)(std::string_view)) {
    std::vector<tal::fs::Entry> made;

    for (const auto& [from, to] : pairs) {
        if (!wanted(from.name())) continue;

        try {
            if (std::optional<tal::fs::Entry> found = co_await files->look(from)) made.push_back(std::move(*found));
        } catch (const tal::Trouble&) {
        }
    }

    co_return made;
}

// What a book coming meets in the folder `folder` of its place, its files paired with their targets
// (`pairs`). A recording meets the one there, unless it only completes it (every file there has its
// size and its place among those coming, and some are missing); the same files are the same
// recording, one more than `version_gap` longer or shorter another, else the higher bitrate wins.
// An e-book meets the file of its own format there: other formats go beside it.
tal::Task<std::optional<Clash>> book_clash(tal::Port<tal::fs::Files> files, tal::Path folder, std::vector<std::pair<tal::Path, tal::Path>> pairs, std::optional<std::chrono::seconds> length, bool moving) {
    const std::vector<tal::fs::Entry> sounds = co_await sources_of(files, pairs, &spoken);
    const auto within = [&folder](const tal::Path& one) { return one.within(folder); };
    Clash made;

    if (std::any_of(pairs.begin(), pairs.end(), [&within](const auto& pair) { return within(pair.first); })) co_return std::nullopt;

    if (!sounds.empty()) {
        const std::vector<tal::fs::Entry> held_there = co_await recordings_in(files, folder);

        if (held_there.empty()) co_return std::nullopt;

        const auto awaited = [&](const tal::fs::Entry& present) {
            const auto pair = std::find_if(pairs.begin(), pairs.end(), [&present](const auto& one) { return one.second.same(present.where); });

            return pair != pairs.end() && std::any_of(sounds.begin(), sounds.end(), [&](const tal::fs::Entry& one) { return one.where.same(pair->first) && one.size == present.size; });
        };
        const bool held = std::all_of(held_there.begin(), held_there.end(), awaited);

        if (held && held_there.size() < sounds.size()) co_return std::nullopt;

        made.present = folder;
        made.coming = co_await recording_release(files, folder, sounds);
        made.there = co_await recording_release(files, folder, held_there);

        if (!made.coming.length) made.coming.length = length;

        made.comparison = compared(made.coming, made.there, held, moving);
        made.settling = made.comparison.proposed;

        co_return made;
    }

    for (const auto& [from, to] : pairs) {
        if (!ebook(from.name())) continue;

        std::optional<tal::fs::Entry> coming;
        std::optional<tal::fs::Entry> present;

        try {
            coming = co_await files->look(from);
            present = co_await files->look(to);
        } catch (const tal::Trouble&) {
        }

        if (!coming || !present) continue;

        made.present = to;
        made.coming.where = from;
        made.coming.size = coming->size;
        made.coming.codec = tal::text::lowered(from.extension());
        made.there.where = to;
        made.there.size = present->size;
        made.there.codec = tal::text::lowered(to.extension());

        const bool same = co_await same_bytes(files, from, to);

        made.comparison = compared(made.coming, made.there, same, moving);
        made.settling = made.comparison.proposed;

        co_return made;
    }

    co_return std::nullopt;
}

// The book `known` coming into the library at `root` beside the one of its name there, under the
// first name that is free (`book_doubled`).
tal::Task<Recognized> book_beside(tal::Port<tal::fs::Files> files, tal::Path root, Recognized known) {
    for (int number = 2;; ++number) {
        Recognized made = book_doubled(known, number);
        bool free = true;

        for (const auto& [from, to] : made.inside) free = free && !(co_await there(files, joined_under(root, to)));

        if (free) co_return made;
    }
}

// The book there that `one` replaces put aside into the library's trash, and the folders it takes
// with it noted as made again: the folder of a recording whole, or the files of an e-book in the
// formats coming. What went is told, for its files to be placed anew.
tal::Task<std::vector<tal::Path>> put_book_aside(tal::Port<tal::fs::Files> files, tal::Path root, const Arrival& one, tal::Port<tal::Clock> clock, std::vector<Operation::Trace>& before,
                                                 std::set<std::string>& noted) {
    std::vector<tal::Path> made;
    const tal::Path folder = joined_under(root, one.known.book->folder);
    const bool recorded = one.clash->present.same(folder);

    if (recorded) {
        co_await put_aside_step(files, root, folder, clock, before, noted);
        made.push_back(folder);
    }

    for (const auto& [from, to] : one.known.inside) {
        const tal::Path target = joined_under(root, to);

        if (recorded) {
            std::vector<tal::Path> chain;

            for (tal::Path at = target.parent(); at.same(folder) || at.within(folder); at = at.parent()) chain.push_back(at);

            for (auto at = chain.rbegin(); at != chain.rend(); ++at)
                if (noted.insert(at->text()).second) before.push_back(Operation::Trace{Operation::Deed::made, {}, *at, {}, {}, {}});
        } else if (ebook(target.name())) {
            const bool standing = co_await there(files, target);

            if (!standing) continue;

            co_await put_aside_step(files, root, target, clock, before, noted);
            made.push_back(target);
        }
    }

    co_return made;
}

// The comic at `where`, coming in or there, as a release: its size, its format, its pages and how
// large they are.
tal::Task<Release> comic_release(tal::Port<tal::fs::Files> files, tal::Path where, std::string format) {
    Release made;

    made.where = where;
    made.codec = std::move(format);

    try {
        if (const std::optional<tal::fs::Entry> found = co_await files->look(where)) {
            made.size = found->size;
            made.modified = found->modified;
        }
    } catch (const tal::Trouble&) {
    }

    const ComicPages pages = co_await comic_pages(files, where);

    made.pages = pages.count;
    made.wide = static_cast<std::uint32_t>(pages.wide);
    made.high = static_cast<std::uint32_t>(pages.high);

    co_return made;
}

// The comic `coming` compared with the one `present` there, of the same number: larger pages, by
// more than one part in fifty, and more of them are better. Replacing is proposed when it is only
// better, skipping when it is not better at all, and both when one is better in each, or nothing
// is known of the pages; the same bytes are thrown away when `moving`, else skipped.
Comparison comics_compared(const Release& coming, const Release& present, bool same, bool moving) {
    Comparison made;

    if (same) {
        made.same = true;
        made.proposed = moving ? Settling::discard : Settling::skip;

        return made;
    }

    const bool sized = coming.wide > 0 && present.wide > 0;
    const bool counted = coming.pages > 0 && present.pages > 0;

    if (sized && std::uint64_t{coming.wide} * 50 > std::uint64_t{present.wide} * 51) made.better.push_back(Merit::resolution);

    if (sized && std::uint64_t{present.wide} * 50 > std::uint64_t{coming.wide} * 51) made.worse.push_back(Merit::resolution);

    if (counted && coming.pages > present.pages) made.better.push_back(Merit::pages);

    if (counted && coming.pages < present.pages) made.worse.push_back(Merit::pages);

    if ((!sized && !counted) || (!made.better.empty() && !made.worse.empty())) made.proposed = Settling::both;
    else made.proposed = made.better.empty() ? Settling::skip : Settling::replace;

    return made;
}

// Whether the comic `coming`, at `source`, meets one of its number in the folder of its series in
// the library at `root`, whatever that is named: the two compared (`comics_compared`).
tal::Task<std::optional<Clash>> comic_clash(tal::Port<tal::fs::Files> files, tal::Path root, ShelvedVolume coming, tal::Path source, bool moving, int now) {
    const std::vector<ShelvedVolume> all = co_await volumes_there(files, root, parts_of(coming.to).front(), now);
    const ShelvedVolume* found = nullptr;

    for (const ShelvedVolume& one : all) {
        if (!same_number(one.comic, coming.comic) || joined_under(root, one.from).same(source)) continue;

        if (found == nullptr || one.from == coming.to) found = &one;
    }

    if (found == nullptr) co_return std::nullopt;

    Clash made;

    made.present = joined_under(root, found->from);
    made.coming = co_await comic_release(files, source, coming.format);
    made.there = co_await comic_release(files, made.present, found->format);

    const bool same = co_await same_bytes(files, source, made.present);

    made.comparison = comics_compared(made.coming, made.there, same, moving);
    made.settling = made.comparison.proposed;

    co_return made;
}

// The comic `known`, going into the library at `root` beside another of its number, under a name
// not taken there.
tal::Task<Recognized> comic_beside(tal::Port<tal::fs::Files> files, tal::Path root, Recognized known) {
    constexpr int most = 100;

    for (int number = 2; number < most; ++number) {
        Recognized made = comics_doubled(known, number);
        const tal::Path target = joined_under(root, made.target);
        const bool taken = co_await there(files, target);

        if (!taken) co_return made;
    }

    co_return known;
}

}

// Whether `entry` coming into the library at `root` (`known` as it was recognized, `moving` or
// copied) meets what is there already: for a series, its folder there, with the episodes there,
// coming and in both counted (both stay, the missing ones added); for a film, the file of its
// target, else the film in the folder of its target, else a film of the same title and year in
// the root; for an episode alone, the file of its target only (the other episodes of its season and
// the folder of its series are no clash). What is met is compared (`compared`, the bytes
// `same_as_there`) and settled as the comparison proposes.
// None where nothing is there, for what is not recognized, and for music, whose files there
// already stay (`shelve_album`). A book meets the recording or the format there (`book_clash`), a
// comic alone the one of its number (`comic_clash`).
tal::Task<std::optional<Clash>> clash_of(tal::Port<tal::fs::Files> files, tal::Path root, tal::fs::Entry entry, Recognized known, bool moving, int now) {
    if (known.book && known.standing != Standing::waiting && !known.target.empty() && !known.inside.empty()) {
        std::vector<std::pair<tal::Path, tal::Path>> pairs;
        const Arrival coming{entry, known};
        const tal::Path base = base_of(coming);

        for (const auto& [from, to] : known.inside) pairs.emplace_back(placed_under(base, from), joined_under(root, to));

        co_return co_await book_clash(files, joined_under(root, known.book->folder), std::move(pairs), known.duration, moving);
    }

    if (known.comics) {
        if (known.standing != Standing::moving || known.comics->all.size() != 1 || known.comics->all.front().to.empty()) co_return std::nullopt;

        const ShelvedVolume volume = known.comics->all.front();
        const Arrival coming{entry, known};
        const tal::Path source = placed_under(base_of(coming), volume.from);

        co_return co_await comic_clash(files, root, volume, source, moving, now);
    }

    if (known.standing == Standing::unknown || known.standing == Standing::waiting || known.target.empty() || !known.inside.empty()) co_return std::nullopt;

    const std::vector<std::string> parts = parts_of(known.target);
    const bool folder = folder_like(entry);

    if (parts.empty()) co_return std::nullopt;

    if (known.episodes > 0) {
        const tal::Path series = root / parts.front();
        const bool standing = co_await there(files, series);

        if (!standing) co_return std::nullopt;

        Clash made;

        made.present = series;
        made.series = true;

        const std::vector<DiskEpisode> present = co_await episodes_of(files, series, now);
        const std::vector<DiskEpisode> coming = co_await episodes_of(files, entry.where, now);

        made.episodes_there = present.size();
        made.episodes_coming = coming.size();

        for (const DiskEpisode& one : coming)
            if (std::any_of(present.begin(), present.end(), [&one](const DiskEpisode& other) { return other.season == one.season && other.number == one.number; })) ++made.episodes_both;

        co_return made;
    }

    std::optional<tal::Path> film{entry.where};

    if (folder) film = co_await largest_in(files, entry.where);

    if (!film) co_return std::nullopt;

    const tal::Path target = joined_under(root, known.target);
    const bool taken = co_await there(files, target);
    std::optional<tal::Path> present;

    const bool episode = known.name.episode.has_value();

    if (taken) present = target;
    else if (parts.size() > 1 && !episode) present = co_await largest_in(files, target.parent());

    if (!present && !episode) {
        const std::vector<tal::fs::Entry> all = co_await listed_in(files, root);
        const std::string title = tal::text::lowered(known.name.title);

        for (const tal::fs::Entry& one : all) {
            if (one.where.name() == den || one.where.name() == aside || one.where.same(entry.where)) continue;

            const bool inner = folder_like(one);

            if (!inner && !video(one.where.name())) continue;

            const Named name = named(inner ? root / (std::string{one.where.name()} + ".mkv") : one.where, now);

            if (tal::text::lowered(name.title) != title || name.year != known.name.year) continue;

            present = one.where;

            if (inner) present = co_await largest_in(files, one.where);

            if (present) break;
        }
    }

    if (!present || present->same(*film)) co_return std::nullopt;

    Clash made;

    made.present = *present;

    std::vector<tal::Path> own = co_await subtitles_of(files, *film);
    std::vector<tal::Path> theirs = co_await subtitles_of(files, *present);

    made.coming = co_await release_of(files, *film, std::move(own));
    made.there = co_await release_of(files, *present, std::move(theirs));

    const bool same = co_await same_as_there(files, root, *film, *present);

    made.comparison = compared(made.coming, made.there, same, moving);
    made.settling = made.comparison.proposed;

    co_return made;
}

namespace {

// The places of the files among `entries`.
std::vector<tal::Path> files_of(const std::vector<tal::fs::Entry>& entries) {
    std::vector<tal::Path> made;

    for (const tal::fs::Entry& one : entries)
        if (!folder_like(one)) made.push_back(one.where);

    return made;
}

// The playlist at `where` of `files`, or none when it cannot be read.
tal::Task<std::optional<Playlist>> playlist_at(tal::Port<tal::fs::Files> files, tal::Path where) {
    try {
        const std::optional<tal::Bytes> bytes = co_await files->read(where);

        if (bytes) co_return playlist_read(tal::text::of(*bytes), tal::text::lowered(where.extension()) == "m3u8");
    } catch (const tal::Trouble&) {
    }

    co_return std::nullopt;
}

// The playlists of `one`, an album (or the albums of an artist) coming or put in order in the
// library at `root`, written anew where its tracks get other places: each entry of a track
// (`listing_paired`, by its path or its title) says where it lies then, the one of a track thrown
// away for a better format where that one lies, the one of a track missing stays as it was. The
// playlist so written comes into `lists`, in place of the one there was; one that needs no change
// goes as it is. None where the sieve `rules` say playlists are junk.
tal::Task<void> repoint_playlists(tal::Port<tal::fs::Files> files, tal::Path root, const Arrival& one, Vetting rules, std::vector<Furnishing>& lists) {
    const tal::Path base = base_of(one);
    std::vector<std::pair<tal::Path, tal::Path>> sounds;
    std::vector<std::pair<tal::Path, tal::Path>> found;

    for (const auto& [from, to] : one.known.inside) {
        const tal::Path source = placed_under(base, from);
        const tal::Path target = joined_under(root, to);

        if (playlist_named(source.name())) found.emplace_back(source, target);

        if (!sound(source.name()) || std::any_of(one.aside.begin(), one.aside.end(), [&source](const tal::Path& gone) { return gone.same(source); })) continue;

        sounds.emplace_back(source, target);
    }

    for (const TrackTwin& twin : one.known.order.twins) {
        const tal::Path better = placed_under(base, twin.better);
        const tal::Path worse = placed_under(base, twin.worse);
        const auto kept = std::find_if(sounds.begin(), sounds.end(), [&better](const auto& pair) { return pair.first.same(better); });

        if (kept != sounds.end() && std::any_of(one.aside.begin(), one.aside.end(), [&worse](const tal::Path& gone) { return gone.same(worse); })) sounds.emplace_back(worse, tal::Path{kept->second});
    }

    for (const auto& [source, target] : found) {
        const std::string ending = tal::text::lowered(source.extension());
        const auto barred = [&ending](const std::vector<std::string>& endings) { return std::find(endings.begin(), endings.end(), ending) != endings.end(); };

        if (barred(rules.junk) || barred(rules.blocked)) continue;

        const std::optional<Playlist> list = co_await playlist_at(files, source);

        if (!list) continue;

        std::vector<Track> tracks;
        std::vector<std::string> places;

        for (const auto& [from, to] : sounds) {
            Track track;

            track.where = to;
            tracks.push_back(track_tidied(std::move(track)));
            places.push_back(path_between(source.parent(), from));
        }

        const std::vector<std::optional<std::size_t>> pairs = listing_paired(listed_in_playlist(*list), tracks, places);
        std::vector<std::optional<std::string>> paths(pairs.size());

        for (std::size_t at = 0; at < pairs.size(); ++at)
            if (pairs[at]) paths[at] = path_between(target.parent(), sounds[*pairs[at]].second);

        std::optional<std::string> written = playlist_repointed(*list, paths);

        if (!written) continue;

        const bool in_place = target.same(source);

        if (!in_place && co_await there(files, target)) continue;

        lists.push_back(Furnishing{target, tal::bytes(*written), {}, in_place ? source : tal::Path{}, in_place ? tal::Path{} : source});
    }
}

// How the comic at `source` (`from` of those of `one`) is written on its way to `target` in the
// library at `root`: with what its ComicInfo.xml is to say (`Arrival::describing`), or as a CBZ of
// another archive or of scans; none for one that goes as it is. What it was made from goes into the
// library's trash when it is `moving` or lies in the library, at the moment of `clock`.
Boxed<ComicBinding> binding_for(const Arrival& one, const std::string& from, const tal::Path& source, const tal::Path& target, const tal::Path& root, bool moving, const tal::Port<tal::Clock>& clock,
                                std::set<std::string>& noted) {
    if (!one.known.comics) return {};

    const std::vector<ShelvedVolume>& all = one.known.comics->all;
    const auto volume = std::find_if(all.begin(), all.end(), [&from](const ShelvedVolume& other) { return other.from == from; });
    const auto says = one.describing.find(from);

    if (volume == all.end() || (!volume->scans && !volume->cbz && says == one.describing.end())) return {};

    ComicBinding made;

    if (says != one.describing.end()) made.says = says->second;

    if (moving || one.reviewed) made.kept = free_aside(root, source.name(), clock, noted);

    if (source.same(target)) made.fresh = free_aside(root, "rewritten-" + std::string{source.name()}, clock, noted);

    return made;
}

}

// The steps in `made` that carry `one`, an album (or the albums of an artist) coming, file by file
// into the library at `root` where its pairs (`inside`) want it: the folders made, every file not
// there already placed (an album meeting itself only adds what is missing), the folders it leaves
// taken away after a move, the deepest first. The pairs are under the folder the entry was
// recognized in, which its place `now` there tells, or whole paths for an entry outside it; the
// folders left are those of the entry and of what came with it (`Arrival::leaving`). What lies
// there now but goes first (`gone`) does not hold a place. A comic is written anew on its way where
// it is to say something or to be a CBZ (`binding_for`).
tal::Task<void> shelve_album(tal::Port<tal::fs::Files> files, tal::Path root, const Arrival& one, bool moving, Operation::Shelving& made, std::set<std::string>& noted, std::vector<tal::Path> gone, tal::Port<tal::Clock> clock) {
    const tal::Path base = base_of(one);
    std::vector<tal::Path> left;
    const auto emptying = [&one](const tal::Path& folder) {
        return folder.same(one.entry.where) || folder.within(one.entry.where) ||
               std::any_of(one.leaving.begin(), one.leaving.end(), [&folder](const tal::Path& other) { return folder.same(other) || folder.within(other); });
    };

    for (const auto& [from, to] : one.known.inside) {
        const tal::Path source = placed_under(base, from);
        const tal::Path target = joined_under(root, to);
        const bool leaving = std::any_of(gone.begin(), gone.end(), [&target](const tal::Path& was) { return target.same(was) || target.within(was); });
        Boxed<ComicBinding> binding = binding_for(one, from, source, target, root, moving, clock, noted);
        const bool rewriting = binding && source.same(target);
        const bool standing = !leaving && !rewriting && co_await there(files, target);

        if (standing) continue;

        co_await note_folders_made(files, root, target.parent(), made.before, noted);

        tal::fs::Entry entry;

        entry.where = source;
        entry.type = tal::fs::Type::file;

        try {
            if (std::optional<tal::fs::Entry> found = co_await files->look(source)) entry = std::move(*found);
        } catch (const tal::Trouble&) {
        }

        made.placings.push_back(Operation::Placing{entry, target, std::move(binding)});

        for (tal::Path up = source.parent(); moving && emptying(up); up = up.parent())
            if (std::find_if(left.begin(), left.end(), [&up](const tal::Path& held) { return held.same(up); }) == left.end()) left.push_back(up);
    }

    std::sort(left.begin(), left.end(), [](const tal::Path& a, const tal::Path& b) { return a.text().size() > b.text().size(); });
    made.emptied.insert(made.emptied.end(), left.begin(), left.end());
}

namespace {

// What the sieve says of the file `one` of `files`, `said`, once what lies `beside` it is known: a
// playlist that lists one of the sounds there at least (`listing_paired`) goes in with them.
tal::Task<Vetted> vetted_beside(tal::Port<tal::fs::Files> files, tal::Path one, Vetted said, std::vector<tal::Path> beside) {
    if (said.lot != Lot::junk || said.ground != Ground::playlist) co_return said;

    const tal::Path folder = one.parent();
    std::vector<Track> tracks;
    std::vector<std::string> places;

    for (tal::Path& file : beside) {
        if (!sound(file.name()) || !file.within(folder)) continue;

        places.push_back(under(folder, file));

        Track track;

        track.where = std::move(file);
        tracks.push_back(track_tidied(std::move(track)));
    }

    if (tracks.empty()) co_return said;

    const std::optional<Playlist> list = co_await playlist_at(files, one);

    if (!list) co_return said;

    const std::vector<std::optional<std::size_t>> pairs = listing_paired(listed_in_playlist(*list), tracks, places);

    if (std::any_of(pairs.begin(), pairs.end(), [](const std::optional<std::size_t>& pair) { return pair.has_value(); })) co_return Vetted{Lot::kept, Ground::playlist};

    co_return said;
}

// The placings of `made` through the sieve `rules` (`vetted`): a file the sieve keeps out (junk, or
// blocked) is not placed and stays where it was, or goes into the library's trash when
// `discarding` (a move into the library, `clock` stamping it); a folder placed whole goes file by
// file under its target (but the subtitles `retargeted` elsewhere, beside their film), each file
// judged by its path under the folder, the folders of the targets made first (`note_folders_made`).
// With a move, the folders left go once empty, the deepest first, so that one that keeps junk
// stays. An archive that is a comic is judged by the ending it is given. Every file judged is noted
// in `seen`, with its target when it goes in.
tal::Task<void> sieve(tal::Port<tal::fs::Files> files, tal::Path root, Vetting rules, std::shared_ptr<SieveMemory> memory, bool moving, Operation::Shelving& made, std::set<std::string>& noted,
                       std::vector<Sifted>& seen,
                       const std::vector<std::pair<tal::Path, tal::Path>>& retargeted = {}, bool discarding = false, tal::Port<tal::Clock> clock = {}) {
    std::vector<Operation::Placing> placings = std::exchange(made.placings, {});
    std::vector<tal::Path> sounds;

    for (const Operation::Placing& one : placings)
        if (sound(one.source.where.name())) sounds.push_back(one.source.where);

    for (Operation::Placing& one : placings) {
        // A folder of scans goes whole, as one comic.
        if (one.binding && folder_like(one.source)) {
            seen.push_back(Sifted{one.source.where, std::string{one.source.where.name()}, Vetted{}, one.to});
            made.placings.push_back(std::move(one));

            continue;
        }

        if (!folder_like(one.source)) {
            const std::string place{one.source.where.name()};
            const std::string judged{comic_bound(one.to.name()) ? one.to.name() : one.source.where.name()};
            const Vetted alone = co_await vetted(files, one.source, judged, rules, memory);
            const Vetted said = alone.ground == Ground::playlist ? co_await vetted_beside(files, one.source.where, alone, sounds) : alone;

            seen.push_back(Sifted{one.source.where, place, said, said.lot == Lot::kept ? one.to : tal::Path{}});

            if (said.lot == Lot::kept) made.placings.push_back(std::move(one));
            else if (discarding) co_await put_aside_step(files, root, one.source.where, clock, made.before, noted);

            continue;
        }

        std::vector<tal::fs::Entry> inside;

        try {
            inside = co_await files->walk(one.source.where);
        } catch (const tal::Trouble&) {
        }

        if (moving) made.emptied.push_back(one.source.where);

        for (const tal::fs::Entry& entry : inside) {
            if (folder_like(entry)) {
                if (moving) made.emptied.push_back(entry.where);

                continue;
            }

            const std::string place = std::string{one.source.where.name()} + "/" + under(one.source.where, entry.where);
            const Vetted alone = co_await vetted(files, entry, place, rules, memory);
            const Vetted said = alone.ground == Ground::playlist ? co_await vetted_beside(files, entry.where, alone, files_of(inside)) : alone;
            const auto beside = std::find_if(retargeted.begin(), retargeted.end(), [&entry](const std::pair<tal::Path, tal::Path>& pair) { return pair.first.same(entry.where); });
            const tal::Path to = beside != retargeted.end() ? beside->second : rebased(entry.where, one.source.where, one.to);

            seen.push_back(Sifted{entry.where, place, said, said.lot == Lot::kept ? to : tal::Path{}});

            if (said.lot != Lot::kept) {
                if (discarding) co_await put_aside_step(files, root, entry.where, clock, made.before, noted);

                continue;
            }

            co_await note_folders_made(files, root, to.parent(), made.before, noted);
            made.placings.push_back(Operation::Placing{entry, to});
        }
    }

    std::vector<tal::Path> left;

    for (tal::Path& one : made.emptied)
        if (std::none_of(left.begin(), left.end(), [&one](const tal::Path& held) { return held.same(one); })) left.push_back(std::move(one));

    std::stable_sort(left.begin(), left.end(), [](const tal::Path& a, const tal::Path& b) { return a.stored().size() > b.stored().size(); });
    made.emptied = std::move(left);
}

}

namespace {

// The files `adds` that furnish what comes in (`Furnishing`), as steps in `made`: each written at
// once into the library's trash under a name of its own, then placed from there where it goes,
// the folders down to it made first; what it takes the place of in the library (`aside`) put into
// the trash first; a file coming in that it takes the place of (`replacing`) not placed, and, when
// moving, put into the trash. Taken back, each goes back into the trash. An add for a place that
// something placed already takes (the poster of a series that each of its episodes coming in apart
// adds, or one a folder brings) is left out: the same file would only meet itself there.
tal::Task<void> furnish(tal::Port<tal::fs::Files> files, tal::Path root, bool moving, std::vector<Furnishing> adds, tal::Port<tal::Clock> clock, Operation::Shelving& made,
                          std::set<std::string>& noted) {
    if (adds.empty()) co_return;

    const tal::Path trash = library_trash(root);
    bool trash_there = co_await there(files, trash);

    // Made now, to hold what is written ahead, the trash is no step: taken back, it still holds
    // that.
    if (!trash_there) {
        co_await files->make(trash);
        std::erase_if(made.before, [&trash](const Operation::Trace& step) { return step.deed == Operation::Deed::made && step.to.same(trash); });
        noted.insert(trash.text());
    }

    std::size_t number = 0;

    for (Furnishing& one : adds) {
        if (std::any_of(made.placings.begin(), made.placings.end(), [&one](const Operation::Placing& placing) { return placing.to.same(one.to) && !placing.source.where.same(one.replacing); }))
            continue;

        if (!one.replacing.empty()) {
            std::erase_if(made.placings, [&one](const Operation::Placing& placing) { return placing.source.where.same(one.replacing); });

            if (moving) co_await put_aside_step(files, root, one.replacing, clock, made.before, noted);
        }

        if (!one.aside.empty()) co_await put_aside_step(files, root, one.aside, clock, made.before, noted);

        const tal::Path staged = put_aside(root, "furnished-" + std::to_string(++number) + "-" + std::string{one.to.name()}, clock);
        const std::uint64_t size = one.content.size();

        co_await files->write(staged, std::move(one.content));
        co_await note_folders_made(files, root, one.to.parent(), made.before, noted);

        tal::fs::Entry entry;

        entry.where = staged;
        entry.type = tal::fs::Type::file;
        entry.size = size;
        made.placings.push_back(Operation::Placing{entry, one.to});
    }
}

}

namespace {

// The steps in `made` that carry `arrivals` into the library at `root` (of `library`), copied or
// moved (`kind`), before the sieve (`shelving_of`); `noted` holds the folders noted as made, and
// `retargeted` the subtitles of the folders of the films that go beside them (`nested_of`), which
// the sieve places there (`sieve`); the playlists of albums to be written anew come into `lists`
// (`repoint_playlists`).
tal::Task<void> place_all(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Operation::Kind kind, std::vector<Arrival> arrivals, int now, tal::Port<tal::Clock> clock,
                           Operation::Shelving& made, std::set<std::string>& noted, std::vector<std::pair<tal::Path, tal::Path>>& retargeted, std::vector<Furnishing>& lists, Vetting rules,
                           std::shared_ptr<SieveMemory> memory, bool sweep = false) {
    const bool moving = kind == Operation::Kind::move;

    for (Arrival& one : arrivals) {
        const Settling settling = one.clash ? one.clash->settling : Settling::both;
        const bool folder = folder_like(one.entry);

        if (one.clash && settling == Settling::skip) continue;

        if (one.known.book && one.clash && settling == Settling::both) one.known = co_await book_beside(files, root, std::move(one.known));

        if (one.known.comics && one.clash && settling == Settling::both) one.known = co_await comic_beside(files, root, std::move(one.known));

        if (one.reviewed && (one.removed || one.junk || (one.clash && settling == Settling::discard))) {
            if (one.removed || !one.junk || sweep) co_await put_aside_step(files, root, one.entry.where, clock, made.before, noted);

            continue;
        }

        if (one.reviewed && (one.known.target.empty() || one.known.standing == Standing::unknown)) continue;

        for (const tal::Path& file : one.aside) co_await put_aside_step(files, root, file, clock, made.before, noted);

        if (one.retag && folder) {
            const std::vector<Track> tracks = co_await album_tracks(files, one.entry.where, now);
            const std::vector<Track> after = retagged(tracks, *one.retag);

            for (std::size_t at = 0; at < tracks.size() && at < after.size(); ++at) {
                if (std::any_of(one.aside.begin(), one.aside.end(), [&](const tal::Path& gone) { return gone.same(tracks[at].where); })) continue;

                // The tags as the file holds them, not as they are read for naming
                // (`track_tidied`).
                Track held;

                held.where = tracks[at].where;

                try {
                    held = track_of(tracks[at].where, co_await tal::meta::described(tracks[at].where, files), now);
                } catch (const tal::Trouble&) {
                    continue;
                }

                const tal::meta::Edit edit = tags_edit(held, after[at]);

                if (edit == tal::meta::Edit{}) continue;

                Operation::Trace trace{Operation::Deed::altered, tracks[at].where, tracks[at].where, {}, {}, {}};

                trace.before.tags = tags_before(held, edit);
                trace.after.tags = edit;
                made.after.push_back(std::move(trace));
            }
        }

        if (one.tagging) {
            const tal::Path base = base_of(one);
            std::vector<std::pair<tal::Path, std::string>> inside;

            for (const auto& [from, to] : one.known.inside) inside.emplace_back(placed_under(base, from), to);

            std::vector<Operation::Trace> steps = co_await book_tagging(files, std::move(inside), *one.tagging, now);

            made.after.insert(made.after.end(), std::make_move_iterator(steps.begin()), std::make_move_iterator(steps.end()));
        }

        Nested nested;

        if (one.reviewed && sweep) {
            const std::vector<tal::fs::Entry> laid = co_await laid_of(files, one.entry);

            nested = co_await nested_in_place(files, one.entry, rules, memory, laid);

            for (const tal::Path& folder_of : nested.aside) co_await put_aside_step(files, root, folder_of, clock, made.before, noted);

            const std::vector<Sifted> inside = co_await sifted_in_place(files, one.entry, rules, memory, laid, nested);

            for (const Sifted& file : inside)
                if (file.said.lot != Lot::kept && std::none_of(nested.aside.begin(), nested.aside.end(), [&file](const tal::Path& folder_of) { return file.from.within(folder_of); }))
                    co_await put_aside_step(files, root, file.from, clock, made.before, noted);
        }

        const bool album = !one.known.inside.empty() && (!one.reviewed || one.known.standing != Standing::placed || !one.aside.empty()) && one.known.standing != Standing::unknown;

        if (album && !one.known.comics && settling != Settling::discard) co_await repoint_playlists(files, root, one, rules, lists);

        // Comics in their place that are to say something else are written anew there.
        if (one.reviewed && one.known.standing == Standing::placed && one.known.comics && !one.describing.empty()) {
            std::erase_if(one.known.inside, [&one](const auto& pair) { return !one.describing.contains(pair.first); });
            co_await shelve_album(files, root, one, false, made, noted, {}, clock);
        }

        if (one.reviewed && one.known.standing == Standing::placed) {
            for (const auto& [from, to] : nested.subtitles) {
                tal::fs::Entry entry;

                entry.where = from;
                entry.type = tal::fs::Type::file;
                made.placings.push_back(Operation::Placing{entry, to});
            }

            made.emptied.insert(made.emptied.end(), nested.emptied.begin(), nested.emptied.end());

            if (one.clash && settling == Settling::replace) {
                const tal::Path present_folder = one.clash->present.parent();

                if (!present_folder.same(root) && !present_folder.same(one.entry.where) && !one.entry.where.within(present_folder))
                    co_await put_aside_step(files, root, present_folder, clock, made.before, noted);
                else co_await note_film_aside(files, root, one.clash->present, clock, made.before, noted);
            }

            continue;
        }

        if (one.reviewed && moving)
            for (tal::Path at = one.entry.where.parent(); at.within(root) && !at.same(root); at = at.parent()) made.emptied.push_back(at);

        if (one.clash && settling == Settling::discard) {
            if (moving) made.before.push_back(Operation::Trace{Operation::Deed::trashed, one.entry.where, {}, {}, {}, {}});

            continue;
        }

        if (one.known.target.empty() || one.known.standing == Standing::unknown) {
            made.placings.push_back(Operation::Placing{one.entry, root / one.entry.where.name()});

            continue;
        }

        if (!one.known.inside.empty()) {
            std::vector<tal::Path> gone;

            if (one.known.book && one.clash && settling == Settling::replace) gone = co_await put_book_aside(files, root, one, clock, made.before, noted);

            if (one.known.comics && one.clash && settling == Settling::replace) {
                gone.push_back(one.clash->present);
                co_await put_aside_step(files, root, one.clash->present, clock, made.before, noted);
            }

            co_await shelve_album(files, root, one, moving, made, noted, std::move(gone), clock);

            continue;
        }

        // A series: each episode, with what is its own, named by the series as it is recognized
        // (its title and years, not those of the episode's file) into the series' folder; one
        // already there stays unless it is replaced. Under review, where the series joins another
        // folder of itself, an episode both hold is settled alone by their releases (`compared`):
        // the worse, or the same bytes, goes into the library's trash; both stay when neither wins.
        // What else lies in the folder goes into the series'.
        if (one.known.episodes > 0 && folder) {
            const tal::Path series = root / parts_of(one.known.target).front();
            const std::vector<DiskEpisode> coming = co_await episodes_of(files, one.entry.where, now);
            std::vector<DiskEpisode> present;

            if (one.clash) present = co_await episodes_of(files, series, now);
            std::vector<tal::Path> seasons;
            std::vector<tal::Path> taken;

            for (const DiskEpisode& episode : coming) {
                const auto standing = std::find_if(present.begin(), present.end(), [&episode](const DiskEpisode& other) { return other.season == episode.season && other.number == episode.number; });
                const std::vector<tal::fs::Entry> beside = co_await listed_in(files, episode.where.parent());
                const std::vector<Companion> own = companions(episode.where, beside, false);

                for (const Companion& file : own) taken.push_back(file.where);

                if (standing != present.end() && one.reviewed && settling == Settling::both) {
                    const Release coming_release = co_await release_of(files, episode.where, co_await subtitles_of(files, episode.where));
                    const Release there_release = co_await release_of(files, standing->where, co_await subtitles_of(files, standing->where));
                    const bool same = co_await same_as_there(files, root, episode.where, standing->where);
                    const Settling proposed = compared(coming_release, there_release, same, true).proposed;

                    if (proposed == Settling::discard || proposed == Settling::skip) {
                        co_await note_film_aside(files, root, episode.where, clock, made.before, noted);

                        continue;
                    }

                    if (proposed == Settling::both) continue;

                    co_await note_film_aside(files, root, standing->where, clock, made.before, noted);
                } else if (standing != present.end()) {
                    if (settling != Settling::replace) continue;

                    co_await note_film_aside(files, root, standing->where, clock, made.before, noted);
                }

                Named name = named(episode.where, now);

                name.title = one.known.name.title;
                name.year = one.known.name.year;
                name.last_year = one.known.name.last_year;

                const std::vector<std::string> parts = parts_of(placed(name, library.server, episode.where.extension()));
                tal::Path to = series;

                for (std::size_t at = 1; at < parts.size(); ++at) to = to / parts[at];

                co_await note_folders_made(files, root, to.parent(), made.before, noted);

                for (const Companion& file : own) {
                    tal::fs::Entry entry;

                    entry.where = file.where;
                    entry.type = tal::fs::Type::file;

                    for (const tal::fs::Entry& listed : beside)
                        if (listed.where.same(file.where)) entry = listed;

                    made.placings.push_back(Operation::Placing{entry, to.parent() / renamed_with(file.where.name(), episode.where.stem(), to.stem())});
                }

                const tal::Path season = episode.where.parent();

                if (!season.same(one.entry.where) && std::find_if(seasons.begin(), seasons.end(), [&season](const tal::Path& held) { return held.same(season); }) == seasons.end())
                    seasons.push_back(season);
            }

            co_await note_folders_made(files, root, series, made.before, noted);

            const std::vector<tal::fs::Entry> loose = co_await listed_in(files, one.entry.where);

            for (const tal::fs::Entry& file : loose) {
                if (folder_like(file) || std::any_of(taken.begin(), taken.end(), [&file](const tal::Path& placed) { return placed.same(file.where); })) continue;

                const tal::Path to = series / file.where.name();
                const bool standing = co_await there(files, to);

                if (!standing) made.placings.push_back(Operation::Placing{file, to});
            }

            if (moving) {
                made.emptied.insert(made.emptied.end(), seasons.begin(), seasons.end());
                made.emptied.push_back(one.entry.where);
            }

            continue;
        }

        // What lies in the folder, read once for the film, its files beside it and its folders.
        const std::vector<tal::fs::Entry> laid = folder ? co_await laid_of(files, one.entry) : std::vector<tal::fs::Entry>{};
        std::optional<tal::Path> film{one.entry.where};

        if (folder) {
            const std::optional<tal::fs::Entry> largest = largest_of(one.entry.where, laid);

            film = largest ? std::optional<tal::Path>{largest->where} : std::nullopt;
        }

        if (!film) {
            made.placings.push_back(Operation::Placing{one.entry, root / one.entry.where.name()});

            continue;
        }

        tal::Path target = joined_under(root, one.known.target);

        if (one.clash && settling == Settling::replace) {
            const tal::Path present_folder = one.clash->present.parent();
            const bool apart = !present_folder.same(root) && !present_folder.same(target.parent());

            if (apart) co_await put_aside_step(files, root, present_folder, clock, made.before, noted);
            else co_await note_film_aside(files, root, one.clash->present, clock, made.before, noted);
        }

        if (one.clash && settling == Settling::both) {
            const std::string extension{target.extension()};

            target = target.parent() / (std::string{target.stem()} + " - " + version_label(*one.clash, film->stem()) + (extension.empty() ? std::string{} : "." + extension));
        }

        co_await note_folders_made(files, root, target.parent(), made.before, noted);

        const std::string old_stem{film->stem()};
        const std::string new_stem{target.stem()};
        const std::vector<tal::fs::Entry> beside = folder ? lying_in(one.entry.where, laid) : co_await listed_in(files, film->parent());
        std::set<std::string> named_so;

        // The names taken matter only to a film in a folder; a loose one beside many others would
        // lower every name for nothing.
        if (folder)
            for (const tal::fs::Entry& file : beside)
                if (!folder_like(file)) named_so.insert(tal::text::lowered(renamed_with(file.where.name(), old_stem, new_stem)));

        if (folder) {
            const Nested inner = co_await nested_of(files, one.entry.where, target.parent(), new_stem, named_so, rules, memory, laid);

            retargeted.insert(retargeted.end(), inner.subtitles.begin(), inner.subtitles.end());
        }

        for (const tal::fs::Entry& file : beside) {
            const std::string name{file.where.name()};
            std::string renamed = renamed_with(name, old_stem, new_stem);
            bool own = file.where.same(*film) || renamed != name;

            if (folder && !own && !folder_like(file) && belonging_of(name) == Belonging::subtitles) {
                const std::string language = subtitle_language(name);
                const std::string ending{file.where.extension()};
                const std::string wanted = new_stem + (language.empty() ? std::string{} : "." + language) + "." + ending;

                if (!named_so.contains(tal::text::lowered(wanted))) {
                    named_so.insert(tal::text::lowered(wanted));
                    renamed = wanted;
                    own = true;
                }
            }

            if (!folder && !own) continue;

            const tal::Path to = file.where.same(*film) ? target : target.parent() / renamed;

            if (!own) {
                const bool standing = co_await there(files, to);

                if (standing) continue;
            }

            made.placings.push_back(Operation::Placing{file, to});
        }

        if (folder && moving) made.emptied.push_back(one.entry.where);
    }

}

}

namespace {

// The steps after the entries in `made`, noted on the files as they come, set on those files where
// they go in the library at `root`, so that what they came from stays as it was; one on a file that
// goes nowhere (skipped, kept out, put aside) goes with it, one on a file of the library that stays
// where it is stays on that. The EPUB files they write anew get their places in the trash
// (`keep_packages`), at the moment of `clock`.
void settle_after(Operation::Shelving& made, const tal::Path& root, const tal::Port<tal::Clock>& clock, std::set<std::string>& noted) {
    std::map<std::string, tal::Path> places;
    std::set<std::string> gone;

    if (made.after.empty()) return;

    for (const Operation::Placing& one : made.placings) places.emplace(one.source.where.text(), one.to);

    for (const Operation::Trace& one : made.before)
        if (one.deed == Operation::Deed::moved || one.deed == Operation::Deed::trashed) gone.insert(one.from.text());

    const auto leaves = [&gone](tal::Path where) {
        for (; !where.empty() && !where.same(where.parent()); where = where.parent())
            if (gone.contains(where.text())) return true;

        return false;
    };

    std::vector<Operation::Trace> after;

    for (Operation::Trace& one : made.after) {
        if (const auto placed = places.find(one.from.text()); placed != places.end()) one.from = placed->second;
        else if (!one.from.within(root) || leaves(one.from)) continue;

        one.to = one.from;
        after.push_back(std::move(one));
    }

    made.after = std::move(after);
    keep_packages(made.after, root, clock, noted);
}

}

// The steps that carry `arrivals` into the library at `root` (of `library`), copied or moved
// (`kind`), as the queue takes them (`Operation::Shelving`): the folders of the targets made; a
// film the one coming replaces put aside into the library's trash with the files of its name; one
// that is the same thrown into the trash; each film placed under its target with the files of its
// name named after it and the rest of its folder beside it (subtitles there of another name named
// after it too, with their language, unless another takes that name), a second version under its
// name with the words that tell it apart (`version_label`); for a series each episode in its
// season, those there already passed over unless they are replaced; what is not recognized into the
// root under its own name. Every file goes through the sieve `rules` (`sieve`): what it keeps out
// stays where it was when copied, and goes into the library's trash when moved in. The folders are
// walked anew, but a file `memory` holds unchanged is not read again. Then come the
// files that furnish them (`furnish`), but for those skipped or thrown away. A move takes away
// the folders it leaves empty. The year `now` bounds the years of names, `clock` stamps what is
// put aside. An album with a release to retag by (`Arrival::retag`) has the tags of its tracks
// written from it, and a book to be tagged (`Arrival::tagging`) those of its recordings and the
// packages of its EPUB files, once they are in the library, never in the files they came from
// (`settle_after`): each an altered step that keeps what was before it. Items of the library
// itself under review (`reviewed`):
// one in its place stays there (the copy of it it replaces put aside), one thrown away, and junk
// (`junk`), go into the library's trash, and one that moves takes away the folders above it it
// leaves empty; with `sweep`, what the sieve keeps out of their folders goes into the trash too, in
// place of staying, and so do the folders in them that hold nothing kept (Sample/, an empty Subs/,
// whole), while the subtitles in a folder of their own go beside the film and the folder they leave
// goes (`nested_of`). Coming in or moving, such subtitles go beside the film under its new name.
tal::Task<Operation::Shelving> shelving_of(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Operation::Kind kind, std::vector<Arrival> arrivals, Vetting rules,
                                           std::shared_ptr<SieveMemory> memory, int now, tal::Port<tal::Clock> clock, bool sweep) {
    Operation::Shelving made;
    std::set<std::string> noted;
    std::vector<Sifted> seen;

    rules = vetting_of(std::move(rules), library.holding);
    made.library = std::string{root.name()};
    made.root = root;

    std::vector<Furnishing> adds;

    for (const Arrival& one : arrivals)
        if (!one.clash || (one.clash->settling != Settling::skip && one.clash->settling != Settling::discard)) adds.insert(adds.end(), one.adds.begin(), one.adds.end());

    std::vector<std::pair<tal::Path, tal::Path>> retargeted;
    const bool moving = kind == Operation::Kind::move;
    const bool reviewed = std::any_of(arrivals.begin(), arrivals.end(), [](const Arrival& one) { return one.reviewed; });

    std::vector<Furnishing> lists;

    co_await place_all(files, root, library, kind, std::move(arrivals), now, clock, made, noted, retargeted, lists, rules, memory, sweep);
    co_await sieve(files, root, std::move(rules), memory, moving, made, noted, seen, retargeted, moving && !reviewed, clock);
    adds.insert(adds.end(), std::make_move_iterator(lists.begin()), std::make_move_iterator(lists.end()));
    co_await furnish(files, root, kind == Operation::Kind::move, std::move(adds), clock, made, noted);
    settle_after(made, root, clock, noted);

    co_return made;
}

// The language of subtitles lying in a folder of their own ("Subs/Polish.srt",
// "Subs/2_English.srt"): the word before the extension as for subtitles beside a film
// (`subtitle_language`), else the name itself without a number in front when it names a language
// twa knows; empty otherwise.
std::string nested_language(std::string_view name) {
    std::string made = subtitle_language(name);

    if (!made.empty()) return made;

    const std::size_t dot = name.rfind('.');
    std::string_view stem = name.substr(0, dot == std::string_view::npos ? name.size() : dot);
    const std::size_t digits = stem.find_first_not_of("0123456789");

    if (digits != std::string_view::npos && digits > 0 && (stem[digits] == '_' || stem[digits] == ' ' || stem[digits] == '-')) stem.remove_prefix(digits + 1);

    made = language_of(stem);

    return made.size() == 2 && made != tal::text::lowered(stem) ? made : std::string{};
}

// The folders in the folder of a film `folder` (Subs/, Sample/, Screens/…) seen through the sieve
// `rules`: the subtitles in them, each with where it goes beside the film into `to` under the name
// `stem` with its language ("Film (2020).pl.srt", `nested_language`) when no file has that name
// (`taken`, in small letters; those that would meet stay); the folders that hold nothing the sieve
// keeps, nor such subtitles (empty, or only junk), to go whole (`aside`, the outermost of them);
// and the folders the subtitles leave holding nothing kept (`emptied`, the deepest first). `inside`
// is what lies in `folder`, walked through (`laid_of`); the sieve reads through `memory`.
tal::Task<Nested> nested_of(tal::Port<tal::fs::Files> files, tal::Path folder, tal::Path to, std::string stem, std::set<std::string> taken, Vetting rules,
                            std::shared_ptr<SieveMemory> memory, std::vector<tal::fs::Entry> inside) {
    Nested made;
    std::vector<tal::Path> folders;
    std::vector<std::pair<tal::Path, bool>> kept;

    for (const tal::fs::Entry& one : inside) {
        if (folder_like(one)) {
            folders.push_back(one.where);

            continue;
        }

        if (one.where.parent().same(folder)) continue;

        const std::string name{one.where.name()};
        const Vetted said = co_await vetted(files, one, under(folder, one.where), rules, memory);

        if (said.lot != Lot::kept) continue;

        bool moved = false;

        if (belonging_of(name) == Belonging::subtitles) {
            const std::string language = nested_language(name);
            const std::string wanted = stem + (language.empty() ? std::string{} : "." + language) + "." + std::string{one.where.extension()};

            if (!taken.contains(tal::text::lowered(wanted))) {
                taken.insert(tal::text::lowered(wanted));
                made.subtitles.emplace_back(one.where, to / wanted);
                moved = true;
            }
        }

        kept.emplace_back(one.where, moved);
    }

    std::vector<tal::Path> emptied;

    for (const tal::Path& one : folders) {
        bool holding = false;
        bool left = false;

        for (const auto& [file, moved] : kept)
            if (file.within(one)) {
                holding = true;
                left = left || !moved;
            }

        if (!holding) made.aside.push_back(one);
        else if (!left) emptied.push_back(one);
    }

    std::erase_if(made.aside, [&made](const tal::Path& one) { return std::any_of(made.aside.begin(), made.aside.end(), [&one](const tal::Path& other) { return !other.same(one) && one.within(other); }); });
    std::erase_if(emptied, [&made](const tal::Path& one) { return std::any_of(made.aside.begin(), made.aside.end(), [&one](const tal::Path& other) { return one.within(other); }); });
    std::stable_sort(emptied.begin(), emptied.end(), [](const tal::Path& a, const tal::Path& b) { return a.stored().size() > b.stored().size(); });
    made.emptied = std::move(emptied);

    co_return made;
}

// What lies in `entry` as the sieve weighs it: a folder walked through (nothing when it cannot be),
// a file alone. Read once, it serves every look at the entry that follows (`nested_in_place`,
// `sifted_in_place`, `largest_of`).
tal::Task<std::vector<tal::fs::Entry>> laid_of(tal::Port<tal::fs::Files> files, tal::fs::Entry entry) {
    if (!folder_like(entry)) co_return std::vector<tal::fs::Entry>{entry};

    std::vector<tal::fs::Entry> made;

    try {
        made = co_await files->walk(entry.where);
    } catch (const tal::Trouble&) {
    }

    co_return made;
}

// What lies in `folder` itself among `laid` (`laid_of`), as a listing of it gives it.
std::vector<tal::fs::Entry> lying_in(const tal::Path& folder, const std::vector<tal::fs::Entry>& laid) {
    std::vector<tal::fs::Entry> made;

    for (const tal::fs::Entry& one : laid)
        if (one.where.parent().same(folder)) made.push_back(one);

    return made;
}

// The entry of the largest film lying in `folder` itself among `laid` (`laid_of`), or none.
std::optional<tal::fs::Entry> largest_of(const tal::Path& folder, const std::vector<tal::fs::Entry>& laid) {
    const tal::fs::Entry* largest = nullptr;

    for (const tal::fs::Entry& one : laid)
        if (!folder_like(one) && one.where.parent().same(folder) && video(one.where.name()) && (largest == nullptr || one.size > largest->size)) largest = &one;

    return largest != nullptr ? std::optional<tal::fs::Entry>{*largest} : std::nullopt;
}

// The folders of the folder of a film `entry` of a library as it lies (`nested_of`), its subtitles
// to go beside its film under the film's own name; nothing for a file or a folder without a film.
// `laid` is what lies in it (`laid_of`).
tal::Task<Nested> nested_in_place(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, Vetting rules, std::shared_ptr<SieveMemory> memory, std::vector<tal::fs::Entry> laid) {
    if (!folder_like(entry)) co_return Nested{};

    const std::optional<tal::fs::Entry> film = largest_of(entry.where, laid);

    if (!film) co_return Nested{};

    std::set<std::string> taken = names_in(entry.where, laid);

    co_return co_await nested_of(files, entry.where, entry.where, std::string{film->where.stem()}, std::move(taken), std::move(rules), std::move(memory), std::move(laid));
}

// What the sieve `rules` says of each file of `entry` of a library as it lies (a folder walked
// through, or the file alone): each that the sieve keeps stays where it is (its target its own
// place), but subtitles in a folder of their own, which go beside the film (`nested`, as
// `nested_in_place` gives it); the rest with none. The place of each is its path under the folder,
// and of a picture its width when its head tells it (`head_read`, through `memory`). `laid` is what
// lies in the entry (`laid_of`).
tal::Task<std::vector<Sifted>> sifted_in_place(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, Vetting rules, std::shared_ptr<SieveMemory> memory, std::vector<tal::fs::Entry> laid,
                                               Nested nested) {
    std::vector<Sifted> made;

    for (const tal::fs::Entry& one : laid) {
        if (folder_like(one)) continue;

        const std::string place = folder_like(entry) ? under(entry.where, one.where) : std::string{one.where.name()};
        const FileHead head = co_await head_read(files, one, memory);
        const Vetted alone = vetted(place, head.bytes, rules);
        const Vetted said = alone.ground == Ground::playlist ? co_await vetted_beside(files, one.where, alone, files_of(laid)) : alone;

        made.push_back(Sifted{one.where, place, said, said.lot == Lot::kept ? one.where : tal::Path{}, head.wide});
    }

    for (const auto& [from, to] : nested.subtitles)
        for (Sifted& one : made)
            if (one.from.same(from)) one.to = to;

    co_return made;
}

// What the sieve `rules` says of each file of `one` coming into the library at `root` (of
// `library`), copied or moved (`kind`), in the order they would go, with the target of each that
// goes in (`shelving_of`, for this one alone). One that meets what is there and is to be skipped or
// thrown away is judged as it would go in. The year `now` bounds the years of names; the sieve
// reads through `memory`.
tal::Task<std::vector<Sifted>> sifted_of(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Operation::Kind kind, Arrival one, Vetting rules, std::shared_ptr<SieveMemory> memory,
                                         int now) {
    Operation::Shelving made;
    std::set<std::string> noted;
    std::vector<Sifted> seen;

    if (one.clash && (one.clash->settling == Settling::skip || one.clash->settling == Settling::discard)) one.clash->settling = Settling::replace;

    std::vector<Arrival> alone;

    std::vector<std::pair<tal::Path, tal::Path>> retargeted;

    alone.push_back(std::move(one));
    std::vector<Furnishing> lists;

    co_await place_all(files, root, library, kind, std::move(alone), now, tal::Port<tal::Clock>{}, made, noted, retargeted, lists, rules, memory);
    co_await sieve(files, root, std::move(rules), std::move(memory), kind == Operation::Kind::move, made, noted, seen, retargeted);

    co_return seen;
}

}
