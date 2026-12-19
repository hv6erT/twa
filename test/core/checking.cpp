#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/checksums.hpp"
#include "tal/executor.hpp"
#include "tal/fs.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/progress.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"

#include "tal/testing.hpp"

#include "checks.hpp"
#include "desk.hpp"
#include "operations.hpp"
#include "sounds.hpp"
#include "soundtags.hpp"

// W4b: files read whole (Sprawdź). The checks kept in checks.json, found by the path, size and
// time of change of a file, carried over when twa writes its tags, the oldest dropped; files of
// sums beside a file in each of the forms people write them; a sum given compared with those
// counted; and one reading of a file giving its sums and the check of its sound however tal reads
// it (tags at the start, at the end, a large tag before the sound), alone and through the queue.
// The sounds come from the trials of tal, made by ffmpeg.

namespace {

using tal::Path;
using twa::Beside;
using twa::Checked;
using twa::Checks;
using twa::trial::Desk;

// The bytes of `text`.
[[nodiscard]] tal::Bytes bytes_of(std::string_view text) {
    tal::Bytes made(text.size());

    for (std::size_t at = 0; at < text.size(); ++at) made[at] = static_cast<std::byte>(text[at]);

    return made;
}

// `bytes` in lower-case hexadecimal.
[[nodiscard]] std::string hexed(const tal::Bytes& bytes) {
    std::string made;

    for (const std::byte one : bytes) {
        made += "0123456789abcdef"[std::to_integer<unsigned>(one) >> 4];
        made += "0123456789abcdef"[std::to_integer<unsigned>(one) & 15u];
    }

    return made;
}

// The five sums of `bytes` counted in one go: CRC-32, MD5, SHA-1, SHA-256, SHA-512.
[[nodiscard]] std::vector<std::string> sums_of(const tal::Bytes& bytes) {
    const std::array<tal::checksums::Kind, 5> kinds{tal::checksums::Kind::crc32, tal::checksums::Kind::md5, tal::checksums::Kind::sha1, tal::checksums::Kind::sha256, tal::checksums::Kind::sha512};
    tal::checksums::Checksums sums{kinds};
    std::vector<std::string> made;

    sums.feed(bytes);

    for (const tal::Bytes& one : sums.done()) made.push_back(hexed(one));

    return made;
}

// An entry of `where` of `size` bytes changed at `millis`.
[[nodiscard]] tal::fs::Entry entry_at(std::string_view where, std::uint64_t size, std::int64_t millis) {
    tal::fs::Entry made;

    made.where = Path{where};
    made.type = tal::fs::Type::file;
    made.size = size;
    made.modified = std::chrono::system_clock::time_point{std::chrono::milliseconds{millis}};

    return made;
}

// A check of sound with its sums, checked at `millis`.
[[nodiscard]] Checked sounded(std::int64_t millis) {
    Checked made;

    made.sound = true;
    made.verdict = tal::meta::Check::Verdict::damaged;
    made.frames = 575;
    made.damaged = 2;
    made.damaged_at = 4812300;
    made.damaged_when = std::chrono::milliseconds{192000};
    made.samples = 2646000;
    made.sound_md5 = "a3f1";
    made.loudness = -14.25;
    made.peak = 0.988525;
    made.histogram.assign(750, 0);
    made.histogram[400] = 7;
    made.histogram[401] = 3;
    made.crc32 = "352441c2";
    made.md5 = "900150983cd24fb0d6963f7d28e17f72";
    made.sha1 = "a9993e364706816aba3e25717850c26c9cd0d89d";
    made.sha256 = "ba78";
    made.sha512 = "ddaf";
    made.when = std::chrono::system_clock::time_point{std::chrono::milliseconds{millis}};

    return made;
}

// A file opened through `Tallying`: what it reads is counted.
class Tallied final : public tal::fs::Opened {
public:
    // `file`, its reads counted in `count`.
    Tallied(tal::fs::File file, std::shared_ptr<std::uint64_t> count) : file_(std::move(file)), count_(std::move(count)) {}

