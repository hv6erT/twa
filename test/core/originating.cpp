#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/layout.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "origin.hpp"
#include "properties.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "sheet.hpp"

// W8r: where a film most likely comes from, by its streams alone: each degree of the scale by its
// signs, no guess when the signs are weak or say different things, the row of the sheet with its
// hedge and the chip of the head with its faint lead, and the card showing both over a Matroska
// file put together here.

namespace {

using namespace std::chrono_literals;
using tal::Path;
using tal::meta::Description;
using tal::meta::Stream;
using tal::testing::Scene;
using twa::Origin;
using twa::trial::Desk;
namespace said = twa::said;

// A picture of `codec`, `wide` by `high`.
Stream picture(std::string codec, std::uint32_t wide, std::uint32_t high) {
    Stream made;

    made.kind = Stream::Kind::video;
    made.codec = std::move(codec);
    made.width = wide;
    made.height = high;

    return made;
}

// A picture of `codec`, `wide` by `high`, encoded anew by x264.
Stream encoded(std::string codec, std::uint32_t wide, std::uint32_t high) {
    Stream made = picture(std::move(codec), wide, high);

    made.encoder = "x264 164";
    made.settings = "crf=18";

    return made;
}

// A sound of `codec`, of `bitrate` when given.
Stream sound(std::string codec, std::optional<std::uint32_t> bitrate = std::nullopt) {
    Stream made;

    made.kind = Stream::Kind::audio;
    made.codec = std::move(codec);
    made.bitrate = bitrate;

    return made;
}

// Subtitles of `codec`.
Stream words(std::string codec) {
    Stream made;

    made.kind = Stream::Kind::subtitle;
    made.codec = std::move(codec);

    return made;
}

// A film of `streams`, two hours long, written by `application`.
Description film(std::vector<Stream> streams, std::string application = {}) {
    Description made;

    made.type = "video/x-matroska";
    made.streams = std::move(streams);
    made.properties.duration = 7'200'000ms;
    made.container = tal::meta::Container{};
    made.container->format = "Matroska";
    made.container->application = std::move(application);

    return made;
}

// `one` with Dolby Vision of `profile`.
Stream visioned(Stream one, std::uint8_t profile) {
    one.dolby_vision = tal::meta::DolbyVision{};
    one.dolby_vision->profile = profile;

    return one;
}

// `one` with the bitrate `bits`.
Stream bitrated(Stream one, std::uint32_t bits) {
    one.bitrate = bits;

    return one;
}

// The entry of a film of 18 GB.
tal::fs::Entry film_entry() {
    tal::fs::Entry made;

    made.where = Path{"/home/film.mkv"};
    made.type = tal::fs::Type::file;
    made.size = 18'000'000'000;

    return made;
}

// The source of a sheet of the film `one`, in the entry `film_entry`.
twa::SheetSource source_of(const Description& one) {
    twa::SheetSource made;

    made.entry = film_entry();
    made.described = &one;

    return made;
}

// The row `key` of `sheet`, or an empty one with that key not there.
twa::SheetRow row_of(const twa::PropertySheet& sheet, std::string_view key) {
    if (const twa::SheetRow* found = twa::row_in(sheet, std::string{key})) return *found;

    return twa::SheetRow{};
}

// An element of EBML: its id (as many bytes as it has) and its body, with its size in eight bytes.
std::string element(std::uint32_t id, const std::string& body) {
    std::string made;
    bool begun = false;

    for (int shift = 24; shift >= 0; shift -= 8) {
        const auto byte = static_cast<char>((id >> shift) & 0xFF);

        if (byte != 0 || begun) {
            made += byte;
            begun = true;
        }
    }

    made += '\x01';

    for (int shift = 48; shift >= 0; shift -= 8) made += static_cast<char>((body.size() >> shift) & 0xFF);

    return made + body;
}

// An element of EBML of the unsigned `value`, in four bytes.
std::string number(std::uint32_t id, std::uint32_t value) {
    std::string body;

    for (int shift = 24; shift >= 0; shift -= 8) body += static_cast<char>((value >> shift) & 0xFF);

    return element(id, body);
}

// An element of EBML of the float `value`, in eight bytes.
std::string decimal(std::uint32_t id, double value) {
    std::uint64_t bits = 0;
    std::string body;

    std::memcpy(&bits, &value, sizeof bits);

    for (int shift = 56; shift >= 0; shift -= 8) body += static_cast<char>((bits >> shift) & 0xFF);

    return element(id, body);
}

// A Matroska file of a film repacked from a disc as far as its headers tell: HEVC of 1920×1080 and
// TrueHD in eight channels, written by MakeMKV, five seconds long, without frames.
std::string repacked_mkv() {
    const std::string head = element(0x1A45DFA3, number(0x4286, 1) + number(0x42F7, 1) + number(0x42F2, 4) + number(0x42F3, 8) + element(0x4282, "matroska") +
                                                     number(0x4287, 4) + number(0x4285, 2));
    const std::string info = element(0x1549A966, number(0x2AD7B1, 1'000'000) + decimal(0x4489, 5000.0) + element(0x4D80, "libebml") + element(0x5741, "MakeMKV v1.17.7"));
    const std::string shown = element(0xAE, number(0xD7, 1) + number(0x73C5, 1) + number(0x83, 1) + element(0x86, "V_MPEGH/ISO/HEVC") + element(0xE0, number(0xB0, 1920) + number(0xBA, 1080)));
    const std::string heard = element(0xAE, number(0xD7, 2) + number(0x73C5, 2) + number(0x83, 2) + element(0x86, "A_TRUEHD") + element(0xE1, decimal(0xB5, 48000.0) + number(0x9F, 8)));

    return head + element(0x18538067, info + element(0x1654AE6B, shown + heard));
}

}

