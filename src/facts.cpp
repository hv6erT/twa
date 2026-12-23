#include "facts.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/meta.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "incoming.hpp"
#include "item.hpp"
#include "library.hpp"
#include "memories.hpp"
#include "music.hpp"
#include "said.hpp"
#include "soundtags.hpp"

namespace twa {

namespace {

// The words a fact goes by whatever the language of the program, without marks and in small
// letters.
struct Worded {
    Fact fact;
    std::string_view polish;
    std::string_view english;
};

constexpr std::array<Worded, 14> worded{{
    {Fact::title, "tytul", "title"},
    {Fact::artist, "wykonawca", "artist"},
    {Fact::album, "album", "album"},
    {Fact::album_artist, "wykonawca albumu", "album artist"},
    {Fact::genre, "gatunek", "genre"},
    {Fact::year, "rok", "year"},
    {Fact::track, "numer", "track"},
    {Fact::disc, "plyta", "disc"},
    {Fact::taken, "wykonano", "taken"},
    {Fact::camera, "aparat", "camera"},
    {Fact::season, "sezon", "season"},
    {Fact::episode, "odcinek", "episode"},
    {Fact::episode_title, "tytul odcinka", "episode title"},
    {Fact::resolution, "rozdzielczosc", "resolution"},
}};

// `text` as words are compared: without marks, in small letters.
std::string plain(std::string_view text) { return tal::text::folded(tal::text::unmarked(text)); }

// Whether `one` is a folder or a link to one.
bool foldered(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// Puts `value` in `facts` as `one`, unless it is empty or something stands there.
void put(Facts& facts, Fact one, const std::string& value) {
    if (!value.empty()) (void)facts.values.try_emplace(one, value);
}

// Puts the number `value`, when there is one.
void put(Facts& facts, Fact one, const std::optional<int>& value) {
    if (value) put(facts, one, std::to_string(*value));
}

// The path of the subtitles `where` without the word of their language ("Heat.pl.srt" as
// "Heat.srt"), so that they are known by the name of their film.
tal::Path without_language(const tal::Path& where) {
    const tal::Path stem{std::string{where.stem()}};
    const std::string_view word = stem.extension();
    const bool language = (word.size() == 2 || word.size() == 3) && std::all_of(word.begin(), word.end(), [](char one) { return std::isalpha(static_cast<unsigned char>(one)) != 0; });

    return language ? where.parent() / (std::string{stem.stem()} + "." + std::string{where.extension()}) : where;
}

// The description at `where`; none when it is not there, cannot be read or is no such description.
tal::Task<std::optional<Nfo>> description_at(tal::Port<tal::fs::Files> files, tal::Path where) {
    std::optional<tal::Bytes> bytes;

    try {
        tal::Task<std::optional<tal::Bytes>> reading = files->read(where);

        bytes = co_await std::move(reading);
    } catch (const tal::Trouble&) {
    }

    co_return bytes ? Nfo::read(tal::text::of(*bytes)) : std::nullopt;
}

// The description of the series whose episode lies in `folder`: "tvshow.nfo" there, or in the
// folder above a folder of a season; each looked for once (`series`).
tal::Task<std::optional<Nfo>> series_at(tal::Port<tal::fs::Files> files, tal::Path folder, std::shared_ptr<SeriesRead> series) {
    const std::vector<tal::Path> places{folder / "tvshow.nfo", folder.parent() / "tvshow.nfo"};

    for (const tal::Path& place : places) {
        const std::string key = place.text();

        if (!series->described.contains(key)) {
            tal::Task<std::optional<Nfo>> reading = description_at(files, place);
            std::optional<Nfo> found = co_await std::move(reading);

            series->described.insert_or_assign(key, std::move(found));
        }

        if (const std::optional<Nfo>& found = series->described.at(key); found && found->kind() == NfoKind::tvshow) co_return found;
    }

    co_return std::nullopt;
}

// What the name of a film, an episode or a folder of one says (`named`).
void put_named(Facts& facts, const Named& name) {
    put(facts, Fact::title, name.title);
    put(facts, Fact::year, name.year);
    put(facts, Fact::season, name.season);

    if (name.episode && name.last_episode) {
        const auto two = [](int number) { return number < 10 ? "0" + std::to_string(number) : std::to_string(number); };

        put(facts, Fact::episode, two(*name.episode) + "-" + two(*name.last_episode));
    } else {
        put(facts, Fact::episode, name.episode);
    }

    put(facts, Fact::episode_title, name.episode_title);
}

// The first four digits of `text`, a date, when it begins with them.
std::string year_in(const std::string& text) {
    return text.size() >= 4 && std::all_of(text.begin(), text.begin() + 4, [](char one) { return std::isdigit(static_cast<unsigned char>(one)) != 0; }) ? text.substr(0, 4) : std::string{};
}

}

// The fact the word `word` of a mask names: in Polish or in English, or in the language of the
// program, with marks or without; none for another word.
std::optional<Fact> fact_named(std::string_view word) {
    const std::string wanted = plain(word);

    for (const Worded& one : worded)
        if (wanted == one.polish || wanted == one.english || wanted == plain(fact_said(one.fact))) return one.fact;

    return std::nullopt;
}

// The word of `one` in the language of the program, as a mask has it.
std::string fact_said(Fact one) {
    switch (one) {
        case Fact::title: return said::renaming::facts::title();
        case Fact::artist: return said::renaming::facts::artist();
        case Fact::album: return said::renaming::facts::album();
        case Fact::album_artist: return said::renaming::facts::album_artist();
        case Fact::genre: return said::renaming::facts::genre();
        case Fact::year: return said::renaming::facts::year();
        case Fact::track: return said::renaming::facts::track();
        case Fact::disc: return said::renaming::facts::disc();
        case Fact::taken: return said::renaming::facts::taken();
        case Fact::camera: return said::renaming::facts::camera();
        case Fact::season: return said::renaming::facts::season();
        case Fact::episode: return said::renaming::facts::episode();
        case Fact::episode_title: return said::renaming::facts::episode_title();
        case Fact::resolution: return said::renaming::facts::resolution();
    }

    return {};
}

// What is known of `entry` through `files` for its name: of a sound, its tags (`track_of`); of a
// photo, when it was taken (ISO 8601) and with what; of a film, an episode or their subtitles, the
// description beside it (the one of its name, else of a film "movie.nfo"; of an episode, that of
// its series too, `series`), and what that does not say, its name (`named`, the year `now`), and
// with `pictures` the resolution of its picture; of a folder, what its name says; of anything else
// nothing. A film's own title inside the file is not asked, being mostly the name of a release. A
// file that cannot be read has its trouble.
tal::Task<Facts> facts_of(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, bool pictures, int now, std::shared_ptr<SeriesRead> series) {
    Facts made;
    const tal::Path where = entry.where;

    if (foldered(entry)) {
        put_named(made, named(where.parent() / (std::string{where.name()} + ".mkv"), now));
        made.values.erase(Fact::episode);

        co_return made;
    }

    const bool subtitles = belonging_of(where.name()) == Belonging::subtitles;
    const bool film = video(where.name());

    if (sound(where.name()) || photo(where.name()) || (film && pictures)) {
        try {
            tal::Task<tal::meta::Description> describing = tal::meta::described(where, files);
            const tal::meta::Description told = co_await std::move(describing);

            if (sound(where.name())) {
                const Track track = track_of(where, told, now);

                put(made, Fact::title, track.title);
                put(made, Fact::artist, track.artist);
                put(made, Fact::album, track.album);
                put(made, Fact::album_artist, track.album_artist);
                put(made, Fact::genre, tag_text(told, "genre"));
                put(made, Fact::year, track.year);
                put(made, Fact::track, track.number);
                put(made, Fact::disc, track.disc);
            } else if (film) {
                Release picture;

                for (const tal::meta::Stream& one : told.streams)
                    if (one.kind == tal::meta::Stream::Kind::video && picture.wide == 0) {
                        picture.wide = one.width.value_or(0);
                        picture.high = one.height.value_or(0);
                    }

                put(made, Fact::resolution, resolution_said(picture));
            } else if (told.photo) {
                put(made, Fact::taken, told.photo->taken);
                put(made, Fact::camera, std::string{tal::text::trimmed(told.photo->model)});
            }
        } catch (const tal::Trouble& why) {
            made.trouble = why.what();
        }
    }

    if (!film && !subtitles) co_return made;

    const tal::Path known = subtitles ? without_language(where) : where;
    const Named name = named(known, now);
    tal::Task<std::optional<Nfo>> reading = description_at(files, known.parent() / (std::string{known.stem()} + ".nfo"));
    std::optional<Nfo> described = co_await std::move(reading);

    if (!described && !name.serial()) {
        tal::Task<std::optional<Nfo>> common = description_at(files, known.parent() / "movie.nfo");

        described = co_await std::move(common);
    }

    if (name.serial() || (described && described->kind() == NfoKind::episode)) {
        tal::Task<std::optional<Nfo>> asking = series_at(files, known.parent(), std::move(series));
        const std::optional<Nfo> whole = co_await std::move(asking);

        if (described && described->kind() == NfoKind::episode) {
            put(made, Fact::title, described->value("showtitle"));
            put(made, Fact::season, described->value("season"));

            // A file of two episodes is known by its name alone.
            if (!name.last_episode) put(made, Fact::episode, described->value("episode"));

            put(made, Fact::episode_title, described->value("title"));
        }

        if (whole) {
            put(made, Fact::title, whole->value("title"));
            put(made, Fact::year, whole->value("year"));
            put(made, Fact::year, year_in(whole->value("premiered")));
        }
    } else if (described && described->kind() == NfoKind::movie) {
        put(made, Fact::title, described->value("title"));
        put(made, Fact::year, described->value("year"));
        put(made, Fact::year, year_in(described->value("premiered")));
    }

    put_named(made, name);

    co_return made;
}

}