    // Reads as `file_` does, counting the bytes.
    tal::Task<tal::Bytes> read(std::uint64_t at, std::size_t most) override {
        tal::Task<tal::Bytes> reading = file_.read(at, most);
        tal::Bytes made = co_await std::move(reading);

        *count_ += made.size();

        co_return made;
    }

    // Writes as `file_` does.
    tal::Task<void> write(std::uint64_t at, tal::Bytes what) override { return file_.write(at, std::move(what)); }

    // The size of `file_`.
    tal::Task<std::uint64_t> size() override { return file_.size(); }

    // Flushes `file_`.
    tal::Task<void> flush() override { return file_.flush(); }

private:
    tal::fs::File file_;
    std::shared_ptr<std::uint64_t> count_;
};

// A disk in memory that counts in `read` the bytes read through the files it opens.
class Tallying final : public twa::trial::Slow {
public:
    using Slow::Slow;

    std::shared_ptr<std::uint64_t> read = std::make_shared<std::uint64_t>(0);

    // `file` opened on the disk in memory, its reads counted.
    tal::Task<tal::fs::File> open(const tal::Path& file, tal::fs::Mode how = tal::fs::Mode::read) override {
        tal::Task<tal::fs::File> opening = Slow::open(file, how);
        tal::fs::File made = co_await std::move(opening);

        co_return tal::fs::File{std::make_shared<Tallied>(std::move(made), read)};
    }
};

// The check of `raw` written at `where` on a disk in memory, read whole (`sound` as tal's sound).
[[nodiscard]] Checked checked_at(const tal::Bytes& raw, bool sound, tal::Progress* progress = nullptr) {
    tal::Loop loop;
    auto memory = std::make_shared<tal::fs::Memory>();
    const tal::Port<tal::fs::Files> files{memory};
    tal::Progress own;

    tal::wait(loop, memory->write(Path{"/s"}, raw));

    const tal::fs::Entry entry = tal::wait(loop, memory->look(Path{"/s"})).value();

    return tal::wait(loop, twa::checked_whole(files, entry, sound, progress != nullptr ? *progress : own));
}

}

TRIAL("Checks: found by the path, the size and the time of change; written and read back whole") {
    const tal::Loop loop;
    Checks checks;
    const tal::fs::Entry one = entry_at("/m/a.flac", 1000, 5000);

    checks.put(one, sounded(7000));

    OUGHT(checks.find(one) == sounded(7000));
    OUGHT(!checks.find(entry_at("/m/a.flac", 1001, 5000)));
    OUGHT(!checks.find(entry_at("/m/a.flac", 1000, 5001)));
    OUGHT(!checks.find(entry_at("/m/b.flac", 1000, 5000)));

    Checked plain;

    plain.md5 = "abc";
    plain.when = std::chrono::system_clock::time_point{std::chrono::milliseconds{8000}};
    checks.put(entry_at("/m/t.txt", 3, 1), plain);

    Checks again;

    OUGHT(again.read(checks.written()));
    OUGHT(again.find(one) == sounded(7000));
    OUGHT(again.find(entry_at("/m/t.txt", 3, 1)) == plain);
    SAME(again.written(), checks.written());
    OUGHT(checks.written().size() < 4000);
    OUGHT(!again.read("{\"files\": [{\"where\": \"/x\"}]}"));
    OUGHT(!again.read("not json"));
    SAME(again.size(), std::size_t{2});
}

