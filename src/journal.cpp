#include "journal.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/layout.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "books.hpp"
#include "item.hpp"
#include "library.hpp"
#include "moments.hpp"
#include "music.hpp"
#include "renaming.hpp"
#include "said.hpp"

namespace twa {

namespace {

constexpr std::array<std::string_view, 16> act_names{"copy",    "move",    "trash",   "erase", "rename", "make",   "alter", "place",
                                                     "rewrite", "shelve", "restore", "archive", "pack", "create", "link", "sync"};

constexpr std::array<std::string_view, 11> deed_names{"copied", "moved", "trashed", "erased", "made", "altered", "restored", "created", "linked", "shortcut", "bound"};

// The fields of a photo as the file keeps them: those set by their names (the keywords as a list),
// those cleared as a list of names.
tal::json::Value written_photo(const PhotoMeta& one) {
    tal::json::Value made = tal::json::Value::object();
    const tal::meta::Edit& set = one.set;

    if (set.orientation) made.put("orientation", static_cast<std::int64_t>(*set.orientation));

    if (set.taken) made.put("taken", *set.taken);

    if (set.description) made.put("caption", *set.description);

    if (set.creator) made.put("author", *set.creator);

    if (set.copyright) made.put("copyright", *set.copyright);

    if (set.rating) made.put("rating", *set.rating);

    if (set.keywords) {
        tal::json::Value words = tal::json::Value::array();

        for (const std::string& word : *set.keywords) words.push(word);

        made.put("keywords", std::move(words));
    }

    if (!one.cleared.empty()) {
        tal::json::Value cleared = tal::json::Value::array();

        for (const PhotoField field : one.cleared) cleared.push(std::string{photo_field_name(field)});

        made.put("cleared", std::move(cleared));
    }

    return made;
}

// The fields of a photo read from their form in the file; what is missing or of another kind is
// not held.
PhotoMeta photo_of(const tal::json::Value& one) {
    PhotoMeta made;
    const auto text = [&one](std::string_view name, std::optional<std::string>& into) {
        if (const tal::json::Value* found = one.find(name); found != nullptr && found->kind() == tal::json::Kind::string) into = found->string();
    };

    if (const tal::json::Value* found = one.find("orientation"); found != nullptr && found->kind() == tal::json::Kind::integer && found->integer() >= 1 && found->integer() <= 8)
        made.set.orientation = static_cast<std::uint8_t>(found->integer());

    text("taken", made.set.taken);
    text("caption", made.set.description);
    text("author", made.set.creator);
    text("copyright", made.set.copyright);

    if (const tal::json::Value* found = one.find("rating"); found != nullptr && found->kind() == tal::json::Kind::integer && found->integer() >= -1 && found->integer() <= 5)
        made.set.rating = found->integer();

    if (const tal::json::Value* found = one.find("keywords"); found != nullptr && found->kind() == tal::json::Kind::array) {
        std::vector<std::string> words;

        for (std::size_t at = 0; at < found->size(); ++at)
            if (found->at(at).kind() == tal::json::Kind::string) words.push_back(found->at(at).string());

        made.set.keywords = std::move(words);
    }

    if (const tal::json::Value* found = one.find("cleared"); found != nullptr && found->kind() == tal::json::Kind::array)
        for (std::size_t at = 0; at < found->size(); ++at)
            if (found->at(at).kind() == tal::json::Kind::string)
                if (const std::optional<PhotoField> field = photo_field_named(found->at(at).string())) made.cleared.push_back(*field);

    return made;
}

// The names the journal keeps the tags of sound by, with their place in an edit: the texts, then
// the numbers.
constexpr std::array<std::pair<std::string_view, std::optional<std::string> tal::meta::Edit::*>, 18> tag_texts{{
    {"title", &tal::meta::Edit::title},
    {"artist", &tal::meta::Edit::artist},
    {"album_artist", &tal::meta::Edit::album_artist},
    {"album", &tal::meta::Edit::album},
    {"date", &tal::meta::Edit::date},
    {"genre", &tal::meta::Edit::genre},
    {"recording_id", &tal::meta::Edit::recording_id},
    {"release_id", &tal::meta::Edit::release_id},
    {"release_group_id", &tal::meta::Edit::release_group_id},
    {"album_artist_id", &tal::meta::Edit::album_artist_id},
    {"composer", &tal::meta::Edit::composer},
    {"label", &tal::meta::Edit::label},
    {"catalog", &tal::meta::Edit::catalog},
    {"isrc", &tal::meta::Edit::isrc},
    {"track_gain", &tal::meta::Edit::track_gain},
    {"track_peak", &tal::meta::Edit::track_peak},
    {"album_gain", &tal::meta::Edit::album_gain},
    {"album_peak", &tal::meta::Edit::album_peak},
}};

// The names of the schemes of tags of sound that fields are written into by their keys, as the file
// keeps them.
constexpr std::array<std::pair<std::string_view, tal::meta::Scheme>, 3> field_schemes{{
    {"vorbis", tal::meta::Scheme::vorbis},
    {"id3v2", tal::meta::Scheme::id3v2},
    {"itunes", tal::meta::Scheme::itunes},
}};
constexpr std::array<std::pair<std::string_view, std::optional<std::uint32_t> tal::meta::Edit::*>, 4> tag_numbers{{
    {"track", &tal::meta::Edit::track},
    {"tracks", &tal::meta::Edit::tracks},
    {"disc", &tal::meta::Edit::disc},
    {"discs", &tal::meta::Edit::discs},
}};

// The tags of sound of `one` as the file keeps them, each one held by its name (`tag_texts`,
// `tag_numbers`), an empty text or a nought for one taken away.
tal::json::Value written_tags(const tal::meta::Edit& one) {
    tal::json::Value made = tal::json::Value::object();

    for (const auto& [name, field] : tag_texts)
        if (one.*field) made.put(std::string{name}, *(one.*field));

    for (const auto& [name, field] : tag_numbers)
        if (one.*field) made.put(std::string{name}, static_cast<std::int64_t>(*(one.*field)));

    return made;
}

// The tags of sound read from their form in the file; what is missing or of another kind is not
// held.
tal::meta::Edit tags_of(const tal::json::Value& one) {
    tal::meta::Edit made;

    for (const auto& [name, field] : tag_texts)
        if (const tal::json::Value* found = one.find(name); found != nullptr && found->kind() == tal::json::Kind::string) made.*field = found->string();

    for (const auto& [name, field] : tag_numbers)
        if (const tal::json::Value* found = one.find(name); found != nullptr && found->kind() == tal::json::Kind::integer && found->integer() >= 0 && found->integer() <= 0xFFFFFFFF)
            made.*field = static_cast<std::uint32_t>(found->integer());

    return made;
}

// Fields of tags of sound written by their keys as the file keeps them: each its scheme, its key
// and its values (none for one taken away).
tal::json::Value written_fields(const std::vector<tal::meta::Change>& fields) {
    tal::json::Value made = tal::json::Value::array();

    for (const tal::meta::Change& one : fields) {
        const auto scheme = std::find_if(field_schemes.begin(), field_schemes.end(), [&one](const auto& held) { return held.second == one.scheme; });

        if (scheme == field_schemes.end()) continue;

        tal::json::Value held = tal::json::Value::object();
        tal::json::Value values = tal::json::Value::array();

        for (const tal::meta::Value& value : one.values) values.push(std::holds_alternative<std::string>(value) ? tal::json::Value{std::get<std::string>(value)} : tal::json::Value{std::get<std::int64_t>(value)});

        held.put("scheme", std::string{scheme->first});
        held.put("key", one.key);
        held.put("values", std::move(values));
        made.push(std::move(held));
    }

    return made;
}

// Fields of tags of sound read from their form in the file; one of another form is passed.
std::vector<tal::meta::Change> fields_of(const tal::json::Value& one) {
    std::vector<tal::meta::Change> made;

    for (std::size_t at = 0; at < one.size(); ++at) {
        const tal::json::Value& held = one.at(at);

        if (held.kind() != tal::json::Kind::object) continue;

        const tal::json::Value* scheme = held.find("scheme");
        const tal::json::Value* key = held.find("key");
        const tal::json::Value* values = held.find("values");

        if (scheme == nullptr || key == nullptr || values == nullptr || scheme->kind() != tal::json::Kind::string || key->kind() != tal::json::Kind::string || values->kind() != tal::json::Kind::array) continue;

        const auto named = std::find_if(field_schemes.begin(), field_schemes.end(), [scheme](const auto& known) { return known.first == scheme->string(); });

        if (named == field_schemes.end()) continue;

        tal::meta::Change change{named->second, key->string(), {}};

        for (std::size_t value = 0; value < values->size(); ++value) {
            const tal::json::Value& given = values->at(value);

            if (given.kind() == tal::json::Kind::string) change.values.emplace_back(given.string());
            else if (given.kind() == tal::json::Kind::integer) change.values.emplace_back(given.integer());
        }

        made.push_back(std::move(change));
    }

    return made;
}

// A revision of the headers of a Matroska file as the file keeps it: the title, each track by its
// number with what changes of it, each chapter by its place with its title; only what is held.
tal::json::Value written_revision(const tal::meta::Revision& one) {
    tal::json::Value made = tal::json::Value::object();
    tal::json::Value tracks = tal::json::Value::array();
    tal::json::Value chapters = tal::json::Value::array();

    if (one.title) made.put("title", *one.title);

    for (const tal::meta::TrackRevision& track : one.tracks) {
        tal::json::Value held = tal::json::Value::object();

        held.put("number", static_cast<std::int64_t>(track.number));

        for (const auto& [name, text] : {std::pair{"name", &track.name}, std::pair{"language", &track.language}, std::pair{"bcp47", &track.language_bcp47}})
            if (*text) held.put(name, **text);

        for (const auto& [name, flag] : {std::pair{"default", &track.by_default}, std::pair{"forced", &track.forced}, std::pair{"hearing", &track.hearing_impaired}, std::pair{"commentary", &track.commentary}})
            if (*flag) held.put(name, **flag);

        tracks.push(std::move(held));
    }

    for (const tal::meta::ChapterRevision& chapter : one.chapters) {
        tal::json::Value held = tal::json::Value::object();

        held.put("index", static_cast<std::int64_t>(chapter.index));
        held.put("title", chapter.title);
        chapters.push(std::move(held));
    }

    made.put("tracks", std::move(tracks));
    made.put("chapters", std::move(chapters));

    return made;
}

// A revision read from its form in the file; what is missing or of another kind is not held.
tal::meta::Revision revision_of(const tal::json::Value& one) {
    tal::meta::Revision made;
    const auto text = [](const tal::json::Value& object, std::string_view name) -> std::optional<std::string> {
        const tal::json::Value* found = object.find(name);

        return found != nullptr && found->kind() == tal::json::Kind::string ? std::optional<std::string>{found->string()} : std::nullopt;
    };
    const auto flag = [](const tal::json::Value& object, std::string_view name) -> std::optional<bool> {
        const tal::json::Value* found = object.find(name);

        return found != nullptr && found->kind() == tal::json::Kind::boolean ? std::optional<bool>{found->boolean()} : std::nullopt;
    };
    const auto number = [](const tal::json::Value& object, std::string_view name) -> std::optional<std::int64_t> {
        const tal::json::Value* found = object.find(name);

        return found != nullptr && found->kind() == tal::json::Kind::integer && found->integer() >= 0 ? std::optional<std::int64_t>{found->integer()} : std::nullopt;
    };

    made.title = text(one, "title");

    if (const tal::json::Value* tracks = one.find("tracks"); tracks != nullptr && tracks->kind() == tal::json::Kind::array)
        for (std::size_t at = 0; at < tracks->size(); ++at) {
            const tal::json::Value& held = tracks->at(at);

            if (held.kind() != tal::json::Kind::object || !number(held, "number") || *number(held, "number") > 0xFFFFFFFF) continue;

            made.tracks.push_back(tal::meta::TrackRevision{static_cast<std::uint32_t>(*number(held, "number")), text(held, "name"), text(held, "language"), text(held, "bcp47"),
                                                           flag(held, "default"), flag(held, "forced"), flag(held, "hearing"), flag(held, "commentary")});
        }

    if (const tal::json::Value* chapters = one.find("chapters"); chapters != nullptr && chapters->kind() == tal::json::Kind::array)
        for (std::size_t at = 0; at < chapters->size(); ++at) {
            const tal::json::Value& held = chapters->at(at);

            if (held.kind() != tal::json::Kind::object || !number(held, "index") || !text(held, "title")) continue;

            made.chapters.push_back(tal::meta::ChapterRevision{static_cast<std::size_t>(*number(held, "index")), *text(held, "title")});
        }

    return made;
}

// What the package of an EPUB says as the file keeps it, with where the file that says so is kept
// while it is not in its place.
tal::json::Value written_package(const BookPackage& one) {
    tal::json::Value made = tal::json::Value::object();

    made.put("title", one.title);
    made.put("author", one.author);
    made.put("series", one.series);
    made.put("volume", one.volume);
    made.put("kept", std::string{one.kept.stored()});

    return made;
}

// What the package of an EPUB says read from its form in the file.
BookPackage package_read(const tal::json::Value& one) {
    const auto text = [&one](std::string_view name) {
        const tal::json::Value* found = one.find(name);

        return found != nullptr && found->kind() == tal::json::Kind::string ? found->string() : std::string{};
    };

    return BookPackage{text("title"), text("author"), text("series"), text("volume"), tal::Path::restored(text("kept"))};
}

// How a CBZ was made, as the file keeps it: what its ComicInfo.xml came to say, and where the comic
// it was made from is kept in the trash.
tal::json::Value written_binding(const ComicBinding& one) {
    tal::json::Value made = tal::json::Value::object();

    made.put("says", changes_saved(one.says));
    made.put("kept", std::string{one.kept.stored()});
    made.put("fresh", std::string{one.fresh.stored()});

    return made;
}

// How a CBZ was made read from its form in the file.
ComicBinding binding_read(const tal::json::Value& one) {
    const auto text = [&one](std::string_view name) {
        const tal::json::Value* found = one.find(name);

        return found != nullptr && found->kind() == tal::json::Kind::string ? found->string() : std::string{};
    };
    const tal::json::Value* says = one.find("says");

    return ComicBinding{says != nullptr ? changes_kept(*says) : std::vector<ComicChange>{}, tal::Path::restored(text("kept")), tal::Path::restored(text("fresh"))};
}

// Properties as the file keeps them: the attributes, the day of change in nanoseconds (so that an
// undo gives it back whole), the rights, the fields of a photo, the tags of sound, the revision of
// Matroska headers, the content of a small file (null for one that was not there) and what the
// package of an EPUB says, and how a CBZ was made, each only when it is held.
tal::json::Value written_alteration(const Alteration& one) {
    tal::json::Value made = tal::json::Value::object();

    if (one.attributes) {
        tal::json::Value attributes = tal::json::Value::object();

        attributes.put("hidden", one.attributes->hidden);
        attributes.put("readonly", one.attributes->readonly);
        attributes.put("system", one.attributes->system);
        attributes.put("executable", one.attributes->executable);
        made.put("attributes", std::move(attributes));
    }

    if (one.modified) made.put("modified", static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(one.modified->time_since_epoch()).count()));

