#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/meta.hpp"
#include "twa/clash.hpp"
#include "proving.hpp"

// Weighing two files in a clash (`judged`): which one is better, on which grounds, and when they
// are other material; then the names when both stay: "(2)" beside, a version label in a library,
// and what is wrong with a typed name. All on descriptions built by hand, as the tags adapter would
// give them.

using namespace twa::shelf;

namespace {

namespace meta = talcite::meta;

using Kind = meta::Stream::Kind;

// A picture stream of the codec and size, with its depth and transfer when given.
meta::Stream picture(std::string codec, std::uint32_t wide, std::uint32_t high, std::optional<std::uint16_t> depth = std::nullopt,
                     std::optional<meta::Transfer> transfer = std::nullopt) {
    meta::Stream made;

    made.kind = Kind::video;
    made.codec = std::move(codec);
    made.width = wide;
    made.height = high;
    made.depth = depth;
    made.transfer = transfer;

    return made;
}

// A sound stream of the codec, channels and language.
meta::Stream voice(std::string codec, std::uint16_t channels, std::string language = "eng") {
    meta::Stream made;

    made.kind = Kind::audio;
    made.codec = std::move(codec);
    made.channels = channels;
    made.language = std::move(language);

    return made;
}

// A subtitle stream in the language.
meta::Stream subtitle(std::string language) {
    meta::Stream made;

    made.kind = Kind::subtitle;
    made.codec = "srt";
    made.language = std::move(language);

    return made;
}

// A file of the name and size that lasts `minutes` and has the streams.
Look film(std::string name, std::uintmax_t size, double minutes, std::vector<meta::Stream> streams) {
    Look made;

    made.name = talcite::fs::from_string(name);
    made.size = size;

    meta::Description told;

    told.properties.duration = std::chrono::milliseconds{static_cast<std::int64_t>(minutes * 60000)};
    told.streams = std::move(streams);
    made.told = std::move(told);

    return made;
}

// A sound file: one stream of the codec with its rate, depth and bitrate, lasting `seconds`, with
// a title and an artist in Vorbis comments when given.
Look song(std::string codec, std::uint32_t rate, std::optional<std::uint16_t> depth, std::uint32_t bitrate, double seconds,
          std::string title = {}, std::string artist = {}) {
    Look made;

    made.name = talcite::fs::from_string("01 - In the Flesh." + codec);

    meta::Stream sound = voice(codec, 2);

    sound.rate = rate;
    sound.depth = depth;
    sound.bitrate = bitrate;

    meta::Description told;

    told.properties.duration = std::chrono::milliseconds{static_cast<std::int64_t>(seconds * 1000)};
    told.properties.bitrate = bitrate;
    told.streams = {sound};

    if (!title.empty()) told.fields.push_back(meta::Field{meta::Scheme::vorbis, "TITLE", title});

    if (!artist.empty()) told.fields.push_back(meta::Field{meta::Scheme::vorbis, "ARTIST", artist});

    made.told = std::move(told);

    return made;
}

}

// The rung of a picture by the larger of its width and its height at 16:9: a letterboxed 1920×800
// and a 4:3 1440×1080 stand on 1080p; under 720p the height tells PAL from NTSC.
TRIAL("Clash: the rung of a picture") {
    const auto of = [](std::uint32_t wide, std::uint32_t high) { return rung(picture("hevc", wide, high)).value_or("?"); };

    same(of(3840, 2160), std::string{"2160p"});
    same(of(3840, 1600), std::string{"2160p"});
    same(of(2560, 1440), std::string{"1440p"});
    same(of(1920, 1080), std::string{"1080p"});
    same(of(1920, 800), std::string{"1080p"});
    same(of(1440, 1080), std::string{"1080p"});
    same(of(1280, 720), std::string{"720p"});
    same(of(720, 576), std::string{"576p"});
    same(of(720, 480), std::string{"480p"});
    ought(!rung(meta::Stream{}).has_value());
}

