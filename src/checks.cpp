#include "checks.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/executor.hpp"
#include "tal/json.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "moments.hpp"

// What twa learns by reading a file whole (Sprawdź, Alt+Y): the sums of the file and, for sound,
// the check of tal (`tal::meta::checked`): its verdict, the damage, the samples, the MD5 of FLAC's
// sound and its loudness. One reading gives both: the reader that tal reads through sums the bytes
// in their order (`Summed`).
//
// The results are kept in checks.json beside state.json, by the path, the size and the time of
// the change of the file, so a changed file loses its result by itself. When twa writes the tags
// of a file, its sound stays as it was, so the result of the sound passes to the file as it is
// now; its sums do not. The oldest checks go once there are more than so many.
//
// Files of sums beside a file (.md5, .sha1, .sha256, .sha512, .sfv, .ffp) are read for the lines
// that name it, in the forms GNU ("sum *name"), BSD ("SHA256 (name) = sum"), SFV ("name crc") and
// FFP ("name:md5", FLAC's MD5 of the sound) write.
namespace twa {

namespace {

// How far before the end a read counts as a look at the tags there, which the reader does not
// sum ahead of time: they are summed when the reading comes to them, or at the end.
constexpr std::uint64_t tail = std::uint64_t{1} << 20;

// How many bytes are read at a time when the sums read on their own.
constexpr std::size_t piece = std::size_t{1} << 20;

// The largest file of sums that is read.
constexpr std::uint64_t largest_sums = std::uint64_t{4} << 20;

// The version of checks.log this twa writes (checks.json, written whole before, was 1).
constexpr std::int64_t checks_version = 2;

// The sums asked for, in the order of the fields of `Checked`.
constexpr std::array<tal::checksums::Kind, 5> all_sums{tal::checksums::Kind::crc32, tal::checksums::Kind::md5, tal::checksums::Kind::sha1, tal::checksums::Kind::sha256,
                                                      tal::checksums::Kind::sha512};

// `bytes` in lower-case hexadecimal.
std::string hexed(std::span<const std::byte> bytes) {
    std::string made;

    for (const std::byte one : bytes) {
        made += "0123456789abcdef"[std::to_integer<unsigned>(one) >> 4];
        made += "0123456789abcdef"[std::to_integer<unsigned>(one) & 15u];
    }

    return made;
}

// The milliseconds since the epoch of `when`.
std::int64_t millis(std::chrono::system_clock::time_point when) { return std::chrono::duration_cast<std::chrono::milliseconds>(when.time_since_epoch()).count(); }

// The text of the member `name` of `object`; empty without it.
std::string text_in(const tal::json::Value& object, std::string_view name) {
    const tal::json::Value* one = object.find(name);

    return one != nullptr && one->kind() == tal::json::Kind::string ? one->string() : std::string{};
}

// The whole number of the member `name` of `object`; none without it.
std::optional<std::int64_t> integer_in(const tal::json::Value& object, std::string_view name) {
    const tal::json::Value* one = object.find(name);

    return one != nullptr && one->kind() == tal::json::Kind::integer ? std::optional<std::int64_t>{one->integer()} : std::nullopt;
}

// The number of the member `name` of `object`, whole or not; none without it.
std::optional<double> number_in(const tal::json::Value& object, std::string_view name) {
    const tal::json::Value* one = object.find(name);

    if (one == nullptr) return std::nullopt;

    if (one->kind() == tal::json::Kind::integer) return static_cast<double>(one->integer());

    return one->kind() == tal::json::Kind::number ? std::optional<double>{one->number()} : std::nullopt;
}

// The check `one` as an object: the verdict and its numbers when the sound was checked, the sums,
// the histogram of loudness as pairs of a bin and its count.
tal::json::Value check_written(const Checked& one) {
    tal::json::Value made = tal::json::Value::object();

    made.put("when", millis(one.when));

    if (one.sound) {
        made.put("verdict", static_cast<std::int64_t>(one.verdict));
        made.put("frames", static_cast<std::int64_t>(one.frames));
        made.put("damaged", static_cast<std::int64_t>(one.damaged));

        if (one.damaged_at) made.put("damaged_at", static_cast<std::int64_t>(*one.damaged_at));

        if (one.damaged_when) made.put("damaged_when", static_cast<std::int64_t>(one.damaged_when->count()));

        if (one.samples) made.put("samples", static_cast<std::int64_t>(*one.samples));

        if (!one.sound_md5.empty()) made.put("sound_md5", one.sound_md5);

        if (one.loudness) made.put("loudness", *one.loudness);

        if (one.peak) made.put("peak", *one.peak);

        tal::json::Value bins = tal::json::Value::array();

        for (std::size_t at = 0; at < one.histogram.size(); ++at) {
            if (one.histogram[at] == 0) continue;

            tal::json::Value pair = tal::json::Value::array();

            pair.push(static_cast<std::int64_t>(at));
            pair.push(static_cast<std::int64_t>(one.histogram[at]));
            bins.push(std::move(pair));
        }

        if (!one.histogram.empty()) made.put("histogram", std::move(bins));
    }

    for (const auto& [name, sum] : {std::pair{"crc32", &one.crc32}, {"md5", &one.md5}, {"sha1", &one.sha1}, {"sha256", &one.sha256}, {"sha512", &one.sha512}})
        if (!sum->empty()) made.put(name, *sum);

    return made;
}

// The check written as `object`; none when it is not one.
std::optional<Checked> check_read(const tal::json::Value& object) {
    if (object.kind() != tal::json::Kind::object) return std::nullopt;

    Checked made;
    const std::optional<std::int64_t> when = integer_in(object, "when");

    const std::optional<std::chrono::system_clock::time_point> moment = when ? moment_of(std::chrono::milliseconds{*when}) : std::nullopt;

    if (!moment) return std::nullopt;

    made.when = *moment;

    if (const std::optional<std::int64_t> verdict = integer_in(object, "verdict"); verdict && *verdict >= 0 && *verdict <= 3) {
        made.sound = true;
        made.verdict = static_cast<tal::meta::Check::Verdict>(*verdict);
        made.frames = static_cast<std::uint64_t>(integer_in(object, "frames").value_or(0));
        made.damaged = static_cast<std::uint64_t>(integer_in(object, "damaged").value_or(0));

        if (const std::optional<std::int64_t> at = integer_in(object, "damaged_at")) made.damaged_at = static_cast<std::uint64_t>(*at);

        if (const std::optional<std::int64_t> at = integer_in(object, "damaged_when")) made.damaged_when = std::chrono::milliseconds{*at};

        if (const std::optional<std::int64_t> samples = integer_in(object, "samples")) made.samples = static_cast<std::uint64_t>(*samples);

        made.sound_md5 = text_in(object, "sound_md5");
        made.loudness = number_in(object, "loudness");
        made.peak = number_in(object, "peak");

        if (const tal::json::Value* bins = object.find("histogram"); bins != nullptr && bins->kind() == tal::json::Kind::array) {
            made.histogram.assign(750, 0);

            for (std::size_t at = 0; at < bins->size(); ++at) {
                const tal::json::Value& pair = bins->at(at);

                if (pair.kind() != tal::json::Kind::array || pair.size() != 2 || pair.at(0).kind() != tal::json::Kind::integer || pair.at(1).kind() != tal::json::Kind::integer) continue;

                if (const std::int64_t bin = pair.at(0).integer(); bin >= 0 && bin < 750) made.histogram[static_cast<std::size_t>(bin)] = static_cast<std::uint32_t>(pair.at(1).integer());
            }
        }
    }

    made.crc32 = text_in(object, "crc32");
    made.md5 = text_in(object, "md5");
    made.sha1 = text_in(object, "sha1");
    made.sha256 = text_in(object, "sha256");
    made.sha512 = text_in(object, "sha512");

    return made;
}

// Feeds `sums` the bytes `part`, where it is run: on the pool, as `Summed` runs it, so that summing
// a large file leaves the loop free.
tal::Task<void> feed_checksums(tal::checksums::Checksums& sums, std::span<const std::byte> part) {
    sums.feed(part);

    co_return;
}

// A reader of `file` (`size` bytes) that feeds `sums` the bytes in their order as they are read:
// a read that goes on from what was summed is summed, a read further on fills the gap first unless
// it is a look at the end (the tags there), and what was never read is read at the end (`sum_rest`).
// The bytes are summed on the pool (`feed_checksums`). The progress counts the bytes summed.
class Summed final : public tal::meta::Reader {
public:
    // A reader of `file` of `size` bytes feeding `sums`.
    Summed(const tal::fs::File& file, std::uint64_t size, tal::checksums::Checksums& sums, tal::Progress& progress)
        : file_(&file), size_(size), sums_(&sums), progress_(&progress) {
        progress.expect(size);
    }

