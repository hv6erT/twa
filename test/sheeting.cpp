#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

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
#include "info.hpp"
#include "library.hpp"
#include "nfo.hpp"
#include "options.hpp"
#include "properties.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "sheet.hpp"
#include "sieve.hpp"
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

// a.mkv, 2834 bytes, written by ffmpeg (as the head of this file says).
constexpr std::string_view ffmpeg_film =
"1a45dfa3a34286810142f7810142f2810442f381084282886d6174726f736b6142878104428581021853806701000000"
    "00000ade114d9b74cfbf84c420da3a4dbb8b53ab841549a96653ac81a14dbb8b53ab841654ae6b53ac81d44dbb8c53ab"
    "841043a77053ac8202944dbb8c53ab841254c36753ac8202ef4dbb8c53ab841c53bb6b53ac820ab1ec01000000000000"
    "440000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000001549a966aebf84ea34ca032ad7b1830f42407ba98553746172794d"
    "80844c6176665741844c617666448988409f4000000000001654ae6b41babf84b096b4a5ae0100000000000087d78101"
    "73c58800000000000000019c810022b59c83756e6488810083810123e383843b9aca00868f565f4d532f5646572f464f"
    "55524343e094b08110ba81109a810255b08855b1810055b9810255ee8100ec0100000000000002000063a2a828000000"
    "100000001000000001001800464656310003000000000000000000000000000000000000ae0100000000000070d78102"
    "73c58800000000000000029c8100536e864c656b746f7222b59c83706f6c8686415f464c4143838102e1919f8101b588"
    "40bf4000000000006264811055ee810063a2aa664c6143800000220240024000000b00000d01f400f000003e8022054b"
    "0f4ee3aba7e05490fd09d5799dae010000000000006ad7810373c58800000000000000039c810022b59c83656e678881"
    "008686415f464c4143838102e1919f8101b58840bf4000000000006264811055ee810063a2aa664c6143800000220240"
    "024000000b00000d01f400f000003e8022054b0f4ee3aba7e05490fd09d5799dae010000000000002fd7810473c58800"
    "000000000000049c810022b59c83706f6c888100868b535f544558542f5554463883811155ee81001043a770d6bf84b3"
    "2f026445b9010000000000004645db8101b69f73c4810191810092843b9aca00809085885069657277737a79437c8375"
    "6e64b69f73c4810291843b9aca00928477359400808d85854472756769437c83756e641254c367413dbf847031669273"
    "73cb63c08b63c588000000000000000167c89645a387454e434f4445524487894c617663206666763167c8a145a38844"
    "55524154494f4e44879330303a30303a30322e303030303030303030007373cb63c08b63c588000000000000000267c8"
    "9645a387454e434f4445524487894c61766320666c616367c8a145a3884455524154494f4e44879330303a30303a3032"
    "2e303030303030303030007373cb63c08b63c588000000000000000367c89645a387454e434f4445524487894c617663"
    "20666c616367c8a145a3884455524154494f4e44879330303a30303a30322e303030303030303030007373ca63c08b63"
    "c588000000000000000467c89545a387454e434f4445524487884c6176632073727467c8a145a3884455524154494f4e"
    "44879330303a30303a30312e303030303030303030001f43b6754679bf84ffbf70f7e78100a3417481000080e4640b3e"
    "9d687384fea8e5a7e1e82942264cc00071800075847d180f22bd477892498000fa73f7286c003e7c7ea3f90cb08007c7"
    "1fa871e180f5e0003ce0003d241481a0f307912a0007cb9efdbd5d72000f4404383141141100fe2075ef7fca60d3f140"
    "00f490e18e31c628c51000fa0007cfcae96fe1000f90001d218b0c5862c32432430003e5c92432431c31c31c31c31fa8"
    "e31c638c508a11422f5142284508a1284a12fca128461184611847f1846118461184611fc611846118462311e0007300"
    "08a708000940006a0038002140078000550001a0884c4bb3b03b60005a8001c8003e50003a8002d0003e4229f8000e70"
    "784fcbc03f0000b5000990002c8001ee210000ce1c30005a0005d040000791fc003e50e414924a42aaa494cbc98c1ad6"
    "87f5dbea03e000550140070003ac000428000940018a207400720c00042800096000b50005a8001cc07a0c83c0016a7e"
    "7c000f8c90003e700f4000b50005cf000da45a1f07e3f0002d45ec50a38f82000080fff8240800ca000000ce76a38f83"
    "000080fff8240800ca000000ce76a08da18784000000416c619b8203e8a38f82004880fff8240801cd000000a20ea38f"
    "83004880fff8240801cd000000a20ea38f82009080fff8240802c40000001686a38f83009080fff8240802c400000016"
    "86a38f8200d880fff8240803c30000007afea38f8300d880fff8240803c30000007afea38f82012080fff8240804d600"
    "0000ff93a38f83012080fff8240804d6000000ff93a38f82016880fff8240805d100000093eba38f83016880fff82408"
    "05d100000093eba38f8201b080fff8240806d80000002763a38f8301b080fff8240806d80000002763a38f8201f880ff"
    "f8240807df0000004b1ba38f8301f880fff8240807df0000004b1ba38f82024080fff8240808f2000000adbca38f8302"
    "4080fff8240808f2000000adbca38f82028880fff8240809f5000000c1c4a38f83028880fff8240809f5000000c1c4a3"
    "8f8202d080fff824080afc000000754ca38f8302d080fff824080afc000000754ca38f82031880fff824080bfb000000"
    "1934a38f83031880fff824080bfb0000001934a38f82036080fff824080cee0000009c59a38f83036080fff824080cee"
    "0000009c59a38f8203a880fff824080de9000000f021a38f8303a880fff824080de9000000f021a3412b8103e80000cf"
    "511f22bd471e24bb4b749a4d813e5cf7458b164448910079e3dd1f08f2e380ed8f7499b24074f0001e320fff09c27cc4"
    "e1ca1c39f7e5be8ffd90007afe46719c67100078c85d5fbbaa6257ca8021ab1ac6b1ac6b1000f88fcf2f5dfc2001f27d"
    "8de378de378de33f7c778de378de378de36f3b46d1b46d1b46d1b79da368da368da368d7ceb1ac6b1ac6b1ac6be758d6"
    "358d6358d635f3ac6b1ac6b1ac691a7000b88002917f48d866815008196ec5f31362a80f44b97f93b628002c97f06851"
    "0000d0085847b5f8400169f6f657725e30c0016c6220784002e6bd9939066ba930666cd741bfa60cce0017288001ce02"
    "274000e90003d210003ac000529d7d8503d92e41f4bc9131e2907c410003a8002d6100059994f934a001f38682003863"
    "bd4307e410a38f8203f080fff824080ee000000044a9a38f8303f080fff824080ee000000044a9a38f82043880fff824"
    "080fe700000028d1a38f83043880fff824080fe700000028d1a38f82048080fff8240810ba00000009e2a38f83048080"
    "fff8240810ba00000009e2a38f8204c880fff8240811bd000000659aa38f8304c880fff8240811bd000000659aa38f82"
    "051080fff8240812b4000000d112a38f83051080fff8240812b4000000d112a38f82055880fff8240813b3000000bd6a"
    "a38f83055880fff8240813b3000000bd6aa38f8205a080fff8240814a60000003807a38f8305a080fff8240814a60000"
    "003807a38f8205e880fff8240815a1000000547fa38f8305e880fff8240815a1000000547fa38f82063080fff8240816"
    "a8000000e0f7a38f83063080fff8240816a8000000e0f7a38f82067880fff8240817af0000008c8fa38f83067880fff8"
    "240817af0000008c8fa38f8206c080fff8240818820000006a28a38f8306c080fff8240818820000006a28a38f820708"
    "80fff8240819850000000650a38f83070880fff8240819850000000650a38f82075080fff824081a8c000000b2d8a38f"
    "83075080fff824081a8c000000b2d8a39182079880fff874081b01bffa0000007748a39183079880fff874081b01bffa"
    "00000077481c53bb6ba8bf8416a58244bba0b38100b78af78101f1820432f08109b78ff78104f1820432f08201a2b282"
    "03e8";