// A film weighed against another of the same running time: the first ground on which one leads
// decides (here the rung), and the verdict lists every ground of the winner in order, and those of
// the other side apart. A bitrate does not count across codecs, a depth not without both depths.
TRIAL("Clash: a better picture wins, with all its grounds and the other side's") {
    const Look incoming = film("Heat.1995.2160p.mkv", 24'100'000'000, 170,
                               {picture("hevc", 3840, 2160, 10, meta::Transfer::pq), voice("truehd", 8), voice("ac3", 6, "pol"), subtitle("pol"),
                                subtitle("eng")});
    const Look present = film("Heat (1995).mkv", 8'200'000'000, 170, {picture("h264", 1920, 1080), voice("dts", 6), subtitle("eng")});

    const Weighing made = judged(incoming, present, std::nullopt);

    ought(made.way == Weighing::Way::better);
    ought(made.side == Side::incoming);
    ought(made.grounds == (std::vector<Ground>{Ground::resolution, Ground::light, Ground::lossless, Ground::channels, Ground::voices,
                                               Ground::subtitles}));
    ought(made.against.empty());
    ought(ahead(Ground::pace, incoming, present) == Side::neither);
    ought(ahead(Ground::depth, incoming, present) == Side::neither);

    // The old one has a Polish voice and English subtitles the new one lacks: still the better
    // picture, with those against.
    Look polish = present;

    polish.told->streams.push_back(voice("ac3", 2, "pol"));

    const Look english = film("Heat.1995.2160p.mkv", 24'100'000'000, 170, {picture("hevc", 3840, 2160, 10), voice("truehd", 8)});
    const Weighing other = judged(english, polish, std::nullopt);

    ought(other.way == Weighing::Way::better && other.side == Side::incoming);
    ought(other.against == (std::vector<Ground>{Ground::voices, Ground::subtitles}));

    // Subtitles in a file beside count as the film's.
    Look beside = present;

    beside.beside = {"pol"};

    ought(ahead(Ground::subtitles, incoming, beside) == Side::neither);
}

// A bitrate leads only between the same codec at the same rung, and only when it is more than 15%
// higher; then it decides between two otherwise equal files.
TRIAL("Clash: a bitrate counts only at the same codec and rung, when clearly higher") {
    const auto at = [](std::uintmax_t size, std::string codec = "h264") {
        return film("Alien.1979.mkv", size, 117, {picture(std::move(codec), 1920, 1080), voice("dts", 6)});
    };

    const Weighing richer = judged(at(13'000'000'000), at(10'000'000'000), std::nullopt);

    ought(richer.way == Weighing::Way::better && richer.side == Side::incoming);
    ought(richer.grounds == std::vector<Ground>{Ground::pace});

    ought(judged(at(10'500'000'000), at(10'000'000'000), std::nullopt).way == Weighing::Way::equal);
    ought(judged(at(4'000'000'000, "hevc"), at(10'000'000'000), std::nullopt).way == Weighing::Way::equal);
    ought(judged(at(10'000'000'000), at(13'000'000'000), std::nullopt).side == Side::present);
}

// Other material is not weighed: films a minute apart are another cut, sound files three seconds
// apart or with another title or artist another recording. The same bytes are one file twice.
TRIAL("Clash: other material, and the same bytes") {
    const Look cut = film("Heat.1995.Directors.Cut.mkv", 26'700'000'000, 188, {picture("hevc", 3840, 2160)});
    const Look theatrical = film("Heat (1995).mkv", 24'100'000'000, 170, {picture("hevc", 3840, 2160)});

    const Weighing apart = judged(cut, theatrical, std::nullopt);

    ought(apart.way == Weighing::Way::apart);
    ought(apart.gap == std::chrono::seconds{18 * 60});
    ought(!apart.retagged);

    ought(judged(film("a.mkv", 1, 100.5, {picture("h264", 1920, 1080)}), film("b.mkv", 1, 100, {picture("h264", 1920, 1080)}), std::nullopt).way ==
          Weighing::Way::equal);

    const Weighing live = judged(song("flac", 44100, 16, 900'000, 199, "In the Flesh?", "Pink Floyd"),
                                song("flac", 44100, 16, 900'000, 199, "In the Flesh (live)", "Pink Floyd"), std::nullopt);

    ought(live.way == Weighing::Way::apart && live.retagged);

    ought(judged(song("mp3", 44100, std::nullopt, 320'000, 199, "In the Flesh?"), song("mp3", 44100, std::nullopt, 320'000, 199, "in the flesh?"),
                 std::nullopt)
              .way == Weighing::Way::equal);

    ought(judged(song("mp3", 44100, std::nullopt, 320'000, 199), song("mp3", 44100, std::nullopt, 320'000, 195), std::nullopt).way ==
          Weighing::Way::apart);

    ought(judged(cut, theatrical, true).way == Weighing::Way::identical);
}

// Sound files: lossless before lossy, then the depth and the sampling of two lossless ones, the
// bitrate of the same lossy codec, the cover. Two lossy codecs are not weighed by bitrate.
TRIAL("Clash: sound files by losslessness, depth, sampling, bitrate and cover") {
    const Look studio = song("flac", 96000, 24, 2'304'000, 199);
    const Look disc = song("flac", 44100, 16, 900'000, 199);
    const Look high = song("mp3", 44100, std::nullopt, 320'000, 199);
    const Look low = song("mp3", 44100, std::nullopt, 128'000, 199);
    const Look aac = song("aac", 44100, std::nullopt, 256'000, 199);

    const Weighing best = judged(studio, high, std::nullopt);

    ought(best.way == Weighing::Way::better && best.side == Side::incoming);
    ought(best.grounds == std::vector<Ground>{Ground::lossless});

    ought(judged(studio, disc, std::nullopt).grounds == (std::vector<Ground>{Ground::depth, Ground::sampling}));
    ought(judged(low, high, std::nullopt).side == Side::present);
    ought(judged(low, high, std::nullopt).grounds == std::vector<Ground>{Ground::pace});
    ought(judged(aac, high, std::nullopt).way == Weighing::Way::equal);

    Look covered = high;

    covered.told->pictures.push_back(meta::Picture{meta::Role::front, "image/jpeg", "", 1000});

    ought(judged(covered, high, std::nullopt).grounds == std::vector<Ground>{Ground::cover});
    ought(medium_of(studio) == Medium::audio);
}

// Files that are neither videos nor sounds, or of two kinds, have only facts: which is newer, which
// is larger.
TRIAL("Clash: other files have only facts") {
    Look fresh;

    fresh.name = "sprawozdanie-3.pdf";
    fresh.size = 1'840'000;
    fresh.changed = std::chrono::sys_seconds{std::chrono::seconds{2'000'000'000}};

    Look old = fresh;

    old.size = 1'620'000;
    old.changed = std::chrono::sys_seconds{std::chrono::seconds{1'999'700'000}};

    const Weighing made = judged(fresh, old, std::nullopt);

    ought(made.way == Weighing::Way::facts);
    ought(medium_of(fresh) == Medium::other);
    ought(ahead(Ground::newer, fresh, old) == Side::incoming);
    ought(ahead(Ground::larger, old, fresh) == Side::present);
    ought(ahead(Ground::newer, fresh, fresh) == Side::neither);
    ought(judged(fresh, song("mp3", 44100, std::nullopt, 128'000, 10), std::nullopt).way == Weighing::Way::facts);
    ought(judged(fresh, fresh, true).way == Weighing::Way::identical);
}

// Beside the old file the new one gets " (2)" before the extension, as Windows Explorer names it,
// or the next free number; letter case does not tell names apart.
TRIAL("Clash: a name beside, numbered as in Explorer") {
    same(numbered_aside("Heat.mkv", std::vector<std::string>{"Heat.mkv"}), std::string{"Heat (2).mkv"});
    same(numbered_aside("Heat.mkv", std::vector<std::string>{"Heat.mkv", "heat (2).MKV"}), std::string{"Heat (3).mkv"});
    same(numbered_aside("Notatki", std::vector<std::string>{}), std::string{"Notatki (2)"});
    same(numbered_aside("archiwum.tar.gz", std::vector<std::string>{}), std::string{"archiwum.tar (2).gz"});
}

// The label of another version in a library: the edition the name says, spelled as a label, else
// the rung of the picture, else the release tag of the name, else "2".
TRIAL("Clash: the label of another version") {
    const auto named = [](std::string name, std::vector<meta::Stream> streams = {}) {
        return version_label(film(std::move(name), 1, 100, std::move(streams)));
    };

    same(named("Heat.1995.Directors.Cut.2160p.mkv", {picture("hevc", 3840, 2160)}), std::string{"Director's Cut"});
    same(named("Heat (1995) Director's Cut.mkv"), std::string{"Director's Cut"});
    same(named("Blade.Runner.1982.Final.Cut.mkv"), std::string{"Final Cut"});
    same(named("Aliens.1986.Special.Edition.mkv"), std::string{"Special Edition"});
    same(named("Heat.1995.mkv", {picture("hevc", 3840, 2160)}), std::string{"2160p"});
    same(named("Heat.1995.BluRay.x264-GRP.mkv"), std::string{"BluRay"});
    same(named("Heat.mkv"), std::string{"2"});
}

// A typed name is checked as it is typed: an empty one, one a system refuses, one taken (without
// letter case) and another extension anywhere; in a film library also an extra, a part and a name
// that does not start with the folder's; Plex loses the history of a present film renamed. The
// first five keep the name from being used.
TRIAL("Clash: the flaws of a typed name") {
    const Naming plain{false, false, twa::shelf::Layout::neutral, "Nowe", "Heat.mkv", false};
    const std::vector<std::string> taken{"Heat.mkv", "Heat (2).mkv"};

    ought(flaws("Heat (3).mkv", plain, taken).empty());
    ought(flaws("  ", plain, taken) == std::vector<Flaw>{Flaw::empty});
    ought(flaws("Heat: 1995.mkv", plain, taken) == std::vector<Flaw>{Flaw::unportable});
    ought(flaws("heat (2).MKV", plain, taken) == std::vector<Flaw>{Flaw::taken});
    ought(flaws("Heat (3).mp4", plain, taken) == std::vector<Flaw>{Flaw::ending});
    ought(flaws("Heat - trailer.mkv", plain, taken).empty());

    const Naming library{true, true, twa::shelf::Layout::jellyfin, "Heat (1995)", "Heat.1995.2160p.mkv", false};
    const std::vector<std::string> shelf{"Heat (1995).mkv"};

    ought(flaws("Heat (1995) - 2160p.mkv", library, shelf).empty());
    ought(flaws("Heat (1995) - trailer.mkv", library, shelf) == std::vector<Flaw>{Flaw::extra});
    ought(flaws("Heat (1995) - pt1.mkv", library, shelf) == std::vector<Flaw>{Flaw::part});
    ought(flaws("Gorączka 2160p.mkv", library, shelf) == std::vector<Flaw>{Flaw::unprefixed});

    const Naming plex{true, true, twa::shelf::Layout::plex, "Heat (1995)", "Heat (1995).mkv", true};

    ought(flaws("Heat (1995).mkv", plex, std::vector<std::string>{}).empty());
    ought(flaws("Heat (1995) - 1080p.mkv", plex, std::vector<std::string>{}) == std::vector<Flaw>{Flaw::forgetful});

    const Naming coming{true, true, twa::shelf::Layout::plex, "Heat (1995)", "Heat.1995.2160p.mkv", false};

    ought(flaws("Heat (1995) - 2160p.mkv", coming, std::vector<std::string>{}).empty());

    const Naming album{true, false, twa::shelf::Layout::jellyfin, "The Wall (1979)", "01 - In the Flesh.flac", false};

    ought(flaws("01 - In the Flesh (2).flac", album, std::vector<std::string>{}).empty());

    for (const Flaw one : {Flaw::empty, Flaw::unportable, Flaw::taken, Flaw::extra, Flaw::part}) ought(blocking(one));

    for (const Flaw one : {Flaw::ending, Flaw::unprefixed, Flaw::forgetful}) ought(!blocking(one));
}

// A language in any of its spellings is one language to a comparison: two letters, three of
// either kind of ISO 639-2, a region after it; an unknown code stays as written, and "und" is none.
// So "pl" subtitles beside a film and a "pol" track inside another are the same subtitles.
TRIAL("Clash: languages compare in every spelling") {
    same(tongue("pl"), std::string{"pol"});
    same(tongue("POL"), std::string{"pol"});
    same(tongue("pl-PL"), std::string{"pol"});
    same(tongue("deu"), std::string{"ger"});
    same(tongue("de"), std::string{"ger"});
    same(tongue("zh_CN"), std::string{"chi"});
    same(tongue("tlh"), std::string{"tlh"});
    same(tongue("und"), std::string{});
    same(tongue(""), std::string{});

    Look mine = film("Heat.mkv", 1000, 170, {picture("h264", 1920, 1080), voice("ac3", 6, "eng"), subtitle("pol")});
    Look theirs = film("Heat.mkv", 1000, 170, {picture("h264", 1920, 1080), voice("ac3", 6, "en")});

    theirs.beside = {"pl"};

    same(ahead(Ground::subtitles, mine, theirs), Side::neither);
    same(ahead(Ground::voices, mine, theirs), Side::neither);
}

// The subtitles beside a film are the subtitle files that continue its stem after a dot, by the
// first word before the extension that names a language; a subtitle of a longer stem or without a
// language says nothing, and every language counts once.
TRIAL("Clash: the languages of the subtitles beside a film") {
    std::vector<std::filesystem::path> around;

    for (const char* name : {"Heat.mkv", "Heat.pl.srt", "heat.ENG.forced.srt", "Heat.forced.de.ass", "Heat.srt", "Heat-2.fr.srt", "Heat.pol.sub",
                             "Heat.pl.nfo", "Other.it.srt"})
        around.push_back(talcite::fs::from_string(name));

    const std::vector<std::string> found = beside_of(talcite::fs::from_string("Heat.mkv"), around);

    const std::vector<std::string> wanted{"pol", "eng", "ger"};

    same(found, wanted);
}