    if (one.rights) made.put("rights", static_cast<std::int64_t>(*one.rights));

    if (one.photo) made.put("photo", written_photo(*one.photo));

    if (one.tags) made.put("tags", written_tags(*one.tags));

    if (one.fields) made.put("fields", written_fields(*one.fields));

    if (one.revision) made.put("revision", written_revision(*one.revision));

    if (one.content) made.put("content", *one.content ? tal::json::Value{**one.content} : tal::json::Value{});

    if (one.package) made.put("package", written_package(*one.package));

    if (one.comic) made.put("comic", written_binding(*one.comic));

    return made;
}

// Properties read from their form in the file; what is missing or of another kind is not held.
Alteration alteration_of(const tal::json::Value* one) {
    Alteration made;

    if (one == nullptr || one->kind() != tal::json::Kind::object) return made;

    if (const tal::json::Value* attributes = one->find("attributes"); attributes != nullptr && attributes->kind() == tal::json::Kind::object) {
        const auto flag = [attributes](std::string_view name) {
            const tal::json::Value* found = attributes->find(name);

            return found != nullptr && found->kind() == tal::json::Kind::boolean && found->boolean();
        };

        made.attributes = tal::fs::Attributes{flag("hidden"), flag("readonly"), flag("system"), flag("executable")};
    }

    if (const tal::json::Value* modified = one->find("modified"); modified != nullptr && modified->kind() == tal::json::Kind::integer)
        made.modified = std::chrono::system_clock::time_point{std::chrono::duration_cast<std::chrono::system_clock::duration>(std::chrono::nanoseconds{modified->integer()})};

    if (const tal::json::Value* rights = one->find("rights"); rights != nullptr && rights->kind() == tal::json::Kind::integer && rights->integer() >= 0 && rights->integer() <= 07777)
        made.rights = static_cast<std::uint16_t>(rights->integer());

    if (const tal::json::Value* photo = one->find("photo"); photo != nullptr && photo->kind() == tal::json::Kind::object) made.photo = photo_of(*photo);

    if (const tal::json::Value* tags = one->find("tags"); tags != nullptr && tags->kind() == tal::json::Kind::object) made.tags = tags_of(*tags);

    if (const tal::json::Value* fields = one->find("fields"); fields != nullptr && fields->kind() == tal::json::Kind::array) made.fields = fields_of(*fields);

    if (const tal::json::Value* revision = one->find("revision"); revision != nullptr && revision->kind() == tal::json::Kind::object) made.revision = revision_of(*revision);

    if (const tal::json::Value* content = one->find("content"); content != nullptr && content->kind() == tal::json::Kind::string) made.content = std::optional<std::string>{content->string()};
    else if (content != nullptr && content->kind() == tal::json::Kind::null) made.content = std::optional<std::string>{};

    if (const tal::json::Value* package = one->find("package"); package != nullptr && package->kind() == tal::json::Kind::object) made.package = package_read(*package);

    if (const tal::json::Value* comic = one->find("comic"); comic != nullptr && comic->kind() == tal::json::Kind::object) made.comic = binding_read(*comic);

    return made;
}

// The place of `name` among `names`, or none.
template <std::size_t N>
std::optional<std::size_t> place_of(const std::array<std::string_view, N>& names, std::string_view name) {
    const auto found = std::find(names.begin(), names.end(), name);

    return found == names.end() ? std::nullopt : std::optional<std::size_t>{static_cast<std::size_t>(found - names.begin())};
}

// What the journal calls an operation of the kind `kind`; none for an undo or a redo, which leave
// no record of their own, nor for a check or a review, which change nothing.
std::optional<Journal::Act> act_of(Operation::Kind kind) {
    switch (kind) {
        case Operation::Kind::copy: return Journal::Act::copy;
        case Operation::Kind::move: return Journal::Act::move;
        case Operation::Kind::trash: return Journal::Act::trash;
        case Operation::Kind::erase: return Journal::Act::erase;
        case Operation::Kind::alter: return Journal::Act::alter;
        case Operation::Kind::rename: return Journal::Act::rename;
        case Operation::Kind::finish: return Journal::Act::move;
        case Operation::Kind::restore: return Journal::Act::restore;
        case Operation::Kind::archive: return Journal::Act::archive;
        case Operation::Kind::pack: return Journal::Act::pack;
        case Operation::Kind::sync: return Journal::Act::sync;
        case Operation::Kind::undo:
        case Operation::Kind::redo:
        case Operation::Kind::check:
        case Operation::Kind::take_back:
        case Operation::Kind::fetch:
        case Operation::Kind::review: break;
    }

    return std::nullopt;
}

// Whether a step can be undone: all but what was erased.
bool reversible(const Journal::Step& one) { return one.trace.deed != Operation::Deed::erased; }

// The text of the string `name` of `object`, or nothing when it has none.
std::string text_of(const tal::json::Value& object, std::string_view name) {
    const tal::json::Value* found = object.find(name);

    return found != nullptr && found->kind() == tal::json::Kind::string ? found->string() : std::string{};
}

// A record read from its JSON form; none when it is not one.
std::optional<Journal::Record> record_of(const tal::json::Value& one) {
    if (one.kind() != tal::json::Kind::object) return std::nullopt;

    const tal::json::Value* id = one.find("id");
    const tal::json::Value* when = one.find("when");
    const tal::json::Value* steps = one.find("steps");
    const std::optional<std::size_t> act = place_of(act_names, text_of(one, "act"));

    if (id == nullptr || id->kind() != tal::json::Kind::integer || when == nullptr || when->kind() != tal::json::Kind::integer || steps == nullptr ||
        steps->kind() != tal::json::Kind::array || !act)
        return std::nullopt;

    Journal::Record made;

    const std::optional<std::chrono::system_clock::time_point> moment = moment_of(std::chrono::milliseconds{when->integer()});

    if (!moment) return std::nullopt;

    made.id = static_cast<std::uint64_t>(id->integer());
    made.when = *moment;
    made.act = static_cast<Journal::Act>(*act);

    if (const tal::json::Value* dropped = one.find("dropped"); dropped != nullptr && dropped->kind() == tal::json::Kind::boolean) made.dropped = dropped->boolean();

    if (made.act == Journal::Act::place) {
        made.place = text_of(one, "place");

        if (const tal::json::Value* restored = one.find("restored"); restored != nullptr && restored->kind() == tal::json::Kind::boolean) made.restored = restored->boolean();

        if (made.place.empty()) return std::nullopt;
    }

    for (std::size_t at = 0; at < steps->size(); ++at) {
        const tal::json::Value& step = steps->at(at);
        const std::optional<std::size_t> deed = step.kind() == tal::json::Kind::object ? place_of(deed_names, text_of(step, "deed")) : std::nullopt;

        if (!deed) return std::nullopt;

        Journal::Step kept;

        kept.trace = Operation::Trace{static_cast<Operation::Deed>(*deed), tal::Path::restored(text_of(step, "from")), tal::Path::restored(text_of(step, "to")),
                                      tal::Path::restored(text_of(step, "kept")), alteration_of(step.find("before")), alteration_of(step.find("after"))};

        if (const tal::json::Value* undone = step.find("undone"); undone != nullptr && undone->kind() == tal::json::Kind::boolean) kept.undone = undone->boolean();

        made.steps.push_back(std::move(kept));
    }

    return made;
}

// The traces of `steps` at `at`, in that order.
std::vector<Operation::Trace> traces_at(const std::vector<Journal::Step>& steps, const std::vector<std::size_t>& at) {
    std::vector<Operation::Trace> made;

    for (const std::size_t one : at) made.push_back(steps[one].trace);

    return made;
}

}

