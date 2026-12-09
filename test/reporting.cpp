#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/executor.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"

#include "tal/testing.hpp"

#include "media.hpp"
#include "mediainfo.hpp"
#include "report.hpp"
#include "said.hpp"

// W5a: the full report in the form of MediaInfo. Each field of the report of a file that ffmpeg
// made stands, with its value, where MediaInfo 24.01 has it for the same file, in its order; the
// fields where twa knows better than MediaInfo (the exact length of an MP3 with its LAME tag, the
// bitrate counted from the frames) are named. The JSON likewise, key by key.

namespace {

using tal::Path;

struct Parsed {
    std::string title;
    std::vector<std::pair<std::string, std::string>> fields;
};

// The sections of the text `text` of MediaInfo: a heading, then its fields (the name to column 41,
// ": ", the value).
std::vector<Parsed> parsed(std::string_view text) {
    std::vector<Parsed> made;
    std::size_t at = 0;

    while (at < text.size()) {
        const std::size_t end = text.find('\n', at);
        std::string line{text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at)};

        at = end == std::string_view::npos ? text.size() : end + 1;

        if (!line.empty() && line.back() == '\r') line.pop_back();

        if (line.empty()) continue;

        const std::size_t colon = line.find(" : ");

        if (colon == std::string::npos) {
            made.push_back(Parsed{line, {}});

            continue;
        }

        std::string name = line.substr(0, colon);

        while (!name.empty() && name.back() == ' ') name.pop_back();

        if (!made.empty()) made.back().fields.emplace_back(name, line.substr(colon + 3));
    }

    return made;
}

// The fields MediaInfo has in `golden` that the text of `report` lacks, "Section/Name", each once.
std::vector<std::string> text_missing(const twa::Report& report, std::string_view golden) {
    std::vector<std::string> made;
    std::string text;

    for (const twa::ReportLine& line : twa::report_lines({report})) text += line.text + "\n";

    const std::vector<Parsed> ours = parsed(text);

    for (const Parsed& section : parsed(golden)) {
        const Parsed* other = nullptr;

        for (const Parsed& one : ours)
            if (one.title == section.title) other = &one;

        for (const auto& [name, value] : section.fields) {
            const bool held = other != nullptr && std::any_of(other->fields.begin(), other->fields.end(), [&name](const auto& field) { return field.first == name; });
            const std::string missing = section.title + "/" + name;

            if (!held && std::find(made.begin(), made.end(), missing) == made.end()) made.push_back(missing);
        }
    }

    return made;
}

// The report of the file `bytes` named `name`, read as tal reads it from a disk in memory.
twa::Report report_at(std::string_view name, std::string_view bytes) {
    tal::Loop loop;
    auto memory = std::make_shared<tal::fs::Memory>();
    const tal::Port<tal::fs::Files> files{memory};
    const Path where = Path{"/m"} / std::string{name};

    tal::wait(loop, memory->make(Path{"/m"}));
    tal::wait(loop, memory->write(where, tal::bytes(bytes)));

    const tal::fs::Entry entry = tal::wait(loop, memory->look(where)).value();

    return twa::report_of(entry, tal::wait(loop, tal::meta::described(where, files)));
}

// Where the text of `report` differs from `golden` (of MediaInfo): each field that MediaInfo does
// not have in that section, has otherwise, or has in another order, "Section/Name: ours ≠ its"; the
// complete name aside.
std::vector<std::string> text_differences(const twa::Report& report, std::string_view golden) {
    std::vector<std::string> made;
    std::string text;

    for (const twa::ReportLine& line : twa::report_lines({report})) text += line.text + "\n";

    const std::vector<Parsed> theirs = parsed(golden);

    for (const Parsed& section : parsed(text)) {
        const Parsed* other = nullptr;

        for (const Parsed& one : theirs)
            if (one.title == section.title) other = &one;

        if (other == nullptr) {
            made.push_back(section.title + ": no such section");

            continue;
        }

        std::size_t after = 0;

        for (const auto& [name, value] : section.fields) {
            if (name == "Complete name") continue;

            std::size_t found = other->fields.size();

            for (std::size_t at = 0; at < other->fields.size(); ++at)
                if (other->fields[at].first == name) found = at;

            if (found == other->fields.size()) made.push_back(section.title + "/" + name + ": " + value + " ≠ nothing");
            else if (other->fields[found].second != value) made.push_back(section.title + "/" + name + ": " + value + " ≠ " + other->fields[found].second);
            else if (found < after) made.push_back(section.title + "/" + name + ": out of order");

            if (found < other->fields.size()) after = found;
        }
    }

    return made;
}

