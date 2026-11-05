#include "twa/infoview.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/encoding.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/meta.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/snapshot.hpp"
#include "talcite/unpack.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"
#include "twa/skins.hpp"

#include "cells.hpp"
#include "census.hpp"
#include "infosheet.hpp"
#include "mediawords.hpp"
#include "prompts.hpp"
#include "prose.hpp"
#include "tagger.hpp"
#include "tags.hpp"
#include "unpack.hpp"
#include "xml.hpp"

#include "proving.hpp"
#include "stage.hpp"

// Trials of the Info window: the sums of a text file, the drawings to scale, the words of numbers,
// the census of a library, and the window itself for a video, a piece of music in an album, a PDF
// document (also an encrypted one), a library item, a series and the root of a library. The window
// reads through the same seams as the program: the real tag reader with miniz for PDF, a fixed
// description of a video for the picture, the fake tags of the music trials for an album.

namespace {

namespace stdfs = std::filesystem;

constexpr talcite::ui::Mods ctrl{.ctrl = true};

// The mono skin, with Unicode glyphs or ASCII ones.
[[nodiscard]] talcite::ui::Skin monochrome(bool unicode) {
    talcite::ui::Skin made = twa::skins::read("mono").get();

    made.unicode(unicode);

    return made;
}

// Bytes of a text.
[[nodiscard]] talcite::Bytes bytes_of(std::string_view text) {
    return talcite::Bytes(reinterpret_cast<const std::byte*>(text.data()), reinterpret_cast<const std::byte*>(text.data()) + text.size());
}

// The sums of a text fed at once.
[[nodiscard]] std::optional<twa::ui::Prose> read_whole(std::string_view text) {
    twa::ui::Reading reading;
    const talcite::Bytes bytes = bytes_of(text);

    if (!reading.fed(std::span<const std::byte>{bytes.data(), bytes.size()})) return std::nullopt;

    return reading.ended();
}

// The sums of a text fed one byte at a time, so that every sequence and every CR LF is cut.
[[nodiscard]] std::optional<twa::ui::Prose> read_bytewise(std::string_view text) {
    twa::ui::Reading reading;
    const talcite::Bytes bytes = bytes_of(text);

    for (const std::byte& one : bytes)
        if (!reading.fed(std::span<const std::byte>{&one, 1})) return std::nullopt;

    return reading.ended();
}

// How many cells of a drawing's line lie in the role.
[[nodiscard]] std::size_t cells_in(const twa::ui::Inked& one, std::string_view role) {
    std::size_t made = 0;

    for (const talcite::ui::Mark& mark : one.marks)
        if (mark.role == role) made += static_cast<std::size_t>(talcite::measured(std::string_view{one.text}.substr(mark.from, mark.upto - mark.from)).wide);

    return made;
}

// A video's description as a tag reader would give it: a picture of 1920 by 800 in HEVC with ten
// bits and PQ, two sounds, Polish subtitles, an hour and a half; or, with `full_hd`, 1920 by 1080
// in H.264.
class Described final : public talcite::MetaProvider {
public:
    explicit Described(bool full_hd = false) : full_hd_(full_hd) {}

    // The provider's name.
    [[nodiscard]] std::string_view name() const override { return "fixed video"; }

    // The same description for every file.
    [[nodiscard]] std::string describe(talcite::meta::Reader&, talcite::meta::Description& into) override {
        into.type = "video/x-matroska";
        into.properties.duration = std::chrono::milliseconds{5'400'000};

        talcite::meta::Stream picture;

        picture.kind = talcite::meta::Stream::Kind::video;
        picture.codec = full_hd_ ? "h264" : "hevc";
        picture.width = 1920;
        picture.height = full_hd_ ? 1080 : 800;
        picture.depth = full_hd_ ? 8 : 10;
        picture.transfer = full_hd_ ? talcite::meta::Transfer::standard : talcite::meta::Transfer::pq;

        talcite::meta::Stream first;

        first.kind = talcite::meta::Stream::Kind::audio;
        first.codec = "dts";
        first.channels = 6;
        first.language = "eng";

        talcite::meta::Stream second;

        second.kind = talcite::meta::Stream::Kind::audio;
        second.codec = "ac3";
        second.channels = 2;
        second.language = "pol";
        second.name = "Lektor";

        talcite::meta::Stream words;

        words.kind = talcite::meta::Stream::Kind::subtitle;
        words.codec = "srt";
        words.language = "pol";

        into.streams = {picture, first, second, words};

        return {};
    }

    // No pictures.
    [[nodiscard]] std::string picture(talcite::meta::Reader&, std::size_t, talcite::Bytes&) override { return "There is no such picture."; }

private:
    bool full_hd_ = false;
};

// The readers of the window with a tag reader behind the meta seam.
[[nodiscard]] twa::codecs::Readers reading_with(std::shared_ptr<talcite::MetaProvider> meta) {
    return twa::codecs::Readers{twa::codecs::Xml{talcite::adapters::pugixml::codec()}, twa::codecs::Meta{std::move(meta)}};
}

// The real tag reader with miniz unpacking PDF streams, as twa binds it.
[[nodiscard]] std::shared_ptr<talcite::MetaProvider> real_tags() {
    return talcite::adapters::tags::provider(talcite::Seam<talcite::UnpackProvider>{talcite::adapters::miniz::provider()});
}

// A file of the content, its folders made first.
void put(const stdfs::path& where, std::string_view content = "wideo") {
    stdfs::create_directories(where.parent_path());

    std::ofstream{where, std::ios::binary} << content;
}

// A PDF file of the objects, numbered from one, with a classic cross-reference table computed from
// where they land and a trailer with the extra keys.
[[nodiscard]] std::string pdf_of(const std::vector<std::string>& objects, const std::string& trailer) {
    std::string made = "%PDF-1.4\n";
    std::vector<std::size_t> offsets;

    for (std::size_t at = 0; at < objects.size(); ++at) {
        offsets.push_back(made.size());
        made += std::to_string(at + 1) + " 0 obj\n" + objects[at] + "\nendobj\n";
    }

    const std::size_t table = made.size();

    made += "xref\n0 " + std::to_string(objects.size() + 1) + "\n0000000000 65535 f\r\n";

    for (const std::size_t one : offsets) {
        char line[32];

        (void)std::snprintf(line, sizeof line, "%010zu 00000 n\r\n", one);

        made += line;
    }

    made += "trailer\n<< /Size " + std::to_string(objects.size() + 1) + " " + trailer + " >>\nstartxref\n" + std::to_string(table) + "\n%%EOF\n";

    return made;
}

// The window alone in a root with the mono skin, looking at an entry; returns once nothing is
// counted any more and the volume has come.
struct Shown {
    talcite::Loop& loop;
    talcite::ui::Root top;
    std::shared_ptr<twa::ui::InfoView> view;

    // A window over the readers, in a root with the mono skin and Unicode glyphs.
    Shown(talcite::Loop& given, twa::codecs::Readers readers)
        : loop(given), view(std::make_shared<twa::ui::InfoView>(std::move(readers), talcite::Seam<talcite::ImageProvider>{})) {
        top.unicode(true);
        top.skin(monochrome(true));
        top.children().add(view);
    }