    // The size of the file.
    tal::Task<std::uint64_t> size() override { co_return size_; }

    // Up to `much` bytes from `at`, summed as they come in order.
    tal::Task<tal::Bytes> read(std::uint64_t at, std::size_t much) override {
        if (at > summed_ && at + tail < size_) {
            tal::Task<void> filling = sum_to(at);

            co_await std::move(filling);
        }

        tal::Task<tal::Bytes> reading = file_->read(at, much);
        tal::Bytes made = co_await std::move(reading);
        tal::Task<void> summing = sum_part(at, made);

        co_await std::move(summing);

        co_return made;
    }

    // Reads and sums what was never read, to the end.
    tal::Task<void> sum_rest() {
        tal::Task<void> filling = sum_to(size_);

        co_await std::move(filling);
    }

private:
    // Reads and sums from what was summed up to `to`.
    tal::Task<void> sum_to(std::uint64_t to) {
        while (summed_ < to) {
            const auto much = static_cast<std::size_t>(std::min<std::uint64_t>(piece, to - summed_));
            tal::Task<tal::Bytes> reading = file_->read(summed_, much);
            const tal::Bytes part = co_await std::move(reading);

            if (part.empty()) throw tal::Trouble{tal::Kind::broken, "The file ended before its size."};

            tal::Task<void> summing = sum_part(summed_, part);

            co_await std::move(summing);
        }
    }

