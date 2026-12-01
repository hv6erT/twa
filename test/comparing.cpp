#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/executor.hpp"
#include "tal/fs.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"

#include "tal/testing.hpp"

#include "compare.hpp"
#include "incoming.hpp"
#include "media.hpp"
#include "mediasaid.hpp"
#include "said.hpp"
#include "sieve.hpp"

// W5b: two files compared. The rows of the card of each side by side, A and B; for two films the
// rules of coming into a library, the better side of each marked, and what they make of them.

namespace {

using tal::Path;
using twa::said::sheet::compare::keeps_a;
using twa::said::sheet::compare::tally;

// A file at `where` of `size` bytes and what it holds as `told`, for a side of a comparison.
struct Side {
    tal::fs::Entry entry;
    tal::meta::Description told;

    [[nodiscard]] twa::SheetSource source() const { return twa::SheetSource{entry, &told, nullptr, {}, {}}; }
};

// A film at `where`: its picture `wide` by `high`, `depth` bits deep, in HDR or not, of `codec` at
// `bitrate`; its sounds and subtitles in `sounds` and `subtitles` (by language); `length` long and
// `size` bytes in all.
Side film(std::string_view where, std::uint32_t wide, std::uint32_t high, std::uint16_t depth, bool hdr, std::string codec, std::uint32_t bitrate, std::vector<std::string> sounds,
          std::vector<std::string> subtitles, std::chrono::minutes length, std::uint64_t size) {
    Side made;
    tal::meta::Stream picture;

    made.entry.where = Path{std::string{where}};
    made.entry.size = size;
    picture.kind = tal::meta::Stream::Kind::video;
    picture.codec = std::move(codec);
    picture.width = wide;
    picture.height = high;
    picture.depth = depth;
    picture.transfer = hdr ? tal::meta::Transfer::pq : tal::meta::Transfer::standard;
    picture.bitrate = bitrate;
    made.told.streams.push_back(picture);

    for (const std::string& one : sounds) {
        tal::meta::Stream sound;

        sound.kind = tal::meta::Stream::Kind::audio;
        sound.codec = "ac3";
        sound.language = one;
        made.told.streams.push_back(sound);
    }

    for (const std::string& one : subtitles) {
        tal::meta::Stream words;

        words.kind = tal::meta::Stream::Kind::subtitle;
        words.codec = "subrip";
        words.language = one;
        made.told.streams.push_back(words);
    }

    made.told.properties.duration = std::chrono::duration_cast<std::chrono::milliseconds>(length);

    return made;
}

// The rows of `sheet` in its section `id`, by key: what A has, what B has, which is better.
std::vector<std::string> rows_of(const twa::PropertySheet& sheet, std::string_view id) {
    std::vector<std::string> made;

    for (const twa::SheetSection& section : sheet.sections)
        if (section.id == id)
            for (const twa::SheetGroup& group : section.groups)
                for (const twa::SheetRow& row : group.rows) made.push_back(row.key + ": " + row.value + " | " + row.aside + (row.better > 0 ? " ▲A" : row.better < 0 ? " ▲B" : ""));

    return made;
}

// The ids of the sections of `sheet`.
std::vector<std::string> sections_of(const twa::PropertySheet& sheet) {
    std::vector<std::string> made;

    for (const twa::SheetSection& one : sheet.sections) made.push_back(one.id);

    return made;
}

// The film of 4K in HDR with Polish sound and subtitles, and the film of 1080p without.
const Side& four_k() {
    static const Side made = film("/f/Diuna.2160p.mkv", 3840, 1600, 10, true, "hevc", 47'300'000, {"pol", "eng"}, {"pol"}, std::chrono::minutes{155}, 61'400'000'000);

    return made;
}

const Side& full_hd() {
    static const Side made = film("/f/Diuna.1080p.mkv", 1920, 800, 8, false, "h264", 29'100'000, {"eng"}, {}, std::chrono::minutes{155}, 33'900'000'000);

    return made;
}

}

// Two films: the rules each by what A and B have, ▲ on the better side of those the rules weigh
// (the codec and the bitrate not weighed between two resolutions, the length never); A better in
// all six, so A stays, and how many rows of the cards differ. B against A the other way round.
TRIAL("Comparison: two films by the rules of coming in, the better side marked, which stays") {
    namespace compare = twa::said::sheet::compare;
    const twa::PropertySheet sheet = twa::comparison_of(four_k().source(), full_hd().source(), std::nullopt);

    SAME(sheet.head.title, compare::title());
    SAME(sheet.head.line, compare::line("Diuna.2160p.mkv", "Diuna.1080p.mkv"));
    SAME(sections_of(sheet).front(), std::string{"rules"});
    SAME(rows_of(sheet, "rules"), (std::vector<std::string>{"rules.resolution: 2160p · 3840 × 1600 | 1080p · 1920 × 800 ▲A", "rules.hdr: HDR | SDR ▲A",
                                                             "rules.depth: " + compare::bits(10, "10") + " | " + compare::bits(8, "8") + " ▲A",
                                                             "rules.codec: " + twa::codec_named("hevc") + " | " + twa::codec_named("h264"),
                                                             "rules.bitrate: " + twa::bitrate_said(47'300'000) + " | " + twa::bitrate_said(29'100'000),
                                                             "rules.polish-sound: " + twa::said::info::yes() + " | " + twa::said::info::no() + " ▲A",
                                                             "rules.polish-subtitles: " + twa::said::info::yes() + " | " + twa::said::info::no() + " ▲A", "rules.sounds: 2 | 1 ▲A",
                                                             "rules.length: 2:35:00 | 2:35:00"}));
    OUGHT(sheet.head.standing.starts_with(tally("6", "0") + " · " + keeps_a() + " · "));

    const twa::PropertySheet back = twa::comparison_of(full_hd().source(), four_k().source(), std::nullopt);

    OUGHT(back.head.standing.starts_with(tally("0", "6") + " · " + compare::keeps_b() + " · "));
    OUGHT(std::all_of(back.sections.front().groups.front().rows.begin(), back.sections.front().groups.front().rows.end(), [](const twa::SheetRow& row) { return row.better <= 0; }));
}

// The same film in another length is another version: both stay. Two alike are even. Of one size,
// until their bytes are known they are being compared; the same bytes say so alone.
TRIAL("Comparison: another version, even, the same bytes and the bytes being compared") {
    namespace compare = twa::said::sheet::compare;
    const Side longer = film("/f/Diuna.cut.mkv", 1920, 800, 8, false, "h264", 29'100'000, {"eng"}, {}, std::chrono::minutes{170}, 33'900'000'000);
    const Side twin = film("/f/Diuna.copy.mkv", 1920, 800, 8, false, "h264", 29'100'000, {"eng"}, {}, std::chrono::minutes{155}, 33'900'000'000);

    OUGHT(twa::comparison_of(full_hd().source(), longer.source(), false).head.standing.starts_with(tally("0", "0") + " · " + compare::version() + " · "));
    OUGHT(twa::comparison_of(full_hd().source(), twin.source(), false).head.standing.starts_with(tally("0", "0") + " · " + compare::even() + " · "));
    OUGHT(twa::comparison_of(full_hd().source(), twin.source(), std::nullopt).head.standing.find(compare::sampling()) != std::string::npos);
    OUGHT(twa::comparison_of(full_hd().source(), longer.source(), std::nullopt).head.standing.find(compare::sampling()) != std::string::npos);
    OUGHT(twa::comparison_of(four_k().source(), full_hd().source(), std::nullopt).head.standing.find(compare::sampling()) == std::string::npos);
    OUGHT(twa::comparison_of(full_hd().source(), twin.source(), true).head.standing.starts_with(compare::same() + " · "));
}

// The rows of the cards of two files side by side by their keys, a track of A beside the track of B
// numbered alike under both their titles: a row one of them lacks says "—" there, a row neither has
// a value for is left out, a row with the same value is counted as the same, and only those that
// differ stay in sight when only they are asked for. Sounds have no rules.
TRIAL("Comparison: the rows of two cards side by side, those that differ, sounds without rules") {
    namespace compare = twa::said::sheet::compare;
    Side one = film("/f/a.mkv", 1920, 800, 8, false, "h264", 0, {"eng"}, {}, std::chrono::minutes{100}, 1000);
    Side other = film("/f/b.mkv", 1920, 800, 8, false, "h264", 0, {"pol", "eng"}, {}, std::chrono::minutes{100}, 2000);

    one.told.streams.at(1).name = "Lektor";

    const twa::PropertySheet sheet = twa::comparison_of(one.source(), other.source(), false);
    const twa::SheetRow* name = twa::row_in(sheet, "audio1.name");
    const twa::SheetRow* second = twa::row_in(sheet, "audio2.codec");
    const twa::SheetRow* depth = twa::row_in(sheet, "video1.depth");

    if (name == nullptr || second == nullptr || depth == nullptr) {
        OUGHT(false);

        return;
    }

    SAME(name->value + " | " + name->aside, std::string{"Lektor | —"});
    SAME(second->value + " | " + second->aside, "— | " + twa::codec_named("ac3"));
    OUGHT(twa::differs(*name) && twa::differs(*second) && !twa::differs(*depth));
    OUGHT(twa::row_in(sheet, "sums.compare") == nullptr && twa::row_in(sheet, "general.title") == nullptr);

    std::size_t sounds = 0;
    std::size_t different = 0;
    std::size_t same = 0;

    for (const twa::SheetSection& section : sheet.sections) {
        if (section.id == "rules") continue;

        for (const twa::SheetGroup& group : section.groups) {
            if (section.id == "audio") ++sounds;

            if (section.id == "audio" && group.rows.front().key.starts_with("audio1.")) OUGHT(group.title.find(" ⇄ ") != std::string::npos);

            for (const twa::SheetRow& row : group.rows) ++(twa::differs(row) ? different : same);
        }
    }

    SAME(sounds, std::size_t{2});
    OUGHT(sheet.head.standing.ends_with(compare::counted(std::to_string(different), std::to_string(same))));
    SAME(rows_of(sheet, "rules")[5], "rules.polish-sound: " + twa::said::info::no() + " | " + twa::said::info::yes() + " ▲B");

    std::size_t rules_differing = 0;

    for (const twa::SheetGroup& group : sheet.sections.front().groups)
        rules_differing += static_cast<std::size_t>(std::count_if(group.rows.begin(), group.rows.end(), [](const twa::SheetRow& row) { return twa::differs(row); }));

    const twa::SievedSheet sifted = twa::sieved(sheet, twa::PropertyFilter{}, twa::Sieving{.differing = true}, {});

    SAME(sifted.shown, different + rules_differing);

    for (const twa::SievedSection& section : sifted.sections)
        for (const twa::SievedGroup& group : section.groups)
            for (const twa::SievedRow& row : group.rows) OUGHT(twa::differs(row.row));

    Side song = one;
    Side tune = other;

    song.told.streams.erase(song.told.streams.begin());
    tune.told.streams.erase(tune.told.streams.begin());

    const twa::PropertySheet heard = twa::comparison_of(song.source(), tune.source(), false);

    const std::vector<std::string> ids = sections_of(heard);

    OUGHT(std::ranges::find(ids, std::string{"rules"}) == ids.end());
    OUGHT(heard.head.standing.find(compare::tally("0", "1")) == std::string::npos);
}

// The release of a film from what the card holds of it is the release `release_of` reads.
TRIAL("Comparison: the release of a film from the card, as the library reads it") {
    tal::Loop loop;
    auto memory = std::make_shared<tal::fs::Memory>();
    const tal::Port<tal::fs::Files> files{memory};
    const Path where{"/m/matroska.mkv"};

    tal::wait(loop, memory->make(Path{"/m"}));
    tal::wait(loop, memory->write(where, tal::bytes(twa::media::matroska)));

    const tal::fs::Entry entry = tal::wait(loop, memory->look(where));
    const tal::meta::Description told = tal::wait(loop, tal::meta::described(where, files));
    const twa::Release read = tal::wait(loop, twa::release_of(files, where));

    SAME(twa::release_from(entry, told), read);
    OUGHT(read.where.same(where) && read.size == entry.size && read.modified == entry.modified);
    SAME(read.sounds, (std::vector<std::string>{"pl", "en"}));
    SAME(read.subtitles, std::vector<std::string>{"pl"});
    SAME(read.depth, std::uint16_t{10});
}