    // Points the window at the file or folder and waits until it has said all it can.
    [[nodiscard]] bool looked(const stdfs::path& where, std::optional<twa::shelf::Item> item = std::nullopt) {
        std::optional<talcite::fs::Entry> got;

        (void)outcome(loop, talcite::fs::entry(where).then([&got](talcite::fs::Entry one) { got = one; }));

        twa::ui::Pointed what;

        what.entry = got;
        what.item = std::move(item);
        what.folder = where.parent_path();

        view->look(what);

        return awaited(loop, [this] { return !view->reading() && view->text().find("Volume") != std::string::npos; });
    }

    // The text of the window.
    [[nodiscard]] const std::string& text() const { return view->text(); }
};

}

// A text is read for how it is written: the ends of its lines (here mixed, CRLF first, LF from the
// fourth line), whether its last line has one, its lines and empty lines, words, characters and
// bytes, the characters outside ASCII in order, its longest line and its tabs. Fed byte by byte it
// gives the same, so a sequence or a CR LF cut between two pieces is read whole.
TRIAL("Info: a text is read for its line ends, lines, words, characters and longest line") {
    const std::string_view text = "Ala ma kota\r\nżółć\r\n\r\n\tWiersz z tabulatorem\nostatni bez końca";

    const std::optional<twa::ui::Prose> whole = read_whole(text);

    ought(whole.has_value());

    if (!whole) return;

    same(whole->coding, twa::ui::Coding::utf8);
    ought(!whole->marked);
    same(whole->crlf, std::uint64_t{3});
    same(whole->lf, std::uint64_t{1});
    same(whole->switched, std::optional<std::uint64_t>{4});
    ought(!whole->ended);
    same(whole->lines, std::uint64_t{5});
    same(whole->empty, std::uint64_t{1});
    same(whole->words, std::uint64_t{10});
    same(whole->characters, std::uint64_t{53});
    same(whole->bytes, std::uint64_t{text.size()});
    same(whole->foreign, std::uint64_t{5});
    same(whole->letters, (std::vector<char32_t>{U'ó', U'ć', U'ł', U'ń', U'ż'}));
    same(whole->measure.longest, std::uint64_t{21});
    same(whole->measure.longest_at, std::uint64_t{4});
    same(whole->tabs, std::uint64_t{1});

    same(read_bytewise(text), whole);
}

// The coding: UTF-16 by its byte order mark in either order (a surrogate pair is one character),
// UTF-8 with its mark, ASCII, and an eight-bit text of a code page, whose characters are its bytes
// and whose letters are not named; a zero makes a file binary, which is no text at all.
TRIAL("Info: UTF-16 and UTF-8 by their marks, ASCII, an eight-bit text, and a binary file") {
    const std::optional<twa::ui::Prose> little = read_whole(std::string_view{"\xFF\xFE" "A\0B\x01\r\0\n\0=\xD8\x00\xDE", 14});

    ought(little.has_value());

    if (little) {
        same(little->coding, twa::ui::Coding::utf16le);
        ought(little->marked);
        same(little->lines, std::uint64_t{2});
        same(little->crlf, std::uint64_t{1});
        same(little->characters, std::uint64_t{3});
        same(little->letters, (std::vector<char32_t>{U'ł', U'\U0001F600'}));
    }

    const std::optional<twa::ui::Prose> big = read_whole(std::string_view{"\xFE\xFF\0A\x01" "B", 6});

    ought(big.has_value() && big->coding == twa::ui::Coding::utf16be && big->characters == 2);

    const std::optional<twa::ui::Prose> marked = read_whole("\xEF\xBB\xBFza\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87\n");

    ought(marked.has_value() && marked->coding == twa::ui::Coding::utf8 && marked->marked && marked->characters == 6 && marked->ended);

    const std::optional<twa::ui::Prose> plain = read_whole("one two\nthree\n");

    ought(plain.has_value() && plain->coding == twa::ui::Coding::ascii && plain->words == 3 && plain->lf == 2 && !plain->switched);

    const std::optional<twa::ui::Prose> eight = read_whole("za\xBF\xF3\xB3\xE6 g\xEA\x9Cl\xB9\n");

    ought(eight.has_value());

    if (eight) {
        same(eight->coding, twa::ui::Coding::eight);
        same(eight->characters, eight->bytes);
        same(eight->foreign, std::uint64_t{7});
        ought(eight->letters.empty());
        same(eight->measure.longest, std::uint64_t{12});
    }

    ought(!read_whole(std::string_view{"PK\x03\x04\0\0", 6}).has_value());
    ought(!read_bytewise(std::string_view{"abc\0def", 7}).has_value());

    const std::optional<twa::ui::Prose> nothing = read_whole("");

    ought(nothing.has_value() && nothing->lines == 0 && nothing->ended);
}

// A frame is drawn to scale inside its 16:9 outline: a cinema frame of 2.40:1 fills the width and
// takes six of the eight rows, a 4:3 frame fills the height and takes 22 of the 28 columns; the
// label stands in the middle. A page is drawn the same way without the outline.
TRIAL("Info: a frame and a page are drawn to scale") {
    const talcite::ui::Skin skin = monochrome(false);

    const std::vector<twa::ui::Inked> cinema = twa::ui::framed(1920, 800, "1920 x 800", true, skin);

    same(cinema.size(), std::size_t{8});

    std::size_t rows = 0;

    for (const twa::ui::Inked& one : cinema)
        if (cells_in(one, "twa.info.frame") > 0) ++rows;

    same(rows, std::size_t{6});
    same(cells_in(cinema[1], "twa.info.frame"), std::size_t{28});
    ought(cinema[4].text.find("1920 x 800") != std::string::npos);
    same(cells_in(cinema[0], "twa.info.outline"), std::size_t{28});

    const std::vector<twa::ui::Inked> tv = twa::ui::framed(1440, 1080, "4:3", true, skin);

    same(cells_in(tv[0], "twa.info.frame"), std::size_t{22});
    same(cells_in(tv[0], "twa.info.outline"), std::size_t{6});

    const std::vector<twa::ui::Inked> page = twa::ui::framed(5953, 8419, "210x297", false, skin);

    same(cells_in(page[0], "twa.info.frame"), std::size_t{12});
    same(cells_in(page[0], "twa.info.outline"), std::size_t{0});
    ought(twa::ui::framed(0, 800, "x", true, skin).empty());
}