// Bytes from a string of lower-case hexadecimal digits.
std::string lump(std::string_view hex) {
    std::string made;

    const auto value = [](char one) -> int { return one <= '9' ? one - '0' : one - 'a' + 10; };

    for (std::size_t at = 0; at + 1 < hex.size(); at += 2) made.push_back(static_cast<char>(value(hex[at]) * 16 + value(hex[at + 1])));

    return made;
}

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

    OUGHT(false);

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

// What of the sheet of `film` the filter `text` leaves in sight, with the switches `how`.
twa::SievedSheet sifted(const std::string& text, Sieving how = {}, const std::set<std::string>& changed = {}) {
    const tal::fs::Entry entry = film_entry();
    const tal::meta::Description one = film();

    return twa::sieved(twa::sheet_of({entry, &one, nullptr, {}, {}}), PropertyFilter{text}, how, changed);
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
        screen->begun();
        settled(desk, scene);
        folder().point(name);
        screen->commands().find("properties")->run();
        settled(desk, scene);
    }

    // Settles the loop of `desk` and then `scene`.
    static void settled(Desk& desk, Scene& scene) {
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
    void active(std::size_t number) const { screen->workspace().activate(*screen->workspace().panes()[number - 1]); }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
};

// A home with the film of ffmpeg and a text beside it.
void furnished(Desk& desk) {
    desk.file("/home/film.mkv", lump(ffmpeg_film));
    desk.file("/home/note.txt", "abc");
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

    OUGHT(ids_of(sheet) == (std::vector<std::string>{"general", "video", "audio", "subtitles", "chapters", "attachments", "file"}));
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

    SAME(row_of(sheet, "subtitles1.language").value, std::string{"pl-PL"});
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
    SAME(row_of(tagged, "subtitles2.language").value, std::string{"und"});
    SAME(row_of(tagged, "subtitles2.language").aside, std::string{"ISO 639-2"});

    tal::meta::Description plain;
    tal::meta::Stream picture{tal::meta::Stream::Kind::video, "h264", "", "", 1920, 1080};

    picture.aspect = tal::meta::Ratio{16, 9};
    picture.colour = tal::meta::Colour{.primaries = 1, .transfer = 1, .matrix = 0, .full_range = true};
    picture.frame_rate = tal::meta::Ratio{25, 1};
    picture.constant_rate = true;
    plain.streams = {picture};

    const PropertySheet sdr = twa::sheet_of({entry, &plain, nullptr, {}, {}});

    OUGHT(std::none_of(sdr.sections[1].groups[0].rows.begin(), sdr.sections[1].groups[0].rows.end(), [](const SheetRow& one) { return one.key == "video1.mastering"; }));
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

// The head of a file: its own title, the chips of the picture, length, sounds, subtitles and size;
// of an item, the title of its description with the year, original title and director under it,
// its state with what it holds (its description, its numbers, the chapters), and the sections of
// its description (each field a text) and numbers before the file's.
TRIAL("Properties: the head and the sections of an item of a library") {
    const tal::fs::Entry entry = film_entry();
    const tal::meta::Description one = film();
    const PropertySheet plain = twa::sheet_of({entry, &one, nullptr, {}, {}});

    SAME(plain.head.title, std::string{"Dune: Part One"});
    OUGHT(plain.head.line.empty());
    OUGHT(plain.head.chips == (std::vector<twa::SheetChip>{{"3840×1600"}, {"HEVC Main 10"}, {"HDR10", true}, {said::info::frame_rate(tal::text::number(23.976, 3))}, {"2:35:29"},
                                                           {"TrueHD Atmos 7.1 · ENG"}, {"AC-3 5.1 · POL"},
                                                           {said::sheet::subtitles_chip("PL-PL " + said::info::flags::forced())},
                                                           {tal::text::size(61'400'000'000) + " · " + said::info::megabits(tal::text::number(52.6, 1))}}));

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
    OUGHT(ids_of(held) == (std::vector<std::string>{"general", "video", "audio", "subtitles", "chapters", "attachments", "nfo", "identity", "file"}));
    SAME(held.sections[6].groups[0].title, said::sheet::groups::nfo("Diuna.nfo"));
    SAME(held.sections[6].groups[0].rows.front().value, std::string{"Diuna"});
    OUGHT(held.sections[6].groups[0].rows.front().kind == RowKind::text);
    SAME(held.sections[7].groups[0].rows[1].label, twa::source_named("imdb"));
    SAME(held.sections[7].groups[0].rows[1].value, std::string{"tt1160419"});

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

    SAME(polish.size(), std::size_t{12});
    SAME(polish.front(), std::string{"audio2.codec"});

    const std::vector<std::string> atmos = keys_of(sifted("atmos"));

    SAME(atmos.size(), std::size_t{12});
    OUGHT(std::all_of(atmos.begin(), atmos.end(), [](const std::string& key) { return key.starts_with("audio1."); }));

    const std::vector<std::string> named_lector = keys_of(sifted("LEKTOR"));

    OUGHT(std::find(named_lector.begin(), named_lector.end(), "audio2.name") != named_lector.end());
    OUGHT(keys_of(sifted("\"crf=16\"")) == (std::vector<std::string>{"video1.encoder"}));
    SAME(sifted("crf=16").shown, std::size_t{0});
    OUGHT(keys_of(sifted("\"Rozdział 2\"")) == (std::vector<std::string>{"chapter2"}));
    OUGHT(keys_of(sifted("rozdzial 2")).size() >= 1);

    const std::vector<std::string> languages = keys_of(sifted(tal::text::lowered(said::sheet::names::language()) + "=pol"));

    OUGHT(languages == (std::vector<std::string>{"audio2.language"}));

    const std::size_t all = sifted("").shown;
    const twa::SievedSheet without = sifted("-" + said::sheet::sections::audio());

    SAME(sifted("").total, all);
    SAME(without.shown, all - 24);

    const twa::SievedSheet marked = sifted("rozdział");

    for (const twa::SievedSection& section : marked.sections)
        for (const twa::SievedGroup& group : section.groups)
            for (const twa::SievedRow& one : group.rows)
                if (one.row.key == "chapter1") OUGHT(one.value_marks == (std::vector<tal::Mark>{tal::Mark{0, 9, "hit", {}}}));

    const twa::SievedSheet lone = sifted("\"crf=16\"");

    for (const twa::SievedSection& section : lone.sections) {
        if (section.id == "video") {
            SAME(section.hits, std::size_t{1});
            SAME(section.total, std::size_t{14});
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
              key.ends_with(".commentary") || key.starts_with("chapter") || key == "general.title" || key.starts_with("file."));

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
// field; the filter typed after Ctrl+F shows the rows of every section, each group under
// "Section › Group", the groups without hits named last, and counts them; Esc clears it and then
// goes back to the list; Tab shows the next section, Shift+Tab the one before; a click on a
// section, or ↑ ↓ in the list, shows it, and Enter there goes to its rows; a click on a switch
// turns it, and so does its command; Ctrl+C copies the rows in sight.
TRIAL("Properties: the card over a film, its filter, switches and keys") {
    Desk desk;
    Scene scene{{.screen = {120, 40}}};

    furnished(desk);

    Shown shown{desk, scene, "film.mkv"};
    twa::PropertiesView& view = shown.view();

    OUGHT(ids_of(shown.card().sheet()) == (std::vector<std::string>{"general", "video", "audio", "subtitles", "chapters", "file"}));
    SAME(view.head().front(), std::string{"Stary"});
    OUGHT(view.head()[2].find(" │ " + said::info::frame_rate(tal::text::number(1, 0)) + " │ ") != std::string::npos);
    SAME(view.sections().model().rows(), std::size_t{6});
    SAME(view.section(), std::size_t{0});
    SAME(view.lines().front(), said::sheet::groups::container());
    SAME(*view.table().current, std::size_t{1});

    const std::optional<tal::Spot> titled = scene.where("Stary ✎");

    OUGHT(titled.has_value());

    if (titled) OUGHT(scene.at({titled->x + 6, titled->y}).look.ink != scene.at(*titled).look.ink);

    SAME(view.count(), said::sheet::section(said::sheet::sections::general()) + " · " + said::sheet::parameters(8, "8"));
    SAME(*view.field().hint, said::sheet::filter_hint());
    OUGHT(scene.where(said::sheet::filter_hint().substr(0, 10)).has_value());

    shown.active(2);
    shown.screen->commands().find("filter")->run();
    Shown::settled(desk, scene);
    scene.type("pol");
    Shown::settled(desk, scene);

    SAME(*view.field().text, std::string{"pol"});
    SAME(shown.card().filter().text(), std::string{"pol"});

    const twa::SievedSheet narrowed = shown.card().sifted();

    SAME(view.count(), said::sheet::shown(std::to_string(narrowed.shown), std::to_string(narrowed.total)));
    OUGHT(narrowed.shown < narrowed.total);
    SAME(*view.sections().current, std::size_t{2});
    OUGHT(view.lines().front().starts_with(said::sheet::sections::audio() + " › " + said::sheet::sections::audio() + " #1 · pol"));
    OUGHT(view.lines().back().starts_with(said::sheet::folded("").substr(0, 8)));
    OUGHT(view.lines().back().find(said::sheet::folded_group(said::sheet::sections::audio() + " #2 · eng · FLAC 1 (mono)", "12")) != std::string::npos);
    OUGHT(!scene.where(said::sheet::filter_hint().substr(0, 10)).has_value());

    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);
    OUGHT(view.table().focused());

    shown.screen->commands().find("copy")->run();
    Shown::settled(desk, scene);
    OUGHT(!desk.clipboard->copied.empty());

    std::string expected;

    for (const std::string& line : shown.card().lines()) expected += (expected.empty() ? "" : "\n") + line;

    SAME(desk.clipboard->copied.empty() ? std::string{} : desk.clipboard->copied.back(), expected);
    OUGHT(expected.find("\n" + said::sheet::names::track_name() + ": Lektor\n") != std::string::npos);

    scene.press(Key{Code::escape});
    Shown::settled(desk, scene);
    OUGHT(shown.card().filter().empty());
    SAME(*view.field().text, std::string{});

    scene.press(Key{Code::tab});
    Shown::settled(desk, scene);
    SAME(view.section(), std::size_t{1});
    SAME(*view.sections().current, std::size_t{1});
    OUGHT(view.lines().front().starts_with(said::sheet::sections::video() + " #1 · FFV1"));
    SAME(view.count(), said::sheet::section(said::sheet::sections::video()) + " · " + said::sheet::parameters(12, "12"));
    scene.press(Key{Code::tab, Mods{.shift = true}});
    Shown::settled(desk, scene);
    SAME(view.section(), std::size_t{0});
    scene.press(Key{Code::tab, Mods{.shift = true}});
    Shown::settled(desk, scene);
    SAME(view.section(), std::size_t{5});

    const std::optional<tal::Spot> chapters = scene.where(said::sheet::sections::chapters());

    OUGHT(chapters.has_value());

    if (chapters) scene.click(*chapters);

    Shown::settled(desk, scene);
    SAME(view.section(), std::size_t{4});
    OUGHT(view.sections().focused());
    scene.press(Key{Code::up});
    Shown::settled(desk, scene);
    SAME(view.section(), std::size_t{3});
    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);
    OUGHT(view.table().focused());

    SAME(view.switches().size(), std::size_t{4});
    scene.click(*view.switches()[0]);
    Shown::settled(desk, scene);
    OUGHT(shown.card().sieving().editable);
    OUGHT(view.switches()[0]->has_class("on"));
    shown.screen->commands().find("properties-editable")->run();
    Shown::settled(desk, scene);
    OUGHT(!shown.card().sieving().editable);
    OUGHT(!view.switches()[0]->has_class("on"));
    shown.screen->commands().find("properties-filled")->run();
    Shown::settled(desk, scene);
    OUGHT(shown.card().sieving().filled);
    OUGHT(view.switches()[2]->has_class("on"));

    scene.press(Key{Code::escape});
    Shown::settled(desk, scene);
    OUGHT(shown.screen->workspace().active() == shown.screen->workspace().panes()[0]);
}

// A filter not pinned goes when the card follows the cursor to another file; pinned, it stays.
// The card's filter, switches and pin go with the layout and come back from it.
TRIAL("Properties: the pinned filter, and the card kept in a layout") {
    Desk desk;
    Scene scene{{.screen = {120, 40}}};

    furnished(desk);

    Shown shown{desk, scene, "film.mkv"};

    shown.card().filter(PropertyFilter{"pol"});
    shown.folder().point("note.txt");
    Shown::settled(desk, scene);
    OUGHT(shown.card().filter().empty());
    SAME(shown.card().sheet().head.title, std::string{"note.txt"});

    shown.folder().point("film.mkv");
    Shown::settled(desk, scene);
    shown.card().filter(PropertyFilter{"pol"});
    shown.card().pin(true);
    shown.card().sieving(Sieving{.filled = true});
    shown.folder().point("note.txt");
    Shown::settled(desk, scene);
    SAME(shown.card().filter().text(), std::string{"pol"});

    const tal::json::Value record = shown.card().saved();
    const std::shared_ptr<twa::PropertiesCard> back = twa::PropertiesCard::restored(tal::Port<tal::fs::Files>{desk.memory}, record);

    QUIETED(desk.loop);
    SAME(back->kind(), std::string{"properties"});
    SAME(back->filter().text(), std::string{"pol"});
    OUGHT(back->pinned());
    OUGHT(back->sieving() == (Sieving{.filled = true}));
    OUGHT(back->entry() && back->entry()->where.same(Path{"/home/note.txt"}));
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

// The card over a film of a library, a folder with its description and poster: the poster in
// the head, the title of the description, its state with a ✓ (in the part "ok") before what it
// holds, and the section of the description.
TRIAL("Properties: the card of an item of a library") {
    Desk desk;
    Scene scene{{.screen = {140, 40}}};

    desk.folder("/Filmy/Blade Runner (1982)");
    desk.file("/Filmy/Blade Runner (1982)/Blade Runner (1982).mkv", lump(ffmpeg_film));
    desk.file("/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo", "<movie><title>Łowca androidów</title><year>1982</year></movie>");
    desk.file("/Filmy/Blade Runner (1982)/poster.jpg", "poster");
    tal::wait(desk.loop, twa::founded(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));

    tal::Document document{scene.time()};
    tal::Layers* layers = &document.children().add<tal::Layers>();
    auto screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                                tal::Port<tal::Desktop>{desk.desktop}, Path{"/Filmy"});

    (void)layers->open(screen);
    scene.show(document);
    screen->begun();
    Shown::settled(desk, scene);
    dynamic_cast<twa::FolderCard&>(*screen->workspace().panes()[0]->card()).point("Blade Runner (1982)");
    screen->commands().find("properties")->run();
    Shown::settled(desk, scene);
    Shown::settled(desk, scene);

    auto& card = dynamic_cast<twa::PropertiesCard&>(*screen->workspace().panes()[1]->card());
    auto& view = dynamic_cast<twa::PropertiesView&>(*screen->workspace().panes()[1]->view());

    OUGHT(card.item().has_value());
    OUGHT(!card.poster_picture().empty());
    SAME(view.head().front(), std::string{"Łowca androidów"});
    SAME(view.head()[1], std::string{"(1982)"});
    OUGHT(ids_of(card.sheet()) == (std::vector<std::string>{"nfo", "file"}));

    const std::string standing = *view.standing().text;

    OUGHT(standing.find("✓ " + said::sheet::described()) != std::string::npos);
    OUGHT(!view.standing().marks->empty());

    for (const tal::Mark& one : *view.standing().marks) {
        SAME(standing.substr(one.from, one.upto - one.from), std::string{"✓"});
        SAME(one.part, std::string{"ok"});
    }
}