// The name of `act` as the files keep it.
std::string_view act_name(Journal::Act act) { return act_names[static_cast<std::size_t>(act)]; }

// The act of the name `name`, or none.
std::optional<Journal::Act> act_named(std::string_view name) {
    const std::optional<std::size_t> at = place_of(act_names, name);

    return at ? std::optional<Journal::Act>{static_cast<Journal::Act>(*at)} : std::nullopt;
}

// The name of `deed` as the files keep it.
std::string_view deed_name(Operation::Deed deed) { return deed_names[static_cast<std::size_t>(deed)]; }

// The deed of the name `name`, or none.
std::optional<Operation::Deed> deed_named(std::string_view name) {
    const std::optional<std::size_t> at = place_of(deed_names, name);

    return at ? std::optional<Operation::Deed>{static_cast<Operation::Deed>(*at)} : std::nullopt;
}

// Properties altered as the files keep them (`written_alteration`).
tal::json::Value alteration_saved(const Alteration& one) { return written_alteration(one); }

// Properties altered read from their form in the files (`alteration_of`).
Alteration alteration_read(const tal::json::Value* one) { return alteration_of(one); }

// An empty journal of at most `most` records, the oldest going first. It tells `Changes` whenever
// its records change.
Journal::Journal(std::size_t most) : most_(most) {}