// The sampling plane: a file of 24 bit and 96 kHz takes half the width and three of the four rows
// inside the outline of 192 kHz and 32 bit; a CD takes its corner. Bars go in eighths of a cell, a
// stacked bar gives the cells left by rounding to the largest remainders, and the small chart has
// eight heights.
TRIAL("Info: the sampling plane, bars in eighths, a stacked bar and a small chart") {
    const talcite::ui::Skin skin = monochrome(true);

    const std::vector<twa::ui::Inked> plane = twa::ui::sampled(96000, 24, skin);

    same(plane.size(), std::size_t{6});
    same(cells_in(plane[2], "twa.info.sample") + cells_in(plane[2], "twa.info.size"), std::size_t{13});
    same(cells_in(plane[1], "twa.info.sample"), std::size_t{0});
    same(cells_in(plane[4], "twa.info.cd") + cells_in(plane[4], "twa.info.size"), std::size_t{6});
    ought(plane[4].text.find("CD") != std::string::npos);

    const std::string full = talcite::utf8::encode(skin.glyph("twa.info.bar.full"));
    const std::string half = talcite::utf8::encode(skin.glyph("twa.info.bar.4"));

    same(twa::ui::barred(0.5, 4, "twa.info.bar", skin).text, full + full + "  ");
    same(twa::ui::barred(0.125, 4, "twa.info.bar", skin).text, half + "   ");
    same(twa::ui::barred(2.0, 2, "twa.info.bar", skin).text, full + full);
    same(twa::ui::barred(0.0, 3, "twa.info.bar", skin).text, std::string{"   "});

    const twa::ui::Inked bar = twa::ui::stacked({{"twa.state.tidy", 1}, {"twa.state.proposed", 1}, {"twa.state.clashing", 1}}, 10, skin);

    same(cells_in(bar, "twa.state.tidy"), std::size_t{4});
    same(cells_in(bar, "twa.state.proposed"), std::size_t{3});
    same(cells_in(bar, "twa.state.clashing"), std::size_t{3});

    const twa::ui::Inked chart = twa::ui::sparked({0, 4, 8}, "twa.info.bar", skin);

    same(chart.text, talcite::utf8::encode(skin.glyph("twa.info.spark.1")) + talcite::utf8::encode(skin.glyph("twa.info.spark.5")) +
                         talcite::utf8::encode(skin.glyph("twa.info.spark.8")));
}