// Where the JSON of `report` differs from `golden` (of MediaInfo): each key of each track, "extra"
// within it, that MediaInfo does not have or has otherwise, "Type/Key: ours ≠ its"; the time of the
// change of the file aside.
std::vector<std::string> json_differences(const twa::Report& report, std::string_view golden) {
    std::vector<std::string> made;
    const tal::json::Value ours = tal::json::parsed(twa::report_json({report}));
    const tal::json::Value theirs = tal::json::parsed(golden);
    const tal::json::Value& our_tracks = *ours.find("media")->find("track");
    const tal::json::Value& their_tracks = *theirs.find("media")->find("track");
    const auto text_of = [](const tal::json::Value* one) { return one != nullptr && one->kind() == tal::json::Kind::string ? one->string() : std::string{"nothing"}; };

    if (ours.find("creatingLibrary")->find("name")->string() != "twa") made.push_back("creatingLibrary is not twa");

    for (std::size_t at = 0; at < our_tracks.size(); ++at) {
        const tal::json::Value& track = our_tracks.at(at);
        const tal::json::Value* other = nullptr;

        for (std::size_t one = 0; one < their_tracks.size(); ++one)
            if (text_of(their_tracks.at(one).find("@type")) == text_of(track.find("@type")) && text_of(their_tracks.at(one).find("@typeorder")) == text_of(track.find("@typeorder"))) other = &their_tracks.at(one);

        const std::string type = text_of(track.find("@type"));

        if (other == nullptr) {
            made.push_back(type + ": no such track");

            continue;
        }

        for (const std::string& name : track.names()) {
            if (name == "File_Modified_Date") continue;

            if (name == "extra") {
                const tal::json::Value& extra = *track.find("extra");

                for (const std::string& key : extra.names())
                    if (text_of(extra.find(key)) != text_of(other->find("extra") != nullptr ? other->find("extra")->find(key) : nullptr))
                        made.push_back(type + "/extra." + key + ": " + text_of(extra.find(key)) + " ≠ " + text_of(other->find("extra") != nullptr ? other->find("extra")->find(key) : nullptr));

                continue;
            }

            if (text_of(track.find(name)) != text_of(other->find(name))) made.push_back(type + "/" + name + ": " + text_of(track.find(name)) + " ≠ " + text_of(other->find(name)));
        }
    }

    return made;
}

// The value of `key` in the first track of `type` in the JSON `json`; "nothing" for none.
std::string json_field(const std::string& json, const std::string& type, const std::string& key) {
    const tal::json::Value parsed = tal::json::parsed(json);
    const tal::json::Value& tracks = *parsed.find("media")->find("track");

    for (std::size_t at = 0; at < tracks.size(); ++at) {
        const tal::json::Value* named = tracks.at(at).find("@type");

        if (named == nullptr || named->string() != type) continue;

        const tal::json::Value* found = tracks.at(at).find(key);

        return found != nullptr && found->kind() == tal::json::Kind::string ? found->string() : std::string{"nothing"};
    }

    return "nothing";
}

}

// What MediaInfo says of each file that tal does not read, so the report leaves it out: the frame
// rates of sound, the sizes of streams that MediaInfo counts by reading them whole, the kind of
// service of AC-3, the order of fields and how they are stored, the boxes of the configuration of
// an MP4 and the sources of its durations, the samples of a JPEG, the checks of Matroska.
TRIAL("Report: what MediaInfo says that tal does not read, field by field") {
    SAME(text_missing(report_at("matroska.mkv", twa::media::matroska), twa::mediainfo::matroska_text),
         (std::vector<std::string>{"General/ErrorDetectionType", "Audio #1/Frame rate", "Audio #1/Bit depth", "Audio #1/Stream size", "Audio #1/Service kind", "Audio #2/Frame rate"}));
    SAME(text_missing(report_at("mpeg4.mp4", twa::media::mpeg4), twa::mediainfo::mpeg4_text),
         (std::vector<std::string>{"Video/Codec configuration box", "Audio/Source duration", "Audio/Source_Duration_LastFrame", "Audio/Bit rate mode", "Audio/Frame rate",
                                   "Audio/Source stream size", "Audio/Default", "Audio/Alternate group"}));
    SAME(text_missing(report_at("jpeg.jpg", twa::media::jpeg), twa::mediainfo::jpeg_text),
         (std::vector<std::string>{"Image/Color space", "Image/Chroma subsampling", "Image/Bit depth", "Image/Compression mode", "Image/Stream size"}));
    SAME(text_missing(report_at("flac.flac", twa::media::flac), twa::mediainfo::flac_text), std::vector<std::string>{"Audio/Stream size"});
    SAME(text_missing(report_at("mpeg_audio.mp3", twa::media::mpeg_audio), twa::mediainfo::mpeg_audio_text),
         (std::vector<std::string>{"General/Writing library", "Audio/Frame rate", "Audio/Stream size"}));
    SAME(text_missing(report_at("dolby_vision.mp4", twa::media::dolby_vision), twa::mediainfo::dolby_vision_text), std::vector<std::string>{"Video/Codec configuration box"});
    SAME(text_missing(report_at("hdr10.mkv", twa::media::hdr10), twa::mediainfo::hdr10_text), (std::vector<std::string>{"General/ErrorDetectionType", "Audio/Frame rate"}));
    SAME(text_missing(report_at("mbaff.mp4", twa::media::mbaff), twa::mediainfo::mbaff_text),
         (std::vector<std::string>{"Video/Scan type, store method", "Video/Scan order", "Video/Codec configuration box"}));
    SAME(text_missing(report_at("baseline.mkv", twa::media::baseline), twa::mediainfo::baseline_text), std::vector<std::string>{"General/ErrorDetectionType"});
}