    // Sums, on the pool, the part of `bytes` read at `at` that goes on from what was summed.
    tal::Task<void> sum_part(std::uint64_t at, std::span<const std::byte> bytes) {
        if (at > summed_ || at + bytes.size() <= summed_) co_return;

        const std::span<const std::byte> fresh = bytes.subspan(static_cast<std::size_t>(summed_ - at));
        tal::Task<void> feeding = tal::elsewhere(tal::pool(), feed_checksums(*sums_, fresh));

        co_await std::move(feeding);

        summed_ += fresh.size();
        progress_->add(fresh.size());
    }

    const tal::fs::File* file_;
    std::uint64_t size_;
    tal::checksums::Checksums* sums_;
    tal::Progress* progress_;
    std::uint64_t summed_ = 0;
};

// `name` cut to what follows the last slash of either kind, in small letters, for comparing names
// in files of sums.
std::string plain_name(std::string_view name) {
    while (name.starts_with("./") || name.starts_with(".\\")) name.remove_prefix(2);

    return tal::text::lowered(name);
}

}

// The loudness of `one` as tal measures it, for gating an album (`tal::meta::together`).
tal::meta::Loudness loudness_of(const Checked& one) {
    tal::meta::Loudness made;

    made.integrated = one.loudness;
    made.peak = one.peak.value_or(0);
    made.histogram = one.histogram;

    return made;
}

// The sum `kind` of `one`; empty when it was not counted.
const std::string& sum_of(const Checked& one, tal::checksums::Kind kind) {
    switch (kind) {
        case tal::checksums::Kind::crc32: return one.crc32;
        case tal::checksums::Kind::md5: return one.md5;
        case tal::checksums::Kind::sha1: return one.sha1;
        case tal::checksums::Kind::sha256: return one.sha256;
        case tal::checksums::Kind::sha512: return one.sha512;
    }

    return one.md5;
}

// A keeper of at most `most` checks.
Checks::Checks(std::size_t most) : most_(most) {}

namespace {

// The check `checked` of the file at `where` of `size` bytes changed at `modified` (milliseconds),
// as a line of checks.log keeps it.
[[nodiscard]] tal::json::Value check_line(const std::string& where, std::uint64_t size, std::int64_t modified, const Checked& checked) {
    tal::json::Value file = tal::json::Value::object();

    file.put("where", where);
    file.put("size", static_cast<std::int64_t>(size));
    file.put("modified", modified);
    file.put("check", check_written(checked));

    return file;
}

}

// The checks of `text` in place of those kept (no more than the most, the newest kept); false,
// keeping them, when it is not checks. A log (`written`): its first line its version, then a check
// a line, a check of a path written again in place of the one before (the last one counts), a last
// line cut short by a write broken off passed. Checks written whole (checks.json of the twa before
// the log) are read too.
bool Checks::read(std::string_view text) {
    std::vector<std::pair<std::string, Kept>> made;
    const auto taken = [&made](const tal::json::Value& one) {
        if (one.kind() != tal::json::Kind::object) return false;

        const std::string where = text_in(one, "where");
        const std::optional<std::int64_t> size = integer_in(one, "size");
        const std::optional<std::int64_t> modified = integer_in(one, "modified");
        const tal::json::Value* check = one.find("check");
        std::optional<Checked> checked = check != nullptr ? check_read(*check) : std::nullopt;

        if (where.empty() || !size || !modified || !checked) return false;

        made.emplace_back(where, Kept{static_cast<std::uint64_t>(*size), *modified, std::move(*checked), 0});

        return true;
    };

    try {
        const std::vector<std::string_view> lines = lines_of(text);
        std::optional<tal::json::Value> head;

        try {
            if (!lines.empty()) head = tal::json::parsed(lines.front());
        } catch (const tal::Trouble&) {
        }

        if (head && head->kind() == tal::json::Kind::object && head->find("files") == nullptr) {
            if (head->find("version") == nullptr) return false;

            for (std::size_t at = 1; at < lines.size(); ++at) {
                if (tal::text::trimmed(lines[at]).empty()) continue;

                bool good = false;

                try {
                    good = taken(tal::json::parsed(lines[at]));
                } catch (const tal::Trouble&) {
                }

                if (!good && at + 1 == lines.size()) break;

                if (!good) return false;
            }
        } else {
            const tal::json::Value whole = tal::json::parsed(text);
            const tal::json::Value* files = whole.kind() == tal::json::Kind::object ? whole.find("files") : nullptr;

            if (files == nullptr || files->kind() != tal::json::Kind::array) return false;

            for (std::size_t at = 0; at < files->size(); ++at)
                if (!taken(files->at(at))) return false;
        }
    } catch (const tal::Trouble&) {
        return false;
    }

    kept_.clear();
    aged_.clear();

    for (auto& [where, one] : made) store(std::move(where), std::move(one));

    return true;
}

// The checks kept as checks.log keeps them, folded: its version (`checks_version`) in the first
// line, then a check a line, the oldest first.
std::string Checks::written() const {
    tal::json::Value head = tal::json::Value::object();

    head.put("version", checks_version);

    std::string made = tal::json::written(head) + "\n";

    for (const auto& [age, where] : aged_) {
        const Kept& one = kept_.find(where)->second;

        made += tal::json::written(check_line(where, one.size, one.modified, one.checked)) + "\n";
    }

    return made;
}

// Keeps the checks as the log `file` through `files` from now on (`LogFile`): a check kept is added
// at its end, and the log is written whole, folded, at its first change and once it grew past
// twice the checks kept.
void Checks::keep(tal::Port<tal::fs::Files> files, tal::Path file) { log_.keep(std::move(files), std::move(file)); }

// The check of the file `one` as it is now (its path, size and time of change); none when it was
// not checked so.
std::optional<Checked> Checks::find(const tal::fs::Entry& one) const {
    const Kept* kept = found(one);

    return kept != nullptr ? std::optional<Checked>{kept->checked} : std::nullopt;
}

// Keeps `made` as the check of the file `one` as it is now.
void Checks::put(const tal::fs::Entry& one, Checked made) {
    std::string where{one.where.stored()};

    store(where, Kept{one.size, millis(one.modified), std::move(made), 0});
    log_check(where);
}

// The check of the sound of `before` passed to the file as it is `after` twa wrote its tags: the
// sound is as it was, the sums are not.
void Checks::carry(const tal::fs::Entry& before, const tal::fs::Entry& after) {
    const Kept* was = found(before);

    if (was == nullptr || !was->checked.sound) return;

    Checked made = was->checked;

    made.crc32.clear();
    made.md5.clear();
    made.sha1.clear();
    made.sha256.clear();
    made.sha512.clear();
    std::string where{after.where.stored()};

    store(where, Kept{after.size, millis(after.modified), std::move(made), 0});
    log_check(where);
}

// The check kept for `one` as it is now: of its path, its size and its time of change.
const Checks::Kept* Checks::found(const tal::fs::Entry& one) const {
    const auto at = kept_.find(one.where.stored());

    if (at == kept_.end() || at->second.size != one.size || at->second.modified != millis(one.modified)) return nullptr;

    return &at->second;
}

// Keeps `made` as the check of `where` in place of any check of it, dropping the oldest checks
// past the most (the first kept first among checks of the same time).
void Checks::store(std::string where, Kept made) {
    if (const auto at = kept_.find(where); at != kept_.end()) {
        aged_.erase(Age{at->second.checked.when, at->second.order});
        kept_.erase(at);
    }

    made.order = order_++;
    aged_.emplace(Age{made.checked.when, made.order}, where);
    kept_.emplace(std::move(where), std::move(made));

    while (kept_.size() > most_) {
        const auto oldest = aged_.begin();

        kept_.erase(oldest->second);
        aged_.erase(oldest);
    }
}

// The check of `where`, just kept, added to the log, or the log written whole when it is to be
// (`LogFile::whole_wanted`); nothing when it went at once, past the most.
void Checks::log_check(const std::string& where) {
    if (!log_.kept()) return;

    if (log_.whole_wanted(kept_.size())) {
        log_.rewrite(written());

        return;
    }

    if (const auto at = kept_.find(where); at != kept_.end()) log_.append(tal::json::written(check_line(where, at->second.size, at->second.modified, at->second.checked)));
}

// The kind of sums a file of `name` holds by its extension ("md5", "sha1", "sha256", "sha512",
// "sfv" for CRC-32, "ffp" for FLAC's MD5 of the sound); empty for another file.
std::string kind_of_sums(std::string_view name) {
    const std::string lowered = tal::text::lowered(name);

    for (const std::string_view kind : {"md5", "sha1", "sha256", "sha512", "sfv", "ffp"})
        if (lowered.ends_with("." + std::string{kind})) return std::string{kind};

    return {};
}

// The names and sums in `text`, a file of sums of `kind`: lines "sum *name" or "sum  name" (GNU),
// "ALGORITHM (name) = sum" (BSD, the algorithm in place of the kind), "name crc" (SFV, ';' begins
// a comment) or "name:md5" (FFP); the sums in small letters, the kind of a BSD line before its
// name ("sha256:name"). Lines of another form are passed.
std::vector<std::pair<std::string, std::string>> sums_in(std::string_view text, std::string_view kind) {
    std::vector<std::pair<std::string, std::string>> made;
    const auto hex = [](std::string_view word) { return !word.empty() && std::all_of(word.begin(), word.end(), [](char one) { return std::isxdigit(static_cast<unsigned char>(one)) != 0; }); };

    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);

    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);

        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);

        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);

        if (line.empty() || line.front() == ';' || line.front() == '#') continue;

        if (const std::size_t open = line.find(" ("), shut = line.rfind(") = "); open != std::string_view::npos && shut != std::string_view::npos && shut > open) {
            const std::string algorithm = tal::text::lowered(line.substr(0, open));
            const std::string_view sum = line.substr(shut + 4);
            const std::string_view name = line.substr(open + 2, shut - open - 2);
            const std::string said = algorithm == "sha-1" ? "sha1" : algorithm == "sha-256" ? "sha256" : algorithm == "sha-512" ? "sha512" : algorithm;

            if (hex(sum)) made.emplace_back(said + ":" + std::string{name}, tal::text::lowered(sum));

            continue;
        }

        if (kind == "sfv") {
            const std::size_t space = line.find_last_of(" \t");

            if (space != std::string_view::npos && line.size() - space - 1 == 8 && hex(line.substr(space + 1))) {
                std::string_view name = line.substr(0, space);

                while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) name.remove_suffix(1);

                made.emplace_back(std::string{name}, tal::text::lowered(line.substr(space + 1)));
            }

            continue;
        }

        if (kind == "ffp") {
            const std::size_t colon = line.rfind(':');

            if (colon != std::string_view::npos && line.size() - colon - 1 == 32 && hex(line.substr(colon + 1))) made.emplace_back(std::string{line.substr(0, colon)}, tal::text::lowered(line.substr(colon + 1)));

            continue;
        }

        const std::size_t space = line.find(' ');

        if (space == std::string_view::npos || !hex(line.substr(0, space))) continue;

        std::string_view name = line.substr(space + 1);

        if (name.starts_with(" ") || name.starts_with("*")) name.remove_prefix(1);

        made.emplace_back(std::string{name}, tal::text::lowered(line.substr(0, space)));
    }

    return made;
}