// The words of numbers: a running time, a rate, a ratio, a PDF date (the time as written, the
// zone left out), a codec, a layout of channels, the proportions a census groups frames by.
TRIAL("Info: running times, rates, ratios, dates, codecs and proportions in words") {
    same(twa::ui::lasted(std::chrono::milliseconds{9'840'000}), std::string{"2 h 44 min"});
    same(twa::ui::lasted(std::chrono::milliseconds{120'000}), std::string{"2 min"});
    same(twa::ui::lasted(std::chrono::milliseconds{7'000}), std::string{"7 s"});
    same(twa::ui::paced(50'140'000), std::string{"50.1 Mb/s"});
    same(twa::ui::paced(119'000), std::string{"119 kb/s"});
    same(twa::ui::ratio_of(1920, 800), std::string{"2.40:1"});
    same(twa::ui::pdf_date("D:20260302141137+01'00'"), std::string{"2026-03-02 14:11:37"});
    same(twa::ui::pdf_date("D:2026"), std::string{"2026"});
    same(twa::ui::pdf_date("yesterday"), std::string{"yesterday"});
    same(twa::ui::codec_name("hevc"), std::string{"HEVC"});
    same(twa::ui::codec_name("pcm_s24le"), std::string{"PCM"});
    same(twa::ui::codec_name("x-unknown"), std::string{"X-UNKNOWN"});
    same(twa::ui::channels_of(6), std::string{"5.1"});
    same(twa::ui::channels_of(2), std::string{"stereo"});

    // The readers of tags name MPEG-2 and MPEG-1 "mpeg2" and "mpeg1", not as ffmpeg does; Info
    // looked for ffmpeg's names and showed "MPEG2". One table for every window now (`mediawords`).
    same(twa::ui::codec_name("mpeg2"), std::string{"MPEG-2"});
    same(twa::ui::codec_name("mpeg1"), std::string{"MPEG-1"});
    same(twa::ui::channels_of(7), std::string{"6.1"});
    same(twa::ui::clocked(std::chrono::milliseconds{9'840'000}), std::string{"2:44:00"});
    same(twa::ui::clocked(std::chrono::milliseconds{65'000}), std::string{"1:05"});
    same(twa::ui::aspect_of(1920, 1080), std::string{"16:9"});
    same(twa::ui::aspect_of(1920, 800), std::string{"2.39:1"});
    same(twa::ui::aspect_of(1440, 1080), std::string{"4:3"});
    same(twa::ui::aspect_of(1500, 1000), std::string{"1.50:1"});
    same(twa::ui::aspect_of(0, 1000), std::string{});
}

// A census adds up items (their kinds, descriptions, posters, ids, decades), the episodes of a
// series in their seasons, the pictures of videos by rung, light and proportions with their
// running time and sizes per kind, and the history's entries with the last one.
TRIAL("Info: a census adds up items, episodes, pictures and history") {
    twa::ui::Census census;

    twa::shelf::Item heat;

    heat.card.identity = twa::shelf::Identity{twa::shelf::Kind::movie, "Heat", {}, twa::shelf::Years{1995, {}}};
    heat.nfo = "/a/Heat.nfo";
    heat.poster = "/a/poster.jpg";
    heat.card.description.set(twa::shelf::Trait::ids, std::map<std::string, std::string>{{"tmdb", "949"}});

    twa::shelf::Item alien;

    alien.card.identity = twa::shelf::Identity{twa::shelf::Kind::movie, "Alien", {}, twa::shelf::Years{1979, {}}};

    twa::ui::counted(census, heat);
    twa::ui::counted(census, alien);

    same(census.items, std::size_t{2});
    same(census.kinds[twa::shelf::Kind::movie], std::size_t{2});
    same(census.nfo, std::size_t{1});
    same(census.posters, std::size_t{1});
    same(census.identified, std::size_t{1});
    same(census.decades, (std::map<int, std::size_t>{{1970, 1}, {1990, 1}}));

    const auto season = [](int number) {
        return std::make_shared<const twa::shelf::Identity>(twa::shelf::Identity{twa::shelf::Kind::season, {}, {}, {}, number});
    };

    std::vector<twa::shelf::Episode> episodes;

    for (const int one : {1, 1, 2})
        episodes.push_back(twa::shelf::Episode{"/a/e.mkv", {}, twa::shelf::Identity{twa::shelf::Kind::episode, "x", {}, {}, 1, {}, {}, season(one)}});

    twa::ui::counted(census, episodes);

    same(census.kinds[twa::shelf::Kind::episode], std::size_t{3});
    same(census.seasons, std::size_t{2});

    twa::shelf::Look look;

    look.size = 1000;
    look.told = talcite::meta::Description{};
    look.told->properties.duration = std::chrono::milliseconds{3'600'000};

    talcite::meta::Stream picture;

    picture.kind = talcite::meta::Stream::Kind::video;
    picture.width = 3840;
    picture.height = 2160;
    picture.transfer = talcite::meta::Transfer::hlg;

    look.told->streams = {picture};

    twa::ui::counted(census, look, twa::shelf::Kind::movie);
    twa::ui::counted(census, twa::shelf::Look{}, twa::shelf::Kind::episode);

    same(census.pictures.looked, std::size_t{2});
    same(census.pictures.rungs, (std::map<std::string, std::size_t>{{"2160p", 1}}));
    same(census.pictures.hlg, std::size_t{1});
    same(census.pictures.aspects, (std::map<std::string, std::size_t>{{"16:9", 1}}));
    same(census.pictures.lasting, std::chrono::milliseconds{3'600'000});
    same(census.bytes[twa::shelf::Kind::movie], std::uintmax_t{1000});
    same(census.sized[twa::shelf::Kind::episode], std::size_t{1});

    twa::shelf::Entry early;
    twa::shelf::Entry late;

    early.when = std::chrono::sys_seconds{std::chrono::seconds{1000}};
    late.when = std::chrono::sys_seconds{std::chrono::seconds{2000}};
    late.cause = twa::shelf::Cause::drop;

    twa::ui::counted(census, std::vector<twa::shelf::Entry>{late, early});

    same(census.entries, std::optional<std::size_t>{2});
    same(census.last, std::optional<std::chrono::sys_seconds>{late.when});
    same(census.last_cause, std::optional<twa::shelf::Cause>{twa::shelf::Cause::drop});
}

// A video file: the frame to scale with its size, proportions and kind, codec, depth and light,
// running time and rate, the container; each sound with its codec, layout and language; the
// subtitles in the file and beside it; the volume last.
TRIAL("Info: a video shows its frame to scale, its sounds and its subtitles") {
    talcite::Loop loop;

    const stdfs::path folder = nooked("twa-info-wideo");

    put(folder / "Heat (1995).mkv", std::string(1000, 'x'));
    put(folder / "Heat (1995).en.srt", "1\n");

    Shown shown{loop, reading_with(std::make_shared<Described>())};

    ought(shown.looked(folder / "Heat (1995).mkv"));

    const std::string& text = shown.text();

    ought(text.find("Picture  1080p") != std::string::npos);
    ought(text.find("1920 × 800 px") != std::string::npos);
    ought(text.find("2.40:1 · cinema") != std::string::npos);
    ought(text.find("HEVC · 10-bit") != std::string::npos);
    ought(text.find(" HDR10 ") != std::string::npos);
    ought(text.find("1 h 30 min") != std::string::npos);
    ought(text.find("Matroska") != std::string::npos);
    ought(text.find("DTS 5.1") != std::string::npos);
    ought(text.find("AC-3 stereo") != std::string::npos);
    ought(text.find("Lektor") != std::string::npos);
    ought(text.find("In the file") != std::string::npos);
    ought(text.find("Beside") != std::string::npos);
    ought(text.find("Volume") != std::string::npos);

    settled(loop);
}

// A piece of music: what its tags say, how it sounds, and its album: the other sound files of its
// folder in the order of their names, with their titles from the tags, the one pointed at marked.
TRIAL("Info: a piece of music shows its tags and its album") {
    talcite::Loop loop;

    const stdfs::path folder = nooked("twa-info-album");

    put(folder / "01 - Jeden.mp3", id3("Nagrania", "Czesław Niemen", "1/3", "Jednego serca"));
    put(folder / "02 - Dwa.mp3", id3("Nagrania", "Czesław Niemen", "2/3", "Dziwny jest ten świat"));
    put(folder / "03 - Trzy.mp3", id3("Nagrania", "Czesław Niemen", "3/3", "Sen o Warszawie"));
    put(folder / talcite::fs::from_string("okładka.jpg"), "jpeg");

    Shown shown{loop, faked()};

    ought(shown.looked(folder / "02 - Dwa.mp3"));

    const std::string& text = shown.text();

    ought(text.find("Dziwny jest ten świat") != std::string::npos);
    ought(text.find("Czesław Niemen") != std::string::npos);
    ought(text.find("2 of 3") != std::string::npos);
    ought(text.find("Album  3 tracks") != std::string::npos);
    ought(text.find("Jednego serca") != std::string::npos);
    ought(text.find("Sen o Warszawie") != std::string::npos);
    ought(text.find("▸ 2") != std::string::npos);
    ought(text.find("okładka") == std::string::npos);

    settled(loop);
}

// An album of a library in Info: its folder read as an album, with its tracks, as a single track
// shows the album it belongs to.
TRIAL("Info: an album item shows its tracks") {
    talcite::Loop loop;

    const stdfs::path folder = nooked("twa-info-album-item") / "Nagrania";

    put(folder / "01 - Jeden.mp3", id3("Nagrania", "Czesław Niemen", "1/2", "Jednego serca"));
    put(folder / "02 - Dwa.mp3", id3("Nagrania", "Czesław Niemen", "2/2", "Dziwny jest ten świat"));

    twa::shelf::Item album;

    album.card.identity.kind = twa::shelf::Kind::album;
    album.card.identity.title = "Nagrania";
    album.path = folder;

    Shown shown{loop, faked()};

    ought(shown.looked(folder, album));
    ought(awaited(loop, [&shown] { return shown.text().find("Album  2 tracks") != std::string::npos; }));
    ought(shown.text().find("Dziwny jest ten świat") != std::string::npos);

    settled(loop);
}

// A PDF document through the real tag reader: its information, the most common page drawn with
// its paper, how many sizes and pages, which pages carry text, the fonts and the form.
TRIAL("Info: a PDF document shows its information, its pages and its fonts") {
    talcite::Loop loop;

    const stdfs::path folder = nooked("twa-info-pdf");

    put(folder / "raport.pdf",
        pdf_of({"<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
                "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595.276 841.89] /Resources << /Font << /F1 5 0 R >> >> >>",
                "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595.276 419.53] >>", "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
                "<< /Title (Raport roczny) /Author (Ewa) /Producer (pdfTeX-1.40.26) /CreationDate (D:20260302141137+01'00') >>"},
               "/Root 1 0 R /Info 6 0 R"));

    Shown shown{loop, reading_with(real_tags())};

    ought(shown.looked(folder / "raport.pdf"));

    const std::string& text = shown.text();

    ought(text.find("Document  PDF 1.4") != std::string::npos);
    ought(text.find("Raport roczny") != std::string::npos);
    ought(text.find("Ewa") != std::string::npos);
    ought(text.find("pdfTeX-1.40.26") != std::string::npos);
    ought(text.find("2026-03-02 14:11:37") != std::string::npos);
    ought(text.find("Pages  2") != std::string::npos);
    ought(text.find("A4 · 210 × 297 mm") != std::string::npos);
    ought(text.find("portrait · 2 sizes") != std::string::npos);
    ought(text.find("1 of 2 pages have text") != std::string::npos);
    ought(text.find("1 · none embedded") != std::string::npos);
    ought(text.find("Form") != std::string::npos);

    settled(loop);
}

// An encrypted PDF says that it is encrypted, and nothing else about itself.
TRIAL("Info: an encrypted PDF says only that it is encrypted") {
    talcite::Loop loop;

    const stdfs::path folder = nooked("twa-info-pdf-zaszyfrowany");

    put(folder / "tajne.pdf", pdf_of({"<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
                                      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] >>", "<< /Title (Tajne) >>",
                                      "<< /Filter /Standard /V 2 /R 3 /Length 128 /O <00> /U <00> /P -4 >>"},
                                     "/Root 1 0 R /Info 4 0 R /Encrypt 5 0 R"));

    Shown shown{loop, reading_with(real_tags())};

    ought(shown.looked(folder / "tajne.pdf"));

    const std::string& text = shown.text();

    ought(text.find("Protection") != std::string::npos);
    ought(text.find("encrypted") != std::string::npos);
    ought(text.find("Pages") == std::string::npos);
    ought(text.find("Tajne") == std::string::npos);

    settled(loop);
}

// A text file through the window: how it is written, and how long its lines are once there are
// enough of them for a chart, one column a length when the lines are short, with an axis that
// names the ends and the middle and a note of the length most lines have.
TRIAL("Info: a text file shows its coding, its line ends and the lengths of its lines") {
    talcite::Loop loop;

    const stdfs::path folder = nooked("twa-info-tekst");

    std::string lines;

    for (int at = 0; at < 30; ++at) lines += std::string(static_cast<std::size_t>(at % 7 + 1), 'a') + "\r\n";

    put(folder / "list.txt", lines);

    Shown shown{loop, twa::codecs::Readers{}};

    ought(shown.looked(folder / "list.txt"));

    const std::string& text = shown.text();

    ought(text.find("Text  ASCII") != std::string::npos);
    ought(text.find("CRLF (Windows)") != std::string::npos);
    ought(text.find("with a line end") != std::string::npos);
    ought(text.find("Line lengths") != std::string::npos);
    ought(text.find("7 characters · line 7") != std::string::npos);
    ought(text.find("0  3   7\n") != std::string::npos);
    ought(text.find("mostly 1 character\n") != std::string::npos);

    settled(loop);
}

// Lines of every length from 0 to 99 make a chart of twenty columns of five lengths each: the axis
// names 0, the middle column's 45 and 99, and the note gives the range of the first column, since
// all hold as many lines.
TRIAL("Info: the chart of long lines groups their lengths into twenty columns") {
    std::string text;

    for (std::size_t length = 0; length < 100; ++length) text += std::string(length, 'a') + "\n";

    const std::optional<twa::ui::Prose> read = read_whole(text);

    ought(read.has_value());

    if (!read) return;

    twa::ui::Facts facts;

    twa::ui::prose_facts(facts, *read, monochrome(true));

    const std::string written = twa::ui::written(facts).text;

    ought(written.find("0        45       99\n") != std::string::npos);
    ought(written.find("mostly 0–4 characters\n") != std::string::npos);
}

// A library item tells first what it is: its title, then in one dim line the original title, the
// years, the kind, the running time and the rating; the genres, the director, the first four
// actors and the premiere; its ids and its description files; its buttons on a line of their own.
// Then its plot, laid out for the width, the video of its content in one short section (the file,
// then a line each for the picture, the sounds and the subtitles), and only then its folder, with
// its size and contents in one line, and the volume in two.
TRIAL("Info: a library item tells what it is, then its plot, its video and its folder") {
    talcite::Loop loop;

    const stdfs::path folder = nooked("twa-info-pozycja") / "Heat (1995)";

    put(folder / "Heat (1995).mkv", std::string(100, 'x'));
    put(folder / "Heat (1995).en.srt", "1\n");

    twa::shelf::Item heat;

    heat.card.identity = twa::shelf::Identity{twa::shelf::Kind::movie, "Gorączka", {}, twa::shelf::Years{1995, {}}};
    heat.card.description.set(twa::shelf::Trait::original, std::string{"Heat"});
    heat.card.description.set(twa::shelf::Trait::runtime, std::chrono::minutes{170});
    heat.card.description.set(twa::shelf::Trait::rated, std::string{"R"});
    heat.card.description.set(twa::shelf::Trait::genre, std::vector<std::string>{"Crime", "Drama"});
    heat.card.description.set(twa::shelf::Trait::premiered, std::chrono::year_month_day{std::chrono::year{1995}, std::chrono::December, std::chrono::day{15}});
    heat.card.description.set(twa::shelf::Trait::cast, std::vector<twa::shelf::Actor>{{"Al Pacino", "Vincent Hanna", {}},
                                                                                       {"Robert De Niro", "Neil McCauley", {}},
                                                                                       {"Val Kilmer", "Chris Shiherlis", {}},
                                                                                       {"Jon Voight", "Nate", {}},
                                                                                       {"Tom Sizemore", "Michael Cheritto", {}}});
    heat.card.description.set(twa::shelf::Trait::plot, std::string{"A crew of thieves plans one last job while a detective closes in on them, "
                                                                   "and both men see how alike they are."});
    heat.card.description.set(twa::shelf::Trait::ids, std::map<std::string, std::string>{{"tmdb", "949"}, {"imdb", "tt0113277"}});
    heat.card.description.set(twa::shelf::Trait::director, std::vector<std::string>{"Michael Mann"});
    heat.path = folder;
    heat.content = folder / "Heat (1995).mkv";
    heat.nfo = folder / "Heat (1995).nfo";
    heat.size = 100;

    Shown shown{loop, reading_with(std::make_shared<Described>())};

    ought(shown.looked(folder, heat));

    const std::string& text = shown.text();

    ought(text.starts_with("Gorączka\n"));
    ought(text.find("Heat · 1995 · Movie · 2 h 50 min · R\n") != std::string::npos);
    ought(text.find("Crime · Drama") != std::string::npos);
    ought(text.find("Michael Mann") != std::string::npos);
    ought(text.find("Al Pacino, Robert De Niro, Val Kilmer, Jon Voight\n") != std::string::npos);
    ought(text.find("Tom Sizemore") == std::string::npos);
    ought(text.find("1995-12-15") != std::string::npos);
    ought(text.find("imdb tt0113277 · tmdb 949") != std::string::npos);
    ought(text.find("NFO ✓ · poster — · backdrop —") != std::string::npos);
    ought(text.find("\n[Recognize as…]  [Card…]\n") != std::string::npos);
    ought(text.find("Library item") == std::string::npos);

    const std::size_t plot = text.find("Plot");
    const std::size_t picture = text.find("Picture");
    const std::size_t place = text.find("Folder");

    ought(text.find("Director") < plot);
    ought(text.find("A crew of thieves") != std::string::npos && plot < text.find("A crew of thieves"));
    ought(plot < picture);
    ought(picture < place);
    ought(place < text.find("Volume"));

    // The video in one short section, the folder and the volume briefly.
    ought(text.find("\n─ File  1080p") < picture);
    ought(text.find("\nHeat (1995).mkv   100 B · Matroska · 1 h 30 min\n") != std::string::npos);
    ought(text.find("1920 × 800 · 2.40:1 cinema · HEVC 10-bit") != std::string::npos);
    ought(text.find("1920 × 800 · 2.40:1 cinema · HEVC 10-bit") > picture);
    ought(text.find("DTS 5.1 eng · AC-3 stereo pol Lektor\n") != std::string::npos);
    ought(text.find("pol in the file · ") != std::string::npos);
    ought(text.find(" beside it\n") != std::string::npos);
    ought(text.find("HDR10") < picture);
    ought(text.find("1920 × 800 px") == std::string::npos);
    ought(text.find("100 B · 2 files · 0 folders\n") != std::string::npos);
    ought(text.find("100 B · 2 files · 0 folders\n") > place);
    ought(text.find("Holds") == std::string::npos);

    const std::size_t volume = text.find("Volume");
    const std::string after = text.substr(text.find('\n', volume) + 1);

    ought(after.find(" · ") < after.find('\n'));
    ought(after.find("taken") < after.find('\n', after.find('\n') + 1));
    ought(after.find("File system") == std::string::npos);

    settled(loop);
}

// The root of a library, from `..` inside it: the folder, then the census, from the items of the
// panel's scan (eight videos, more than are read at once): the items by kind, the seasons and
// episodes of its series, how many have their description and an id, the history; the pictures of
// all its videos by rung; the running time and the decades; the average size of a film and of an
// episode.
TRIAL("Info: the root of a library shows the census of the library") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path root = nooked("twa-info-biblioteka");

    put(root / "Heat (1995)" / "Heat (1995).mkv", std::string(3000, 'x'));
    put(root / "Heat (1995)" / "Heat (1995).nfo", "<movie><title>Heat</title><uniqueid type=\"tmdb\">949</uniqueid></movie>");
    put(root / "Alien (1979).mkv", std::string(1000, 'x'));
    put(root / "Poirot (1989)" / "tvshow.nfo", "<tvshow><title>Poirot</title></tvshow>");
    put(root / "Poirot (1989)" / "Season 01" / "Poirot S01E01.mkv", std::string(10, 'x'));
    put(root / "Poirot (1989)" / "Season 01" / "Poirot S01E02.mkv", std::string(30, 'x'));
    put(root / "Poirot (1989)" / "Season 02" / "Poirot S02E01.mkv", std::string(20, 'x'));
    put(root / "Poirot (1989)" / "Season 02" / "Poirot S02E02.mkv", std::string(40, 'x'));
    put(root / "Poirot (1989)" / "Season 02" / "Poirot S02E03.mkv", std::string(50, 'x'));
    put(root / "Poirot (1989)" / "Season 02" / "Poirot S02E04.mkv", std::string(60, 'x'));

    twa::shelf::founded(twa::shelf::Library{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}, twa::codecs::json()).get();

    twa::ui::Panels one{settings, reading_with(std::make_shared<Described>(true))};

    one.unicode(true);
    one.skin(monochrome(true));
    one.visit(one.left(), root);

    ought(awaited(loop, [&one, &root] { return one.left()->where() == root && !one.left()->entries().empty() && !one.left()->shelving(); }));

    one.left()->table()->which(0);

    ought(pressed(one, U'x', ctrl));
    ought(pressed(one, U'i'));
    ought(awaited(loop, [&one] { return !one.info()->reading() && one.info()->text().find("Average") != std::string::npos; }));

    const std::string& text = one.info()->text();

    ought(text.find("Library  Jellyfin") != std::string::npos);
    ought(text.find("3 · 2 films · 1 series") != std::string::npos);
    ought(text.find("2 seasons · 6 episodes") != std::string::npos);
    ought(text.find("1 of 3 have an id") != std::string::npos);
    ought(text.find("0 entries") != std::string::npos);
    ought(text.find("Picture  8 files") != std::string::npos);
    ought(text.find("1080p") != std::string::npos);
    ought(text.find("16:9 ×8") != std::string::npos);
    ought(text.find("12 h 0 min") != std::string::npos);
    ought(text.find("film 2.0 KB · episode 35 B") != std::string::npos);

    // The census came from the panel's own scan: `..` carries its items, shared, and says when the
    // scan runs. A change of that is announced, so Info learns it.
    ought(awaited(loop, [&one] {
        const twa::ui::Pointed seen = one.left()->pointed();

        return seen.items != nullptr && seen.items->size() == 3 && !seen.scanning;
    }));

    // A file that grows reads the listing again (the system's watch), and the scan stays with it:
    // the census does not have to scan the library anew.
    put(root / "Alien (1979).mkv", std::string(1500, 'x'));

    ought(awaited(loop, [&one] {
        for (const talcite::fs::Entry& each : one.left()->entries())
            if (each.where.filename() == "Alien (1979).mkv") return each.size == 1500;

        return false;
    }));

    ought(one.left()->pointed().items != nullptr);

    int heard = 0;

    const talcite::ui::Hook counting = one.left()->on<twa::ui::PointedEvent>([&heard](twa::ui::PointedEvent&) {
        ++heard;

        return false;
    });

    one.left()->shelving(true);
    one.left()->shelving(true);

    same(heard, 1);
    ought(one.left()->pointed().scanning);

    one.left()->shelving(false);

    same(heard, 2);

    settled(loop);
}

// On `..` of a library's root the census takes the items the panel beside has scanned: while that
// scan runs it waits, without a scan of its own, and counts the panel's items when they come. With
// neither (a root pointed at from outside, or a scan given up), it scans the root itself.
TRIAL("Info: the census takes the panel's items, waits for its scan, and scans only without them") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-info-spis");

    put(root / "Heat (1995)" / "Heat (1995).mkv", std::string(3000, 'x'));
    put(root / "Alien (1979).mkv", std::string(1000, 'x'));

    twa::shelf::founded(twa::shelf::Library{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}, twa::codecs::json()).get();

    // Three films the panel says it has, unlike the two on the disk, so that the count tells whose
    // items were taken.
    std::vector<twa::shelf::Item> theirs(3);

    for (std::size_t at = 0; at < theirs.size(); ++at) {
        theirs[at].path = root / ("Film " + std::to_string(at));
        theirs[at].card.identity.kind = twa::shelf::Kind::movie;
    }

    twa::ui::Pointed scanning;

    scanning.upward = true;
    scanning.folder = root;
    scanning.scanning = true;

    Shown shown{loop, reading_with(std::make_shared<Described>())};

    shown.view->look(scanning);

    ought(awaited(loop, [&shown] { return shown.text().find("Library  Jellyfin") != std::string::npos; }));

    settled(loop);

    ought(shown.view->counting());
    ought(shown.text().find("films") == std::string::npos);

    twa::ui::Pointed scanned = scanning;

    scanned.scanning = false;
    scanned.items = std::make_shared<const std::vector<twa::shelf::Item>>(theirs);

    shown.view->look(scanned);

    ought(awaited(loop, [&shown] { return !shown.view->reading() && shown.text().find("Volume") != std::string::npos; }));
    ought(shown.text().find("3 · 3 films") != std::string::npos);

    // Without the panel's items and without its scan, the census scans the root itself.
    twa::ui::Pointed alone = scanning;

    alone.scanning = false;

    Shown other{loop, reading_with(std::make_shared<Described>())};

    other.view->look(alone);

    ought(awaited(loop, [&other] { return !other.view->reading() && other.text().find("2 · 2 films") != std::string::npos; }));
}

// Info asks the disk only once the cursor has rested on a thing: at once it shows what the panel
// knows (a folder as a folder) and is still reading, without anything counted yet; the rest comes
// after the pause.
TRIAL("Info: the disk is asked only after the cursor rests") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-info-postoj");

    put(base / "kat" / "plik.txt", "treść");

    Shown shown{loop, reading_with(std::make_shared<Described>())};

    std::optional<talcite::fs::Entry> got;

    (void)outcome(loop, talcite::fs::entry(base / "kat").then([&got](talcite::fs::Entry one) { got = one; }));

    twa::ui::Pointed what;

    what.entry = got;
    what.folder = base;

    shown.view->look(what);

    ought(shown.view->reading());
    ought(!shown.view->counting());
    ought(shown.text().find("kat") != std::string::npos);
    ought(shown.text().find("Holds") != std::string::npos);
    ought(shown.text().find("Volume") == std::string::npos);

    ought(awaited(loop, [&shown] { return !shown.view->reading() && shown.text().find("Volume") != std::string::npos; }));
    ought(shown.text().find("1 file") != std::string::npos);
}

// A series: its seasons with a dot for every episode, and the pictures of its episodes.
TRIAL("Info: a series shows its seasons and the pictures of its episodes") {
    talcite::Loop loop;

    const stdfs::path root = nooked("twa-info-serial");
    const stdfs::path series = root / "Poirot (1989)";

    put(series / "tvshow.nfo", "<tvshow><title>Poirot</title></tvshow>");
    put(series / "Season 01" / "Poirot S01E01.mkv");
    put(series / "Season 01" / "Poirot S01E02.mkv");
    put(series / "Season 01" / "Poirot S01E03.mkv");
    put(series / "Season 02" / "Poirot S02E01.mkv");

    twa::shelf::founded(twa::shelf::Library{root, twa::shelf::Layout::jellyfin, twa::shelf::Realm::film}, twa::codecs::json()).get();

    twa::shelf::Item poirot;

    poirot.card.identity = twa::shelf::Identity{twa::shelf::Kind::series, "Poirot", {}, twa::shelf::Years{1989, {}}};
    poirot.path = series;

    Shown shown{loop, reading_with(std::make_shared<Described>(true))};

    ought(shown.looked(series, poirot));

    const std::string& text = shown.text();

    ought(text.find("Episodes  2 seasons · 4 episodes") != std::string::npos);
    ought(text.find("S01 ●●●   3") != std::string::npos);
    ought(text.find("S02 ●     1") != std::string::npos);
    ought(text.find("Picture  4 files") != std::string::npos);
    ought(text.find("16:9 ×4") != std::string::npos);

    settled(loop);
}

// --- Changes from Info ---------------------------------------------------------------------------

namespace {

// The first field under the node.
talcite::ui::Field* field_in(talcite::ui::Node& under) {
    if (auto* one = dynamic_cast<talcite::ui::Field*>(&under)) return one;

    for (std::size_t at = 0; at < under.children().many(); ++at)
        if (talcite::ui::Field* found = field_in(*under.children()[at])) return found;

    return nullptr;
}

// The row of the screen with the text and the column where the text starts, cell by cell.
std::optional<talcite::ui::Spot> spot_of(const talcite::Snapshot& seen, std::string_view line, std::string_view text) {
    for (int y = 0; y < seen.size().high; ++y) {
        const std::string row = read(seen, y);

        if (row.find(line) == std::string::npos) continue;

        if (const std::size_t at = row.find(text); at != std::string::npos) return talcite::ui::Spot{talcite::width(row.substr(0, at)), y};
    }

    return std::nullopt;
}

}

// What Info can change of a file stands as a button after its value, in one column: the name, the
// time and the permissions (or, where the system keeps none, the attributes); the size, the time of
// access and the owner are only told; a file has Open and Open with… on the line under its name.
// `..` changes nothing. A library item's name is the layout's: it has no button, a sentence under
// it says so, and the item has Recognize as... and its card.
TRIAL("Info: the buttons stand after what can be changed") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-info-przyciski");

    put(base / "notatki.txt", "treść");

    Shown shown{loop, reading_with(std::make_shared<Described>())};

    ought(shown.looked(base / "notatki.txt"));

    const std::string text = shown.text();

    const auto line_with = [&text](std::string_view start) {
        const std::size_t at = text.find(start);

        return at == std::string::npos ? std::string{} : text.substr(at, text.find('\n', at) - at);
    };

    ought(line_with("Name").find("[Change…]") != std::string::npos);
    ought(line_with("Modified").find("[Change…]") != std::string::npos);
    ought(line_with("Rights").find("[Change…]") != std::string::npos || line_with("Attributes").find("[Change…]") != std::string::npos);
    ought(line_with("Size").find("[Change…]") == std::string::npos);
    ought(line_with("Size").find("[Open]") == std::string::npos);
    ought(line_with("Accessed").find("[Change…]") == std::string::npos);
    same(line_with("Name").find("[Change…]"), line_with("Modified").find("[Change…]"));

    // Open and Open with… stand on the line under the name, in the column of the buttons.
    const std::size_t named = text.find('\n', text.find("Name")) + 1;
    const std::string opening = text.substr(named, text.find('\n', named) - named);

    ought(opening.find("[Open] [Open with…]") != std::string::npos);
    same(opening.find("[Open]"), line_with("Name").find("[Change…]"));

    // A link to the file opens as the file does; a link to nothing has nothing to open.
    if (symlinked(base / "skrot.txt", base / "notatki.txt", false)) {
        ought(shown.looked(base / "skrot.txt"));
        ought(shown.text().find("[Open] [Open with…]") != std::string::npos);
    }

    if (symlinked(base / "zerwany.txt", base / "nie-ma.txt", false)) {
        ought(shown.looked(base / "zerwany.txt"));
        ought(shown.text().find("zerwany.txt") != std::string::npos);
        ought(shown.text().find("[Open]") == std::string::npos);
    }

    // The folder from `..` inside it.
    twa::ui::Pointed upward;

    upward.upward = true;
    upward.folder = base;

    shown.view->look(upward);

    ought(awaited(loop, [&shown] { return !shown.view->reading() && shown.text().find("Volume") != std::string::npos; }));
    ought(shown.text().find("[Change…]") == std::string::npos);
    ought(shown.text().find("[Open]") == std::string::npos);

    // A library item.
    const stdfs::path root = nooked("twa-info-przyciski-biblioteka");

    put(root / "Heat (1995)" / "Heat (1995).mkv", std::string(100, 'x'));

    twa::shelf::Item heat;

    heat.path = root / "Heat (1995)";
    heat.content = root / "Heat (1995)" / "Heat (1995).mkv";
    heat.card.identity.kind = twa::shelf::Kind::movie;
    heat.card.identity.title = "Heat";

    ought(shown.looked(root / "Heat (1995)", heat));

    const std::string item = shown.text();
    const std::size_t name = item.find("Name");

    ought(item.substr(name, item.find('\n', name) - name).find("[Change…]") == std::string::npos);
    ought(item.find("The library's layout gives the name") != std::string::npos);
    ought(item.find("[Recognize as…]  [Card…]") != std::string::npos);
    ought(item.find("Modified") != std::string::npos);
    ought(item.find("[Open]") == std::string::npos);
}

// With the focus in Info, Up and Down go from button to button, the chosen one in its own role,
// and Enter announces the change; a click on a button announces its change too, with or without
// the focus.
TRIAL("Info: Up, Down and Enter choose a button, and so does a click") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-info-wybor");

    put(base / "notatki.txt", "treść");

    Shown shown{loop, reading_with(std::make_shared<Described>())};

    ought(shown.looked(base / "notatki.txt"));

    std::vector<twa::ui::Change> heard;
    std::vector<stdfs::path> about;

    const talcite::ui::Hook changes = shown.view->on<twa::ui::ChangeEvent>([&heard, &about](twa::ui::ChangeEvent& what) {
        heard.push_back(what.what());
        about.push_back(what.pointed().entry ? what.pointed().entry->where : stdfs::path{});

        return true;
    });

    (void)shown.top.render({{0, 0}, {100, 40}});

    shown.view->enter();

    ought(pressed(shown.top, talcite::ui::Code::enter));

    for (int step = 0; step < 3; ++step) {
        ought(pressed(shown.top, talcite::ui::Code::down));
        ought(pressed(shown.top, talcite::ui::Code::enter));
    }

    same(heard, (std::vector<twa::ui::Change>{twa::ui::Change::name, twa::ui::Change::open, twa::ui::Change::open_with, twa::ui::Change::time}));
    same(about.back(), base / "notatki.txt");

    // The chosen button is drawn in its own role.
    const talcite::Snapshot seen = shown.top.render({{0, 0}, {100, 40}});
    const std::optional<talcite::ui::Spot> chosen = spot_of(seen, "Modified", "[Change…]");

    ought(chosen.has_value());

    if (chosen) ought(seen.at(*chosen).style.reverse);

    // A click on the button of the rights (or the attributes).
    const std::optional<talcite::ui::Spot> rights = spot_of(seen, "Rights", "[Change…]");
    const std::optional<talcite::ui::Spot> flags = spot_of(seen, "Attributes", "[Change…]");
    const talcite::ui::Spot at = rights ? *rights : flags ? *flags : talcite::ui::Spot{};

    ought(rights.has_value() || flags.has_value());

    talcite::ui::ClickEvent click{{at.x + 1, at.y}, talcite::ui::Mouse::left};

    (void)shown.top.dispatch(click);

    same(heard.size(), std::size_t{5});

    if (heard.size() == 5) ought(heard.back() == twa::ui::Change::rights || heard.back() == twa::ui::Change::attributes);
}

// The time of a file as Info writes it reads back to the same moment; a text of another shape, a
// day the calendar does not have, or nothing gives nothing.
TRIAL("Info: the time as Info writes it reads back") {
    const std::chrono::sys_seconds when = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());

    same(twa::ui::cells::instant_of(twa::ui::cells::instant(when)), std::optional<std::chrono::sys_seconds>{when});
    same(twa::ui::cells::instant_of("  " + twa::ui::cells::instant(when) + " "), std::optional<std::chrono::sys_seconds>{when});
    ought(!twa::ui::cells::instant_of("2026-02-30 12:00:00").has_value());
    ought(!twa::ui::cells::instant_of("2026-10-29 25:00:00").has_value());
    ought(!twa::ui::cells::instant_of("2026-10-29").has_value());
    ought(!twa::ui::cells::instant_of("29.10.2026 12:00:00").has_value());
    ought(!twa::ui::cells::instant_of("").has_value());
}

// From Info in place of the right panel: Enter on the name opens the rename with the cursor before
// the extension, and the queue renames the file as F6 does, the left panel's cursor following it to
// its new name; the time is set from its window, a text of another shape keeping the window open
// with the right shape; the permissions from theirs, by the octal digits.
TRIAL("Info: the name, the time and the permissions change from Info") {
    talcite::Loop loop;

    twa::Settings settings;

    const stdfs::path base = nooked("twa-info-zmiany");

    put(base / "notatki.txt", "treść");
    put(base / "inny.txt", "x");

    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    ought(awaited(loop, [&one, &base] { return one.left()->where() == base && !one.left()->entries().empty(); }));

    one.left()->table()->focus();

    const auto pointed = [&one](const char* name) {
        const std::vector<talcite::fs::Entry> shown = one.left()->entries();

        for (std::size_t at = 0; at < shown.size(); ++at)
            if (shown[at].where.filename() == name) one.left()->table()->which(at);
    };

    pointed("notatki.txt");

    one.look(1, twa::ui::Look::info);

    ought(awaited(loop, [&one] { return !one.info()->reading() && one.info()->text().find("[Change…]") != std::string::npos; }));

    (void)one.render({{0, 0}, {120, 40}});

    // The name.
    one.info()->enter();

    ought(pressed(one, talcite::ui::Code::enter));
    ought(dynamic_cast<twa::ui::Prompt*>(one.modals()->current()) != nullptr);

    typed(one, "-nowe");

    if (talcite::ui::Field* field = field_in(*one.modals()->current())) same(field->text(), std::string{"notatki-nowe.txt"});

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&base] { return stdfs::exists(base / "notatki-nowe.txt"); }));
    ought(!stdfs::exists(base / "notatki.txt"));
    ought(awaited(loop, [&one, &base] {
        const talcite::fs::Entry* held = one.left()->current();

        return held != nullptr && held->where == base / "notatki-nowe.txt" && one.info()->text().find("notatki-nowe.txt") != std::string::npos;
    }));

    // The time: a wrong shape keeps the window open, the right one sets it.
    ought(awaited(loop, [&one] { return !one.info()->reading(); }));

    (void)one.render({{0, 0}, {120, 40}});

    one.info()->enter();

    for (int step = 0; step < 3; ++step) ought(pressed(one, talcite::ui::Code::down));

    ought(pressed(one, talcite::ui::Code::enter));
    ought(dynamic_cast<twa::ui::Stamp*>(one.modals()->current()) != nullptr);

    talcite::ui::Field* time = one.modals()->current() != nullptr ? field_in(*one.modals()->current()) : nullptr;

    ought(time != nullptr);

    if (time == nullptr) return;

    time->text("wczoraj");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(dynamic_cast<twa::ui::Stamp*>(one.modals()->current()) != nullptr);
    ought(anywhere(one.render({{0, 0}, {120, 40}}), "Write the time as 2026-10-29 19:47:10."));

    time->text("2001-02-03 04:05:06");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(one.modals()->current() == nullptr);

    const std::optional<std::chrono::sys_seconds> wanted = twa::ui::cells::instant_of("2001-02-03 04:05:06");

    ought(awaited(loop, [&base, &wanted] {
        return wanted && std::chrono::floor<std::chrono::seconds>(std::chrono::clock_cast<std::chrono::system_clock>(stdfs::last_write_time(base / "notatki-nowe.txt"))) == *wanted;
    }));

    ought(awaited(loop, [&one] { return !one.info()->reading() && one.info()->text().find("2001-02-03 04:05:06") != std::string::npos; }));

    (void)one.render({{0, 0}, {120, 40}});

    one.info()->enter();

    for (int step = 0; step < 4; ++step) ought(pressed(one, talcite::ui::Code::down));

    ought(pressed(one, talcite::ui::Code::enter));

#ifdef _WIN32
    // Windows keeps attributes in place of permissions: Read-only from their window.
    ought(dynamic_cast<twa::ui::Flags*>(one.modals()->current()) != nullptr);
    ought(pressed(one, U'r'));
    ought(pressed(one, U'o'));
    ought(awaited(loop, [&base] { return (stdfs::status(base / "notatki-nowe.txt").permissions() & stdfs::perms::owner_write) == stdfs::perms::none; }));

    std::error_code why;

    stdfs::permissions(base / "notatki-nowe.txt", stdfs::perms::owner_write, stdfs::perm_options::add, why);
#else
    // The permissions, by the octal digits.
    ought(dynamic_cast<twa::ui::Rights*>(one.modals()->current()) != nullptr);

    talcite::ui::Field* digits = one.modals()->current() != nullptr ? field_in(*one.modals()->current()) : nullptr;

    ought(digits != nullptr);

    if (digits == nullptr) return;

    digits->text("0999");
    digits->focus();

    ought(pressed(one, talcite::ui::Code::enter));
    ought(dynamic_cast<twa::ui::Rights*>(one.modals()->current()) != nullptr);

    digits->text("0600");

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&base] { return (stdfs::status(base / "notatki-nowe.txt").permissions() & stdfs::perms::all) == static_cast<stdfs::perms>(0600); }));
#endif
}
