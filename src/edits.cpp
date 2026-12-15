#include "edits.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <ctime>
#include <map>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "album.hpp"
#include "evidence.hpp"
#include "forms.hpp"
#include "info.hpp"
#include "languagenames.hpp"
#include "library.hpp"
#include "mediasaid.hpp"
#include "music.hpp"
#include "nfo.hpp"
#include "photos.hpp"
#include "said.hpp"
#include "soundtags.hpp"

// The changes of the card of properties waiting to be saved: whether a text may be the value of a
// row, how the row says a value, and the plan of saving them: the steps an operation of the queue
// takes, the content of the files first (the headers of Matroska, the tags of a sound, the fields
// of a photo, the description of an item), then their days, rights and attributes, last their
// names, so that the steps before find the files where they were. Each step keeps what it changes
// as it was, so that the journal takes the whole back.
namespace twa {

namespace {

// The number `text` holds whole, or none.
std::optional<int> whole(std::string_view text) {
    int made = 0;
    const auto [end, fault] = std::from_chars(text.data(), text.data() + text.size(), made);

    return fault == std::errc{} && end == text.data() + text.size() && !text.empty() ? std::optional<int>{made} : std::nullopt;
}

// A number and its count as a track or a disc is given, "1/21" or "1"; none for another text.
std::optional<std::pair<int, std::optional<int>>> numbered(std::string_view text) {
    const std::size_t slash = text.find('/');
    const std::optional<int> one = whole(text.substr(0, slash));

    if (!one || *one < 1) return std::nullopt;

    if (slash == std::string_view::npos) return std::pair<int, std::optional<int>>{*one, std::nullopt};

    const std::optional<int> of = whole(text.substr(slash + 1));

    if (!of || *of < *one) return std::nullopt;

    return std::pair<int, std::optional<int>>{*one, of};
}

// Whether `text` is a date of a tag: a year, a year and a month, or a day (2026, 2026-11,
// 2026-11-30), the year plausible by `now`.
bool tag_dated(std::string_view text, int now) {
    if (text.size() != 4 && text.size() != 7 && text.size() != 10) return false;

    for (std::size_t at = 0; at < text.size(); ++at) {
        const bool dash = at == 4 || at == 7;

        if (dash != (text[at] == '-')) return false;

        if (!dash && (text[at] < '0' || text[at] > '9')) return false;
    }

    return plausible_year(*whole(text.substr(0, 4)), now);
}

// The words of `text` between commas, without the spaces around them, none empty.
std::vector<std::string> worded(std::string_view text) {
    std::vector<std::string> made;
    std::size_t from = 0;

    while (from <= text.size()) {
        const std::size_t comma = std::min(text.find(',', from), text.size());
        const std::string word{tal::text::trimmed(text.substr(from, comma - from))};

        if (!word.empty()) made.push_back(word);

        from = comma + 1;
    }

    return made;
}

// The moment `text` says, as EXIF writes it in the time of the place: "2026-11-30T18:42:07"; empty
// for text that is no moment.
std::string exif_moment(std::string_view text) {
    const std::optional<std::chrono::system_clock::time_point> when = stamped(text);

    if (!when) return {};

    const std::time_t moment = std::chrono::system_clock::to_time_t(*when);
    std::tm local{};
    char iso[32] = {};

#ifdef _WIN32
    (void)localtime_s(&local, &moment);
#else
    (void)localtime_r(&moment, &local);
#endif
    (void)std::strftime(iso, sizeof iso, "%Y-%m-%dT%H:%M:%S", &local);

    return iso;
}

// Whether `key` is of a field of the headers of a Matroska file.
bool matroska_key(std::string_view key) {
    return key == "general.title" || key.starts_with("chapter") || key.starts_with("video") || key.starts_with("audio") || key.starts_with("subtitles");
}

// The kind and the number of the track of a key such as "audio2.language", with the field after
// the dot; none for a key of no track.
struct TrackKey {
    tal::meta::Stream::Kind kind = tal::meta::Stream::Kind::video;
    std::size_t number = 0;
    std::string field;
};

// The track a key names (`TrackKey`), or none.
std::optional<TrackKey> track_key(std::string_view key) {
    const std::size_t dot = key.find('.');

    if (dot == std::string_view::npos) return std::nullopt;

    const std::string_view head = key.substr(0, dot);

    for (const auto& [word, kind] : {std::pair{std::string_view{"video"}, tal::meta::Stream::Kind::video}, std::pair{std::string_view{"audio"}, tal::meta::Stream::Kind::audio},
                                     std::pair{std::string_view{"subtitles"}, tal::meta::Stream::Kind::subtitle}})
        if (head.starts_with(word))
            if (const std::optional<int> number = whole(head.substr(word.size())); number && *number > 0) return TrackKey{kind, static_cast<std::size_t>(*number), std::string{key.substr(dot + 1)}};

    return std::nullopt;
}

// The `number`th stream of `kind` of `one`, or none.
const tal::meta::Stream* stream_of(const tal::meta::Description& one, tal::meta::Stream::Kind kind, std::size_t number) {
    std::size_t seen = 0;

    for (const tal::meta::Stream& stream : one.streams)
        if (stream.kind == kind && ++seen == number) return &stream;

    return nullptr;
}

// Whether the language of a stream is a tag of BCP 47 rather than a code of ISO 639-2.
bool bcp47(const std::string& language) { return !language.empty() && (language.size() != 3 || language.find('-') != std::string::npos); }

// The revision of the track numbered `number` among `tracks`, made when there is none.
tal::meta::TrackRevision& revision_of(std::vector<tal::meta::TrackRevision>& tracks, std::uint32_t number) {
    for (tal::meta::TrackRevision& one : tracks)
        if (one.number == number) return one;

    tracks.push_back(tal::meta::TrackRevision{number, {}, {}, {}, {}, {}, {}, {}});

    return tracks.back();
}

// Puts into the revisions `after` and `before` the change of the field `field` of `stream` to
// `raw`: its name, its language (the tag of BCP 47 with it when the file had one), a flag.
void revise_track(tal::meta::Revision& after, tal::meta::Revision& before, const tal::meta::Stream& stream, const std::string& field, const std::string& raw) {
    const std::uint32_t number = *stream.number;
    tal::meta::TrackRevision& to = revision_of(after.tracks, number);
    tal::meta::TrackRevision& was = revision_of(before.tracks, number);
    const bool on = raw == "1";

    if (field == "name") {
        to.name = raw;
        was.name = stream.name;
    } else if (field == "language") {
        const LanguageName* chosen = language_known(raw);

        to.language = chosen != nullptr ? chosen->code : raw;

        if (bcp47(stream.language)) to.language_bcp47 = chosen != nullptr ? language_tag(*chosen) : raw;

        if (bcp47(stream.language)) {
            const LanguageName* held = language_known(stream.language);

            was.language = held != nullptr ? held->code : std::string{"und"};
            was.language_bcp47 = stream.language;
        } else {
            was.language = stream.language.empty() ? std::string{"und"} : stream.language;
        }
    } else if (field == "default") {
        to.by_default = on;
        was.by_default = stream.by_default.value_or(false);
    } else if (field == "forced") {
        to.forced = on;
        was.forced = stream.forced.value_or(false);
    } else if (field == "hearing") {
        to.hearing_impaired = on;
        was.hearing_impaired = stream.hearing_impaired.value_or(false);
    } else if (field == "commentary") {
        to.commentary = on;
        was.commentary = stream.commentary.value_or(false);
    }
}

// The tag of a description of Kodi that the key `key` ("nfo.title") changes, with its field; none
// for another key.
std::optional<Field> nfo_field(std::string_view key) {
    for (const Field one : {Field::nfo_title, Field::nfo_original, Field::nfo_year, Field::nfo_director, Field::nfo_genre, Field::nfo_runtime, Field::nfo_plot})
        if (key == "nfo." + std::string{nfo_tag(one)}) return one;

    return std::nullopt;
}

// Whether `change` is of the entry at `where`.
bool touches(const Change& change, const tal::Path& where) {
    return std::any_of(change.paths.begin(), change.paths.end(), [&where](const tal::Path& one) { return one.same(where); });
}

// The bytes of `where` as text; none when it is not there.
tal::Task<std::optional<std::string>> read_text(tal::Port<tal::fs::Files> files, tal::Path where) {
    const std::optional<tal::Bytes> bytes = co_await files->read(where);

    if (!bytes) co_return std::nullopt;

    co_return std::optional<std::string>{tal::text::of(*bytes)};
}

// The steps of a plan in the making, each with the changes it carries.
struct Steps {
    Plan plan;