TRIAL("Checks: the check of the sound passes to the file as twa wrote its tags, its sums do not") {
    const tal::Loop loop;
    Checks checks;
    const tal::fs::Entry before = entry_at("/m/a.flac", 1000, 5000);
    const tal::fs::Entry after = entry_at("/m/a.flac", 1200, 9000);

    checks.put(before, sounded(7000));
    checks.carry(before, after);

    const std::optional<Checked> carried = checks.find(after);

    OUGHT(carried.has_value() && carried->sound && carried->sound_md5 == "a3f1" && carried->loudness == -14.25);
    OUGHT(carried && carried->md5.empty() && carried->sha256.empty() && carried->crc32.empty());
    OUGHT(!checks.find(before));
    SAME(checks.size(), std::size_t{1});

    Checked plain;

    plain.md5 = "abc";
    checks.put(entry_at("/m/t.txt", 3, 1), plain);
    checks.carry(entry_at("/m/t.txt", 3, 1), entry_at("/m/t.txt", 4, 2));

    OUGHT(!checks.find(entry_at("/m/t.txt", 4, 2)));
}

TRIAL("Checks: past the most kept the oldest checks go") {
    const tal::Loop loop;
    Checks checks{2};

    checks.put(entry_at("/1", 1, 1), sounded(3000));
    checks.put(entry_at("/2", 1, 1), sounded(1000));
    checks.put(entry_at("/3", 1, 1), sounded(2000));

    SAME(checks.size(), std::size_t{2});
    OUGHT(checks.find(entry_at("/1", 1, 1)).has_value());
    OUGHT(!checks.find(entry_at("/2", 1, 1)));
    OUGHT(checks.find(entry_at("/3", 1, 1)).has_value());
}

// D. Kept as a log: the first check written whole, a check kept after added as a line, a check of
// the same path written again (the last line counting); the log reads back the same, a last line
// cut short passed; checks.json of the twa before the log, written whole, is read too.
TRIAL("Checks: kept as a log, a check added at its end; the checks written whole read") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};
    const auto text_at = [&desk](const char* where) { return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{where})).value()); };
    Checks checks;

    desk.make_folder("/settings");
    checks.keep(files, Path{"/settings/checks.log"});
    checks.put(entry_at("/m/a.flac", 1000, 5000), sounded(7000));
    QUIETED(desk.loop);

    SAME(text_at("/settings/checks.log"), checks.written());

    checks.put(entry_at("/m/b.flac", 1000, 5000), sounded(8000));
    checks.put(entry_at("/m/a.flac", 1200, 6000), sounded(9000));
    QUIETED(desk.loop);

    const std::string logged = text_at("/settings/checks.log");
    Checks back;

    SAME(std::count(logged.begin(), logged.end(), '\n'), std::ptrdiff_t{4});
    OUGHT(back.read(logged));
    SAME(back.written(), checks.written());
    SAME(back.size(), std::size_t{2});
    OUGHT(back.find(entry_at("/m/a.flac", 1200, 6000)) == sounded(9000));
    OUGHT(!back.find(entry_at("/m/a.flac", 1000, 5000)));
    OUGHT(back.read(logged + R"({"where":"/m/c.flac","size":)"));
    SAME(back.size(), std::size_t{2});

    const std::string line = checks.written().substr(checks.written().find('\n') + 1);
    const std::string whole = R"({"version": 1, "files": [)" + line.substr(0, line.find('\n')) + "]}";
    Checks old;

    OUGHT(old.read(whole));
    SAME(old.size(), std::size_t{1});
}

