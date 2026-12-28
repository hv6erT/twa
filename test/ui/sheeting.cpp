#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "tal/archive.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "imdb.hpp"
#include "info.hpp"
#include "itemforms.hpp"
#include "journal.hpp"
#include "languagenames.hpp"
#include "library.hpp"
#include "mediasaid.hpp"
#include "nfo.hpp"
#include "options.hpp"
#include "properties.hpp"
#include "report.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "sheet.hpp"
#include "sieve.hpp"
#include "spinner.hpp"
#include "card.hpp"
#include "workspace.hpp"

// W3b: the card of media properties. Its sheet is made from descriptions put together here, as
// the readers would give them for a film from mkvmerge (HDR10, two sounds, subtitles, chapters, an
// attached cover) and for an item of a library with its description and numbers; the filter and
// its switches are tried on that sheet rule by rule. The card itself is tried on a screen, over a
// file written by ffmpeg (two seconds of FFV1, two FLAC sounds, Polish and English, SubRip in
// Polish, the title "Stary" and two chapters) read by tal::meta as any file is.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::PropertyFilter;
using twa::PropertySheet;
using twa::RowKind;
using twa::SheetRow;
using twa::Sieving;
using twa::trial::Desk;
namespace said = twa::said;

// A film as mkvmerge writes one: HEVC in HDR10 (BT.2020, a mastering display and light levels)
// with its encoder, TrueHD Atmos in English (the default), AC-3 in Polish named "Lektor", SubRip in
// Polish (forced), two chapters and a cover.
tal::meta::Description film() {
    using tal::meta::Stream;

    tal::meta::Description made;
    Stream picture{Stream::Kind::video, "hevc", "", "", 3840, 1600, 10, tal::meta::Transfer::pq};
    Stream atmos{Stream::Kind::audio, "truehd", "eng", "", std::nullopt, std::nullopt, std::nullopt, std::nullopt, 8};
    Stream lector{Stream::Kind::audio, "ac3", "pol", "Lektor", std::nullopt, std::nullopt, std::nullopt, std::nullopt, 6};
    Stream words{Stream::Kind::subtitle, "srt", "pl-PL"};

    picture.profile = "Main 10@L5.1@High";
    picture.frame_rate = tal::meta::Ratio{24000, 1001};
    picture.aspect = tal::meta::Ratio{12, 5};
    picture.chroma = "4:2:0";
    picture.encoder = "x265 3.5+1";
    picture.codec_id = "V_MPEGH/ISO/HEVC";
    picture.bytes = 55'200'000'000;
    picture.colour = tal::meta::Colour{.primaries = 9, .transfer = 16, .matrix = 9, .full_range = false, .brightest_content = 1003, .brightest_frame = 241,
                                       .mastering = tal::meta::Mastering{.primaries = {{{0.708, 0.292}, {0.170, 0.797}, {0.131, 0.046}}}, .white = {0.3127, 0.329}, .darkest = 0.0001, .brightest = 1000}};
    picture.settings = "crf=16";
    picture.by_default = true;
    atmos.commercial = "Dolby TrueHD with Dolby Atmos";
    atmos.rate = 48000;
    atmos.depth = 24;
    atmos.bitrate = 4'612'000;
    atmos.by_default = true;
    atmos.codec_id = "A_TRUEHD";
    atmos.lossless = true;
    lector.bitrate = 640'000;
    lector.delay = std::chrono::milliseconds{-5};
    words.forced = true;
    words.frames = 41;
    words.codec_id = "S_TEXT/UTF8";
    made.type = "video/x-matroska";
    made.properties.duration = std::chrono::milliseconds{9'329'856};
    made.streams = {picture, atmos, lector, words};
    made.fields = {{tal::meta::Scheme::matroska, "TITLE", std::string{"Dune: Part One"}}};
    made.container = tal::meta::Container{.format = "Matroska", .version = "4", .application = "mkvmerge v64.0.0", .library = "libebml v1.4.2"};
    made.chapters = {tal::meta::Chapter{0ms, 372581ms, "Rozdział 1", "pol"}, tal::meta::Chapter{372581ms, std::nullopt, "Rozdział 2", "pol"}};
    made.attachments = {tal::meta::Attachment{"cover.jpg", "image/jpeg", 421888, {}}};

    return made;
}

// A file of 61 400 000 000 bytes at /Filmy/Diuna/Diuna.mkv.
tal::fs::Entry film_entry() {
    tal::fs::Entry made;

    made.where = Path{"/Filmy/Diuna/Diuna.mkv"};
    made.type = tal::fs::Type::file;
    made.size = 61'400'000'000;

    return made;
}

// The ids of the sections of `sheet`, in order.
std::vector<std::string> ids_of(const PropertySheet& sheet) {
    std::vector<std::string> made;

    for (const twa::SheetSection& one : sheet.sections) made.push_back(one.id);

    return made;
}

// The row of `key` in `sheet`; an empty row, failing the trial, without one.
SheetRow row_of(const PropertySheet& sheet, const std::string& key) {
    for (const twa::SheetSection& section : sheet.sections)
        for (const twa::SheetGroup& group : section.groups)
            for (const SheetRow& one : group.rows)
                if (one.key == key) return one;

    SAME(key, std::string{"a row of the sheet"});

    return {};
}

// The keys of the rows of `sifted` in sight, in order.
std::vector<std::string> keys_of(const twa::SievedSheet& sifted) {
    std::vector<std::string> made;

    for (const twa::SievedSection& section : sifted.sections)
        for (const twa::SievedGroup& group : section.groups)
            for (const twa::SievedRow& one : group.rows) made.push_back(one.row.key);

    return made;
}

// What of the sheet of `film` the filter `text` leaves in sight, with the switches `how`; without
// the section MediaInfo, which says again what the others do, unless `whole`.
twa::SievedSheet sifted(const std::string& text, Sieving how = {}, const std::set<std::string>& changed = {}, bool whole = false) {
    const tal::fs::Entry entry = film_entry();
    const tal::meta::Description one = film();
    PropertySheet sheet = twa::sheet_of({entry, &one, nullptr, {}, {}});

    if (!whole) std::erase_if(sheet.sections, [](const twa::SheetSection& section) { return section.id == "mediainfo"; });

    return twa::sieved(sheet, PropertyFilter{text}, how, changed);
}

// A screen over the disk of `desk`, home at /home, shown on `scene`, the cursor of its folder card
// on `name` and the card of media properties following it in a second pane.
struct Shown {
    Shown(Desk& desk, Scene& scene, const char* name) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        settle(desk, scene);
        folder().point(name);
        screen->commands().find("properties")->run();
        settle(desk, scene);
    }

    // Settles the loop of `desk` and then `scene`.
    static void settle(Desk& desk, Scene& scene) {
        QUIETED(desk.loop);
        scene.wait(0ms);
        QUIETED(desk.loop);
    }

    // The folder card of the first pane.
    [[nodiscard]] twa::FolderCard& folder() const { return dynamic_cast<twa::FolderCard&>(*screen->workspace().panes()[0]->card()); }

    // The card of the second pane.
    [[nodiscard]] twa::PropertiesCard& card() const { return dynamic_cast<twa::PropertiesCard&>(*screen->workspace().panes()[1]->card()); }

    // The view of the second pane.
    [[nodiscard]] twa::PropertiesView& view() const { return dynamic_cast<twa::PropertiesView&>(*screen->workspace().panes()[1]->view()); }

    // Makes the pane numbered `number` (from 1) active.
    void activate(std::size_t number) const { screen->workspace().activate(*screen->workspace().panes()[number - 1]); }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
};