// Stops saving.
Journal::~Journal() = default;

// Hears `queue`: every operation that ends having done something becomes a record (`add_record`),
// and an undo or a redo the journal started settles its record (`settle`). It also undoes and
// redoes through it.
void Journal::follow(std::shared_ptr<Operations> queue) {
    queue_ = std::move(queue);
    seen_.clear();
    heard_ = queue_ != nullptr ? queue_->on<tal::Changes>([this](tal::Changes&) { record_ended(); }) : tal::Hook{};
}

// A record of what was done outside the queue (a rename, a new folder): `act` by `traces`.
void Journal::note(Act act, std::vector<Operation::Trace> traces) {
    Record made;

    made.act = act;

    for (Operation::Trace& one : traces) made.steps.push_back(Step{std::move(one), false});

    add_record(std::move(made));
}

// Undoes the newest record that has steps still to undo and is not being replayed: an operation
// of the queue on its steps not undone yet (but erased ones, which cannot come back), through
// `files`; a place forgotten is kept again at once (`PlaceTurned`) with no operation. None when
// there is no operation to undo or no queue.
std::shared_ptr<Operation> Journal::undo(tal::Port<tal::fs::Files> files) {
    if (queue_ == nullptr) return nullptr;

    for (auto one = records_.rbegin(); one != records_.rend(); ++one) {
        if (running(one->id)) continue;

        if (one->act == Act::place) {
            if (one->restored) continue;

            one->restored = true;
            keep_record(*one);

            PlaceTurned turned{one->place, true};

            bell_.ring(turned);

            return nullptr;
        }

        std::vector<std::size_t> at;

        for (std::size_t step = 0; step < one->steps.size(); ++step)
            if (!one->steps[step].undone && reversible(one->steps[step])) at.push_back(step);

        if (at.empty()) continue;

        std::shared_ptr<Operation> made = queue_->replay(Operation::Kind::undo, std::move(files), traces_at(one->steps, at), described(*one));

        running_.push_back(Running{made, one->id, std::move(at)});

        return made;
    }

    return nullptr;
}