TRIAL("Sums beside: GNU, BSD, SFV and FFP lines, comments, CR LF and a BOM, the name without its letter case") {
    const std::string gnu = "\xEF\xBB\xBF" "900150983CD24FB0D6963F7D28E17F72 *01 - Nokturn.flac\r\n# comment\r\n0123456789abcdef0123456789abcdef  02 - Inny.flac\r\n";
    const std::string bsd = "SHA256 (01 - nokturn.FLAC) = BA7816BF\nMD5 (./01 - Nokturn.flac) = 900150983cd24fb0d6963f7d28e17f72\n";
    const std::string sfv = "; made by someone\n01 - Nokturn.flac 352441C2\n02 - Inny.flac DEADBEEF\n";
    const std::string ffp = "01 - Nokturn.flac:a3f1a3f1a3f1a3f1a3f1a3f1a3f1a3f1\n";

    SAME(twa::kind_of_sums("Album.SHA256"), std::string{"sha256"});
    SAME(twa::kind_of_sums("album.ffp"), std::string{"ffp"});
    OUGHT(twa::kind_of_sums("album.txt").empty());
    OUGHT((twa::sums_in(gnu, "md5") ==
           std::vector<std::pair<std::string, std::string>>{{"01 - Nokturn.flac", "900150983cd24fb0d6963f7d28e17f72"}, {"02 - Inny.flac", "0123456789abcdef0123456789abcdef"}}));
    OUGHT((twa::sums_in(sfv, "sfv") == std::vector<std::pair<std::string, std::string>>{{"01 - Nokturn.flac", "352441c2"}, {"02 - Inny.flac", "deadbeef"}}));

    const std::vector<Beside> found = twa::beside_of({{"album.md5", gnu}, {"album.txt", gnu}, {"all.sha256", bsd}, {"album.sfv", sfv}, {"album.ffp", ffp}}, "01 - Nokturn.flac");

    OUGHT((found == std::vector<Beside>{{"album.md5", "md5", "900150983cd24fb0d6963f7d28e17f72", std::nullopt},
                                         {"all.sha256", "sha256", "ba7816bf", std::nullopt},
                                         {"all.sha256", "md5", "900150983cd24fb0d6963f7d28e17f72", std::nullopt},
                                         {"album.sfv", "crc32", "352441c2", std::nullopt},
                                         {"album.ffp", "ffp", "a3f1a3f1a3f1a3f1a3f1a3f1a3f1a3f1", std::nullopt}}));

    const Checked counted = sounded(1);

    SAME(twa::agreeing(found[0], counted), std::optional<bool>{true});
    SAME(twa::agreeing(found[1], counted), std::optional<bool>{false});
    SAME(twa::agreeing(found[3], counted), std::optional<bool>{true});
    SAME(twa::agreeing(found[4], counted), std::optional<bool>{false});
    SAME(twa::agreeing(found[0], Checked{}), std::optional<bool>{});
}

TRIAL("Sums compared: each kind found by the sum given, with spaces, dashes and a name before it") {
    const Checked counted = sounded(1);

    SAME(twa::clean_sum(" SHA1: A999 3E36-4706 "), std::string{"a9993e364706"});
    SAME(twa::compared("900150983CD24FB0D6963F7D28E17F72", counted), std::optional<std::string>{"md5"});
    SAME(twa::compared("md5:900150983cd24fb0d6963f7d28e17f72", counted), std::optional<std::string>{"md5"});
    SAME(twa::compared("a9993e36 4706816a ba3e2571 7850c26c 9cd0d89d", counted), std::optional<std::string>{"sha1"});
    SAME(twa::compared("352441C2", counted), std::optional<std::string>{"crc32"});
    SAME(twa::compared("a3f1", counted), std::optional<std::string>{"ffp"});
    SAME(twa::compared("ffff", counted), std::optional<std::string>{});
}

TRIAL("Checked whole: a plain file gives its sums, no check of sound, the progress its bytes") {
    tal::Progress progress;
    const Checked got = checked_at(bytes_of("abc"), false, &progress);
    const std::vector<std::string> sums = sums_of(bytes_of("abc"));

    OUGHT(!got.sound);
    SAME(got.crc32, std::string{"352441c2"});
    SAME(got.md5, std::string{"900150983cd24fb0d6963f7d28e17f72"});
    SAME(got.sha1, std::string{"a9993e364706816aba3e25717850c26c9cd0d89d"});
    SAME(got.sha256, sums[3]);
    SAME(got.sha512, sums[4]);
    SAME(progress.done(), std::uint64_t{3});
    SAME(progress.total(), std::uint64_t{3});
}