// A home with the film of ffmpeg and a text beside it.
void furnish(Desk& desk) {
    desk.write_file("/home/film.mkv", twa::trial::film_mkv());
    desk.write_file("/home/note.txt", "abc");
}

}

// The sections of a film in order, General to File; its length to the millisecond with the
// seconds aside, its size with the bytes, its overall bitrate; each track a group numbered among
// its kind, with its codec, name and language (the kind of code aside) and flags; the chapters
// numbered with their starts, the attachment with its type. What changes is a text or a flag: the
// title, names, languages, chapters; the codecs and sizes are read only.
TRIAL("Properties: the sheet of a film, section by section") {
    const tal::fs::Entry entry = film_entry();
    const tal::meta::Description one = film();
    const PropertySheet sheet = twa::sheet_of({entry, &one, nullptr, {}, {}});

    OUGHT(ids_of(sheet) == (std::vector<std::string>{"general", "video", "audio", "subtitles", "chapters", "attachments", "file", "mediainfo"}));
    SAME(sheet.sections[2].groups.size(), std::size_t{2});
    SAME(sheet.sections[1].groups[0].title, said::sheet::sections::video() + " #1 · HEVC · HDR10");
    SAME(sheet.sections[2].groups[0].title, said::sheet::sections::audio() + " #1 · eng · TrueHD Atmos 7.1");
    SAME(sheet.sections[2].groups[1].title, said::sheet::sections::audio() + " #2 · pol · AC-3 5.1");

    const SheetRow duration = row_of(sheet, "general.duration");

    SAME(duration.value, std::string{"2:35:29.856"});
    SAME(duration.aside, said::sheet::seconds(tal::text::number(9329.856, 3)));
    SAME(row_of(sheet, "general.size").value, tal::text::size(61'400'000'000));
    SAME(row_of(sheet, "general.size").aside, said::sheet::bytes(tal::text::number(61'400'000'000, 0)));
    SAME(row_of(sheet, "general.bitrate").value, said::info::megabits(tal::text::number(52.6, 1)));
    SAME(row_of(sheet, "general.format").value, said::info::versioned("Matroska", "4"));
    SAME(row_of(sheet, "general.application").aside, std::string{"libebml v1.4.2"});
    OUGHT(row_of(sheet, "general.title").kind == RowKind::text);
    SAME(row_of(sheet, "general.title").value, std::string{"Dune: Part One"});
    OUGHT(row_of(sheet, "general.size").kind == RowKind::read);

    SAME(row_of(sheet, "video1.size").value, said::info::pixels("3840", "1600"));
    SAME(row_of(sheet, "video1.size").aside, said::sheet::aspects(tal::text::number(2.4, 2) + ":1", "1:1"));
    SAME(row_of(sheet, "video1.codec").value, std::string{"HEVC (H.265)"});
    SAME(row_of(sheet, "video1.codec").aside, std::string{"V_MPEGH/ISO/HEVC"});
    SAME(row_of(sheet, "video1.profile").value, std::string{"Main 10 @ L5.1 @ High"});
    SAME(row_of(sheet, "video1.frames").value, said::info::frame_rate(tal::text::number(23.976, 3)));
    SAME(row_of(sheet, "video1.frames").aside, std::string{"24000/1001"});
    SAME(row_of(sheet, "video1.depth").value, said::info::bits("10") + " · 4:2:0");
    SAME(row_of(sheet, "video1.depth").aside, std::string{"YUV"});
    SAME(row_of(sheet, "video1.hdr").value, std::string{"HDR10"});
    SAME(row_of(sheet, "video1.hdr").aside, std::string{"SMPTE ST 2084 (PQ)"});
    SAME(row_of(sheet, "video1.colours").value, "BT.2020 · " + said::info::range_limited());
    SAME(row_of(sheet, "video1.colours").aside, said::sheet::matrix("BT.2020 NCL"));
    SAME(row_of(sheet, "video1.mastering").value, "BT.2020 · " + said::sheet::luminance(tal::text::number(0.0001, 4), tal::text::number(1000, 0)));
    SAME(row_of(sheet, "video1.mastering").aside, std::string{"SMPTE ST 2086"});
    SAME(row_of(sheet, "video1.light").value, said::sheet::light("1003", "241"));
    SAME(row_of(sheet, "video1.light").aside, std::string{"CTA-861.3"});
    SAME(row_of(sheet, "video1.bitrate").aside, tal::text::size(55'200'000'000) + " · " + said::sheet::share(tal::text::number(90, 0)));
    SAME(row_of(sheet, "video1.encoder").aside, std::string{"crf=16"});
    OUGHT(row_of(sheet, "video1.default").kind == RowKind::flag);
    SAME(row_of(sheet, "video1.default").value, said::info::yes());

    SAME(row_of(sheet, "audio1.codec").value, std::string{"Dolby TrueHD with Dolby Atmos"});
    SAME(row_of(sheet, "audio1.codec").aside, "A_TRUEHD · " + said::info::lossless());
    SAME(row_of(sheet, "audio1.channels").value, "7.1 · " + said::sheet::channels(8, "8"));
    SAME(row_of(sheet, "audio1.sampling").value, said::info::kilohertz(tal::text::number(48, 0)) + " · " + said::info::bits("24"));
    SAME(row_of(sheet, "audio2.name").value, std::string{"Lektor"});
    OUGHT(row_of(sheet, "audio2.name").kind == RowKind::text);
    SAME(row_of(sheet, "audio2.language").aside, std::string{"ISO 639-2"});
    SAME(row_of(sheet, "audio2.delay").value, said::sheet::milliseconds("-5"));
    SAME(row_of(sheet, "audio2.default").value, said::info::no());

    SAME(row_of(sheet, "audio2.language").value, twa::language_named("pol"));
    SAME(row_of(sheet, "audio2.language").raw, std::string{"pol"});
    OUGHT(row_of(sheet, "audio2.language").kind == RowKind::choice);
    SAME(row_of(sheet, "subtitles1.language").value, twa::language_named("pl-PL"));
    SAME(row_of(sheet, "subtitles1.language").aside, std::string{"BCP 47"});
    SAME(row_of(sheet, "subtitles1.forced").value, said::info::yes());
    SAME(row_of(sheet, "subtitles1.format").value, std::string{"SubRip (UTF-8)"});
    SAME(row_of(sheet, "subtitles1.format").aside, "S_TEXT/UTF8 · " + said::info::entries(41, tal::text::number(41, 0)));

    SAME(row_of(sheet, "chapter1").label, std::string{"01 · 0:00.000"});
    SAME(row_of(sheet, "chapter2").label, std::string{"02 · 6:12.581"});
    SAME(row_of(sheet, "chapter2").value, std::string{"Rozdział 2"});
    OUGHT(row_of(sheet, "chapter2").kind == RowKind::text);
    SAME(row_of(sheet, "attachment1").value, std::string{"image/jpeg"});

    tal::meta::Description short_tags;

    short_tags.streams = {tal::meta::Stream{tal::meta::Stream::Kind::subtitle, "srt", "en"}, tal::meta::Stream{tal::meta::Stream::Kind::subtitle, "srt", ""}};

    const PropertySheet tagged = twa::sheet_of({entry, &short_tags, nullptr, {}, {}});

    SAME(row_of(tagged, "subtitles1.language").aside, std::string{"BCP 47"});
    SAME(row_of(tagged, "subtitles2.language").value, twa::language_named("und"));
    SAME(row_of(tagged, "subtitles2.language").aside, std::string{"ISO 639-2"});

    tal::meta::Description plain;
    tal::meta::Stream picture{tal::meta::Stream::Kind::video, "h264", "", "", 1920, 1080};

    picture.aspect = tal::meta::Ratio{16, 9};
    picture.colour = tal::meta::Colour{.primaries = 1, .transfer = 1, .matrix = 0, .full_range = true};
    picture.frame_rate = tal::meta::Ratio{25, 1};
    picture.constant_rate = true;
    plain.streams = {picture};

    const PropertySheet sdr = twa::sheet_of({entry, &plain, nullptr, {}, {}});

    OUGHT(std::none_of(sdr.sections[1].groups[0].rows.begin(), sdr.sections[1].groups[0].rows.end(), [](const SheetRow& row) { return row.key == "video1.mastering"; }));
    SAME(row_of(sdr, "video1.colours").aside, "BT.709 · " + said::sheet::matrix("RGB"));
    SAME(row_of(sdr, "video1.depth").aside, std::string{"RGB"});
    SAME(row_of(sdr, "video1.frames").value, said::info::frame_rate("25"));
    SAME(row_of(sdr, "video1.frames").aside, said::info::constant());

    picture.width = 720;
    picture.height = 576;
    plain.streams = {picture};
    SAME(row_of(twa::sheet_of({entry, &plain, nullptr, {}, {}}), "video1.size").aside, said::sheet::aspects("16:9", "64:45"));

    tal::meta::Stream vision{tal::meta::Stream::Kind::video, "hevc", "", "", 3840, 2160, 10, tal::meta::Transfer::pq};

    vision.dolby_vision = tal::meta::DolbyVision{.version_major = 1, .profile = 8, .level = 6, .rpu = true, .bl = true, .compatibility = 1};
    plain.streams = {vision};

    const PropertySheet dolby = twa::sheet_of({entry, &plain, nullptr, {}, {}});

    SAME(row_of(dolby, "video1.hdr").value, std::string{"Dolby Vision 8.1 · HDR10"});
    SAME(row_of(dolby, "video1.hdr").aside, "BL+RPU · " + said::info::compatible("HDR10") + " · SMPTE ST 2084 (PQ)");
    SAME(dolby.sections[1].groups[0].title, said::sheet::sections::video() + " #1 · HEVC · Dolby Vision 8.1");

    SAME(twa::codec_named("pgs"), said::sheet::drawn("PGS"));
    SAME(twa::codec_short("eac3"), std::string{"E-AC-3"});
    SAME(twa::codec_named("xyz"), std::string{"xyz"});
}

// The last section of a file: what MediaInfo would say of it, a group for each section of its
// report under its heading and a row for each field of the text, as the text says it, read only,
// which the filter finds; the sheet of several files has none.
TRIAL("Properties: the section MediaInfo of a film, as its report says it") {
    const tal::fs::Entry entry = film_entry();
    const tal::meta::Description one = film();
    const PropertySheet sheet = twa::sheet_of({entry, &one, nullptr, {}, {}});
    const twa::Report report = twa::report_of(entry, one);
    const twa::SheetSection& last = sheet.sections.back();

    SAME(last.id, std::string{"mediainfo"});
    SAME(last.name, said::sheet::sections::mediainfo());
    SAME(last.groups.front().title, std::string{"General"});
    SAME(row_of(sheet, "mediainfo.0.Format").value, std::string{"Matroska"});
    SAME(row_of(sheet, "mediainfo.0.Format").label, std::string{"Format"});

    std::vector<twa::ReportLine> said;
    std::vector<twa::ReportLine> shown;

    for (const twa::ReportLine& line : twa::report_lines({report}))
        if (!line.text.empty()) said.push_back(line);

    for (const twa::SheetGroup& group : last.groups) {
        shown.push_back(twa::ReportLine{group.title, true, 0, 0});

        for (const SheetRow& row : group.rows) {
            shown.push_back(twa::ReportLine{twa::report_line(row.label, row.value), false, 0, 0});
            OUGHT(row.kind == twa::RowKind::read);
        }
    }

    SAME(shown.size(), said.size());

    for (std::size_t at = 0; at < said.size() && at < shown.size(); ++at) {
        SAME(shown[at].text, said[at].text);
        SAME(shown[at].heading, said[at].heading);
    }

    const std::vector<std::string> found = keys_of(sifted("matroska", {}, {}, true));

    OUGHT(std::find(found.begin(), found.end(), "mediainfo.0.Format") != found.end());
    OUGHT(ids_of(twa::sheet_of(std::vector<twa::SheetSource>{{entry, &one, nullptr, {}, {}}, {entry, &one, nullptr, {}, {}}})).back() != "mediainfo");
}

// What the streams say of themselves: the length of each track (with its seconds aside), the
// coding of H.264 (CABAC or CAVLC, the frames of reference), the scan of a picture, the brands of
// an MP4 (the major one, then the compatible ones in brackets) and the modes of joint stereo of an
// MP3; the rows stay, empty, where nothing is told.
TRIAL("Properties: lengths of tracks, coding, scan, brands and joint stereo") {
    const tal::fs::Entry entry = film_entry();
    tal::meta::Description one;
    tal::meta::Stream picture{tal::meta::Stream::Kind::video, "h264", "", "", 1920, 1080};
    tal::meta::Stream sound{tal::meta::Stream::Kind::audio, "aac", "pol"};
    tal::meta::Stream words{tal::meta::Stream::Kind::subtitle, "srt", "pol"};

    picture.duration = std::chrono::milliseconds{80};
    picture.cabac = true;
    picture.references = 4;
    picture.scan = tal::meta::Scan::mbaff;
    sound.duration = std::chrono::milliseconds{61'500};
    words.duration = std::chrono::milliseconds{3'723'004};
    one.type = "video/mp4";
    one.streams = {picture, sound, words};
    one.container = tal::meta::Container{.format = "MPEG-4", .version = "isom"};
    one.container->brands = {"isom", "isom", "iso2", "avc1", "mp41"};

    const PropertySheet sheet = twa::sheet_of({entry, &one, nullptr, {}, {}});

    SAME(row_of(sheet, "general.brands").value, std::string{"isom (isom/iso2/avc1/mp41)"});
    SAME(row_of(sheet, "video1.coding").value, "CABAC · " + said::sheet::references(4, "4"));
    SAME(row_of(sheet, "video1.scan").value, said::sheet::scans::mbaff());
    SAME(row_of(sheet, "video1.duration").value, std::string{"0:00.080"});
    SAME(row_of(sheet, "video1.duration").aside, said::sheet::seconds(tal::text::number(0.08, 3)));
    SAME(row_of(sheet, "audio1.duration").value, std::string{"1:01.500"});
    SAME(row_of(sheet, "subtitles1.duration").value, std::string{"1:02:03.004"});

    one.streams.front().cabac = false;
    one.streams.front().references = 1;
    one.streams.front().scan = tal::meta::Scan::progressive;
    one.container->brands = {"mp42"};

    const PropertySheet plain = twa::sheet_of({entry, &one, nullptr, {}, {}});

    SAME(row_of(plain, "general.brands").value, std::string{"mp42"});
    SAME(row_of(plain, "video1.coding").value, "CAVLC · " + said::sheet::references(1, "1"));
    SAME(row_of(plain, "video1.scan").value, said::sheet::scans::progressive());

    one.streams.front() = tal::meta::Stream{tal::meta::Stream::Kind::video, "hevc", "", "", 1920, 1080};
    one.streams.front().scan = tal::meta::Scan::interlaced;
    one.container->brands.clear();

    const PropertySheet bare = twa::sheet_of({entry, &one, nullptr, {}, {}});

    SAME(row_of(bare, "video1.scan").value, said::sheet::scans::interlaced());
    OUGHT(row_of(bare, "video1.coding").value.empty());
    OUGHT(row_of(bare, "video1.duration").value.empty());
    OUGHT(row_of(bare, "general.brands").value.empty());

    tal::meta::Description song;
    tal::meta::Stream layer{tal::meta::Stream::Kind::audio, "mp3", ""};

    layer.mpeg = tal::meta::Mpeg{};
    layer.mpeg->mode = tal::meta::Mpeg::Mode::joint;
    song.type = "audio/mpeg";
    song.properties = tal::meta::Properties{std::chrono::milliseconds{1000}, 44100, 2, 0, 128};
    song.streams = {layer};

    const std::string stereo = row_of(twa::sheet_of({entry, &song, nullptr, {}, {}}), "sound.mpeg").value;

    OUGHT(stereo.find(said::sheet::modes::mid_side()) == std::string::npos);
    OUGHT(stereo.find(said::sheet::modes::intensity()) == std::string::npos);

    song.streams.front().mpeg->mid_side = true;

    const std::string middle = row_of(twa::sheet_of({entry, &song, nullptr, {}, {}}), "sound.mpeg").value;

    OUGHT(middle.ends_with(" · " + said::sheet::modes::mid_side()));

    song.streams.front().mpeg->intensity = true;
    SAME(row_of(twa::sheet_of({entry, &song, nullptr, {}, {}}), "sound.mpeg").value, middle + " · " + said::sheet::modes::intensity());
}

// The head of a file: its own title, the chips of the picture, length, sounds, subtitles and size;
// of an item, the title of its description with the year, original title and director under it,
// its state with what it holds (its description, its numbers, the chapters), and the sections of
// its description (each field a text), numbers, files, poster and twins before the file's.
TRIAL("Properties: the head and the sections of an item of a library") {
    const tal::fs::Entry entry = film_entry();
    const tal::meta::Description one = film();
    const PropertySheet plain = twa::sheet_of({entry, &one, nullptr, {}, {}});

    SAME(plain.head.title, std::string{"Dune: Part One"});
    OUGHT(plain.head.line.empty());
    OUGHT(plain.head.chips == (std::vector<twa::SheetChip>{{"3840×1600"}, {"HEVC Main 10"}, {"HDR10", true}, {said::info::frame_rate(tal::text::number(23.976, 3))}, {"2:35:29"},
                                                           {"TrueHD Atmos 7.1 · ENG"}, {"AC-3 5.1 · POL"},
                                                           {said::sheet::subtitles_chip("PL-PL " + said::info::flags::forced())},
                                                           {tal::text::size(61'400'000'000) + " · " + said::info::megabits(tal::text::number(52.6, 1))}, {"BluRay", false, false, said::origin::guess()}}));

    twa::Item item;

    item.where = entry.where;
    item.nfo = Path{"/Filmy/Diuna/Diuna.nfo"};
    item.nfo_there = true;
    item.described = twa::Nfo::read("<movie><title>Diuna</title><originaltitle>Dune: Part One</originaltitle><year>2021</year><director>Denis Villeneuve</director></movie>");

    const std::vector<twa::Identity> numbers{{"tmdb", "438631"}, {"imdb", "tt1160419"}};
    const PropertySheet held = twa::sheet_of({entry, &one, &item, numbers, "Diuna (2021) · " + said::item::placed(), true});

    SAME(held.head.title, std::string{"Diuna"});
    SAME(held.head.line, "(2021) · Dune: Part One · " + said::sheet::directed("Denis Villeneuve"));
    SAME(held.head.standing, "✓ Diuna (2021) · " + said::item::placed() + " · ✓ " + said::sheet::described() + " · " + twa::source_named("tmdb") + " 438631 · " +
                                 twa::source_named("imdb") + " tt1160419 · " + said::sheet::chapters_note(2, "2"));
    OUGHT(ids_of(held) == (std::vector<std::string>{"general", "video", "audio", "subtitles", "chapters", "attachments", "nfo", "identity", "files", "poster", "file", "mediainfo"}));
    SAME(held.sections[6].groups[0].title, said::sheet::groups::nfo("Diuna.nfo"));
    SAME(held.sections[6].groups[0].rows.front().value, std::string{"Diuna"});
    OUGHT(held.sections[6].groups[0].rows.front().kind == RowKind::text);
    SAME(held.sections[7].groups[0].rows[1].label, twa::source_named("imdb"));
    SAME(held.sections[7].groups[0].rows[1].value, std::string{"tt1160419"});

    twa::SheetSource twinned{entry, &one, &item, {}, {}};

    twinned.twin = "Diuna (2021) [2160p].mkv";
    twinned.printed = "/Stare/Diuna";

    const PropertySheet twins = twa::sheet_of(twinned);

    SAME(ids_of(twins).back(), std::string{"mediainfo"});
    SAME(twins.sections[twins.sections.size() - 3].id, std::string{"print"});
    SAME(row_of(twins, "print.twin").value, said::prints::twin("Diuna (2021) [2160p].mkv"));
    SAME(row_of(twins, "print.printed").value, said::prints::from("/Stare/Diuna"));

    item.described = twa::Nfo::read("<movie><title>Heat</title><originaltitle>Heat</originaltitle><year>1995</year></movie>");

    SAME(twa::sheet_of({entry, &one, &item, {}, {}}).head.line, std::string{"(1995)"});

    tal::fs::Entry folder;

    folder.where = Path{"/Filmy"};
    folder.type = tal::fs::Type::folder;

    const PropertySheet bare = twa::sheet_of({folder, nullptr, nullptr, {}, {}});

    OUGHT(ids_of(bare) == (std::vector<std::string>{"file"}));
    SAME(bare.head.title, std::string{"Filmy"});
}

// The filter's terms: a word found anywhere in a row (its name, value or aside) or in its section
// and group (so "atmos", in the title of a group, keeps the whole sound), every word needed; text
// in quotes taken whole, "=" in it too; a minus leaving rows out; "name=value" by the beginnings of
// both; case and marks not counting. The marks fall on the bytes found; a section without a row
// in sight keeps its count.
TRIAL("Properties: the filter, rule by rule") {
    OUGHT(PropertyFilter{"   "}.empty());
    OUGHT(!PropertyFilter{"x"}.empty());

    const std::vector<std::string> polish = keys_of(sifted("audio pol"));

    SAME(polish.size(), std::size_t{13});
    SAME(polish.front(), std::string{"audio2.codec"});

    const std::vector<std::string> atmos = keys_of(sifted("atmos"));

    SAME(atmos.size(), std::size_t{13});
    OUGHT(std::all_of(atmos.begin(), atmos.end(), [](const std::string& key) { return key.starts_with("audio1."); }));

    const std::vector<std::string> named_lector = keys_of(sifted("LEKTOR"));

    OUGHT(std::find(named_lector.begin(), named_lector.end(), "audio2.name") != named_lector.end());
    OUGHT(keys_of(sifted("\"crf=16\"")) == (std::vector<std::string>{"video1.encoder"}));
    SAME(sifted("crf=16").shown, std::size_t{0});
    OUGHT(keys_of(sifted("\"Rozdział 2\"")) == (std::vector<std::string>{"chapter2"}));
    OUGHT(keys_of(sifted("rozdzial 2")).size() >= 1);

    const std::vector<std::string> languages = keys_of(sifted(tal::text::lowered(said::sheet::names::language()) + "=pol"));

    OUGHT(languages == (std::vector<std::string>{"audio2.language", "subtitles1.language"}));

    const std::size_t all = sifted("").shown;
    const twa::SievedSheet without = sifted("-" + said::sheet::sections::audio());

    SAME(sifted("").total, all);
    SAME(without.shown, all - 26);

    const twa::SievedSheet marked = sifted("rozdział");

    for (const twa::SievedSection& section : marked.sections)
        for (const twa::SievedGroup& group : section.groups)
            for (const twa::SievedRow& one : group.rows)
                if (one.row.key == "chapter1") OUGHT(one.value_marks == (std::vector<tal::Mark>{tal::Mark{0, 9, "hit", {}}}));

    const twa::SievedSheet lone = sifted("\"crf=16\"");

    for (const twa::SievedSection& section : lone.sections) {
        if (section.id == "video") {
            SAME(section.hits, std::size_t{1});
            SAME(section.total, std::size_t{17});
        } else {
            SAME(section.hits, std::size_t{0});
            OUGHT(section.groups.empty());
        }
    }
}

// The switches: only what changes (texts and flags), only what was changed (as the keys given
// say), only rows with a value; they narrow before the filter does.
TRIAL("Properties: the switches narrow the rows") {
    const twa::SievedSheet editable = sifted("", Sieving{.editable = true});

    for (const std::string& key : keys_of(editable))
        OUGHT(key.ends_with(".name") || key.ends_with(".language") || key.ends_with(".default") || key.ends_with(".forced") || key.ends_with(".hearing") ||
              key.ends_with(".commentary") || key.starts_with("chapter") || key == "general.title" || key.starts_with("file.") || key == "sums.compare");

    const std::vector<std::string> changing = keys_of(editable);

    OUGHT(std::any_of(changing.begin(), changing.end(), [](const std::string& key) { return key.starts_with("file."); }));
    OUGHT(keys_of(sifted("", Sieving{.changed = true})).empty());
    OUGHT(keys_of(sifted("", Sieving{.changed = true}, {"audio2.name", "chapter1"})) == (std::vector<std::string>{"audio2.name", "chapter1"}));

    const std::vector<std::string> filled = keys_of(sifted("", Sieving{.filled = true}));

    OUGHT(std::find(filled.begin(), filled.end(), "audio1.name") == filled.end());
    OUGHT(std::find(filled.begin(), filled.end(), "audio2.name") != filled.end());
    OUGHT(keys_of(sifted(said::sheet::names::track_name(), Sieving{.editable = true, .filled = true})) == (std::vector<std::string>{"audio2.name"}));
}

// The card over the film of ffmpeg: its sections as tal::meta reads the file, the title and the
// chips in the head, one section in sight (General first) with its count, the hint in the empty
// field; the filter typed after Ctrl+F shows the rows of every section, each group under "Section ›
// Group", the groups without hits named last, and counts them; Esc clears it and then goes back to
// the list; Tab shows the next section, Shift+Tab the one before; a click on a section, or ↑ ↓ in
// the list, shows it, and Enter there goes to its rows; a click on a switch turns it, and so does
// its command; Ctrl+C copies the rows in sight. The switch "editable" is off: every row is in
// sight.
TRIAL("Properties: the card over a film, its filter, switches and keys") {
    Desk desk;
    Scene scene{{.screen = {120, 40}}};

    furnish(desk);

    Shown shown{desk, scene, "film.mkv"};

    shown.card().set_sieving(twa::Sieving{});
    Shown::settle(desk, scene);
    twa::PropertiesView& view = shown.view();

    OUGHT(ids_of(shown.card().sheet()) == (std::vector<std::string>{"general", "video", "audio", "subtitles", "chapters", "file", "mediainfo"}));
    SAME(view.head().front(), std::string{"Stary"});
    OUGHT(view.head()[2].find(" │ " + said::info::frame_rate(tal::text::number(1, 0)) + " │ ") != std::string::npos);
    SAME(view.sections().model().rows(), std::size_t{7});
    SAME(view.section(), std::size_t{0});
    SAME(view.lines().front(), said::sheet::groups::container());
    OUGHT(view.lines()[*view.table().current].find(" | ") != std::string::npos);

    const std::optional<tal::Spot> titled = scene.where("Stary ✎");

    OUGHT(titled.has_value());

    if (titled) OUGHT(scene.at({titled->x + 6, titled->y}).look.ink != scene.at(*titled).look.ink);

    SAME(view.count(), said::sheet::section(said::sheet::sections::general()) + " · " + said::sheet::parameters(10, "10"));
    SAME(*view.field().hint, said::sheet::filter_hint());
    OUGHT(scene.where(said::sheet::filter_hint().substr(0, 10)).has_value());

    shown.activate(2);
    shown.screen->commands().find("filter")->run();
    Shown::settle(desk, scene);
    scene.type("pol");
    Shown::settle(desk, scene);

    SAME(*view.field().text, std::string{"pol"});
    SAME(shown.card().filter().text(), std::string{"pol"});

    const twa::SievedSheet narrowed = shown.card().sifted();

    SAME(view.count(), said::sheet::shown(std::to_string(narrowed.shown), std::to_string(narrowed.total)));
    OUGHT(narrowed.shown < narrowed.total);
    SAME(*view.sections().current, std::size_t{2});
    OUGHT(view.lines().front().starts_with(said::sheet::sections::audio() + " › " + said::sheet::sections::audio() + " #1 · pol"));
    OUGHT(view.lines().back().starts_with(said::sheet::folded("").substr(0, 8)));
    OUGHT(view.lines().back().find(said::sheet::folded_group(said::sheet::sections::audio() + " #2 · eng · FLAC 1 (mono)", "13")) != std::string::npos);
    OUGHT(!scene.where(said::sheet::filter_hint().substr(0, 10)).has_value());

    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);
    OUGHT(view.table().focused());

    shown.screen->commands().find("copy")->run();
    Shown::settle(desk, scene);
    OUGHT(!desk.clipboard->copied.empty());

    std::string expected;

    for (const std::string& line : shown.card().lines()) expected += (expected.empty() ? "" : "\n") + line;

    SAME(desk.clipboard->copied.empty() ? std::string{} : desk.clipboard->copied.back(), expected);
    OUGHT(expected.find("\n" + said::sheet::names::track_name() + ": Lektor\n") != std::string::npos);

    scene.press(Key{Code::escape});
    Shown::settle(desk, scene);
    OUGHT(shown.card().filter().empty());
    SAME(*view.field().text, std::string{});

    scene.press(Key{Code::tab});
    Shown::settle(desk, scene);
    SAME(view.section(), std::size_t{1});
    SAME(*view.sections().current, std::size_t{1});
    OUGHT(view.lines().front().starts_with(said::sheet::sections::video() + " #1 · FFV1"));
    SAME(view.count(), said::sheet::section(said::sheet::sections::video()) + " · " + said::sheet::parameters(15, "15"));
    scene.press(Key{Code::tab, Mods{.shift = true}});
    Shown::settle(desk, scene);
    SAME(view.section(), std::size_t{0});
    scene.press(Key{Code::tab, Mods{.shift = true}});
    Shown::settle(desk, scene);
    SAME(view.section(), std::size_t{6});

    const std::optional<tal::Spot> chapters = scene.where(said::sheet::sections::chapters());

    OUGHT(chapters.has_value());

    if (chapters) scene.click(*chapters);

    Shown::settle(desk, scene);
    SAME(view.section(), std::size_t{4});
    OUGHT(view.sections().focused());
    scene.press(Key{Code::up});
    Shown::settle(desk, scene);
    SAME(view.section(), std::size_t{3});
    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);
    OUGHT(view.table().focused());

    SAME(view.switches().size(), std::size_t{5});
    scene.click(*view.switches()[0]);
    Shown::settle(desk, scene);
    OUGHT(shown.card().sieving().editable);
    OUGHT(view.switches()[0]->has_class("on"));
    shown.screen->commands().find("properties-editable")->run();
    Shown::settle(desk, scene);
    OUGHT(!shown.card().sieving().editable);
    OUGHT(!view.switches()[0]->has_class("on"));
    shown.screen->commands().find("properties-filled")->run();
    Shown::settle(desk, scene);
    OUGHT(shown.card().sieving().filled);
    OUGHT(view.switches()[2]->has_class("on"));

    scene.press(Key{Code::escape});
    Shown::settle(desk, scene);
    OUGHT(shown.screen->workspace().active() == shown.screen->workspace().panes()[0]);
}

// A filter not pinned goes when the card follows the cursor to another file; pinned, it stays.
// The switch "editable" is on in a new card, and in one of a layout that does not say. The card's
// filter, switches and pin go with the layout and come back from it.
TRIAL("Properties: the pinned filter, and the card kept in a layout") {
    Desk desk;
    Scene scene{{.screen = {120, 40}}};

    furnish(desk);

    Shown shown{desk, scene, "film.mkv"};

    OUGHT(shown.card().sieving() == (Sieving{.editable = true}));
    OUGHT(twa::PropertiesCard::restored(tal::Port<tal::fs::Files>{desk.memory}, tal::json::Value::object())->sieving() == (Sieving{.editable = true}));

    shown.card().filter(PropertyFilter{"pol"});
    shown.folder().point("note.txt");
    Shown::settle(desk, scene);
    OUGHT(shown.card().filter().empty());
    SAME(shown.card().sheet().head.title, std::string{"note.txt"});

    shown.folder().point("film.mkv");
    Shown::settle(desk, scene);
    shown.card().filter(PropertyFilter{"pol"});
    shown.card().pin(true);
    shown.card().set_sieving(Sieving{.filled = true});
    shown.folder().point("note.txt");
    Shown::settle(desk, scene);
    SAME(shown.card().filter().text(), std::string{"pol"});

    const tal::json::Value record = shown.card().saved();
    const std::shared_ptr<twa::PropertiesCard> back = twa::PropertiesCard::restored(tal::Port<tal::fs::Files>{desk.memory}, record);

    QUIETED(desk.loop);
    SAME(back->kind(), std::string{"properties"});
    SAME(back->filter().text(), std::string{"pol"});
    OUGHT(back->pinned());
    OUGHT(back->sieving() == (Sieving{.filled = true}));
    OUGHT(back->entries().size() == 1 && back->entries().front().where.same(Path{"/home/note.txt"}));
}

// Chips go side by side a cell apart; one that does not fit goes whole to the next line; one that
// stands out has the class "lit".
TRIAL("Properties: the chips of the head, whole on their lines") {
    Scene scene{{.screen = {12, 4}}};
    tal::Document document{scene.time()};
    twa::ChipFlow& flow = document.children().add<twa::ChipFlow>();

    flow.set({{"abcd"}, {"HDR", true}, {"xy"}});
    scene.show(document);
    scene.wait(0ms);

    SAME(scene.row(0), std::string{" abcd   HDR "});
    SAME(scene.row(1), std::string{" xy         "});
    OUGHT(flow.texts() == (std::vector<std::string>{"abcd", "HDR", "xy"}));

    std::vector<bool> lit;

    for (const tal::Node& one : flow.children()) lit.push_back(one.has_class("lit"));

    OUGHT(lit == (std::vector<bool>{false, true, false}));
}

// The frame of a head's picture says what is the matter (W8s): while the picture loads, nothing
// for 300 ms, its room kept, then a spinner over "loading…", turning a frame every tenth of a
// second; "no cover" once nothing came, "unreadable cover" for bytes that are no picture; the
// picture itself once one is held. The frame keeps its size throughout.
TRIAL("Properties: the head's picture says whether it loads, is missing or cannot be read") {
    Scene scene{{.screen = {20, 15}}};
    tal::Document document{scene.time()};
    twa::HeadPicture& picture = document.children().add<twa::HeadPicture>();
    const auto seen = [&scene](const std::string& said) { return scene.where(said).has_value(); };
    const auto seen_all = [&seen](const std::string& said) {
        bool all = true;

        for (std::size_t from = 0; from < said.size();) {
            const std::size_t space = std::min(said.find(' ', from), said.size());

            all = all && seen(said.substr(from, space - from));
            from = space + 1;
        }

        return all;
    };

    picture.vacant = twa::Cover::poster;
    scene.show(document);
    scene.wait(0ms);

    const tal::Size framed = picture.measured(tal::Limits{{0, 0}, {20, 15}});

    OUGHT(seen(twa::said::item::no_cover()));

    picture.set_loading(true);
    scene.wait(0ms);

    OUGHT(picture.loading());
    OUGHT(!picture.spinning());
    OUGHT(!seen(twa::said::item::no_cover()) && !seen(twa::said::item::loading_cover()));
    OUGHT(!seen("┌"));
    OUGHT(picture.measured(tal::Limits{{0, 0}, {20, 15}}) == framed);

    scene.wait(299ms);

    OUGHT(!picture.spinning());

    scene.wait(1ms);

    OUGHT(picture.spinning());
    OUGHT(seen("┌"));
    OUGHT(seen(twa::said::item::loading_cover()));
    OUGHT(seen(std::string{twa::spinner_frame(0)}));
    OUGHT(picture.measured(tal::Limits{{0, 0}, {20, 15}}) == framed);

    scene.wait(100ms);

    OUGHT(seen(std::string{twa::spinner_frame(1)}) && !seen(std::string{twa::spinner_frame(0)}));

    picture.set_loading(false);
    scene.wait(0ms);

    OUGHT(!picture.spinning());
    OUGHT(seen(twa::said::item::no_cover()) && !seen(twa::said::item::loading_cover()));

    picture.hold(tal::bytes("not a picture"));
    scene.wait(0ms);

    OUGHT(picture.failed());
    OUGHT(seen_all(twa::said::item::unreadable_cover()) && !seen(twa::said::item::no_cover()));
    OUGHT(picture.measured(tal::Limits{{0, 0}, {20, 15}}) == framed);

    picture.hold(tal::media::Pixels{{2, 2}, {tal::media::Still{tal::Bytes(16, std::byte{200}), 0ms}}});
    scene.wait(0ms);

    OUGHT(!picture.framed());
    OUGHT(!seen("┌") && !seen_all(twa::said::item::unreadable_cover()));

    picture.set_loading(true);
    scene.wait(400ms);

    OUGHT(!seen("┌") && !seen(twa::said::item::loading_cover()));
}

// The card over a film of a library, a folder with its description and poster: the poster in
// the head, the title of the description, its state with a ✓ (in the part "ok") before what it
// holds, and the section of the description.
TRIAL("Properties: the card of an item of a library") {
    Desk desk;
    Scene scene{{.screen = {140, 40}}};

    desk.make_folder("/Filmy/Blade Runner (1982)");
    desk.write_file("/Filmy/Blade Runner (1982)/Blade Runner (1982).mkv", twa::trial::film_mkv());
    desk.write_file("/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo", "<movie><title>Łowca androidów</title><year>1982</year></movie>");
    desk.write_file("/Filmy/Blade Runner (1982)/poster.jpg", "poster");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));

    tal::Document document{scene.time()};
    tal::Layers* layers = &document.children().add<tal::Layers>();
    auto screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                                tal::Port<tal::Desktop>{desk.desktop}, Path{"/Filmy"});

    (void)layers->open(screen);
    scene.show(document);
    screen->begin();
    Shown::settle(desk, scene);
    dynamic_cast<twa::FolderCard&>(*screen->workspace().panes()[0]->card()).point("Blade Runner (1982)");
    screen->commands().find("properties")->run();
    Shown::settle(desk, scene);
    Shown::settle(desk, scene);

    auto& card = dynamic_cast<twa::PropertiesCard&>(*screen->workspace().panes()[1]->card());
    auto& view = dynamic_cast<twa::PropertiesView&>(*screen->workspace().panes()[1]->view());

    OUGHT(card.item().has_value());
    OUGHT(!card.poster_picture().empty());
    SAME(view.head().front(), std::string{"Łowca androidów"});
    SAME(view.head()[1], std::string{"(1982)"});
    OUGHT(ids_of(card.sheet()) == (std::vector<std::string>{"nfo", "identity", "files", "poster", "print", "review", "file"}));

    const std::string standing = *view.standing().text;

    OUGHT(standing.find("✓ " + said::sheet::described()) != std::string::npos);
    OUGHT(!view.standing().marks->empty());

    for (const tal::Mark& one : *view.standing().marks) {
        SAME(standing.substr(one.from, one.upto - one.from), std::string{"✓"});
        SAME(one.part, std::string{"ok"});
    }
}

// The poster of an item read off a slow disk (W8s): while it is read, the head keeps the poster's
// room empty, then turns a spinner over "loading…"; bytes that are no picture then say "unreadable
// cover".
TRIAL("Properties: the poster of an item loads in its frame, then says it cannot be read") {
    Desk desk;
    Scene scene{{.screen = {140, 40}}};

    desk.make_folder("/Filmy/Blade Runner (1982)");
    desk.write_file("/Filmy/Blade Runner (1982)/Blade Runner (1982).mkv", twa::trial::film_mkv());
    desk.write_file("/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo", "<movie><title>Łowca androidów</title><year>1982</year></movie>");
    desk.write_file("/Filmy/Blade Runner (1982)/poster.jpg", "poster");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));

    tal::Document document{scene.time()};
    tal::Layers* layers = &document.children().add<tal::Layers>();
    auto screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.slow}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                                tal::Port<tal::Desktop>{desk.desktop}, Path{"/Filmy"});

    (void)layers->open(screen);
    scene.show(document);
    screen->begin();
    Shown::settle(desk, scene);
    desk.slow->held_files = {Path{"/Filmy/Blade Runner (1982)/poster.jpg"}.text()};
    dynamic_cast<twa::FolderCard&>(*screen->workspace().panes()[0]->card()).point("Blade Runner (1982)");
    screen->commands().find("properties")->run();
    Shown::settle(desk, scene);

    auto& card = dynamic_cast<twa::PropertiesCard&>(*screen->workspace().panes()[1]->card());

    OUGHT(desk.slow->waiting() > 0);
    OUGHT(card.poster_loading());
    OUGHT(!scene.where(said::item::no_cover()).has_value() && !scene.where(said::item::loading_cover()).has_value());

    scene.wait(300ms);

    OUGHT(scene.where(said::item::loading_cover()).has_value());

    desk.slow->held_files.clear();
    desk.slow->release();
    Shown::settle(desk, scene);
    Shown::settle(desk, scene);

    OUGHT(!card.poster_loading());
    OUGHT(!card.poster_picture().empty());
    OUGHT(!scene.where(said::item::loading_cover()).has_value() && !scene.where(said::item::no_cover()).has_value());
    const std::string unreadable = said::item::unreadable_cover();

    OUGHT(scene.where(unreadable.substr(0, unreadable.find(' '))).has_value());
}

// W8u. With IMDb's files made into the index, the number of IMDb in the card of an item has its
// rating beside it: the mark and how many voted.
TRIAL("Properties: the number of IMDb with its rating from IMDb's files") {
    Desk desk;
    Scene scene{{.screen = {140, 40}}};
    const Path imdb{"/settings/twa/imdb"};
    const std::vector<std::string> texts{
        "tconst\taverageRating\tnumVotes\ntt1160419\t8.0\t953000\n",
        "tconst\tparentTconst\tseasonNumber\tepisodeNumber\n",
        "tconst\ttitleType\tprimaryTitle\toriginalTitle\tisAdult\tstartYear\tendYear\truntimeMinutes\tgenres\n"
        "tt1160419\tmovie\tDune: Part One\tDune\t0\t2021\t\\N\t155\tAction\n",
        "titleId\tordering\ttitle\tregion\tlanguage\ttypes\tattributes\tisOriginalTitle\n"};

    tal::wait(desk.loop, desk.memory->make(imdb));

    for (std::size_t at = 0; at < twa::imdb_files.size(); ++at) tal::wait(desk.loop, desk.memory->write(imdb / std::string{twa::imdb_files[at]}, tal::archive::gzipped(tal::bytes(texts[at]))));

    tal::wait(desk.loop, twa::build_imdb(tal::Port<tal::fs::Files>{desk.memory}, imdb, "2026-12-09", nullptr, nullptr));
    desk.make_folder("/Filmy/Diuna (2021)");
    desk.write_file("/Filmy/Diuna (2021)/Diuna (2021).mkv", twa::trial::film_mkv());
    desk.write_file("/Filmy/Diuna (2021)/Diuna (2021).nfo", "<movie><title>Diuna</title><year>2021</year><imdbid>tt1160419</imdbid></movie>");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));

    tal::Document document{scene.time()};
    tal::Layers* layers = &document.children().add<tal::Layers>();
    auto screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                                tal::Port<tal::Desktop>{desk.desktop}, Path{"/Filmy"}, std::nullopt, twa::trial::settings_of(desk));

    (void)layers->open(screen);
    scene.show(document);
    screen->begin();
    Shown::settle(desk, scene);
    dynamic_cast<twa::FolderCard&>(*screen->workspace().panes()[0]->card()).point("Diuna (2021)");
    screen->commands().find("properties")->run();
    Shown::settle(desk, scene);
    Shown::settle(desk, scene);

    auto& card = dynamic_cast<twa::PropertiesCard&>(*screen->workspace().panes()[1]->card());
    const SheetRow* number = twa::row_in(card.sheet(), "identity.imdb");

    OUGHT(number != nullptr);

    if (number == nullptr) return;

    SAME(number->value, std::string{"tt1160419"});
    SAME(number->aside, said::sheet::imdb_rating(5, tal::text::number(8.0, 1), said::sheet::votes_thousands("953")));
}

// The film of ffmpeg changed in its rows: the language of a sound chosen from its list (narrowed by
// the letters typed, ↓ moving the choice), a flag turned, the title of a chapter and of the file;
// they wait, and Ctrl+S writes them as one revision of the headers of Matroska, the file read anew
// showing them. The journal keeps the revision before and after, and Ctrl+Z writes the one before:
// the file is as it was.
TRIAL("Properties: a Matroska film's headers changed, saved as a revision, undone by the reverse") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    furnish(desk);

    Shown shown{desk, scene, "film.mkv"};
    twa::PropertiesView& view = shown.view();
    const auto described = [&desk] { return tal::wait(desk.loop, tal::meta::described(Path{"/home/film.mkv"}, tal::Port<tal::fs::Files>{desk.memory})); };
    const tal::meta::Description before = described();
    const auto opened = [&](const std::string& key) {
        shown.activate(2);
        view.go_to(key);
        scene.press(Key{Code::enter});
        scene.wait(0ms);
    };

    SAME(row_of(shown.card().sheet(), "audio1.language").raw, std::string{"pol"});

    opened("audio1.language");

    OUGHT(view.editor() != nullptr);
    OUGHT(view.editor()->text->empty());

    scene.type("eng");
    scene.wait(0ms);

    OUGHT(scene.where("› " + twa::language_named("eng")).has_value());

    scene.press(Key{Code::enter});
    Shown::settle(desk, scene);

    SAME(row_of(shown.card().sheet(), "audio1.language").raw, std::string{"eng"});
    SAME(row_of(shown.card().sheet(), "audio1.language").value, twa::language_named("eng"));
    OUGHT(scene.where(twa::language_named("eng") + " ●").has_value());

    opened("audio2.forced");
    Shown::settle(desk, scene);

    SAME(row_of(shown.card().sheet(), "audio2.forced").value, said::info::yes());

    for (const auto& [key, text] : {std::pair{std::string{"chapter1"}, std::string{"Początek"}}, std::pair{std::string{"general.title"}, std::string{"Nowy"}}}) {
        opened(key);

        OUGHT(view.editor() != nullptr);

        if (view.editor() != nullptr) view.editor()->text = text;

        scene.press(Key{Code::enter});
        Shown::settle(desk, scene);
    }

    SAME(shown.card().pending().size(), std::size_t{4});

    scene.press(Key{U's', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    const tal::meta::Description after = described();

    OUGHT(shown.card().pending().empty());
    OUGHT(shown.card().trouble().empty());
    SAME(twa::tagged(after, {"title"}), std::string{"Nowy"});
    SAME(after.streams[1].language, std::string{"eng"});
    OUGHT(after.streams[2].forced.value_or(false));
    SAME(after.chapters[0].title, std::string{"Początek"});
    SAME(row_of(shown.card().sheet(), "general.title").value, std::string{"Nowy"});
    SAME(shown.screen->journal().records().size(), std::size_t{1});

    const twa::Journal::Record& record = shown.screen->journal().records().front();

    OUGHT(record.steps.front().trace.before.revision.has_value());
    OUGHT(record.steps.front().trace.after.revision.has_value());

    twa::Journal read;

    OUGHT(read.read(shown.screen->journal().written()));
    OUGHT(read.records()[0].steps == record.steps);

    scene.press(Key{U'z', Mods{.ctrl = true}});
    Shown::settle(desk, scene);

    const tal::meta::Description back = described();

    SAME(twa::tagged(back, {"title"}), std::string{"Stary"});
    SAME(back.streams[1].language, before.streams[1].language);
    OUGHT(!back.streams[2].forced.value_or(false));
    SAME(back.chapters[0].title, before.chapters[0].title);
}