// Redoes the oldest record that has undone steps, was not dropped by a change made since and is not
// being replayed: an operation of the queue on its undone steps, through `files`; a place kept
// again is forgotten again at once (`PlaceTurned`) with no operation. None when there is no
// operation to redo or no queue.
std::shared_ptr<Operation> Journal::redo(tal::Port<tal::fs::Files> files) {
    if (queue_ == nullptr) return nullptr;

    for (Record& one : records_) {
        if (one.dropped || running(one.id)) continue;

        if (one.act == Act::place) {
            if (!one.restored) continue;

            one.restored = false;
            keep_record(one);

            PlaceTurned turned{one.place, false};

            bell_.ring(turned);

            return nullptr;
        }

        std::vector<std::size_t> at;

        for (std::size_t step = 0; step < one.steps.size(); ++step)
            if (one.steps[step].undone) at.push_back(step);

        if (at.empty()) continue;

        std::shared_ptr<Operation> made = queue_->replay(Operation::Kind::redo, std::move(files), traces_at(one.steps, at), described(one));

        running_.push_back(Running{made, one.id, std::move(at)});

        return made;
    }

    return nullptr;
}

// The version of the journal written whole (journal.json, of the twa before the log), and of its
// log that this twa writes (journal.log).
constexpr std::int64_t whole_version = 1;
constexpr std::int64_t log_version = 2;

namespace {

// The record `one` as a line of the log keeps it: its id, its time in milliseconds, what it did,
// whether a change since dropped it, and its steps with their paths as kept (`Path::stored`), for
// properties altered what they were and what they became, and whether they are undone; of a place
// forgotten its address and whether it is kept again.
[[nodiscard]] tal::json::Value record_written(const Journal::Record& one) {
    tal::json::Value record = tal::json::Value::object();
    tal::json::Value steps = tal::json::Value::array();

    for (const Journal::Step& step : one.steps) {
        tal::json::Value kept = tal::json::Value::object();

        kept.put("deed", std::string{deed_names[static_cast<std::size_t>(step.trace.deed)]});
        kept.put("from", std::string{step.trace.from.stored()});
        kept.put("to", std::string{step.trace.to.stored()});
        kept.put("kept", std::string{step.trace.kept.stored()});

        if (step.trace.deed == Operation::Deed::altered || step.trace.deed == Operation::Deed::bound) {
            kept.put("before", written_alteration(step.trace.before));
            kept.put("after", written_alteration(step.trace.after));
        }
        kept.put("undone", step.undone);
        steps.push(std::move(kept));
    }

    record.put("id", one.id);
    record.put("when", std::chrono::duration_cast<std::chrono::milliseconds>(one.when.time_since_epoch()).count());
    record.put("act", std::string{act_names[static_cast<std::size_t>(one.act)]});
    record.put("dropped", one.dropped);
    record.put("steps", std::move(steps));

    if (one.act == Journal::Act::place) {
        record.put("place", one.place);
        record.put("restored", one.restored);
    }

    return record;
}

}