TRIAL("Checked whole: FLAC and MP3 in one reading, their sums those of the whole file, however tal reads it") {
    const tal::Bytes flac = bytes_of(twa::sounds::stereo);
    const Checked got = checked_at(flac, true);

    OUGHT(got.sound && got.verdict == tal::meta::Check::Verdict::sound);
    SAME(got.samples, std::optional<std::uint64_t>{22050});
    OUGHT(got.loudness.has_value() && *got.loudness > -26.9 && *got.loudness < -26.7);
    SAME(got.sound_md5.size(), std::size_t{32});
    OUGHT((std::vector<std::string>{got.crc32, got.md5, got.sha1, got.sha256, got.sha512} == sums_of(flac)));

    // MP3 with ID3v2 before it and ID3v1 after it: tal reads the end first.
    tal::Bytes mp3 = bytes_of(twa::sounds::vbr);
    const tal::Bytes v1 = bytes_of("TAG" + std::string(125, 'x'));

    mp3.insert(mp3.end(), v1.begin(), v1.end());

    const Checked tagged = checked_at(mp3, true);

    OUGHT(tagged.sound && tagged.verdict == tal::meta::Check::Verdict::sound);
    OUGHT((std::vector<std::string>{tagged.crc32, tagged.md5, tagged.sha1, tagged.sha256, tagged.sha512} == sums_of(mp3)));

    // A tag of 2 MiB before the sound: the reading jumps over it, and the sums fill it in.
    const tal::Bytes stream(mp3.begin() + 45, mp3.end());
    const std::size_t padding = std::size_t{2} << 20;
    tal::Bytes large = bytes_of("ID3\x04");

    large.push_back(std::byte{0});
    large.push_back(std::byte{0});

    for (int shift = 21; shift >= 0; shift -= 7) large.push_back(static_cast<std::byte>((padding >> shift) & 0x7F));

    large.resize(large.size() + padding, std::byte{0});
    large.insert(large.end(), stream.begin(), stream.end());

    const Checked jumped = checked_at(large, true);

    OUGHT(jumped.sound && jumped.verdict == tal::meta::Check::Verdict::sound);
    OUGHT((std::vector<std::string>{jumped.crc32, jumped.md5, jumped.sha1, jumped.sha256, jumped.sha512} == sums_of(large)));
}

// A tag at the end of an MP3 longer than tal's first look, which tal reads before the sound: it is
// read where it is, and the sums read it again when they reach it, so the check with its sums reads
// no more than tal's check alone does and that tag.
TRIAL("Checked whole: a tag at the end read first adds no reading for the sums") {
    tal::Loop loop;
    auto memory = std::make_shared<tal::fs::Memory>();
    const auto tallying = std::make_shared<Tallying>(memory);
    const tal::Port<tal::fs::Files> files{tallying};
    const tal::Bytes vbr = bytes_of(twa::sounds::vbr);
    const tal::Bytes v1 = bytes_of("TAG" + std::string(125, 'x'));
    tal::Bytes mp3;

    while (mp3.size() < std::size_t{256} << 10) mp3.insert(mp3.end(), vbr.begin() + 45, vbr.end());

    mp3.insert(mp3.end(), v1.begin(), v1.end());
    tal::wait(loop, memory->write(Path{"/s.mp3"}, mp3));

    const tal::fs::Entry entry = tal::wait(loop, memory->look(Path{"/s.mp3"})).value();
    tal::Progress aside;
    const tal::meta::Check alone = tal::wait(loop, tal::meta::checked(Path{"/s.mp3"}, aside, files));
    const std::uint64_t own = *tallying->read;

    *tallying->read = 0;

    tal::Progress progress;
    const Checked got = tal::wait(loop, twa::checked_whole(files, entry, true, progress));

    OUGHT(got.sound);
    OUGHT((std::vector<std::string>{got.crc32, got.md5, got.sha1, got.sha256, got.sha512} == sums_of(mp3)));
    OUGHT(alone.verdict == got.verdict);
    SAME(*tallying->read, own + v1.size());
}

