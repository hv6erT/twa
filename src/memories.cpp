#include "memories.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdlib>
#include <ctime>
#include <utility>
#include <vector>

#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "library.hpp"

namespace twa {

namespace {

// The endings of photos and of recordings of one's own, in lower case: what a library of memories
// holds.
constexpr auto photo_endings = std::to_array<std::string_view>(
    {"jpg", "jpeg", "jpe", "png", "gif", "webp", "bmp", "tif", "tiff", "heic", "heif", "avif", "jxl", "dng", "cr2", "cr3", "nef", "arw", "orf", "rw2", "raf", "pef", "srw"});

constexpr auto recording_endings = std::to_array<std::string_view>({"mp4", "mov", "m4v", "3gp", "mts", "m2ts", "avi"});

// The words cameras and messengers put around the time in a name, in lower case: not kept beside
// a day ("IMG-20240715-WA0003" keeps "WA0003").
constexpr auto stamp_words = std::to_array<std::string_view>({"img", "vid", "pxl", "mvimg", "pano", "screenshot", "whatsapp", "image", "video", "at"});

// Whether the ending of `name`, case aside, is one of `endings`.
template <std::size_t N>
bool ending_among(std::string_view name, const std::array<std::string_view, N>& endings) {
    const std::string ending = tal::text::lowered(tal::Path{std::string{name}}.extension());

    return std::find(endings.begin(), endings.end(), ending) != endings.end();
}

bool digit(char one) { return one >= '0' && one <= '9'; }

// The number of the `count` digits of `text` at `at`; none where one is not a digit or the text ends.
std::optional<int> digits_at(std::string_view text, std::size_t at, std::size_t count) {
    if (at + count > text.size()) return std::nullopt;

    int made = 0;

    for (std::size_t one = at; one < at + count; ++one) {
        if (!digit(text[one])) return std::nullopt;

        made = made * 10 + (text[one] - '0');
    }

    return made;
}

// How many days `month` of `year` has.
int days_in(int year, int month) {
    constexpr std::array<int, 12> days{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;

    return month == 2 && leap ? 29 : days[static_cast<std::size_t>(month - 1)];
}

// Whether the day and the time of `one` are a day of the calendar and a time of the clock.
bool real(const Moment& one) {
    if (one.year < 1900 || one.year > 2099 || one.month < 1 || one.month > 12 || one.day < 1 || one.day > days_in(one.year, one.month)) return false;

    return one.hour >= 0 && one.hour < 24 && one.minute >= 0 && one.minute < 60 && one.second >= 0 && one.second < 60;
}

// A moment found in a name, with where its text begins and ends.
struct Stamp {
    Moment at;
    std::size_t from = 0;
    std::size_t to = 0;
};

// The time "HHMMSS" written whole at `at` of `text` into `made`, with up to three digits of a
// fraction after it; where it ends, or none.
std::optional<std::size_t> compact_time(std::string_view text, std::size_t at, Moment& made) {
    std::size_t end = at;

    while (end < text.size() && digit(text[end])) ++end;

    if (end - at < 6 || end - at > 9) return std::nullopt;

    made.hour = *digits_at(text, at, 2);
    made.minute = *digits_at(text, at + 2, 2);
    made.second = *digits_at(text, at + 4, 2);
    made.timed = true;

    return end;
}

// The time "HH.MM.SS" at `at` of `text` into `made`, its two marks the same one of ".-:_"; where it
// ends, or none.
std::optional<std::size_t> marked_time(std::string_view text, std::size_t at, Moment& made) {
    const std::optional<int> hour = digits_at(text, at, 2);
    const std::optional<int> minute = digits_at(text, at + 3, 2);
    const std::optional<int> second = digits_at(text, at + 6, 2);

    if (!hour || !minute || !second) return std::nullopt;

    const char mark = text[at + 2];

    if (std::string_view{".-:_"}.find(mark) == std::string_view::npos || text[at + 5] != mark) return std::nullopt;

    if (at + 8 < text.size() && digit(text[at + 8])) return std::nullopt;

    made.hour = *hour;
    made.minute = *minute;
    made.second = *second;
    made.timed = true;

    return at + 8;
}

// The moment written at `at` of `stem`, where a run of digits begins: "20240714" or
// "20240714183205" whole, or with "_", "-", "T" or a space before the time ("IMG_20240714_183205",
// "PXL_20240714_183205123"); or "2024-07-14" (marks "-", "_" or ".") with the time after "-", "_",
// "T", a space or " at " ("Screenshot_2024-07-14-18-32-05", "2024-07-14 18.32.05", "WhatsApp Image
// 2024-07-14 at 18.32.05"). None for a day or a time that is not one.
std::optional<Stamp> stamp_at(std::string_view stem, std::size_t at) {
    std::size_t run = at;

    while (run < stem.size() && digit(stem[run])) ++run;

    Moment made;
    std::size_t end = 0;

    if (run - at == 8 || (run - at >= 14 && run - at <= 17)) {
        made.year = *digits_at(stem, at, 4);
        made.month = *digits_at(stem, at + 4, 2);
        made.day = *digits_at(stem, at + 6, 2);
        end = at + 8;

        if (run - at > 8) {
            end = *compact_time(stem, at + 8, made);
        } else if (end + 1 < stem.size() && std::string_view{"_-T "}.find(stem[end]) != std::string_view::npos) {
            if (const std::optional<std::size_t> timed = compact_time(stem, end + 1, made)) end = *timed;
        }
    } else if (run - at == 4 && run + 6 <= stem.size()) {
        const char mark = stem[run];
        const std::optional<int> month = digits_at(stem, run + 1, 2);
        const std::optional<int> day = digits_at(stem, run + 4, 2);

        if (std::string_view{"-_."}.find(mark) == std::string_view::npos || stem[run + 3] != mark || !month || !day) return std::nullopt;

        if (run + 6 < stem.size() && digit(stem[run + 6])) return std::nullopt;

        made.year = *digits_at(stem, at, 4);
        made.month = *month;
        made.day = *day;
        end = run + 6;

        for (const std::string_view between : {std::string_view{" at "}, std::string_view{"-"}, std::string_view{"_"}, std::string_view{"T"}, std::string_view{" "}}) {
            if (stem.substr(end, between.size()) != between) continue;

            if (const std::optional<std::size_t> timed = marked_time(stem, end + between.size(), made)) {
                end = *timed;

                break;
            }
        }
    } else {
        return std::nullopt;
    }

    if (!real(made)) return std::nullopt;

    return Stamp{made, at, end};
}

// The first moment `stem` says, with where it stands.
std::optional<Stamp> stamp_named(std::string_view stem) {
    for (std::size_t at = 0; at < stem.size(); ++at) {
        if (!digit(stem[at]) || (at > 0 && digit(stem[at - 1]))) continue;

        if (std::optional<Stamp> found = stamp_at(stem, at)) return found;
    }

    return std::nullopt;
}

// What `stem` says beside the moment `stamp`, without the words cameras put there: its other words
// joined by spaces, made fit for a name.
std::string rest_of(std::string_view stem, const Stamp& stamp) {
    const std::string left = std::string{stem.substr(0, stamp.from)} + " " + std::string{stem.substr(stamp.to)};
    std::vector<std::string> words;
    std::string word;

    for (const char one : left + " ") {
        if (std::string_view{" _-."}.find(one) == std::string_view::npos) {
            word += one;

            continue;
        }

        if (!word.empty() && std::find(stamp_words.begin(), stamp_words.end(), tal::text::lowered(word)) == stamp_words.end()) words.push_back(word);

        word.clear();
    }

    std::string made;

    for (const std::string& one : words) made += (made.empty() ? "" : " ") + one;

    return file_safe(made);
}

// `value` in `width` digits, zeros before.
std::string padded(int value, int width) {
    std::string made = std::to_string(value);

    while (static_cast<int>(made.size()) < width) made.insert(made.begin(), '0');

    return made;
}

// The day of `at`: "2024-07-14".
std::string day_text(const Moment& at) { return padded(at.year, 4) + "-" + padded(at.month, 2) + "-" + padded(at.day, 2); }

}

// Whether `name` is a photo, by its ending, case aside: JPEG, PNG, HEIF, a raw file of a camera…
bool photo(std::string_view name) { return ending_among(name, photo_endings); }

// Whether `name` is a recording a phone or a camera makes, by its ending, case aside: MP4, MOV…
bool recording(std::string_view name) { return ending_among(name, recording_endings); }

// The moment the name `stem` (without its ending) says it was taken, the first one in it: a day
// with the time ("IMG_20240714_183205", "2024-07-14 18.32.05"), or a day alone
// ("IMG-20240715-WA0003"); none where it says none, or nothing that is a day of the calendar.
std::optional<Moment> moment_named(std::string_view stem) {
    const std::optional<Stamp> found = stamp_named(stem);

    return found ? std::optional<Moment>{found->at} : std::nullopt;
}

// The moment `text` writes: "2024-07-14T18:32:05" (or with a space, or ":" in the day as EXIF
// writes it), a fraction of a second after it left aside, with "Z" or an offset "+02:00" or
// "+0200"; or a day alone, "2024-07-14". None for any other text.
std::optional<Moment> moment_written(std::string_view text) {
    if (text.size() < 10) return std::nullopt;

    Moment made;
    const char mark = text[4];
    const std::optional<int> year = digits_at(text, 0, 4);
    const std::optional<int> month = digits_at(text, 5, 2);
    const std::optional<int> day = digits_at(text, 8, 2);

    if ((mark != '-' && mark != ':') || text[7] != mark || !year || !month || !day) return std::nullopt;

    made.year = *year;
    made.month = *month;
    made.day = *day;

    if (text.size() == 10) return real(made) ? std::optional<Moment>{made} : std::nullopt;

    if ((text[10] != 'T' && text[10] != ' ') || text.size() < 19 || text[13] != ':' || text[16] != ':') return std::nullopt;

    const std::optional<int> hour = digits_at(text, 11, 2);
    const std::optional<int> minute = digits_at(text, 14, 2);
    const std::optional<int> second = digits_at(text, 17, 2);

    if (!hour || !minute || !second) return std::nullopt;

    made.hour = *hour;
    made.minute = *minute;
    made.second = *second;
    made.timed = true;

    std::size_t at = 19;

    if (at < text.size() && text[at] == '.') {
        ++at;

        while (at < text.size() && digit(text[at])) ++at;
    }

    const std::string_view zone = text.substr(at);

    if (zone == "Z") {
        made.offset = 0;
    } else if (!zone.empty()) {
        const bool colon = zone.size() == 6 && zone[3] == ':';
        const std::optional<int> hours = digits_at(zone, 1, 2);
        const std::optional<int> minutes = digits_at(zone, colon ? 4 : 3, 2);

        if ((zone[0] != '+' && zone[0] != '-') || (!colon && zone.size() != 5) || !hours || !minutes || *hours > 14 || *minutes > 59) return std::nullopt;

        made.offset = (zone[0] == '-' ? -1 : 1) * (*hours * 60 + *minutes);
    }

    return real(made) ? std::optional<Moment>{made} : std::nullopt;
}

// The moment `at` on a clock `offset` minutes east of UTC, to the second, with that offset.
Moment moment_at(std::chrono::system_clock::time_point at, int offset) {
    const auto local = std::chrono::floor<std::chrono::seconds>(at) + std::chrono::minutes{offset};
    const auto day = std::chrono::floor<std::chrono::days>(local);
    const std::chrono::year_month_day date{day};
    const std::chrono::hh_mm_ss<std::chrono::seconds> clock{local - day};

    return Moment{static_cast<int>(date.year()),
                  static_cast<int>(static_cast<unsigned>(date.month())),
                  static_cast<int>(static_cast<unsigned>(date.day())),
                  static_cast<int>(clock.hours().count()),
                  static_cast<int>(clock.minutes().count()),
                  static_cast<int>(clock.seconds().count()),
                  true,
                  offset};
}

// The seconds since 1970 (UTC) at which the photo of a description Google Takeout writes beside it
// (`text`, JSON) was taken: `photoTakenTime.timestamp`, a text of digits; none for a text that is
// not such JSON.
std::optional<std::int64_t> takeout_taken(std::string_view text) {
    tal::json::Value document;

    try {
        document = tal::json::parsed(text);
    } catch (const tal::Trouble&) {
        return std::nullopt;
    }

    if (document.kind() != tal::json::Kind::object) return std::nullopt;

    const tal::json::Value* taken = document.find("photoTakenTime");

    if (taken == nullptr || taken->kind() != tal::json::Kind::object) return std::nullopt;

    const tal::json::Value* stamp = taken->find("timestamp");

    if (stamp == nullptr || stamp->kind() != tal::json::Kind::string) return std::nullopt;

    const std::string& digits = stamp->string();
    std::int64_t made = 0;
    const auto [end, fault] = std::from_chars(digits.data(), digits.data() + digits.size(), made);

    if (fault != std::errc{} || end != digits.data() + digits.size() || made <= 0) return std::nullopt;

    return made;
}

// `at` as a photo's metadata write it: "2024-07-14T18:32:05", with "+02:00" when its offset is
// known; a day alone as "2024-07-14".
std::string moment_text(const Moment& at) {
    std::string made = day_text(at);

    if (!at.timed) return made;

    made += "T" + padded(at.hour, 2) + ":" + padded(at.minute, 2) + ":" + padded(at.second, 2);

    if (!at.offset) return made;

    const int minutes = *at.offset < 0 ? -*at.offset : *at.offset;

    return made + (*at.offset < 0 ? "-" : "+") + padded(minutes / 60, 2) + ":" + padded(minutes % 60, 2);
}

// The name of a memory taken at `at`, now named `stem` and ending in `extension` (put in lower
// case): "2024-07-14 18.32.05.jpg"; for a day alone, what the name says besides the day after it
// ("IMG-20240715-WA0003" → "2024-07-15 WA0003.jpg"), or the day alone.
std::string memory_named(std::string_view stem, std::string_view extension, const Moment& at) {
    std::string made = day_text(at);

    if (at.timed) {
        made += " " + padded(at.hour, 2) + "." + padded(at.minute, 2) + "." + padded(at.second, 2);
    } else if (const std::optional<Stamp> found = stamp_named(stem)) {
        const std::string rest = rest_of(stem, *found);

        if (!rest.empty()) made += " " + rest;
    }

    return extension.empty() ? made : made + "." + tal::text::lowered(extension);
}

// The folder under the root of a library where a memory taken at `at` lies in `layout`: by days,
// "2024/2024-07-14", with the name of the event after it ("2024/2024-07-14 Hel"); by months,
// "2024/07"; by events, "2024/Hel - wakacje", or by its day without one; none where nothing moves.
std::string memory_folder(const Moment& at, MemoryLayout layout, std::string_view event) {
    const std::string year = padded(at.year, 4);
    const std::string named = file_safe(event);

    switch (layout) {
        case MemoryLayout::days: return year + "/" + day_text(at) + (named.empty() ? "" : " " + named);
        case MemoryLayout::months: return year + "/" + padded(at.month, 2);
        case MemoryLayout::events: return year + "/" + (named.empty() ? day_text(at) : named);
        case MemoryLayout::kept: return {};
    }

    return {};
}

// Whether the file named `companion` goes with the memory named `memory` beside it, case aside: its
// XMP, its edits of iOS (AAE) or what Google Takeout writes of it (JSON), named after the whole
// name of the memory ("IMG_1.jpg.xmp", "IMG_1.jpg.supplemental-metadata.json") or after its stem
// ("IMG_1.xmp", "IMG_1.aae").
bool companion_of(std::string_view companion, std::string_view memory) {
    const std::string name = tal::text::lowered(companion);
    const std::string whole = tal::text::lowered(memory);
    const std::string stem = tal::text::lowered(tal::Path{std::string{memory}}.stem());

    for (const std::string_view ending : {std::string_view{".xmp"}, std::string_view{".aae"}, std::string_view{".json"}, std::string_view{".supplemental-metadata.json"}}) {
        if (name == whole + std::string{ending}) return true;

        if (ending != ".supplemental-metadata.json" && ending != ".json" && name == stem + std::string{ending}) return true;
    }

    return false;
}

// The name of the companion `companion` of a memory named `was` once the memory is named `now`: the
// part after the memory's name (or after its stem, case aside) kept: "IMG_1.jpg.xmp" →
// "2024-07-14 18.32.05.jpg.xmp", "IMG_1.xmp" → "2024-07-14 18.32.05.xmp".
std::string companion_named(std::string_view companion, std::string_view was, std::string_view now) {
    const std::string name = tal::text::lowered(companion);
    const tal::Path was_path{std::string{was}};
    const tal::Path now_path{std::string{now}};
    const std::string_view was_stem = was_path.stem();
    const std::string now_stem{now_path.stem()};

    if (name.starts_with(tal::text::lowered(was))) return std::string{now} + std::string{companion.substr(was.size())};

    if (name.starts_with(tal::text::lowered(was_stem))) return now_stem + std::string{companion.substr(was_stem.size())};

    return std::string{companion};
}

// How many minutes east of UTC the clock of the system's own zone stands at `at`: it reads the zone
// of the system, summer time and all.
int system_offset(std::chrono::system_clock::time_point at) {
    const std::time_t moment = std::chrono::system_clock::to_time_t(at);
    std::tm local{};

#ifdef _WIN32
    (void)localtime_s(&local, &moment);
#else
    (void)localtime_r(&moment, &local);
#endif

    const std::chrono::sys_days day{std::chrono::year{local.tm_year + 1900} / (local.tm_mon + 1) / local.tm_mday};
    const auto wall = day + std::chrono::hours{local.tm_hour} + std::chrono::minutes{local.tm_min} + std::chrono::seconds{local.tm_sec};

    return static_cast<int>(std::chrono::duration_cast<std::chrono::minutes>(wall - std::chrono::floor<std::chrono::seconds>(at)).count());
}

// The moment `at` on the clock of the system's own zone then, with its offset: it reads the zone of
// the system.
Moment moment_local(std::chrono::system_clock::time_point at) { return moment_at(at, system_offset(at)); }

// What the memory `told` describes, named `stem` (without its ending), says of when it was taken:
// its metadata (EXIF, XMP or IPTC of a photo); the time a recording was made, in UTC, on the clock of
// the offset it writes beside it, else of the system's zone then (none before 1971, which a camera
// writes when its clock was not set); its name. It reads the zone of the system.
Witnesses witnesses_local(const tal::meta::Description& told, std::string_view stem) {
    Witnesses made;

    if (told.photo && !told.photo->taken.empty()) made.metadata = moment_written(told.photo->taken);

    if (told.container && told.container->made) {
        const Moment at = told.container->offset ? moment_at(*told.container->made, *told.container->offset) : moment_local(*told.container->made);

        if (at.year > 1970) made.recorded = at;
    }

    made.named = moment_named(stem);

    return made;
}

// When a memory was taken by what `said` holds, each trusted before the next: its metadata, its
// sidecar of XMP, the time it was recorded, what Google Takeout wrote, its name, and last the time
// its file was changed; none where none says it.
std::optional<Taken> taken_from(const Witnesses& said) {
    const std::pair<const std::optional<Moment>*, Whence> order[] = {{&said.metadata, Whence::metadata}, {&said.sidecar, Whence::sidecar}, {&said.recorded, Whence::recording},
                                                                     {&said.takeout, Whence::takeout},   {&said.named, Whence::name},       {&said.modified, Whence::file}};

    for (const auto& [at, whence] : order)
        if (*at) return Taken{**at, whence};

    return std::nullopt;
}

// Whether what `said` holds disagrees with `taken`, when it was taken by the most trusted of it: the
// name says a time more than two minutes away (a whole number of hours away is mostly another
// zone; a day alone, another day), or the memory was taken more than a day after its file was last
// changed.
bool dates_differ(const Witnesses& said, const Taken& taken) {
    if (taken.whence != Whence::name && said.named) {
        const Moment& named = *said.named;

        if (!named.timed && (named.year != taken.at.year || named.month != taken.at.month || named.day != taken.at.day)) return true;

        if (named.timed && std::llabs(seconds_between(named, taken.at)) > 120) return true;
    }

    return taken.whence != Whence::file && said.modified && seconds_between(*said.modified, taken.at) > 86'400;
}

// The seconds from `from` to `to` on the wall clock, their offsets aside; a day alone counts from
// its midnight.
std::int64_t seconds_between(const Moment& from, const Moment& to) {
    const auto seconds = [](const Moment& at) {
        const std::chrono::sys_days day{std::chrono::year{at.year} / at.month / at.day};

        return std::chrono::duration_cast<std::chrono::seconds>(day.time_since_epoch()).count() + at.hour * 3600LL + at.minute * 60LL + at.second;
    };

    return seconds(to) - seconds(from);
}

// `at` moved by `seconds` on its wall clock, its offset kept; a day alone becomes timed at its
// midnight first.
Moment moment_shifted(const Moment& at, std::int64_t seconds) {
    const std::chrono::sys_days day{std::chrono::year{at.year} / at.month / at.day};
    const auto moved = std::chrono::sys_seconds{day} + std::chrono::seconds{at.hour * 3600LL + at.minute * 60LL + at.second + seconds};
    Moment made = moment_at(moved, 0);

    made.offset = at.offset;

    return made;
}

// The moment typed by hand: "2024-07-14 08.15.00" as twa names memories, or with ":" in the time,
// "2024-07-14 08.15" without the seconds, or a day alone; none for other text.
std::optional<Moment> moment_typed(std::string_view text) {
    std::string made{text};

    while (!made.empty() && made.back() == ' ') made.pop_back();

    while (!made.empty() && made.front() == ' ') made.erase(made.begin());

    if (made.size() == 16) made += ":00";

    for (std::size_t at = 11; at < made.size(); ++at)
        if (made[at] == '.') made[at] = ':';

    if (made.size() > 10 && made[10] == ' ') made[10] = 'T';

    if (made.size() != 10 && made.size() != 19) return std::nullopt;

    return moment_written(made);
}

// Where the memory lying at `now` under the root of a library (parted by "/") goes when it was taken
// at `at`: into the folder of `layout` (in place, its own folder), named by that moment when
// `dated_names`, else by its own name. The event `event`, when given, names the folder by days or
// by events ("2024/2024-07-14 Hel", "2024/Hel"; empty, the day alone). Else a folder of its day
// keeps the event its name says after the day; by events, a folder of its year keeps the memory in
// it.
std::string memory_placed(std::string_view now, const Moment& at, MemoryLayout layout, bool dated_names, const std::optional<std::string>& event) {
    const std::size_t slash = now.rfind('/');
    const std::string folder{slash == std::string_view::npos ? std::string_view{} : now.substr(0, slash)};
    const std::string_view file = slash == std::string_view::npos ? now : now.substr(slash + 1);
    const tal::Path path{std::string{file}};
    const std::string name = dated_names ? memory_named(path.stem(), path.extension(), at) : std::string{file};
    const std::size_t up = folder.rfind('/');
    const std::string own = up == std::string::npos ? folder : folder.substr(up + 1);
    const std::string above = up == std::string::npos ? std::string{} : folder.substr(0, up);
    std::string placed;

    if (layout == MemoryLayout::kept) {
        placed = folder;
    } else if (event && (layout == MemoryLayout::days || layout == MemoryLayout::events)) {
        placed = memory_folder(at, layout, *event);
    } else if (layout == MemoryLayout::days && own.starts_with(day_text(at)) && (own.size() == 10 || own[10] == ' ')) {
        placed = memory_folder(at, layout, own.size() > 10 ? std::string_view{own}.substr(11) : std::string_view{});
    } else if (layout == MemoryLayout::events && above == padded(at.year, 4) && !own.empty()) {
        placed = folder;
    } else {
        placed = memory_folder(at, layout, {});
    }

    return placed.empty() ? name : placed + "/" + name;
}

}