    // Adds `trace`, made of the changes `by`.
    void add(Operation::Trace trace, std::vector<std::size_t> by) {
        plan.steps.push_back(std::move(trace));
        plan.by.push_back(std::move(by));
    }
};

}

// Why `text` cannot be the value of `row`, or none when it can: a name or a title of an episode
// that cannot be a name, a moment that is not one, rights that are not three octal digits, a rating
// out of 0 to 5, a track or a disc that is not "1" or "1/21", a date of a tag that is no year or
// day, an ISRC out of its form, a gain or a peak of ReplayGain that is no number, a year or a
// length of a description out of its form, a choice that is not on the list, a flag other than on
// or off. `now` is this year.
std::optional<std::string> refusal(const SheetRow& row, const std::string& text, int now) {
    const std::string_view key = row.key;

    if (key == "file.name" || key.starts_with("episode.")) return flaw(text);

    if (row.kind == RowKind::date) return stamped(text) ? std::nullopt : std::optional<std::string>{said::forms::date_wrong()};

    if (key == "file.rights") {
        const bool octal = text.size() == 3 && std::all_of(text.begin(), text.end(), [](char one) { return one >= '0' && one <= '7'; });

        return octal ? std::nullopt : std::optional<std::string>{said::sheet::wrong::rights()};
    }

    if (key == "photo.rating") return text.empty() || (text.size() == 1 && text[0] >= '0' && text[0] <= '5') ? std::nullopt : std::optional<std::string>{said::info::rating_wrong()};

    if (key == "tags.track" || key == "tags.disc") return text.empty() || numbered(text) ? std::nullopt : std::optional<std::string>{said::sheet::wrong::track()};

    if (key == "tags.date") return text.empty() || tag_dated(text, now) ? std::nullopt : std::optional<std::string>{said::sheet::wrong::date()};

    if (key == "tags.isrc") return text.empty() || isrc_valid(text) ? std::nullopt : std::optional<std::string>{said::sheet::wrong::isrc()};

    if (key == "tags.track_gain" || key == "tags.album_gain") return text.empty() || gain_of(text) ? std::nullopt : std::optional<std::string>{said::sheet::wrong::gain()};

    if (key == "tags.track_peak" || key == "tags.album_peak") return text.empty() || peak_of(text) ? std::nullopt : std::optional<std::string>{said::sheet::wrong::peak()};

    if (key == "nfo.year") {
        const std::optional<int> year = whole(text);

        return text.empty() || (text.size() == 4 && year && plausible_year(*year, now)) ? std::nullopt : std::optional<std::string>{said::item::year_wrong()};
    }

    if (key == "nfo.runtime") return text.empty() || (text.size() <= 4 && whole(text)) ? std::nullopt : std::optional<std::string>{said::item::runtime_wrong()};

    if (row.kind == RowKind::flag) return text == "0" || text == "1" ? std::nullopt : std::optional<std::string>{said::sheet::wrong::choice()};

    if (row.kind == RowKind::choice) {
        const bool listed = std::any_of(row.choices.begin(), row.choices.end(), [&text](const SheetChoice& one) { return one.raw == text; });

        return listed ? std::nullopt : std::optional<std::string>{said::sheet::wrong::choice()};
    }

    return std::nullopt;
}

// The value `raw` as `row` says it: a flag as yes or no, a choice by its words (a language by its
// name with its code), the rights with their letters, a rating as stars; any other as it is.
std::string shown_value(const SheetRow& row, const std::string& raw) {
    if (row.kind == RowKind::flag) return raw == "1" ? said::info::yes() : said::info::no();

    if (row.kind == RowKind::choice) {
        for (const SheetChoice& one : row.choices)
            if (one.raw == raw) return one.said;

        return raw;
    }

    if (row.key == "file.rights") {
        unsigned rights = 0;

        (void)std::from_chars(raw.data(), raw.data() + raw.size(), rights, 8);

        return said::info::rights_value(rights_text(static_cast<std::uint16_t>(rights)), raw);
    }

    if (row.key == "photo.rating") return starred(raw.empty() ? std::nullopt : std::optional<std::int64_t>{raw[0] - '0'});

    return raw;
}

namespace {

// What the changes of one entry make of its content, before and after, each with the indexes of
// the changes it carries: a revision of its Matroska headers, an edit of its tags (with fields of
// their own schemes), the fields of its photo.
struct Contents {
    tal::meta::Revision after;
    tal::meta::Revision before;
    std::vector<std::size_t> revising;
    tal::meta::Edit tags;
    std::vector<tal::meta::Change> fields;
    std::vector<tal::meta::Change> fields_before;
    std::vector<std::size_t> tagging;
    PhotoMeta photo;
    std::vector<std::size_t> photographing;
};

// Puts the change `change` of a Matroska header of the file described by `one` into the revision
// of `into`, with what it was: its title, a chapter's, a track's field. Throws `Trouble` for a
// chapter or a track the file has not.
void revise_matroska(Contents& into, const tal::meta::Description& one, const Change& change) {
    const std::string& raw = change.raw;

    if (change.key == "general.title") {
        into.after.title = raw;
        into.before.title = tagged(one, {"title"});
    } else if (change.key.starts_with("chapter")) {
        const std::optional<int> number = whole(std::string_view{change.key}.substr(7));

        if (!number || *number < 1 || static_cast<std::size_t>(*number) > one.chapters.size()) throw tal::Trouble{tal::Kind::missing, said::sheet::wrong::track_gone()};

        into.after.chapters.push_back(tal::meta::ChapterRevision{static_cast<std::size_t>(*number - 1), raw});
        into.before.chapters.push_back(tal::meta::ChapterRevision{static_cast<std::size_t>(*number - 1), one.chapters[static_cast<std::size_t>(*number - 1)].title});
    } else if (const std::optional<TrackKey> track = track_key(change.key)) {
        const tal::meta::Stream* stream = stream_of(one, track->kind, track->number);

        if (stream == nullptr || !stream->number) throw tal::Trouble{tal::Kind::missing, said::sheet::wrong::track_gone()};

        revise_track(into.after, into.before, *stream, track->field, raw);
    }
}

// Puts `raw`, the value of the tag `field`, into `tags`, as tags write it: an ISRC plain, a gain or
// a peak of ReplayGain in their form, a track or a disc with its count when "1/21" gives one.
void edit_tag(tal::meta::Edit& tags, std::string_view field, const std::string& raw) {
    if (field == "title") tags.title = raw;
    else if (field == "artist") tags.artist = raw;
    else if (field == "album") tags.album = raw;
    else if (field == "album_artist") tags.album_artist = raw;
    else if (field == "date") tags.date = raw;
    else if (field == "genre") tags.genre = raw;
    else if (field == "composer") tags.composer = raw;
    else if (field == "label") tags.label = raw;
    else if (field == "catalog") tags.catalog = raw;
    else if (field == "isrc") tags.isrc = isrc_plain(raw);
    else if (field == "track_gain" || field == "album_gain") (field == "track_gain" ? tags.track_gain : tags.album_gain) = raw.empty() ? raw : gain_written(gain_of(raw).value_or(0));
    else if (field == "track_peak" || field == "album_peak") (field == "track_peak" ? tags.track_peak : tags.album_peak) = raw.empty() ? raw : peak_written(peak_of(raw).value_or(0));
    else if (field == "track" || field == "disc") {
        const auto given = numbered(raw);
        const std::uint32_t number = given ? static_cast<std::uint32_t>(given->first) : 0U;
        const std::uint32_t of = given && given->second ? static_cast<std::uint32_t>(*given->second) : 0U;

        (field == "track" ? tags.track : tags.disc) = number;

        if (!given || given->second) (field == "track" ? tags.tracks : tags.discs) = of;
    }
}

// Puts `raw`, the value of the field `field` of a photo, into `photo`; an empty text, rating or
// list of keywords clears its field.
void edit_photo(PhotoMeta& photo, std::string_view field, const std::string& raw) {
    const auto text = [&](PhotoField which, std::optional<std::string>& into) {
        if (raw.empty()) photo.cleared.push_back(which);
        else into = raw;
    };

    if (field == "taken") photo.set.taken = exif_moment(raw);
    else if (field == "orientation") photo.set.orientation = static_cast<std::uint8_t>(whole(raw).value_or(1));
    else if (field == "rating" && raw.empty()) photo.cleared.push_back(PhotoField::rating);
    else if (field == "rating") photo.set.rating = whole(raw).value_or(0);
    else if (field == "caption") text(PhotoField::caption, photo.set.description);
    else if (field == "author") text(PhotoField::author, photo.set.creator);
    else if (field == "copyright") text(PhotoField::copyright, photo.set.copyright);
    else if (field == "keywords" && worded(raw).empty()) photo.cleared.push_back(PhotoField::keywords);
    else if (field == "keywords") photo.set.keywords = worded(raw);
}

// What `changes` make of the content of the entry at `where`, described by `one`: Matroska headers,
// tags and fields of their own, fields of a photo. Throws `Trouble` as `revise_matroska`.
[[nodiscard]] Contents contents_of(const tal::meta::Description& one, const tal::Path& where, const std::vector<Change>& changes) {
    Contents made;

    for (std::size_t at = 0; at < changes.size(); ++at) {
        const Change& change = changes[at];

        if (!touches(change, where)) continue;

        const std::string& raw = change.raw;

        if (matroska_key(change.key)) {
            revise_matroska(made, one, change);
            made.revising.push_back(at);
        } else if (const auto raw_field = raw_of_row(change.key)) {
            const auto& [scheme, key] = *raw_field;

            made.fields.push_back(tal::meta::Change{scheme, key, raw.empty() ? std::vector<tal::meta::Value>{} : std::vector<tal::meta::Value>{raw}});

            tal::meta::Change was{scheme, key, {}};

            for (const std::string& value : raw_values(one, scheme, key)) was.values.emplace_back(value);

            made.fields_before.push_back(std::move(was));
            made.tagging.push_back(at);
        } else if (change.key.starts_with("tags.")) {
            edit_tag(made.tags, std::string_view{change.key}.substr(5), raw);
            made.tagging.push_back(at);
        } else if (change.key.starts_with("photo.")) {
            edit_photo(made.photo, std::string_view{change.key}.substr(6), raw);
            made.photographing.push_back(at);
        }
    }

    return made;
}

// Adds to `made` the steps of the content of `target`, described by `one`, that `contents` gives:
// one revision of its Matroska headers, one edit of its tags (what they were read from the file),
// one of the fields of its photo; `now` is this year.
void plan_contents(Steps& made, const Edited& target, const tal::meta::Description& one, Contents contents, int now) {
    const tal::Path& where = target.entry.where;

    if (!contents.revising.empty()) {
        Operation::Trace trace{Operation::Deed::altered, where, {}, {}, {}, {}};

        trace.before.revision = std::move(contents.before);
        trace.before.modified = target.entry.modified;
        trace.after.revision = std::move(contents.after);
        made.add(std::move(trace), std::move(contents.revising));
    }

    if (!contents.tagging.empty()) {
        Operation::Trace trace{Operation::Deed::altered, where, {}, {}, {}, {}};
        tal::meta::Edit& tags = contents.tags;
        tal::meta::Edit was = tags_before(track_of(where, one, now), tags);

        if (tags.genre) was.genre = tagged(one, {"tcon", "genre", "©gen"});

        for (const auto& [field, given, kept] :
             {std::tuple{"composer", &tags.composer, &was.composer}, {"label", &tags.label, &was.label}, {"catalog", &tags.catalog, &was.catalog}, {"isrc", &tags.isrc, &was.isrc},
              {"track_gain", &tags.track_gain, &was.track_gain}, {"track_peak", &tags.track_peak, &was.track_peak}, {"album_gain", &tags.album_gain, &was.album_gain},
              {"album_peak", &tags.album_peak, &was.album_peak}})
            if (*given) *kept = tag_text(one, field);

        trace.before.tags = std::move(was);
        trace.before.modified = target.entry.modified;
        trace.after.tags = tags;

        if (!contents.fields.empty()) {
            trace.before.fields = std::move(contents.fields_before);
            trace.after.fields = std::move(contents.fields);
        }
        made.add(std::move(trace), std::move(contents.tagging));
    }

    if (!contents.photographing.empty()) {
        Operation::Trace trace{Operation::Deed::altered, where, {}, {}, {}, {}};

        trace.before.photo = photo_before(one, contents.photo);
        trace.before.modified = target.entry.modified;
        trace.after.photo = std::move(contents.photo);
        made.add(std::move(trace), std::move(contents.photographing));
    }
}

// Adds to `made` the step of the description of `item` that `changes` give (its fields and the
// identities it is known by), read through `files`. Throws `Trouble` for a description of another
// program, or a library that keeps none.
tal::Task<void> plan_description(Steps& made, tal::Port<tal::fs::Files> files, const std::vector<Change>& changes, const Item& item) {
    std::vector<std::pair<Field, std::string>> fields;
    std::vector<Identity> known;
    std::vector<std::size_t> describing;

    for (std::size_t at = 0; at < changes.size(); ++at) {
        const Change& change = changes[at];

        if (!touches(change, item.where)) continue;

        if (const std::optional<Field> field = nfo_field(change.key)) {
            fields.emplace_back(*field, change.raw);
            describing.push_back(at);
        } else if (change.key == "nfo.identity") {
            const std::size_t colon = change.raw.find(':');

            if (colon != std::string::npos) known.push_back(Identity{change.raw.substr(0, colon), change.raw.substr(colon + 1)});

            describing.push_back(at);
        }
    }

    if (describing.empty()) co_return;

    if (item.nfo_there && !item.described) throw tal::Trouble{tal::Kind::unsupported, said::item::foreign_kept()};

    if (!item.nfo_there && !item.library.nfo) throw tal::Trouble{tal::Kind::unsupported, said::item::nfo_off()};

    Nfo nfo = item.described ? *item.described : Nfo{item.kind};

    for (const auto& [field, text] : fields) {
        const std::string_view tag = nfo_tag(field);

        if (field == Field::nfo_director || field == Field::nfo_genre) nfo.set(tag, listed(text));
        else nfo.set(tag, text);
    }

    for (const Identity& one : known) nfo.set_identity(one);

    Operation::Trace trace{Operation::Deed::altered, item.nfo, {}, {}, {}, {}};
    tal::Task<std::optional<std::string>> reading = read_text(files, item.nfo);

    trace.before.content = co_await std::move(reading);
    trace.after.content = std::optional<std::string>{nfo.written()};
    made.add(std::move(trace), std::move(describing));
}

// Adds to `made` the steps of the episode of `item` that the change at `at` (of `changes`) gives
// a new title: the title in the episode's description; into `names`, the renames of its file and
// of the files beside it named alike, read through `files`, `now` being this year. Nothing when
// the name stays. Throws `Trouble` for an episode the item has not.
tal::Task<void> plan_episode(Steps& made, std::vector<Steps>& names, tal::Port<tal::fs::Files> files, const Change& change, std::size_t at, const Item& item, int now) {
    const std::string key = change.key.substr(8);
    const auto found = std::find_if(item.episodes.begin(), item.episodes.end(), [&key](const DiskEpisode& one) { return episode_key(one.season, one.number) == key; });

    if (found == item.episodes.end()) throw tal::Trouble{tal::Kind::missing, said::sheet::wrong::track_gone()};

    const tal::Path from = found->where;
    Named name = named(from, now);

    name.episode_title = change.raw;

    const std::string target = marks_kept(placed(name, item.library.server, from.extension()), from.name());
    const tal::Path to = from.parent() / target.substr(target.rfind('/') + 1);

    if (to.same(from)) co_return;

    const std::string old_stem{from.stem()};
    const std::string new_stem{to.stem()};
    const tal::Path nfo = from.parent() / (old_stem + ".nfo");
    tal::Task<std::optional<std::string>> reading = read_text(files, nfo);
    const std::optional<std::string> text = co_await std::move(reading);

    if (std::optional<Nfo> described = text ? Nfo::read(*text) : std::nullopt) {
        Operation::Trace trace{Operation::Deed::altered, nfo, {}, {}, {}, {}};

        described->set("title", change.raw);
        trace.before.content = text;
        trace.after.content = std::optional<std::string>{described->written()};
        made.add(std::move(trace), {at});
    }

    Steps renames;
    tal::Task<std::vector<tal::fs::Entry>> listing = files->list(from.parent());

    for (const tal::fs::Entry& beside : co_await std::move(listing)) {
        const std::string own{beside.where.name()};

        if (own.size() <= old_stem.size() || own.compare(0, old_stem.size(), old_stem) != 0) continue;

        if (own[old_stem.size()] != '.' && own[old_stem.size()] != '-') continue;

        renames.add(Operation::Trace{Operation::Deed::moved, beside.where, from.parent() / (new_stem + own.substr(old_stem.size())), {}, {}, {}}, {at});
    }

    names.push_back(std::move(renames));
}

// Adds to `made` the step of the days, rights and attributes of `entry` that `changes` give, with
// what they were; nothing when none changes.
void plan_alteration(Steps& made, const tal::fs::Entry& entry, const std::vector<Change>& changes) {
    Alteration after;
    Alteration before;
    std::vector<std::size_t> by;
    tal::fs::Attributes attributes = entry.attributes;

    for (std::size_t at = 0; at < changes.size(); ++at) {
        const Change& change = changes[at];

        if (!touches(change, entry.where)) continue;

        if (change.key == "file.modified") {
            if (const std::optional<std::chrono::system_clock::time_point> when = stamped(change.raw)) after.modified = *when;
        } else if (change.key == "file.rights") {
            unsigned given = 0;

            (void)std::from_chars(change.raw.data(), change.raw.data() + change.raw.size(), given, 8);
            after.rights = static_cast<std::uint16_t>((entry.rights.value_or(0) & ~0777U) | (given & 0777U));
        } else if (change.key == "file.readonly") {
            attributes.readonly = change.raw == "1";
            after.attributes = attributes;
        } else if (change.key == "file.hidden") {
            attributes.hidden = change.raw == "1";
            after.attributes = attributes;
        } else if (change.key == "file.system") {
            attributes.system = change.raw == "1";
            after.attributes = attributes;
        } else {
            continue;
        }

        by.push_back(at);
    }

    if (by.empty()) return;

    if (after.attributes) before.attributes = entry.attributes;

    if (after.modified) before.modified = entry.modified;

    if (after.rights) before.rights = entry.rights;

    made.add(Operation::Trace{Operation::Deed::altered, entry.where, {}, {}, before, after}, std::move(by));
}

}

// The plan of saving `changes` of `targets` (the entries they are of, with what was read of them)
// and of `item`, through `files`, `now` being this year: for every entry, first its content (one
// revision of its Matroska headers, one edit of its tags, one of the fields of its photo; the
// description of the item and of each episode renamed), then its days, rights and attributes, last
// its name and the files of the episodes renamed. Each step with the indexes of the changes it
// carries. Throws `Trouble` when a change cannot be planned: a description of a release, a library
// that keeps none, a track that the file has not.
tal::Task<Plan> planned(tal::Port<tal::fs::Files> files, std::vector<Change> changes, std::vector<Edited> targets, std::optional<Item> item, int now) {
    Steps made;
    std::vector<Steps> names;

    for (const Edited& target : targets)
        if (target.described) plan_contents(made, target, *target.described, contents_of(*target.described, target.entry.where, changes), now);

    if (item) {
        tal::Task<void> describing = plan_description(made, files, changes, *item);

        co_await std::move(describing);

        for (std::size_t at = 0; at < changes.size(); ++at) {
            if (!changes[at].key.starts_with("episode.") || !touches(changes[at], item->where)) continue;

            tal::Task<void> renaming = plan_episode(made, names, files, changes[at], at, *item, now);

            co_await std::move(renaming);
        }
    }

    for (const Edited& target : targets) plan_alteration(made, target.entry, changes);

    for (const Edited& target : targets)
        for (std::size_t at = 0; at < changes.size(); ++at)
            if (changes[at].key == "file.name" && touches(changes[at], target.entry.where) && changes[at].raw != target.entry.where.name())
                made.add(Operation::Trace{Operation::Deed::moved, target.entry.where, target.entry.where.parent() / changes[at].raw, {}, {}, {}}, {at});

    for (Steps& renames : names)
        for (std::size_t at = 0; at < renames.plan.steps.size(); ++at) made.add(std::move(renames.plan.steps[at]), std::move(renames.plan.by[at]));

    co_return std::move(made.plan);
}

// Where the entry at `where` goes by `changes`: its folder with the name a change gives it; none
// when no change renames it.
std::optional<tal::Path> renamed_to(const std::vector<Change>& changes, const tal::Path& where) {
    for (const Change& change : changes)
        if (change.key == "file.name" && touches(change, where)) return where.parent() / change.raw;

    return std::nullopt;
}

}