// The sums for the file `name` in `files`, each a file of sums with its text: one for every line
// that names it (in that folder, the name compared without regard to letter case).
std::vector<Beside> beside_of(const std::vector<std::pair<std::string, std::string>>& files, std::string_view name) {
    std::vector<Beside> made;
    const std::string wanted = plain_name(name);

    for (const auto& [file, text] : files) {
        const std::string kind = kind_of_sums(file);

        if (kind.empty()) continue;

        for (const auto& [named, sum] : sums_in(text, kind)) {
            const std::size_t colon = named.find(':');
            const bool bsd = colon != std::string::npos && kind != "ffp" && (named.starts_with("md5:") || named.starts_with("sha1:") || named.starts_with("sha256:") || named.starts_with("sha512:"));
            const std::string own = bsd ? named.substr(colon + 1) : named;

            if (plain_name(own) != wanted) continue;

            made.push_back(Beside{file, bsd ? named.substr(0, colon) : kind == "sfv" ? std::string{"crc32"} : kind, sum, std::nullopt});
        }
    }

    return made;
}

// Whether the sum `one` agrees with `checked`: by its kind, FFP with the MD5 of the sound; none
// when that was not counted.
std::optional<bool> agreeing(const Beside& one, const Checked& checked) {
    const std::string* counted = one.kind == "ffp" ? &checked.sound_md5 : one.kind == "crc32" ? &checked.crc32 : one.kind == "md5" ? &checked.md5 : one.kind == "sha1" ? &checked.sha1
                                 : one.kind == "sha256"                                       ? &checked.sha256
                                 : one.kind == "sha512"                                       ? &checked.sha512
                                                                                              : nullptr;

    if (counted == nullptr || counted->empty()) return std::nullopt;

    return *counted == one.sum;
}

