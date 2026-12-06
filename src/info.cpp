#include "info.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <tuple>
#include <utility>

#include "tal/clock.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "evidence.hpp"
#include "folder.hpp"
#include "said.hpp"
#include "shelving.hpp"

// What the card of properties says of entries and items in words of their own: the kind of an
// entry, its rights, the moments it names, a photo's orientation and rating, the medium of what a
// file holds; the description (NFO) of an item of a library field by field, its numbers at the
// sources and its state as the recognition of a folder has it, and the item read with its poster.
namespace twa {

namespace {

// The digits of `text` from `at` as a number, `at` moved past them; none without a digit there.
std::optional<int> number_at(std::string_view text, std::size_t& at) {
    int made = 0;
    const auto [end, fault] = std::from_chars(text.data() + at, text.data() + text.size(), made);

    if (fault != std::errc{} || end == text.data() + at) return std::nullopt;

    at = static_cast<std::size_t>(end - text.data());

    return made;
}

// The most a poster's picture shown in the card weighs: a poster larger is not read.
constexpr std::size_t poster_bytes = std::size_t{8} << 20;

// Whether the field `one` holds many values parted by commas (the directors, the genres).
bool many_valued(Field one) { return one == Field::nfo_director || one == Field::nfo_genre; }

}

// What kind of entry `one` is, as the card says it.
std::string kind_of(const tal::fs::Entry& one) {
    switch (one.type) {
        case tal::fs::Type::folder: return said::info::folder();
        case tal::fs::Type::file: return said::info::file();
        case tal::fs::Type::link: return said::info::link();
        case tal::fs::Type::device: return said::info::device();
        case tal::fs::Type::other: break;
    }

    return said::info::other();
}

// A size of a page in points as its name (A4, A5, A3, Letter, Legal) when it is one, standing or
// lying, else in millimetres.
std::string paged(const tal::meta::Sheet& one) {
    const double wide = one.width * 25.4 / 72;
    const double high = one.height * 25.4 / 72;
    constexpr std::array<std::tuple<std::string_view, double, double>, 5> known{{{"A4", 210, 297}, {"A5", 148, 210}, {"A3", 297, 420}, {"Letter", 216, 279}, {"Legal", 216, 356}}};
    const auto near = [](double one_side, double other) { return std::abs(one_side - other) < 2.5; };

    for (const auto& [name, short_side, long_side] : known)
        if ((near(wide, short_side) && near(high, long_side)) || (near(wide, long_side) && near(high, short_side))) return std::string{name};

    return said::info::millimetres(tal::text::number(std::round(wide), 0), tal::text::number(std::round(high), 0));
}

// The orientation `one` of EXIF as words: as it stands, turned right, upside down, turned left,
// and each of them mirrored.
std::string turned_text(std::uint8_t one) {
    switch (one) {
        case 2: return said::info::orientations::mirrored();
        case 3: return said::info::orientations::upside();
        case 4: return said::info::orientations::mirrored_upside();
        case 5: return said::info::orientations::mirrored_left();
        case 6: return said::info::orientations::right();
        case 7: return said::info::orientations::mirrored_right();
        case 8: return said::info::orientations::left();
        default: return said::info::orientations::normal();
    }
}

// The value of a photo's rating as stars, ★★★★☆, or that it was rejected.
std::string starred(std::optional<std::int64_t> rating) {
    if (!rating) return "☆☆☆☆☆";

    if (*rating < 0) return said::info::rejected();

    std::string made;

    for (std::int64_t one = 1; one <= 5; ++one) made += one <= *rating ? "★" : "☆";

    return made;
}

// The kind of media a description tells: a photo, a film (a stream of pictures), a sound (by its
// length, its rate, its type or the tags of a sound it holds), a PDF, or none of them.
Medium medium_of(const tal::meta::Description& one) {
    if (one.photo) return Medium::photo;

    if (one.document) return Medium::pdf;

    if (std::any_of(one.streams.begin(), one.streams.end(), [](const tal::meta::Stream& stream) { return stream.kind == tal::meta::Stream::Kind::video; })) return Medium::video;

    const bool tagged = std::any_of(one.fields.begin(), one.fields.end(), [](const tal::meta::Field& field) {
        return field.scheme == tal::meta::Scheme::id3v2 || field.scheme == tal::meta::Scheme::id3v1 || field.scheme == tal::meta::Scheme::vorbis || field.scheme == tal::meta::Scheme::ape;
    });

    if (one.properties.duration || one.properties.rate || one.type.starts_with("audio/") || tagged) return Medium::sound;

    return Medium::none;
}

// The moment a photo was taken (ISO 8601, "2024-07-08T09:10:11" with an offset or without) as
// the language writes a moment, read as the time of the place where it was taken; none for text
// of another form.
std::optional<std::string> taken_stamp(std::string_view taken) {
    if (taken.size() < 19) return std::nullopt;

    std::string plain{taken.substr(0, 19)};

    plain[10] = ' ';

    const std::optional<std::chrono::system_clock::time_point> when = stamped(plain);

    if (!when) return std::nullopt;

    return tal::text::date(*when, tal::text::Style::stamp);
}

// The moment `text` says in local time: a day as 2026-11-18, 18.11.2026 or 11/18/2026 (the way
// of the separator tells which), then if it likes the time as 14:52 or 14:52:07, with AM or PM
// after the American day (a space of no break before them, as the language writes it, a space as
// any); none for text that is not such a moment or names no real one (31.02).
std::optional<std::chrono::system_clock::time_point> stamped(std::string_view text) {
    std::string spaced{text};

    for (const std::string_view wide : {std::string_view{"\u202f"}, std::string_view{"\u00a0"}})
        for (std::size_t found = spaced.find(wide); found != std::string::npos; found = spaced.find(wide, found)) spaced.replace(found, wide.size(), " ");

    const std::string_view trimmed = tal::text::trimmed(spaced);
    std::size_t at = 0;
    const std::optional<int> first = number_at(trimmed, at);

    if (!first || at >= trimmed.size()) return std::nullopt;

    const char separator = trimmed[at];

    if (separator != '-' && separator != '.' && separator != '/') return std::nullopt;

    ++at;

    const std::optional<int> second = number_at(trimmed, at);

    if (!second || at >= trimmed.size() || trimmed[at] != separator) return std::nullopt;

    ++at;

    const std::optional<int> third = number_at(trimmed, at);

    if (!third) return std::nullopt;

    std::tm made{};

    made.tm_year = (separator == '-' ? *first : *third) - 1900;
    made.tm_mon = (separator == '-' ? *second : separator == '.' ? *second : *first) - 1;
    made.tm_mday = separator == '-' ? *third : separator == '.' ? *first : *second;
    made.tm_isdst = -1;

    if (at < trimmed.size() && (trimmed[at] == ' ' || trimmed[at] == 'T')) {
        ++at;

        const std::optional<int> hours = number_at(trimmed, at);

        if (!hours || at >= trimmed.size() || trimmed[at] != ':') return std::nullopt;

        ++at;

        const std::optional<int> minutes = number_at(trimmed, at);

        if (!minutes) return std::nullopt;

        made.tm_hour = *hours;
        made.tm_min = *minutes;

        if (at < trimmed.size() && trimmed[at] == ':') {
            ++at;

            const std::optional<int> seconds = number_at(trimmed, at);

            if (!seconds) return std::nullopt;

            made.tm_sec = *seconds;
        }

        const std::string rest = tal::text::lowered(tal::text::trimmed(trimmed.substr(at)));

        if (separator == '/' && (rest == "am" || rest == "pm")) {
            if (made.tm_hour < 1 || made.tm_hour > 12) return std::nullopt;

            made.tm_hour = made.tm_hour % 12 + (rest == "pm" ? 12 : 0);
            at = trimmed.size();
        }
    }

    if (at != trimmed.size()) return std::nullopt;

    const std::tm wanted = made;
    const std::time_t moment = std::mktime(&made);

    if (moment == static_cast<std::time_t>(-1) || made.tm_year != wanted.tm_year || made.tm_mon != wanted.tm_mon || made.tm_mday != wanted.tm_mday ||
        made.tm_hour != wanted.tm_hour || made.tm_min != wanted.tm_min || made.tm_sec != wanted.tm_sec)
        return std::nullopt;

    // A moment the clock cannot hold (with nanoseconds, after the year 2262) is none.
    if (moment > std::chrono::system_clock::to_time_t(std::chrono::system_clock::time_point::max()) ||
        moment < std::chrono::system_clock::to_time_t(std::chrono::system_clock::time_point::min()))
        return std::nullopt;

    return std::chrono::system_clock::from_time_t(moment);
}

// The rights `rights` as rwxr-xr-x.
std::string rights_text(std::uint16_t rights) {
    std::string made;

    for (int bit = 8; bit >= 0; --bit) made += (static_cast<unsigned>(rights) >> bit & 1U) != 0 ? "rwx"[(8 - bit) % 3] : '-';

    return made;
}

// The label of the field `one` of a description.
std::string field_said(Field one) {
    switch (one) {
        case Field::nfo_title: return said::item::title();
        case Field::nfo_original: return said::item::original();
        case Field::nfo_year: return said::item::year();
        case Field::nfo_director: return said::item::director();
        case Field::nfo_genre: return said::item::genre();
        case Field::nfo_runtime: return said::item::runtime();
        default: return said::item::plot();
    }
}

// The element of a description of Kodi that the field `one` changes.
std::string_view nfo_tag(Field one) {
    switch (one) {
        case Field::nfo_title: return "title";
        case Field::nfo_original: return "originaltitle";
        case Field::nfo_year: return "year";
        case Field::nfo_director: return "director";
        case Field::nfo_genre: return "genre";
        case Field::nfo_runtime: return "runtime";
        case Field::nfo_plot: return "plot";
    }

    return "plot";
}

// What the details `from` of a source say for the field `one` of a description; empty for what
// they do not say.
std::string detail_of(const Details& from, Field one) {
    switch (one) {
        case Field::nfo_title: return from.film.title;
        case Field::nfo_original: return from.film.original;
        case Field::nfo_year: return from.film.years.empty() ? std::string{} : std::to_string(from.film.years.front());
        case Field::nfo_director: return joined(from.directors);
        case Field::nfo_genre: return joined(from.genres);
        case Field::nfo_runtime: return from.film.runtime ? std::to_string(from.film.runtime->count()) : std::string{};
        case Field::nfo_plot: return from.plot;
        default: return {};
    }
}

// The fields a description of `kind` shows, in order.
std::vector<Field> nfo_fields(NfoKind kind) {
    switch (kind) {
        case NfoKind::movie: return {Field::nfo_title, Field::nfo_original, Field::nfo_year, Field::nfo_director, Field::nfo_genre, Field::nfo_runtime, Field::nfo_plot};
        case NfoKind::tvshow: return {Field::nfo_title, Field::nfo_original, Field::nfo_year, Field::nfo_genre, Field::nfo_plot};
        case NfoKind::episode: return {Field::nfo_title, Field::nfo_plot};
        case NfoKind::album:
        case NfoKind::artist: return {};
    }

    return {};
}

// What the description `nfo` holds in the field `one`: the values of a field of many joined by
// ", "; empty for none.
std::string nfo_value(const Nfo& nfo, Field one) {
    const std::string_view tag = nfo_tag(one);

    return many_valued(one) ? joined(nfo.values(tag)) : nfo.value(tag);
}

// The numbers of `item` at the sources: those of its description, then the one of the film the
// recognition `known` (of the folder the item lies in) was certain of; each once.
std::vector<Identity> item_identities(const Item& item, const Recognition* known) {
    std::vector<Identity> made = item.known;
    const Recognized* one = known != nullptr && known->folder().same(item.where.parent()) ? known->of(item.where.name()) : nullptr;
    const Candidate* best = one != nullptr && one->consulted && one->consulted->judged.verdict == Verdict::certain ? one->consulted->best() : nullptr;

    if (best != nullptr && std::none_of(made.begin(), made.end(), [best](const Identity& held) { return held.kind == best->source; })) made.push_back(Identity{best->source, best->id});

    return made;
}

// The item of `entry` (`item_of`), with the picture of its poster when it has one that weighs no
// more than `poster_bytes`; a poster that cannot be read is none.
tal::Task<Itemized> item_read(tal::Port<tal::fs::Files> files, tal::fs::Entry entry) {
    Itemized made;
    tal::Task<std::optional<Item>> finding = item_of(files, std::move(entry), this_year(tal::Port<tal::Clock>{}));

    made.item = co_await std::move(finding);

    if (!made.item || !made.item->poster_there) co_return made;

    try {
        tal::Task<tal::Bytes> drawing = files->read(made.item->poster);

        made.poster = co_await std::move(drawing);
    } catch (const tal::Trouble&) {
    }

    if (made.poster.size() > poster_bytes) made.poster.clear();

    co_return made;
}

// Whether `item` stands where its library wants it, as the recognition `known` (of the folder
// card it was seen in) has it.
bool item_placed(const Item& item, const Recognition* known) {
    const Recognized* one = known != nullptr && known->folder().same(item.where.parent()) ? known->of(item.where.name()) : nullptr;

    return one != nullptr && one->standing == Standing::placed;
}

// The state of `item` as the recognition `known` (of the folder card it was seen in) has it: its
// sign and what it means, with its name as the layout gives it; its own name without one.
std::string item_standing(const Item& item, const Recognition* known) {
    const Recognized* one = known != nullptr && known->folder().same(item.where.parent()) ? known->of(item.where.name()) : nullptr;
    const std::string own{item.where.name()};

    if (one == nullptr || one->standing == Standing::waiting) return own;

    const std::string titled = one->name.title.empty() ? own : one->name.title + (one->name.year ? " (" + std::to_string(*one->name.year) + ")" : std::string{});

    switch (one->standing) {
        case Standing::placed: return titled + " · " + said::item::placed();
        case Standing::moving: return titled + " · " + said::item::moving();
        case Standing::deciding: return titled + " · " + said::item::deciding();
        default: return own + " · " + said::item::unknown();
    }
}

}