// Takes the records of `text` in place of those it holds; false, and nothing changed, when the text
// is not a journal. A log (`written`): its first line its version, then a record a line, a record
// written again in place of its earlier line (the last one counts), a last line cut short by a
// write broken off passed. A journal written whole (journal.json of the twa before the log) is
// read too. The newest records stay when there are more than it keeps. A journal of a later
// version comes from a newer twa (`newer`): its records are read as far as they are understood,
// and it is not written over.
bool Journal::read(std::string_view text) {
    std::vector<Record> made;
    bool later = false;

    try {
        const std::vector<std::string_view> lines = lines_of(text);
        std::optional<tal::json::Value> head;

        try {
            if (!lines.empty()) head = tal::json::parsed(lines.front());
        } catch (const tal::Trouble&) {
        }

        if (head && head->kind() == tal::json::Kind::object && head->find("records") == nullptr) {
            const tal::json::Value* version = head->find("version");

            if (version == nullptr || version->kind() != tal::json::Kind::integer) return false;

            later = version->integer() > log_version;

            std::map<std::uint64_t, Record> by_id;

            for (std::size_t at = 1; at < lines.size(); ++at) {
                if (tal::text::trimmed(lines[at]).empty()) continue;

                std::optional<Record> one;

                try {
                    one = record_of(tal::json::parsed(lines[at]));
                } catch (const tal::Trouble&) {
                }

                if (!one && at + 1 == lines.size()) break;

                if (!one) return false;

                by_id[one->id] = std::move(*one);
            }

            for (auto& [id, one] : by_id) made.push_back(std::move(one));
        } else {
            const tal::json::Value whole = tal::json::parsed(text);
            const tal::json::Value* records = whole.kind() == tal::json::Kind::object ? whole.find("records") : nullptr;

            if (records == nullptr || records->kind() != tal::json::Kind::array) return false;

            const tal::json::Value* version = whole.find("version");

            later = version != nullptr && version->kind() == tal::json::Kind::integer && version->integer() > whole_version;

            for (std::size_t at = 0; at < records->size(); ++at) {
                std::optional<Record> one = record_of(records->at(at));

                if (!one) return false;

                made.push_back(std::move(*one));
            }
        }
    } catch (const tal::Trouble&) {
        return false;
    }

    if (made.size() > most_) made.erase(made.begin(), made.end() - static_cast<std::ptrdiff_t>(most_));

    records_ = std::move(made);
    newer_ = later;
    next_ = 1;

    for (const Record& one : records_) next_ = std::max(next_, one.id + 1);

    tell(tal::Changes{tal::Changes::Kind::reset});

    return true;
}

// The journal as its log keeps it, folded: its version (`log_version`) in the first line, then
// every record, oldest first, a line each (`record_written`).
std::string Journal::written() const {
    tal::json::Value head = tal::json::Value::object();

    head.put("version", log_version);

    std::string made = tal::json::written(head) + "\n";

    for (const Record& one : records_) made += tal::json::written(record_written(one)) + "\n";

    return made;
}

// Keeps the journal as its log `file` through `files` from now on (`LogFile`): a record noted or
// changed is added at its end, and the log is written whole, folded, at its first change and once
// it grew past twice its records.
void Journal::keep(tal::Port<tal::fs::Files> files, tal::Path file) { log_.keep(std::move(files), std::move(file)); }

// One row a record, the newest first.
std::size_t Journal::rows() const { return records_.size(); }

// When the record was made, what it did, and whether it is undone ("yes", "partly", or nothing);
// a record undone whole is in the part "undone".
tal::Entry Journal::entry(std::size_t row, std::size_t column) const {
    const Record& one = records_.at(records_.size() - 1 - row);
    const auto reversed = static_cast<std::size_t>(std::count_if(one.steps.begin(), one.steps.end(), [](const Step& step) { return step.undone; }));
    const auto undoable = static_cast<std::size_t>(std::count_if(one.steps.begin(), one.steps.end(), reversible));
    const bool whole = one.act == Act::place ? one.restored : reversed > 0 && reversed == undoable;
    const std::string part = whole ? "undone" : "";

    switch (column) {
        case 0: return tal::Entry{tal::text::date(one.when, tal::text::Style::stamp), part, {}, tal::Elide::none, false};
        case 1: return tal::Entry{described(one), part, {}, tal::Elide::middle, false};
        default: return tal::Entry{whole ? said::journal::yes() : reversed > 0 ? said::journal::partly() : std::string{}, part, {}, tal::Elide::none, false};
    }
}

// The queue changed: operations that ended and were not seen ended yet become records, or settle
// the record they replayed.
void Journal::record_ended() {
    std::erase_if(seen_, [](const std::weak_ptr<Operation>& one) { return one.expired(); });

    for (const std::shared_ptr<Operation>& one : queue_->all()) {
        if (!one->finished()) continue;

        if (std::any_of(seen_.begin(), seen_.end(), [&one](const std::weak_ptr<Operation>& seen) { return seen.lock() == one; })) continue;

        seen_.push_back(one);

        const auto replaying = std::find_if(running_.begin(), running_.end(), [&one](const Running& running) { return running.operation.lock() == one; });

        if (replaying != running_.end()) {
            const Running running = *replaying;

            running_.erase(replaying);
            settle(*one, running);

            continue;
        }

        const std::optional<Act> act = one->shelving() ? std::optional<Act>{Act::shelve} : act_of(one->kind());

        if (!act || one->traces().empty()) continue;

        Record made;

        made.act = *act;

        for (const Operation::Trace& trace : one->traces()) made.steps.push_back(Step{trace, false});

        add_record(std::move(made));
    }
}

// The undo or redo `one` ended: the steps it replayed are undone, or done again (a step thrown into
// the trash again keeps where the trash keeps it now, as does a step given back from the trash once
// undone); `Replayed` tells which.
void Journal::settle(const Operation& one, const Running& running) {
    Record* record = found(running.id);

    if (record == nullptr) return;

    const bool undoing = one.kind() == Operation::Kind::undo;
    std::vector<Operation::Trace> traces;

    for (const std::size_t replayed : one.replayed()) {
        Step& step = record->steps.at(running.at.at(replayed));

        step.undone = undoing;

        if (undoing == (step.trace.deed == Operation::Deed::restored)) step.trace.kept = one.steps().at(replayed).kept;

        traces.push_back(step.trace);
    }

    keep_record(*record);

    if (traces.empty()) return;

    const Record told_of = *record;
    Replayed made{told_of, undoing, std::move(traces)};

    bell_.ring(made);
}

// Whether anything of the record was undone: a step, or the place it forgot, kept again.
bool Journal::Record::undone_any() const {
    if (act == Act::place) return restored;

    return std::any_of(steps.begin(), steps.end(), [](const Step& step) { return step.undone; });
}

// Notes that the place of the network at `address` was forgotten: undone, it is kept again
// (`PlaceTurned`), redone, forgotten again.
void Journal::note_forgotten(std::string address) {
    Record made;

    made.act = Act::place;
    made.place = std::move(address);
    add_record(std::move(made));
}