// The sums for `entry` in the files of sums of its folder, read through `files`; none when the
// folder cannot be listed, and a file of sums that cannot be read is passed.
tal::Task<std::vector<Beside>> sums_beside(tal::Port<tal::fs::Files> files, tal::fs::Entry entry) {
    std::vector<std::pair<std::string, std::string>> texts;

    try {
        const tal::Path folder = entry.where.parent();
        tal::Task<std::vector<tal::fs::Entry>> listing = files->list(folder);
        const std::vector<tal::fs::Entry> all = co_await std::move(listing);

        for (const tal::fs::Entry& one : all) {
            if (one.type != tal::fs::Type::file || one.size > largest_sums || kind_of_sums(one.where.name()).empty()) continue;

            try {
                tal::Task<std::optional<tal::Bytes>> reading = files->read(one.where);
                const std::optional<tal::Bytes> text = co_await std::move(reading);

                if (text) texts.emplace_back(std::string{one.where.name()}, std::string{reinterpret_cast<const char*>(text->data()), text->size()});
            } catch (const tal::Trouble&) {
            }
        }
    } catch (const tal::Trouble&) {
        co_return std::vector<Beside>{};
    }

    co_return beside_of(texts, entry.where.name());
}

// `given` as a sum: its hexadecimal digits in small letters, spaces, dashes and colons left out,
// a "sha256:" before it too.
std::string clean_sum(std::string_view given) {
    if (const std::size_t colon = given.find(':'); colon != std::string_view::npos && colon < 8) given.remove_prefix(colon + 1);

    std::string made;

    for (const char one : given) {
        if (one == ' ' || one == '-' || one == ':' || one == '\t') continue;

        made += static_cast<char>(std::tolower(static_cast<unsigned char>(one)));
    }

    return made;
}