// The text of the report of each file stands where MediaInfo has it, but where twa reads better
// (the FLAC told by name in both its sections): the encoder's settings of x265 whole (MediaInfo
// leaves out the depth and the frame rate), the scan of HEVC in Matroska (which MediaInfo tells
// only in an MP4), the AAC of an MP4 by its frames (MediaInfo by the bitrate the file declares and
// without the frames it skips), an MP3 by its LAME tag (its exact length without the encoder's
// delay and padding, its bitrate by its frames, its encoder as the tag names it).
TRIAL("Report: the text of MediaInfo for MKV, MP4, JPEG, FLAC, MP3 and Dolby Vision, where twa reads no better") {
    SAME(text_differences(report_at("jpeg.jpg", twa::media::jpeg), twa::mediainfo::jpeg_text), std::vector<std::string>{});
    SAME(text_differences(report_at("flac.flac", twa::media::flac), twa::mediainfo::flac_text), std::vector<std::string>{});
    SAME(text_differences(report_at("mpeg4.mp4", twa::media::mpeg4), twa::mediainfo::mpeg4_text),
         (std::vector<std::string>{"Audio/Bit rate: 97.5 kb/s ≠ 96.0 kb/s", "Audio/Stream size: 12.2 KiB (75%) ≠ 11.8 KiB (73%)"}));
    SAME(text_differences(report_at("mpeg_audio.mp3", twa::media::mpeg_audio), twa::mediainfo::mpeg_audio_text),
         (std::vector<std::string>{"General/Duration: 500 ms ≠ 548 ms", "General/Overall bit rate: 76.6 kb/s ≠ 64.5 kb/s", "Audio/Duration: 500 ms ≠ 549 ms",
                                   "Audio/Bit rate: 64.6 kb/s ≠ 64.0 kb/s", "Audio/Writing library: Lavc60.31 ≠ LAME3.100"}));

    const std::vector<twa::ReportLine> sound = twa::report_lines({report_at("flac.flac", twa::media::flac)});
    const std::string info = twa::report_line("Format/Info", "Free Lossless Audio Codec");

    SAME(std::count_if(sound.begin(), sound.end(), [&info](const twa::ReportLine& line) { return line.text == info; }), std::ptrdiff_t{2});

    SAME(text_differences(report_at("mbaff.mp4", twa::media::mbaff), twa::mediainfo::mbaff_text), std::vector<std::string>{});
    SAME(text_differences(report_at("baseline.mkv", twa::media::baseline), twa::mediainfo::baseline_text), std::vector<std::string>{});

    for (const auto& [name, bytes, golden, rate] : std::vector<std::tuple<std::string, std::string_view, std::string_view, std::string>>{
             {"matroska.mkv", twa::media::matroska, twa::mediainfo::matroska_text, "24000/1001"}, {"hdr10.mkv", twa::media::hdr10, twa::mediainfo::hdr10_text, "25/1"}}) {
        const std::vector<std::string> film = text_differences(report_at(name, bytes), golden);

        SAME(film.size(), std::size_t{2});
        OUGHT(film.size() == 2 && film[0] == "Video/Scan type: Progressive ≠ nothing");
        OUGHT(film.size() == 2 && film[1].starts_with("Video/Encoding settings: cpuid=1111039 / frame-threads=1 / no-wpp / no-pmode / no-pme / no-psnr / no-ssim / log-level=0 / bitdepth=10 / input-csp=1 / fps=" + rate + " /"));
    }

    const std::vector<std::string> vision = text_differences(report_at("dolby_vision.mp4", twa::media::dolby_vision), twa::mediainfo::dolby_vision_text);

    SAME(vision.size(), std::size_t{1});
    OUGHT(vision.front().starts_with("Video/Encoding settings: cpuid=1111039 / frame-threads=1 / no-wpp / no-pmode / no-pme / no-psnr / no-ssim / log-level=0 / bitdepth=10 / input-csp=1 / fps=24/1 /"));
}