// Adds `made` as the newest record, now: what was undone before it can no longer be redone
// (`dropped`), and the oldest records go past the most kept; then tells `Noted`.
void Journal::add_record(Record made) {
    bool reset = false;

    for (Record& one : records_)
        if (one.undone_any() && !one.dropped) {
            one.dropped = true;
            reset = true;
            log_record(one);
        }

    made.id = next_++;
    made.when = std::chrono::system_clock::now();
    records_.push_back(std::move(made));
    log_record(records_.back());

    const Record told_of = records_.back();

    if (records_.size() > most_) {
        records_.erase(records_.begin(), records_.end() - static_cast<std::ptrdiff_t>(most_));
        reset = true;
    }

    tell(reset ? tal::Changes{tal::Changes::Kind::reset} : tal::Changes{tal::Changes::Kind::inserted, 0, 1});

    Noted noted{told_of};

    bell_.ring(noted);
}

// Keeps at most `many` records (at least one) from now on; the oldest beyond go at once.
void Journal::set_most(std::size_t many) {
    most_ = std::max<std::size_t>(many, 1);

    if (records_.size() <= most_) return;

    records_.erase(records_.begin(), records_.end() - static_cast<std::ptrdiff_t>(most_));
    tell(tal::Changes{tal::Changes::Kind::reset});

    if (log_.kept() && !newer_) log_.rewrite(written());
}

// The record `one` changed (steps undone or done again, a place kept or forgotten again): the
// views hear its row changed, and the log keeps it anew (`log_record`).
void Journal::keep_record(const Record& one) {
    const auto at = static_cast<std::size_t>(&one - records_.data());

    tell(tal::Changes{tal::Changes::Kind::changed, records_.size() - 1 - at, 1});
    log_record(one);
}

// The record `one`, noted or changed, added to the log, or the log written whole when it is to be
// (`LogFile::whole_wanted`); nothing for a journal not kept, or of a newer twa.
void Journal::log_record(const Record& one) {
    if (!log_.kept() || newer_) return;

    if (log_.whole_wanted(records_.size())) log_.rewrite(written());
    else log_.append(tal::json::written(record_written(one)));
}

// The record of the id `id`, or none.
Journal::Record* Journal::found(std::uint64_t id) {
    const auto at = std::find_if(records_.begin(), records_.end(), [id](const Record& one) { return one.id == id; });

    return at == records_.end() ? nullptr : &*at;
}

// Whether an undo or a redo of the record of the id `id` is under way.
bool Journal::running(std::uint64_t id) const {
    return std::any_of(running_.begin(), running_.end(), [id](const Running& one) { return one.id == id && !one.operation.expired(); });
}