TRIAL("Checked whole: through the queue, each file with its check, one that is gone skipped with why") {
    tal::Loop loop;
    auto memory = std::make_shared<tal::fs::Memory>();
    const tal::Port<tal::fs::Files> files{memory};

    tal::wait(loop, memory->write(Path{"/a.flac"}, bytes_of(twa::sounds::tone)));
    tal::wait(loop, memory->write(Path{"/b.txt"}, bytes_of("abc")));

    const tal::fs::Entry flac = tal::wait(loop, memory->look(Path{"/a.flac"})).value();
    const tal::fs::Entry text = tal::wait(loop, memory->look(Path{"/b.txt"})).value();
    tal::fs::Entry gone = text;

    gone.where = Path{"/c.txt"};

    twa::Operations queue;
    const std::shared_ptr<twa::Operation> made = queue.check(files, {flac, text, gone}, {true, false, false});

    QUIETED(loop);

    OUGHT(made->stage() == twa::Stage::done);
    SAME(made->checks().size(), std::size_t{2});
    OUGHT(made->checks()[0].second.sound && made->checks()[0].second.loudness.has_value());
    SAME(made->checks()[1].second.md5, std::string{"900150983cd24fb0d6963f7d28e17f72"});
    SAME(made->skipped().size(), std::size_t{1});
    SAME(made->troubles().size(), std::size_t{1});
    SAME(made->size(), flac.size + text.size + gone.size);
    OUGHT(twa::described(*made).find("3") != std::string::npos);
}

// The tags of sound as the card reads and writes them: a field found by any key it goes by, keys of
// the vocabulary (pictures and identifiers among them) and keys written as they are, gains in dB
// with a comma or a minus sign, peaks never below zero, an ISRC of exactly twelve characters.
TRIAL("Sound tags: fields by their keys, gains, peaks and ISRCs read and written") {
    tal::meta::Description one;

    one.fields = {{tal::meta::Scheme::id3v2, "TSRC", std::string{"PLA011234567"}}, {tal::meta::Scheme::id3v2, "TXXX:REPLAYGAIN_TRACK_GAIN", std::string{"-7.92 dB"}}};

    SAME(twa::tag_text(one, "isrc"), std::string{"PLA011234567"});
    SAME(twa::tag_text(one, "track_gain"), std::string{"-7.92 dB"});
    OUGHT(twa::vocabulary_key("APIC:cover") && twa::vocabulary_key("UFID:http://musicbrainz.org") && twa::vocabulary_key("TSRC"));
    OUGHT(!twa::vocabulary_key("TXXX:Source"));
    OUGHT(twa::key_writable(tal::meta::Scheme::id3v2, "TXXX:Source") && twa::key_writable(tal::meta::Scheme::id3v2, "TCOM"));
    OUGHT(!twa::key_writable(tal::meta::Scheme::id3v2, "TXXX") && !twa::key_writable(tal::meta::Scheme::id3v2, "APIC"));
    SAME(twa::gain_of("-7.92 dB"), std::optional<double>{-7.92});
    SAME(twa::gain_of("\xE2\x88\x92" "7,92 dB"), std::optional<double>{-7.92});
    SAME(twa::gain_of("7.92 LU"), std::optional<double>{});
    SAME(twa::peak_of("0.988525"), std::optional<double>{0.988525});
    SAME(twa::peak_of("-0.5"), std::optional<double>{});
    SAME(twa::gain_written(-0.001), std::string{"0.00 dB"});
    SAME(twa::gain_written(-7.921), std::string{"-7.92 dB"});
    SAME(twa::peak_written(0.5), std::string{"0.500000"});
    OUGHT(twa::isrc_valid("pl-a01-12-34567"));
    OUGHT(!twa::isrc_valid("PLA0112345678") && !twa::isrc_valid("PLA01123456") && !twa::isrc_valid("1LA011234567"));
}