// W8r. Each degree by its signs. A DVD: MPEG-2 or drawn subtitles of standard definition, or a
// picture of 720 encoded anew; a service's file of standard definition sounding as services do.
// HDTV: interlaced, MPEG-2 in high definition, or the sound MP2. A disc repacked: not encoded anew,
// with a sound without loss, DTS, AC-3 of 640 kb/s, PGS, Dolby Vision 7, MakeMKV, or the bitrate of
// a disc. Encoded anew, by x264 or by an encoder ffmpeg names (a graphics card's, AV1's), from a
// disc by the sound or subtitles of one, from a service by E-AC-3 or WebVTT. A service's as given:
// AV1 or VP9, Dolby Vision 5 or 8, E-AC-3 or AAC, subtitles of a service, even segments by x264's
// settings, or a lower bitrate. The names are those of the scale.
TRIAL("Origin: each degree by its signs") {
    using Got = std::optional<Origin>;

    SAME(twa::origin_of(film({picture("mpeg2", 720, 576), sound("ac3", 448'000)})), Got{Origin::dvd});
    SAME(twa::origin_of(film({picture("h264", 720, 480), words("vobsub")})), Got{Origin::dvd});
    SAME(twa::origin_of(film({encoded("h264", 720, 432), sound("ac3", 448'000)})), Got{Origin::dvd});

    Stream anamorphic = encoded("h264", 704, 576);

    anamorphic.aspect = tal::meta::Ratio{16, 9};

    SAME(twa::origin_of(film({anamorphic})), Got{Origin::dvd});
    SAME(twa::origin_of(film({picture("h264", 640, 480), sound("aac")})), Got{Origin::web_dl});

    Stream interlaced = picture("h264", 1920, 1080);

    interlaced.scan = tal::meta::Scan::interlaced;

    SAME(twa::origin_of(film({interlaced, sound("ac3", 384'000)})), Got{Origin::hdtv});
    SAME(twa::origin_of(film({picture("mpeg2", 1920, 1080)})), Got{Origin::hdtv});
    SAME(twa::origin_of(film({picture("h264", 1280, 720), sound("mp2")})), Got{Origin::hdtv});

    SAME(twa::origin_of(film({picture("hevc", 3840, 2160), sound("truehd")})), Got{Origin::remux});
    SAME(twa::origin_of(film({picture("h264", 1920, 1080), sound("dts")})), Got{Origin::remux});
    SAME(twa::origin_of(film({picture("h264", 1920, 1080), sound("ac3", 640'000)})), Got{Origin::remux});
    SAME(twa::origin_of(film({picture("h264", 1920, 1080), words("pgs")})), Got{Origin::remux});
    SAME(twa::origin_of(film({visioned(picture("hevc", 3840, 2160), 7)})), Got{Origin::remux});
    SAME(twa::origin_of(film({picture("h264", 1920, 1080)}, "MakeMKV v1.17.7")), Got{Origin::remux});
    SAME(twa::origin_of(film({bitrated(picture("h264", 1920, 1080), 28'000'000), sound("ac3", 448'000)})), Got{Origin::remux});
    SAME(twa::origin_of(film({bitrated(picture("hevc", 3840, 2160), 58'000'000)})), Got{Origin::remux});

    SAME(twa::origin_of(film({encoded("h264", 1920, 800), sound("dts")})), Got{Origin::bluray});
    SAME(twa::origin_of(film({encoded("h264", 1920, 800), sound("aac"), words("pgs")})), Got{Origin::bluray});
    SAME(twa::origin_of(film({encoded("h264", 1920, 800), sound("ac3", 640'000)})), Got{Origin::bluray});
    SAME(twa::origin_of(film({encoded("h264", 1920, 800), sound("eac3", 640'000)})), Got{Origin::web_rip});
    SAME(twa::origin_of(film({encoded("h264", 1920, 800), sound("aac"), words("webvtt")})), Got{Origin::web_rip});

    Stream handbraked = picture("h264", 1920, 800);

    SAME(twa::origin_of(film({handbraked, sound("dts")}, "HandBrake 1.8.0 2024061200")), Got{Origin::bluray});

    Stream by_card = bitrated(picture("hevc", 1920, 1080), 6'000'000);

    by_card.encoder = "Lavc60.31.102 hevc_nvenc";

    SAME(twa::origin_of(film({by_card, sound("eac3", 640'000)})), Got{Origin::web_rip});
    SAME(twa::origin_of(film({by_card, sound("dts")})), Got{Origin::bluray});

    Stream anew = picture("av1", 1920, 1080);

    anew.encoder = "Lavc60.31.102 libsvtav1";

    SAME(twa::origin_of(film({anew, sound("eac3")})), Got{Origin::web_rip});
    SAME(twa::origin_of(film({anew, sound("dts")})), Got{Origin::bluray});

    Stream even = encoded("h264", 1920, 1080);

    even.settings = "cabac=1 / ref=3 / keyint=48 / keyint_min=25 / scenecut=0 / rc=2pass";

    SAME(twa::origin_of(film({even, sound("eac3", 640'000)})), Got{Origin::web_dl});
    SAME(twa::origin_of(film({even, sound("aac")})), Got{Origin::web_dl});

    even.settings = "keyint=250 / keyint_min=25 / scenecut=0";

    SAME(twa::origin_of(film({even, sound("eac3", 640'000)})), Got{Origin::web_rip});

    even.settings = "keyint=48 / keyint_min=25 / scenecut=40";

    SAME(twa::origin_of(film({even, sound("eac3", 640'000)})), Got{Origin::web_rip});

    SAME(twa::origin_of(film({picture("av1", 1920, 1080)})), Got{Origin::web_dl});
    SAME(twa::origin_of(film({picture("vp9", 3840, 2160)})), Got{Origin::web_dl});
    SAME(twa::origin_of(film({visioned(picture("hevc", 3840, 2160), 5)})), Got{Origin::web_dl});
    SAME(twa::origin_of(film({visioned(picture("hevc", 3840, 2160), 8)})), Got{Origin::web_dl});
    SAME(twa::origin_of(film({picture("h264", 1920, 1080), sound("eac3", 768'000)})), Got{Origin::web_dl});
    SAME(twa::origin_of(film({picture("h264", 1920, 1080), sound("aac")})), Got{Origin::web_dl});
    SAME(twa::origin_of(film({picture("h264", 1920, 1080), words("ttml")})), Got{Origin::web_dl});
    SAME(twa::origin_of(film({bitrated(picture("h264", 1920, 1080), 7'500'000), sound("ac3", 384'000)})), Got{Origin::web_dl});
    SAME(twa::origin_of(film({bitrated(picture("hevc", 3840, 2160), 24'000'000)})), Got{Origin::web_dl});

    Stream counted = picture("h264", 1920, 1080);

    counted.bytes = 6'750'000'000;

    SAME(twa::origin_of(film({counted})), Got{Origin::web_dl});

    SAME(std::string{twa::origin_named(Origin::remux)}, std::string{"Remux"});
    SAME(std::string{twa::origin_named(Origin::bluray)}, std::string{"BluRay"});
    SAME(std::string{twa::origin_named(Origin::web_dl)}, std::string{"WEB-DL"});
    SAME(std::string{twa::origin_named(Origin::web_rip)}, std::string{"WEBRip"});
    SAME(std::string{twa::origin_named(Origin::hdtv)}, std::string{"HDTV"});
    SAME(std::string{twa::origin_named(Origin::dvd)}, std::string{"DVD"});
}

// W8r. No guess: without a picture or its size; standard definition encoded anew at another width
// without anamorphosis, or not encoded with nothing of a service; encoded anew with nothing of a
// disc or a service, AAC and AC-3 of 448 kb/s being anyone's, or with both; not encoded with signs
// of a disc and of a service, or with nothing to tell, or with the bitrate of a disc and the sound
// of a service.
TRIAL("Origin: weak or contradicting signs give no guess") {
    SAME(twa::origin_of(film({sound("flac")})), std::optional<Origin>{});
    SAME(twa::origin_of(film({Stream{}})), std::optional<Origin>{});
    SAME(twa::origin_of(film({encoded("h264", 640, 360), sound("aac")})), std::optional<Origin>{});
    SAME(twa::origin_of(film({picture("h264", 640, 480), sound("ac3", 448'000)})), std::optional<Origin>{});
    SAME(twa::origin_of(film({encoded("hevc", 1920, 1080), sound("aac")})), std::optional<Origin>{});

    Stream anew = picture("av1", 1920, 1080);

    anew.encoder = "Lavc60.31.102 libsvtav1";

    SAME(twa::origin_of(film({anew, sound("opus")})), std::optional<Origin>{});
    SAME(twa::origin_of(film({encoded("hevc", 1920, 1080), sound("ac3", 448'000)})), std::optional<Origin>{});
    SAME(twa::origin_of(film({encoded("hevc", 1920, 1080), sound("dts"), sound("eac3")})), std::optional<Origin>{});
    SAME(twa::origin_of(film({visioned(picture("hevc", 3840, 2160), 5), words("pgs")})), std::optional<Origin>{});
    SAME(twa::origin_of(film({picture("h264", 1920, 1080), sound("ac3", 448'000)})), std::optional<Origin>{});
    SAME(twa::origin_of(film({bitrated(picture("h264", 1920, 1080), 28'000'000), sound("eac3")})), std::optional<Origin>{});
}

// W8r. The sheet of a film: under the bitrate the row Origin, read only, its value the degree with
// "probably" as its hedge, and the head's last chip the degree after a faint "≈"; without a guess
// the row has no value and no hedge, and there is no chip; a file without a picture has no row.
// Two films: the degree they share, hedged; two of different degrees each with how many.
TRIAL("Origin: the row of the sheet with its hedge, the chip of the head") {
    const Description disc = film({picture("hevc", 3840, 2160), sound("truehd")});
    const Description unknown = film({encoded("hevc", 1920, 1080), sound("aac")});
    const Description service = film({picture("h264", 1920, 1080), sound("eac3", 768'000)});
    const Description heard = film({sound("flac")});
    const twa::PropertySheet sheet = twa::sheet_of(source_of(disc));
    const twa::SheetRow row = row_of(sheet, "general.origin");

    SAME(row.label, said::origin::name());
    SAME(row.value, std::string{"Remux"});
    SAME(row.hedge, said::origin::probably());
    OUGHT(row.kind == twa::RowKind::read);
    SAME(sheet.head.chips.back(), (twa::SheetChip{"Remux", false, false, said::origin::guess()}));

    const std::vector<twa::SheetGroup>& groups = sheet.sections.front().groups;
    std::vector<std::string> keys;

    for (const twa::SheetRow& one : groups.front().rows) keys.push_back(one.key);

    const auto bitrate = std::find(keys.begin(), keys.end(), "general.bitrate");

    OUGHT(bitrate != keys.end() && std::next(bitrate) != keys.end() && *std::next(bitrate) == "general.origin");

    const twa::PropertySheet blank = twa::sheet_of(source_of(unknown));

    SAME(row_of(blank, "general.origin").key, std::string{"general.origin"});
    OUGHT(row_of(blank, "general.origin").value.empty() && row_of(blank, "general.origin").hedge.empty());
    OUGHT(std::none_of(blank.head.chips.begin(), blank.head.chips.end(), [](const twa::SheetChip& one) { return !one.lead.empty(); }));
    OUGHT(row_of(twa::sheet_of(source_of(heard)), "general.origin").key.empty());

    const twa::PropertySheet both = twa::sheet_of(std::vector<twa::SheetSource>{source_of(disc), source_of(disc)});

    SAME(row_of(both, "general.origin").value, std::string{"Remux"});
    SAME(row_of(both, "general.origin").hedge, said::origin::probably());

    const twa::PropertySheet mixed = twa::sheet_of(std::vector<twa::SheetSource>{source_of(disc), source_of(service)});

    OUGHT(row_of(mixed, "general.origin").value.find("Remux") != std::string::npos && row_of(mixed, "general.origin").value.find("WEB-DL") != std::string::npos);
    SAME(row_of(mixed, "general.origin").hedge, said::origin::probably());
}

// W8r. The card over a Matroska file of a disc repacked: the head's chip "≈ Remux" with ≈ in
// another ink than the degree, which is bold, the row Origin "Remux probably" with "probably" in another ink than
// "Remux".
TRIAL("Origin: the card shows the degree, hedged") {
    Desk desk;
    Scene scene{{.screen = {120, 40}}};

    desk.write_file("/home/film.mkv", repacked_mkv());

    tal::Document document{scene.time()};
    auto& layers = document.children().add<tal::Layers>();
    auto screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                                tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});

    (void)layers.open(screen);
    scene.show(document);
    screen->begin();
    QUIETED(desk.loop);
    scene.wait(0ms);
    dynamic_cast<twa::FolderCard&>(*screen->workspace().panes()[0]->card()).point("film.mkv");
    screen->commands().find("properties")->run();
    QUIETED(desk.loop);
    scene.wait(0ms);
    QUIETED(desk.loop);

    auto& card = dynamic_cast<twa::PropertiesCard&>(*screen->workspace().panes()[1]->card());

    card.set_sieving(twa::Sieving{});
    QUIETED(desk.loop);
    scene.wait(0ms);

    const std::optional<tal::Spot> chip = scene.where(said::origin::guess() + " Remux");

    OUGHT(chip.has_value());

    if (chip) OUGHT(scene.at(*chip).look.ink != scene.at({chip->x + 2, chip->y}).look.ink && scene.at({chip->x + 2, chip->y}).look.bold && !scene.at(*chip).look.bold);

    const std::optional<tal::Spot> row = scene.where("Remux " + said::origin::probably());

    OUGHT(row.has_value());

    if (row) OUGHT(scene.at(*row).look.ink != scene.at({row->x + 6, row->y}).look.ink);

    OUGHT(scene.where(said::origin::name()).has_value());
}