// What `one` did, as the journal says it: the name of a single entry, the count of several, and
// where they went; a rename by both names, a new folder by its path, a place forgotten by its
// address, a file written anew (a description, a poster) by its name, properties altered by the
// name or the count; what came into a library by the film, the album or the book, or how many of
// them.
std::string described(const Journal::Record& one) {
    const auto first = [&one](std::initializer_list<Operation::Deed> deeds) -> const Operation::Trace* {
        for (const Journal::Step& step : one.steps)
            if (std::find(deeds.begin(), deeds.end(), step.trace.deed) != deeds.end()) return &step.trace;

        return nullptr;
    };
    const auto counted = [&one](std::initializer_list<Operation::Deed> deeds) {
        return static_cast<std::size_t>(std::count_if(one.steps.begin(), one.steps.end(), [&deeds](const Journal::Step& step) {
            return std::find(deeds.begin(), deeds.end(), step.trace.deed) != deeds.end();
        }));
    };

    switch (one.act) {
        case Journal::Act::copy:
        case Journal::Act::move: {
            const Operation::Deed deed = one.act == Journal::Act::copy ? Operation::Deed::copied : Operation::Deed::moved;
            const Operation::Trace* trace = first({deed});
            const std::size_t many = counted({deed});

            if (trace == nullptr) return {};

            const std::string name{trace->from.name()};
            const std::string where = trace->to.parent().text();

            if (one.act == Journal::Act::copy) return many == 1 ? said::journal::copy_named(name, where) : said::journal::copy(many, std::to_string(many), where);

            return many == 1 ? said::journal::move_named(name, where) : said::journal::move(many, std::to_string(many), where);
        }
        case Journal::Act::trash:
        case Journal::Act::erase: {
            const Operation::Trace* trace = first({Operation::Deed::trashed, Operation::Deed::erased});
            const std::size_t many = counted({Operation::Deed::trashed, Operation::Deed::erased});

            if (trace == nullptr) return {};

            const std::string name{trace->from.name()};

            if (one.act == Journal::Act::trash) return many == 1 ? said::journal::trash_named(name) : said::journal::trash(many, std::to_string(many));

            return many == 1 ? said::journal::erase_named(name) : said::journal::erase(many, std::to_string(many));
        }
        case Journal::Act::rename: {
            const Operation::Trace* trace = first({Operation::Deed::moved});
            const auto many = static_cast<std::size_t>(std::count_if(one.steps.begin(), one.steps.end(), [](const Journal::Step& step) { return !passing_name(step.trace.from.name()); }));

            if (many > 1) return said::journal::rename_many(many, std::to_string(many));

            return trace == nullptr ? std::string{} : said::journal::rename(std::string{trace->from.name()}, std::string{trace->to.name()});
        }
        case Journal::Act::make: {
            const Operation::Trace* trace = first({Operation::Deed::made});

            return trace == nullptr ? std::string{} : said::journal::make(trace->to.text());
        }
        case Journal::Act::alter: {
            const Operation::Trace* trace = first({Operation::Deed::altered, Operation::Deed::bound});
            const std::size_t many = counted({Operation::Deed::altered, Operation::Deed::bound});

            if (trace == nullptr) return {};

            return many == 1 ? said::journal::alter_named(std::string{trace->from.name()}) : said::journal::alter(many, std::to_string(many));
        }
        case Journal::Act::place: return said::journal::place(one.place);
        case Journal::Act::restore: {
            const Operation::Trace* trace = first({Operation::Deed::restored});
            const std::size_t many = counted({Operation::Deed::restored});

            if (trace == nullptr) return {};

            return many == 1 ? said::journal::restore_named(std::string{trace->to.name()}) : said::journal::restore(many, std::to_string(many));
        }
        case Journal::Act::rewrite: return one.steps.empty() ? std::string{} : said::journal::rewrite(std::string{one.steps.back().trace.to.name()});
        case Journal::Act::archive: {
            const Operation::Trace* trace = first({Operation::Deed::trashed, Operation::Deed::erased});

            return trace == nullptr ? std::string{} : said::journal::archive(std::string{trace->from.name()});
        }
        case Journal::Act::pack: {
            const Operation::Trace* trace = first({Operation::Deed::restored});

            return trace == nullptr ? std::string{} : said::journal::pack(std::string{trace->to.name()});
        }
        case Journal::Act::link: {
            const Operation::Trace* trace = first({Operation::Deed::linked, Operation::Deed::shortcut});
            const std::size_t many = counted({Operation::Deed::linked, Operation::Deed::shortcut});

            if (trace == nullptr) return {};

            return many == 1 ? said::journal::link_named(std::string{trace->to.name()}) : said::journal::link(many, std::to_string(many));
        }
        case Journal::Act::sync: {
            std::size_t many = 0;

            // A version thrown aside is one change with the one that took its place, the step
            // after.
            for (std::size_t at = 0; at < one.steps.size(); ++at) {
                const Operation::Trace& step = one.steps[at].trace;
                const Operation::Trace* next = at + 1 < one.steps.size() ? &one.steps[at + 1].trace : nullptr;

                if (step.deed == Operation::Deed::trashed && next != nullptr && next->deed == Operation::Deed::copied && next->to.same(step.from)) continue;

                ++many;
            }

            return said::journal::sync(many, std::to_string(many));
        }
        case Journal::Act::create: {
            const Operation::Trace* trace = first({Operation::Deed::created});

            return trace == nullptr ? std::string{} : said::journal::create(trace->to.text());
        }
        case Journal::Act::shelve: {
            std::vector<const Operation::Trace*> films;

            for (const Journal::Step& step : one.steps)
                if ((step.trace.deed == Operation::Deed::copied || step.trace.deed == Operation::Deed::moved) && video(step.trace.to.name()) && step.trace.to.text().find(den) == std::string::npos)
                    films.push_back(&step.trace);

            // Of music and of books, each album or book by its folder, an e-book by its own name;
            // tags written in what lay in its place already, as tags are.
            if (films.empty()) {
                std::vector<std::string> named;

                for (const Journal::Step& step : one.steps) {
                    const tal::Path& to = step.trace.to;
                    const bool heard = spoken(to.name());

                    if ((step.trace.deed != Operation::Deed::copied && step.trace.deed != Operation::Deed::moved) || (!heard && !ebook(to.name())) || library_of_aside(to)) continue;

                    std::string name{heard ? (disc_named(to.parent().name()) ? to.parent().parent() : to.parent()).name() : to.stem()};

                    if (std::find(named.begin(), named.end(), name) == named.end()) named.push_back(std::move(name));
                }

                if (named.size() == 1) return said::journal::shelve_named(named.front());

                if (!named.empty()) return said::journal::shelve_items(named.size(), std::to_string(named.size()));

                const Operation::Trace* tagged = first({Operation::Deed::altered});
                const std::size_t many = counted({Operation::Deed::altered});

                if (tagged == nullptr) return {};

                return many == 1 ? said::journal::alter_named(std::string{tagged->from.name()}) : said::journal::alter(many, std::to_string(many));
            }

            const std::string name{films.front()->to.name()};

            return films.size() == 1 ? said::journal::shelve_named(name) : said::journal::shelve(films.size(), std::to_string(films.size()));
        }
    }

    return {};
}

// The card of the journal of changes, `journal` when it is given at once; a card read from a layout
// is given the screen's journal later (`show`), and tells `Restated` then.
JournalCard::JournalCard(std::shared_ptr<Journal> journal) : journal_(std::move(journal)) {}

// A card of the journal from the record of a layout; the screen gives it the journal.
std::shared_ptr<JournalCard> JournalCard::restored(const tal::json::Value& record) {
    auto made = std::make_shared<JournalCard>();

    made->take_id(record);

    return made;
}

// "Change log", whatever the journal holds.
std::string JournalCard::title() const { return said::journal::title(); }

// The card as the layout keeps it: its kind and id.
tal::json::Value JournalCard::saved() const { return recorded(); }

// A view of the card for a pane.
std::shared_ptr<View> JournalCard::viewed() { return std::make_shared<JournalView>(std::static_pointer_cast<JournalCard>(shared_from_this())); }

// Shows `journal`, once; a card showing a journal keeps it.
void JournalCard::show(std::shared_ptr<Journal> journal) {
    if (journal_ != nullptr || journal == nullptr) return;

    journal_ = std::move(journal);

    Restated made;

    tell(made);
}

// A view of the journal, in the class "journal": a row a record, the newest first, with when it
// was made, what it did and whether it is undone, over a line of its keys. Until the card has the
// journal it shows nothing.
JournalView::JournalView(std::shared_ptr<JournalCard> card) : View(card) {
    add_class("journal");
    hooks_.add(card->on<Restated>([this](Restated&) { build(); }));
    build();
}

// The card shown.
JournalCard& JournalView::journal() const { return static_cast<JournalCard&>(card()); }

// The focus goes to the table.
void JournalView::focus_in() {
    if (table_ != nullptr) table_->focus();
}

// The table of the journal over the line of its keys, in a column, once the card has the journal.
void JournalView::build() {
    if (table_ != nullptr || journal().journal() == nullptr) return;

    tal::Column& column = children().add<tal::Column>();

    table_ = &column.children().add<tal::Table>(journal().journal(),
                                                std::vector<tal::Heading>{{said::journal::when(), tal::Share{0, 16}}, {said::journal::what(), tal::Share{3, 20}}, {said::journal::undone(), tal::Share{0, 8}}});
    table_->set_share(tal::Share{1, 0});

    tal::Label& keys = column.children().add<tal::Label>(said::journal::keys());

    keys.add_class("status");
}

}