// The JSON of the report likewise, key by key: the same fields where twa reads better, and the
// samples of the MP3 without the encoder's delay and padding. The keys only the JSON has (the
// compatible brands, the mode of joint stereo and its extension) as MediaInfo has them.
TRIAL("Report: the JSON of MediaInfo, key by key, where twa reads no better") {
    SAME(json_differences(report_at("jpeg.jpg", twa::media::jpeg), twa::mediainfo::jpeg_json), std::vector<std::string>{});
    SAME(json_differences(report_at("flac.flac", twa::media::flac), twa::mediainfo::flac_json), std::vector<std::string>{});
    SAME(json_differences(report_at("mpeg4.mp4", twa::media::mpeg4), twa::mediainfo::mpeg4_json), (std::vector<std::string>{"Audio/BitRate: 97550 ≠ 96000", "Audio/StreamSize: 12477 ≠ 12114"}));
    SAME(json_differences(report_at("mpeg_audio.mp3", twa::media::mpeg_audio), twa::mediainfo::mpeg_audio_json),
         (std::vector<std::string>{"General/Duration: 0.500 ≠ 0.548", "General/OverallBitRate: 76640 ≠ 64531", "Audio/Duration: 0.500 ≠ 0.549", "Audio/BitRate: 64598 ≠ 64000",
                                   "Audio/Encoded_Library: Lavc60.31 ≠ LAME3.100", "Audio/SamplingCount: 22050 ≠ 24192"}));

    SAME(json_differences(report_at("mbaff.mp4", twa::media::mbaff), twa::mediainfo::mbaff_json), std::vector<std::string>{});
    SAME(json_differences(report_at("baseline.mkv", twa::media::baseline), twa::mediainfo::baseline_json), std::vector<std::string>{});

    for (const auto& [name, bytes, golden] : std::vector<std::tuple<std::string, std::string_view, std::string_view>>{{"matroska.mkv", twa::media::matroska, twa::mediainfo::matroska_json},
                                                                                                                       {"hdr10.mkv", twa::media::hdr10, twa::mediainfo::hdr10_json}}) {
        const std::vector<std::string> film = json_differences(report_at(name, bytes), golden);

        SAME(film.size(), std::size_t{2});
        OUGHT(film.size() == 2 && film[0] == "Video/ScanType: Progressive ≠ nothing" && film[1].starts_with("Video/Encoded_Library_Settings: "));
    }

    const std::vector<std::string> vision = json_differences(report_at("dolby_vision.mp4", twa::media::dolby_vision), twa::mediainfo::dolby_vision_json);

    SAME(vision.size(), std::size_t{1});
    OUGHT(vision.front().starts_with("Video/Encoded_Library_Settings: "));

    for (const auto& [name, bytes, golden, type, key] : std::vector<std::tuple<std::string, std::string_view, std::string_view, std::string, std::string>>{
             {"mbaff.mp4", twa::media::mbaff, twa::mediainfo::mbaff_json, "General", "CodecID_Compatible"},
             {"mpeg_audio.mp3", twa::media::mpeg_audio, twa::mediainfo::mpeg_audio_json, "Audio", "Format_Settings_Mode"},
             {"mpeg_audio.mp3", twa::media::mpeg_audio, twa::mediainfo::mpeg_audio_json, "Audio", "Format_Settings_ModeExtension"}}) {
        const std::string ours = json_field(twa::report_json({report_at(name, bytes)}), type, key);

        OUGHT(ours != "nothing");
        SAME(ours, json_field(std::string{golden}, type, key));
    }
}

// The report saved beside its file: of one file, its name with .txt or .json after it; of several,
// mediainfo.txt or mediainfo.json in the folder of the first; of none, nowhere.
TRIAL("Report: where it is saved") {
    tal::fs::Entry film;
    tal::fs::Entry sound;

    film.where = Path{"/f/a/film.mkv"};
    sound.where = Path{"/f/b/n.flac"};

    SAME(twa::report_destination({film}, false), Path{"/f/a/film.mkv.txt"});
    SAME(twa::report_destination({film}, true), Path{"/f/a/film.mkv.json"});
    SAME(twa::report_destination({film, sound}, false), Path{"/f/a/mediainfo.txt"});
    SAME(twa::report_destination({sound, film}, true), Path{"/f/b/mediainfo.json"});
    SAME(twa::report_destination({}, false), Path{});
}