// The kind of the sum of `checked` that `given` is ("crc32", "md5", "sha1", "sha256", "sha512",
// or "ffp" for the MD5 of the sound); none when it is none of them.
std::optional<std::string> compared(std::string_view given, const Checked& checked) {
    const std::string sum = clean_sum(given);

    for (const auto& [kind, counted] : {std::pair{"crc32", &checked.crc32}, {"md5", &checked.md5}, {"sha1", &checked.sha1}, {"sha256", &checked.sha256}, {"sha512", &checked.sha512}, {"ffp", &checked.sound_md5}})
        if (!counted->empty() && *counted == sum) return std::string{kind};

    return std::nullopt;
}

// The check of `entry` read whole through `files`, the progress counting the bytes: its sums and,
// for `sound`, tal's check of the sound in the same reading.
tal::Task<Checked> checked_whole(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, bool sound, tal::Progress& progress, tal::Port<tal::Clock> clock) {
    tal::Task<tal::fs::File> opening = files->open(entry.where);
    const tal::fs::File file = co_await std::move(opening);
    tal::Task<std::uint64_t> sizing = file.size();
    const std::uint64_t size = co_await std::move(sizing);
    tal::checksums::Checksums sums{all_sums};
    Summed reader{file, size, sums, progress};
    Checked made;

    if (sound) {
        tal::Progress aside;
        tal::Task<tal::meta::Check> checking = tal::meta::checked(reader, aside);
        const tal::meta::Check check = co_await std::move(checking);

        if (check.verdict != tal::meta::Check::Verdict::unsupported) {
            made.sound = true;
            made.verdict = check.verdict;
            made.frames = check.frames;
            made.damaged = check.damaged;
            made.damaged_at = check.damaged_at;
            made.damaged_when = check.damaged_when;
            made.samples = check.samples;

            if (check.md5) made.sound_md5 = hexed(*check.md5);

            if (check.loudness) {
                made.loudness = check.loudness->integrated;
                made.peak = check.loudness->peak;
                made.histogram = check.loudness->histogram;
            }
        }
    }

    tal::Task<void> finishing = reader.sum_rest();

    co_await std::move(finishing);

    const std::vector<tal::Bytes> counted = sums.done();

    made.crc32 = hexed(counted[0]);
    made.md5 = hexed(counted[1]);
    made.sha1 = hexed(counted[2]);
    made.sha256 = hexed(counted[3]);
    made.sha512 = hexed(counted[4]);
    made.when = clock->calendar();

    co_return made;
}

}