// The numbers as MediaInfo writes them, each as MediaInfo 24.01 wrote it for a file of that size,
// length, bitrate or sampling rate; the unique ID of a Matroska file in decimal.
TRIAL("Report: sizes, lengths, bitrates and sampling rates as MediaInfo writes them") {
    SAME(twa::bytes_reported(803), std::string{"803 Bytes"});
    SAME(twa::bytes_reported(1817), std::string{"1.77 KiB"});
    SAME(twa::bytes_reported(16676), std::string{"16.3 KiB"});
    SAME(twa::bytes_reported(73755), std::string{"72.0 KiB"});
    SAME(twa::bytes_reported(678'912), std::string{"663 KiB"});
    SAME(twa::bytes_reported(61'416'000'000), std::string{"57.2 GiB"});
    SAME(twa::bytes_reported(1'000'000), std::string{"977 KiB"});
    SAME(twa::bytes_reported(1'030'000), std::string{"1 006 KiB"});
    SAME(twa::bytes_reported(1'048'500), std::string{"1 024 KiB"});
    SAME(twa::bytes_reported(1'050'000), std::string{"1.00 MiB"});
    SAME(twa::bytes_reported(104'800'000), std::string{"99.9 MiB"});
    SAME(twa::bytes_reported(1'048'064'000), std::string{"1 000 MiB"});
    SAME(twa::time_reported(std::chrono::milliseconds{500}), std::string{"500 ms"});
    SAME(twa::time_reported(std::chrono::milliseconds{1021}), std::string{"1 s 21 ms"});
    SAME(twa::time_reported(std::chrono::milliseconds{1521}), std::string{"1 s 521 ms"});
    SAME(twa::time_reported(std::chrono::milliseconds{60'000}), std::string{"1 min 0 s"});
    SAME(twa::time_reported(std::chrono::milliseconds{312'480}), std::string{"5 min 12 s"});
    SAME(twa::time_reported(std::chrono::milliseconds{3'725'000}), std::string{"1 h 2 min"});
    SAME(twa::bitrate_reported(1601, false), std::string{"1 601 b/s"});
    SAME(twa::bitrate_reported(15128, false), std::string{"15.1 kb/s"});
    SAME(twa::bitrate_reported(64000, false), std::string{"64.0 kb/s"});
    SAME(twa::bitrate_reported(88200, true), std::string{"88.2 kb/s"});
    SAME(twa::bitrate_reported(352800, true), std::string{"352.8 kb/s"});
    SAME(twa::bitrate_reported(216800, false), std::string{"217 kb/s"});
    SAME(twa::bitrate_reported(612432, false), std::string{"612 kb/s"});
    SAME(twa::bitrate_reported(1'536'000, false), std::string{"1 536 kb/s"});
    SAME(twa::bitrate_reported(2'116'800, false), std::string{"2 117 kb/s"});
    SAME(twa::bitrate_reported(9'216'000, false), std::string{"9 216 kb/s"});
    SAME(twa::bitrate_reported(12'288'000, false), std::string{"12.3 Mb/s"});
    SAME(twa::bitrate_reported(98'304'000, false), std::string{"98.3 Mb/s"});
    SAME(twa::sampling_reported(8000), std::string{"8 000 Hz"});
    SAME(twa::sampling_reported(11025), std::string{"11.025 kHz"});
    SAME(twa::sampling_reported(16000), std::string{"16.0 kHz"});
    SAME(twa::sampling_reported(22050), std::string{"22.05 kHz"});
    SAME(twa::sampling_reported(44100), std::string{"44.1 kHz"});
    SAME(twa::sampling_reported(192000), std::string{"192 kHz"});
    SAME(twa::grouped(3840), std::string{"3 840"});
    SAME(twa::grouped(1234567), std::string{"1 234 567"});
    SAME(twa::decimal_of("2ddf1232b5ea2ed4bc136f628e5a754f"), std::string{"60973511110855368857691663590697366863"});
    SAME(twa::decimal_of("0"), std::string{"0"});
    SAME(twa::decimal_of("x1"), std::string{});
    SAME(twa::report_line("ID", "1"), "ID" + std::string(39, ' ') + ": 1");
}

// Several reports one after another, an empty line between them and between sections; the names of
// the fields and the sections as MediaInfo gives them; Audio numbered when there are two; the
// chapters as the Menu; JSON of several an array.
TRIAL("Report: several files, numbered sections and the chapters") {
    const twa::Report film = report_at("matroska.mkv", twa::media::matroska);
    const twa::Report sound = report_at("flac.flac", twa::media::flac);
    const std::vector<twa::ReportLine> lines = twa::report_lines({film, sound});
    std::vector<std::string> headings;

    for (const twa::ReportLine& line : lines)
        if (line.heading) headings.push_back(line.text);

    SAME(headings, (std::vector<std::string>{"General", "Video", "Audio #1", "Audio #2", "Text", "Menu", "General", "Audio"}));
    OUGHT(std::any_of(lines.begin(), lines.end(), [](const twa::ReportLine& line) { return line.text == twa::report_line("00:00:00.500", "Koniec"); }));
    OUGHT(lines.front().heading && lines.back().report == 1);
    OUGHT(std::any_of(lines.begin(), lines.end(), [](const twa::ReportLine& line) { return line.report == 1 && line.section == 0 && line.text.empty(); }));

    SAME(twa::field_name("Channels"), std::string{"Channel(s)"});
    SAME(twa::field_name("extra._00_00_00_500"), std::string{"00:00:00.500"});
    SAME(twa::section_title(film.sections[3]), std::string{"Audio #2"});

    const tal::json::Value both = tal::json::parsed(twa::report_json({film, sound}));

    OUGHT(both.kind() == tal::json::Kind::array && both.size() == 2);
    SAME(both.at(1).find("media")->find("@ref")->string(), std::string{"/m/flac.flac"});
}

// A video of HDR10 as tal describes it: its colours, its mastering display and its light levels
// named as MediaInfo names them, a primaries of no known gamut by its coordinates, two gamuts told
// apart by the white point, the time of the writing and of the change of the file in UTC, a
// language MediaInfo writes by its English name; no overall bitrate mode for a video.
TRIAL("Report: colours, HDR, the mastering display, times and languages as MediaInfo names them") {
    tal::meta::Description one;
    tal::meta::Stream video;
    tal::meta::Colour colour;
    tal::meta::Mastering mastering;
    tal::fs::Entry entry;

    mastering.primaries = {tal::meta::Chromaticity{0.708, 0.292}, tal::meta::Chromaticity{0.170, 0.797}, tal::meta::Chromaticity{0.131, 0.046}};
    mastering.white = tal::meta::Chromaticity{0.3127, 0.3290};
    mastering.darkest = 0.005;
    mastering.brightest = 4000;
    colour.primaries = 9;
    colour.transfer = 16;
    colour.matrix = 9;
    colour.full_range = false;
    colour.brightest_content = 1003;
    colour.brightest_frame = 241;
    colour.mastering = mastering;
    video.kind = tal::meta::Stream::Kind::video;
    video.codec = "hevc";
    video.codec_id = "V_MPEGH/ISO/HEVC";
    video.width = 3840;
    video.height = 1600;
    video.aspect = tal::meta::Ratio{12, 5};
    video.language = "pol";
    video.colour = colour;
    one.type = "video/x-matroska";
    one.container = tal::meta::Container{"Matroska", "4", {}, "mkvmerge v64.0.0", {}, std::chrono::system_clock::time_point{std::chrono::seconds{1'641'975'267}}};
    one.streams = {video};
    entry.where = Path{"/m/Diuna.mkv"};
    entry.size = 61'416'000'000;
    entry.modified = std::chrono::system_clock::time_point{std::chrono::seconds{1'764'612'455}};

    const twa::Report report = twa::report_of(entry, one);
    std::vector<std::string> texts;

    for (const twa::ReportLine& line : twa::report_lines({report})) texts.push_back(line.text);

    for (const auto& [name, value] : std::vector<std::pair<std::string, std::string>>{{"HDR format", "SMPTE ST 2086, HDR10 compatible"},
                                                                                       {"Width", "3 840 pixels"},
                                                                                       {"Display aspect ratio", "2.40:1"},
                                                                                       {"Language", "Polish"},
                                                                                       {"Color range", "Limited"},
                                                                                       {"Color primaries", "BT.2020"},
                                                                                       {"Transfer characteristics", "PQ"},
                                                                                       {"Matrix coefficients", "BT.2020 non-constant"},
                                                                                       {"Mastering display color primaries", "BT.2020"},
                                                                                       {"Mastering display luminance", "min: 0.0050 cd/m2, max: 4000 cd/m2"},
                                                                                       {"Maximum Content Light Level", "1003 cd/m2"},
                                                                                       {"Maximum Frame-Average Light Level", "241 cd/m2"},
                                                                                       {"Encoded date", "2022-01-12 08:14:27 UTC"},
                                                                                       {"Writing application", "mkvmerge v64.0.0"}})
        OUGHT(std::find(texts.begin(), texts.end(), twa::report_line(name, value)) != texts.end());

    const tal::json::Value json = tal::json::parsed(twa::report_json({report}));
    const tal::json::Value& general = json.find("media")->find("track")->at(0);
    const tal::json::Value& track = json.find("media")->find("track")->at(1);

    SAME(general.find("File_Modified_Date")->string(), std::string{"2025-12-01 18:07:35 UTC"});
    SAME(general.find("FileExtension")->string(), std::string{"mkv"});
    SAME(track.find("Language")->string(), std::string{"pl"});
    SAME(track.find("HDR_Format_Compatibility")->string(), std::string{"HDR10"});
    SAME(track.find("DisplayAspectRatio")->string(), std::string{"2.400"});

    mastering.primaries[0].x = 0.69;
    colour.mastering = mastering;
    colour.transfer = 18;
    one.streams.front().colour = colour;
    texts.clear();

    for (const twa::ReportLine& line : twa::report_lines({twa::report_of(entry, one)})) texts.push_back(line.text);

    OUGHT(std::find(texts.begin(), texts.end(), twa::report_line("Mastering display color primaries", "R: x=0.690000 y=0.292000, G: x=0.170000 y=0.797000, B: x=0.131000 y=0.046000, White point: x=0.312700 y=0.329000")) != texts.end());
    OUGHT(std::find(texts.begin(), texts.end(), twa::report_line("Transfer characteristics", "HLG")) != texts.end());
    OUGHT(std::none_of(texts.begin(), texts.end(), [](const std::string& line) { return line.starts_with("HDR format"); }));

    mastering.primaries = {tal::meta::Chromaticity{0.680, 0.320}, tal::meta::Chromaticity{0.265, 0.690}, tal::meta::Chromaticity{0.150, 0.060}};
    mastering.white = tal::meta::Chromaticity{0.314, 0.351};
    colour.mastering = mastering;
    colour.transfer = 16;
    one.streams.front().colour = colour;
    one.streams.front().bitrate_mode = tal::meta::BitrateMode::constant;
    one.properties.duration = std::chrono::milliseconds{2000};
    texts.clear();

    for (const twa::ReportLine& line : twa::report_lines({twa::report_of(entry, one)})) texts.push_back(line.text);

    OUGHT(std::find(texts.begin(), texts.end(), twa::report_line("Mastering display color primaries", "DCI P3")) != texts.end());
    OUGHT(std::find(texts.begin(), texts.end(), twa::report_line("Duration", "2 s 0 ms")) != texts.end());
    OUGHT(std::none_of(texts.begin(), texts.end(), [](const std::string& line) { return line.starts_with("Overall bit rate mode"); }));
}


// Dolby Vision as MediaInfo 24.01 wrote it for these configurations: the profile with the
// compatibility of its base layer, the codec and level, the layers; HDR10 compatible only beside a
// mastering display of PQ, and then SMPTE ST 2086 after it; each part by its key in the JSON.
TRIAL("Report: Dolby Vision by its profile, layers and compatibility, alone or beside HDR10") {
    const auto reported = [](tal::meta::DolbyVision vision, bool hdr10) {
        tal::meta::Description one;
        tal::meta::Stream video;
        tal::fs::Entry entry;

        video.kind = tal::meta::Stream::Kind::video;
        video.codec = "hevc";
        video.dolby_vision = vision;

        if (hdr10) {
            tal::meta::Colour colour;

            colour.transfer = 16;
            colour.mastering = tal::meta::Mastering{};
            video.colour = colour;
        }

        one.streams = {video};
        entry.where = Path{"/m/v.mp4"};

        return twa::report_of(entry, one);
    };
    const auto field = [](const twa::Report& report, std::string_view key) {
        for (const twa::ReportField& one : report.sections.at(1).fields)
            if (one.key == key) return one.text + " | " + one.raw;

        return std::string{"none"};
    };
    const tal::meta::DolbyVision eight{1, 0, 8, 6, true, false, true, 1};
    const tal::meta::DolbyVision seven{1, 0, 7, 6, true, true, true, 6};
    const tal::meta::DolbyVision ten{1, 0, 10, 6, true, false, true, 2};
    const tal::meta::DolbyVision eleven{1, 0, 11, 13, true, false, true, 0};
    const tal::meta::DolbyVision nine{1, 0, 9, 6, true, false, true, 2};
    const tal::meta::DolbyVision five{1, 0, 5, 6, true, false, true, 0};

    SAME(field(reported(eight, false), "HDR_Format"), std::string{"Dolby Vision, Version 1.0, Profile 8, dvhe.08.06, BL+RPU | Dolby Vision"});
    SAME(field(reported(eight, false), "HDR_Format_Compatibility"), std::string{"none"});
    SAME(field(reported(eight, true), "HDR_Format"), std::string{"Dolby Vision, Version 1.0, Profile 8.1, dvhe.08.06, BL+RPU, HDR10 compatible / SMPTE ST 2086, HDR10 compatible | Dolby Vision / SMPTE ST 2086"});
    SAME(field(reported(eight, true), "HDR_Format_Version"), std::string{" | 1.0 / "});
    SAME(field(reported(eight, true), "HDR_Format_Profile"), std::string{" | dvhe.08 / "});
    SAME(field(reported(eight, true), "HDR_Format_Level"), std::string{" | 06 / "});
    SAME(field(reported(eight, true), "HDR_Format_Settings"), std::string{" | BL+RPU / "});
    SAME(field(reported(eight, true), "HDR_Format_Compatibility"), std::string{" | HDR10 / HDR10"});
    SAME(field(reported(seven, false), "HDR_Format"), std::string{"Dolby Vision, Version 1.0, Profile 7.6, dvhe.07.06, BL+EL+RPU, Blu-ray compatible | Dolby Vision"});
    SAME(field(reported(seven, false), "HDR_Format_Compatibility"), std::string{" | Blu-ray"});
    SAME(field(reported(ten, false), "HDR_Format"), std::string{"Dolby Vision, Version 1.0, Profile 10.2, dav1.10.06, BL+RPU, SDR compatible | Dolby Vision"});
    SAME(field(reported(ten, false), "HDR_Format_Profile"), std::string{" | dav1.10"});
    SAME(field(reported(nine, false), "HDR_Format_Profile"), std::string{" | dvav.09"});
    SAME(field(reported(five, false), "HDR_Format"), std::string{"Dolby Vision, Version 1.0, Profile 5, dvhe.05.06, BL+RPU | Dolby Vision"});
    SAME(field(reported(five, true), "HDR_Format"), std::string{"Dolby Vision, Version 1.0, Profile 5.0, dvhe.05.06, BL+RPU / SMPTE ST 2086, HDR10 compatible | Dolby Vision / SMPTE ST 2086"});
    SAME(field(reported(five, true), "HDR_Format_Compatibility"), std::string{" |  / HDR10"});
    SAME(field(reported(eleven, false), "HDR_Format"), std::string{"Dolby Vision, Version 1.0, Profile 11, 11.11.13, BL+RPU | Dolby Vision"});
}

// ReplayGain of the tags as MediaInfo 24.01 wrote it: of the album in General and of the track in
// Audio, the gain in two places with dB in the text, the peak in six; a tag without a number left
// out. The catalog number by the name of its tag, among the extra fields of the JSON.
TRIAL("Report: ReplayGain and the catalog number from the tags") {
    tal::meta::Description one;
    tal::meta::Stream sound;
    tal::fs::Entry entry;

    sound.kind = tal::meta::Stream::Kind::audio;
    sound.codec = "flac";
    one.streams = {sound};
    one.fields = {tal::meta::Field{tal::meta::Scheme::vorbis, "REPLAYGAIN_ALBUM_GAIN", std::string{"-6.5 dB"}},
                  tal::meta::Field{tal::meta::Scheme::vorbis, "REPLAYGAIN_ALBUM_PEAK", std::string{"1"}},
                  tal::meta::Field{tal::meta::Scheme::vorbis, "REPLAYGAIN_TRACK_GAIN", std::string{"loud"}},
                  tal::meta::Field{tal::meta::Scheme::vorbis, "REPLAYGAIN_TRACK_PEAK", std::string{" 0.988525"}},
                  tal::meta::Field{tal::meta::Scheme::vorbis, "CATALOGNUMBER", std::string{"447 096-2"}}};
    entry.where = Path{"/m/s.flac"};

    const twa::Report report = twa::report_of(entry, one);
    std::vector<std::string> texts;

    for (const twa::ReportLine& line : twa::report_lines({report})) texts.push_back(line.text);

    for (const std::string& line : {twa::report_line("Album replay gain", "-6.50 dB"), twa::report_line("Album replay gain peak", "1.000000"),
                                    twa::report_line("Replay gain peak", "0.988525"), twa::report_line("CATALOGNUMBER", "447 096-2")})
        OUGHT(std::find(texts.begin(), texts.end(), line) != texts.end());

    OUGHT(std::none_of(texts.begin(), texts.end(), [](const std::string& line) { return line.starts_with(twa::report_line("Replay gain", "")); }));

    const tal::json::Value json = tal::json::parsed(twa::report_json({report}));
    const tal::json::Value& general = json.find("media")->find("track")->at(0);

    SAME(general.find("Album_ReplayGain_Gain")->string(), std::string{"-6.50"});
    SAME(general.find("extra")->find("CATALOGNUMBER")->string(), std::string{"447 096-2"});
}
