#include "seen.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

namespace twa {

namespace {

// The version of seen.json this twa writes of a library of films or memories: 7 since a series
// keeps the seasons of its episodes (6 since a title is the one the library's rule gives; 5 since a
// folder of episodes is a series and a title takes the spelling of its NFO; 4 since albums keep how
// their tracks keep their order, W10e; 3 since names are read with their other titles and editions,
// W10c), so that what an older reading said is read again.
constexpr std::int64_t seen_version = 7;

// The version of seen.json of a library of music: 8 since an album takes the files in the folders
// of its discs with it; the libraries of the other kinds need not be read again for that.
constexpr std::int64_t seen_music_version = 8;

// The version of seen.json of a library of books: 9 since a book keeps what the tags of its files
// say of it (8 since the description beside a book goes before its files).
constexpr std::int64_t seen_books_version = 9;

// The version of seen.json of a library of comics: 3 since a comic keeps what its ComicInfo.xml
// says; 4 for one that turns other archives into CBZ, where they go elsewhere.
constexpr std::int64_t seen_comics_version = 3;
constexpr std::int64_t seen_converted_version = 4;

// The version of seen.json of the library `one`.
std::int64_t version_for(const Library& one) {
    if (one.holding == Holding::comics) return one.convert ? seen_converted_version : seen_comics_version;

    return of_books(one.holding) ? seen_books_version : one.holding == Holding::music ? seen_music_version : seen_version;
}

// How much of seen.json is read: room for a library of a hundred thousand entries and more.
constexpr tal::json::Limits seen_limits{std::size_t{256} << 20, 64, std::size_t{32} << 20, 400};

// The text at `name` in `one`, or empty.
std::string text_at(const tal::json::Value& one, std::string_view name) {
    const tal::json::Value* found = one.find(name);

    return found != nullptr && found->kind() == tal::json::Kind::string ? found->string() : std::string{};
}

// The whole number at `name` in `one`, or none.
std::optional<std::int64_t> number_at(const tal::json::Value& one, std::string_view name) {
    const tal::json::Value* found = one.find(name);

    return found != nullptr && found->kind() == tal::json::Kind::integer ? std::optional<std::int64_t>{found->integer()} : std::nullopt;
}

// The whole number at `name` in `one` as an int, or none.
std::optional<int> small_at(const tal::json::Value& one, std::string_view name) {
    const std::optional<std::int64_t> found = number_at(one, name);

    return found ? std::optional<int>{static_cast<int>(*found)} : std::nullopt;
}

// Whether `name` in `one` is true.
bool yes_at(const tal::json::Value& one, std::string_view name) {
    const tal::json::Value* found = one.find(name);

    return found != nullptr && found->kind() == tal::json::Kind::boolean && found->boolean();
}

// Puts `value` at `name` in `made` when there is one.
void put_some(tal::json::Value& made, std::string name, const std::optional<int>& value) {
    if (value) made.put(std::move(name), *value);
}

// Puts `value` at `name` in `made` unless it is empty.
void put_text(tal::json::Value& made, std::string name, const std::string& value) {
    if (!value.empty()) made.put(std::move(name), value);
}

// What the tags of files of a book say of it, as seen.json keeps it.
tal::json::Value tags_saved(const BookTags& one) {
    tal::json::Value made = tal::json::Value::object();

    put_text(made, "title", one.title);
    put_text(made, "author", one.author);
    put_text(made, "artist", one.artist);
    put_text(made, "narrator", one.narrator);
    put_text(made, "reader", one.reader);
    put_text(made, "series", one.series);
    put_text(made, "volume", one.volume);
    put_some(made, "year", one.year);

    if (!one.numbered) made.put("unnumbered", true);

    if (one.package) made.put("package", true);

    if (one.sealed) made.put("sealed", true);

    made.put("files", static_cast<std::int64_t>(one.files));

    return made;
}

// What the tags of files of a book say of it, read from `record` (`tags_saved`).
BookTags tags_read(const tal::json::Value& record) {
    return BookTags{text_at(record, "title"),   text_at(record, "author"), text_at(record, "artist"), text_at(record, "narrator"), text_at(record, "reader"), text_at(record, "series"),
                    text_at(record, "volume"),  small_at(record, "year"),  !yes_at(record, "unnumbered"), yes_at(record, "package"), yes_at(record, "sealed"),
                    static_cast<std::size_t>(std::max<std::int64_t>(number_at(record, "files").value_or(1), 1))};
}

// The comics `one` as seen.json keeps them.
tal::json::Value comics_saved(const ShelvedComics& one) {
    tal::json::Value made = tal::json::Value::object();
    tal::json::Value all = tal::json::Value::array();
    tal::json::Value rest = tal::json::Value::array();

    for (const ShelvedVolume& volume : one.all) {
        tal::json::Value each = tal::json::Value::object();

        put_text(each, "series", volume.comic.series);
        put_some(each, "began", volume.comic.began);
        each.put("form", static_cast<std::int64_t>(volume.comic.form));
        put_text(each, "number", volume.comic.number);
        put_text(each, "within", volume.comic.within);
        put_text(each, "title", volume.comic.title);
        put_some(each, "year", volume.comic.year);
        put_text(each, "from", volume.from);
        put_text(each, "to", volume.to);
        put_text(each, "format", volume.format);

        if (volume.pages > 0) each.put("pages", static_cast<std::int64_t>(volume.pages));

        if (volume.broken) each.put("broken", true);

        if (volume.guessed) each.put("guessed", true);

        if (volume.manga) each.put("manga", true);

        if (volume.sealed) each.put("sealed", true);

        if (volume.scans) each.put("scans", true);

        if (volume.cbz) each.put("cbz", true);

        if (volume.size > 0) each.put("size", static_cast<std::int64_t>(volume.size));

        if (volume.told) each.put("told", told_saved(*volume.told));

        all.push(std::move(each));
    }

    for (const auto& [from, to] : one.rest) {
        tal::json::Value pair = tal::json::Value::array();

        pair.push(from);
        pair.push(to);
        rest.push(std::move(pair));
    }

    made.put("all", std::move(all));

    if (rest.size() > 0) made.put("rest", std::move(rest));

    if (one.scans > 0) made.put("scans", static_cast<std::int64_t>(one.scans));

    return made;
}

// The comics `record` keeps (`comics_saved`).
ShelvedComics comics_kept(const tal::json::Value& record) {
    ShelvedComics made;

    if (const tal::json::Value* all = record.find("all"); all != nullptr && all->kind() == tal::json::Kind::array)
        for (std::size_t at = 0; at < all->size(); ++at) {
            const tal::json::Value& each = all->at(at);

            if (each.kind() != tal::json::Kind::object) continue;

            const std::int64_t form = number_at(each, "form").value_or(0);
            ShelvedVolume volume;

            volume.comic.series = text_at(each, "series");
            volume.comic.began = small_at(each, "began");

            if (form >= 0 && form <= static_cast<std::int64_t>(ComicForm::special)) volume.comic.form = static_cast<ComicForm>(form);

            volume.comic.number = text_at(each, "number");
            volume.comic.within = text_at(each, "within");
            volume.comic.title = text_at(each, "title");
            volume.comic.year = small_at(each, "year");
            volume.from = text_at(each, "from");
            volume.to = text_at(each, "to");
            volume.format = text_at(each, "format");
            volume.pages = static_cast<std::size_t>(std::max<std::int64_t>(number_at(each, "pages").value_or(0), 0));
            volume.broken = yes_at(each, "broken");
            volume.guessed = yes_at(each, "guessed");
            volume.manga = yes_at(each, "manga");
            volume.sealed = yes_at(each, "sealed");
            volume.scans = yes_at(each, "scans");
            volume.cbz = yes_at(each, "cbz");
            volume.size = static_cast<std::uint64_t>(std::max<std::int64_t>(number_at(each, "size").value_or(0), 0));

            if (const tal::json::Value* told = each.find("told")) volume.told = told_kept(*told);

            made.all.push_back(std::move(volume));
        }

    if (const tal::json::Value* rest = record.find("rest"); rest != nullptr && rest->kind() == tal::json::Kind::array)
        for (std::size_t at = 0; at < rest->size(); ++at) {
            const tal::json::Value& pair = rest->at(at);

            if (pair.kind() == tal::json::Kind::array && pair.size() == 2 && pair.at(0).kind() == tal::json::Kind::string && pair.at(1).kind() == tal::json::Kind::string)
                made.rest.emplace_back(pair.at(0).string(), pair.at(1).string());
        }

    made.scans = static_cast<std::size_t>(std::max<std::int64_t>(number_at(record, "scans").value_or(0), 0));

    return made;
}

// `one` as seen.json keeps it.
tal::json::Value glimpse_saved(const Glimpse& one) {
    tal::json::Value made = tal::json::Value::object();

    made.put("place", one.place);
    made.put("folder", one.folder);
    made.put("size", static_cast<std::int64_t>(one.size));
    made.put("modified", one.modified);

    if (one.inner) made.put("inner", static_cast<std::int64_t>(*one.inner));

    if (one.beneath) {
        tal::json::Value beneath = tal::json::Value::array();

        for (const FolderStamp& folder : *one.beneath) {
            tal::json::Value stamp = tal::json::Value::array();

            stamp.push(folder.place);
            stamp.push(folder.modified);
            beneath.push(std::move(stamp));
        }

        made.put("beneath", std::move(beneath));
    }

    made.put("recognized", recognized_saved(one.recognized));

    return made;
}

// The glimpse `record` holds (`glimpse_saved`), or none for what is not one.
std::optional<Glimpse> glimpse_read(const tal::json::Value& record) {
    if (record.kind() != tal::json::Kind::object) return std::nullopt;

    const std::optional<std::int64_t> size = number_at(record, "size");
    const std::optional<std::int64_t> modified = number_at(record, "modified");
    const tal::json::Value* recognized = record.find("recognized");
    Glimpse made;

    made.place = text_at(record, "place");

    if (made.place.empty() || !size || *size < 0 || !modified || recognized == nullptr) return std::nullopt;

    std::optional<Recognized> known = recognized_read(*recognized);

    if (!known) return std::nullopt;

    made.folder = yes_at(record, "folder");
    made.size = static_cast<std::uint64_t>(*size);
    made.modified = *modified;

    if (const std::optional<std::int64_t> inner = number_at(record, "inner"); inner && *inner >= 0) made.inner = static_cast<std::uint64_t>(*inner);

    if (const tal::json::Value* beneath = record.find("beneath"); beneath != nullptr && beneath->kind() == tal::json::Kind::array) {
        std::vector<FolderStamp> stamps;

        for (std::size_t at = 0; at < beneath->size(); ++at) {
            const tal::json::Value& stamp = beneath->at(at);

            if (stamp.kind() != tal::json::Kind::array || stamp.size() != 2 || stamp.at(0).kind() != tal::json::Kind::string || stamp.at(1).kind() != tal::json::Kind::integer) return std::nullopt;

            stamps.push_back(FolderStamp{stamp.at(0).string(), stamp.at(1).integer()});
        }

        made.beneath = std::move(stamps);
    }

    made.recognized = std::move(*known);

    return made;
}

// The time of change of `entry`, in nanoseconds since 1970.
std::int64_t changed_at(const tal::fs::Entry& entry) { return static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(entry.modified.time_since_epoch()).count()); }

}

// The file of what the disk said of the entries of the library at `root`, in its `.twa`.
tal::Path seen_file(const tal::Path& root) { return root / std::string{den} / "seen.json"; }

// What the disk said of `one`, as seen.json keeps it: all but what the sources answered and what
// the prints say (`consulted`, `printed`, `twin`), which have places of their own.
tal::json::Value recognized_saved(const Recognized& one) {
    tal::json::Value made = tal::json::Value::object();
    tal::json::Value name = tal::json::Value::object();

    made.put("standing", static_cast<std::int64_t>(one.standing));
    put_text(name, "title", one.name.title);
    put_some(name, "year", one.name.year);
    put_some(name, "last_year", one.name.last_year);
    put_some(name, "season", one.name.season);
    put_some(name, "episode", one.name.episode);
    put_text(name, "episode_title", one.name.episode_title);
    put_some(name, "part", one.name.part);
    put_text(name, "tail", one.name.tail);

    if (one.name.dated) name.put("dated", true);

    if (one.name.episodic) name.put("episodic", true);

    put_some(name, "last_episode", one.name.last_episode);
    put_text(name, "edition", one.name.edition);

    if (!one.name.also.empty()) {
        tal::json::Value also = tal::json::Value::array();

        for (const std::string& title : one.name.also) also.push(tal::json::Value{title});

        name.put("also", std::move(also));
    }

    made.put("name", std::move(name));
    put_text(made, "now", one.now);
    put_text(made, "target", one.target);
    put_text(made, "length", one.length);

    if (one.episodes > 0) made.put("episodes", static_cast<std::int64_t>(one.episodes));

    if (!one.seasons.empty()) {
        tal::json::Value seasons = tal::json::Value::array();

        for (const int season : one.seasons) seasons.push(tal::json::Value{static_cast<std::int64_t>(season)});

        made.put("seasons", std::move(seasons));
    }

    if (one.runtime) made.put("runtime", static_cast<std::int64_t>(one.runtime->count()));

    if (one.duration) made.put("duration", static_cast<std::int64_t>(one.duration->count()));

    put_some(made, "described_year", one.described_year);

    if (one.edition) made.put("edition", true);

    put_text(made, "misdescribed", one.misdescribed);

    tal::json::Value known = tal::json::Value::array();

    for (const Identity& identity : one.known) {
        tal::json::Value each = tal::json::Value::object();

        each.put("kind", identity.kind);
        each.put("id", identity.id);
        known.push(std::move(each));
    }

    made.put("known", std::move(known));

    tal::json::Value inside = tal::json::Value::array();

    for (const auto& [first, second] : one.inside) {
        tal::json::Value pair = tal::json::Value::array();

        pair.push(first);
        pair.push(second);
        inside.push(std::move(pair));
    }

    made.put("inside", std::move(inside));

    if (one.book) {
        tal::json::Value book = tal::json::Value::object();

        put_text(book, "series", one.book->series);
        put_text(book, "volume", one.book->volume);
        put_text(book, "narrator", one.book->narrator);
        put_text(book, "folder", one.book->folder);
        put_text(book, "stem", one.book->stem);

        if (one.book->described) book.put("described", true);

        if (one.book->torn) book.put("torn", true);

        if (!one.book->tags.empty()) {
            tal::json::Value tags = tal::json::Value::array();

            for (const BookTags& held : one.book->tags) tags.push(tags_saved(held));

            book.put("tags", std::move(tags));
        }

        made.put("book", std::move(book));
    }

    if (one.comics) made.put("comics", comics_saved(*one.comics));

    if (one.albums > 0) made.put("albums", static_cast<std::int64_t>(one.albums));

    put_text(made, "artist", one.artist);
    put_text(made, "format", one.format);

    if (one.order != AlbumOrder{}) {
        tal::json::Value order = tal::json::Value::object();
        const auto pairs = [](const std::vector<std::pair<int, int>>& all) {
            tal::json::Value list = tal::json::Value::array();

            for (const auto& [disc, number] : all) {
                tal::json::Value pair = tal::json::Value::array();

                pair.push(static_cast<std::int64_t>(disc));
                pair.push(static_cast<std::int64_t>(number));
                list.push(std::move(pair));
            }

            return list;
        };
        tal::json::Value twins = tal::json::Value::array();

        for (const TrackTwin& twin : one.order.twins) {
            tal::json::Value each = tal::json::Value::object();

            each.put("title", twin.title);
            each.put("better", twin.better);
            each.put("worse", twin.worse);
            each.put("lossless", twin.lossless);
            twins.push(std::move(each));
        }

        order.put("missing", pairs(one.order.missing));
        order.put("repeated", pairs(one.order.repeated));
        order.put("absent", static_cast<std::int64_t>(one.order.absent));
        order.put("twins", std::move(twins));
        order.put("discs", static_cast<std::int64_t>(one.order.discs));
        made.put("order", std::move(order));
    }

    return made;
}

// What `record` keeps of what the disk said (`recognized_saved`), or none for what is not that,
// or for an entry that waits (it was never recognized).
std::optional<Recognized> recognized_read(const tal::json::Value& record) {
    if (record.kind() != tal::json::Kind::object) return std::nullopt;

    const std::optional<std::int64_t> standing = number_at(record, "standing");
    const tal::json::Value* name = record.find("name");

    if (!standing || *standing <= static_cast<std::int64_t>(Standing::waiting) || *standing > static_cast<std::int64_t>(Standing::unknown)) return std::nullopt;

    if (name == nullptr || name->kind() != tal::json::Kind::object) return std::nullopt;

    Recognized made;

    made.standing = static_cast<Standing>(*standing);
    made.name.title = text_at(*name, "title");
    made.name.year = small_at(*name, "year");
    made.name.last_year = small_at(*name, "last_year");
    made.name.season = small_at(*name, "season");
    made.name.episode = small_at(*name, "episode");
    made.name.episode_title = text_at(*name, "episode_title");
    made.name.part = small_at(*name, "part");
    made.name.tail = text_at(*name, "tail");
    made.name.dated = yes_at(*name, "dated");
    made.name.episodic = yes_at(*name, "episodic");
    made.name.last_episode = small_at(*name, "last_episode");
    made.name.edition = text_at(*name, "edition");

    if (const tal::json::Value* also = name->find("also"); also != nullptr && also->kind() == tal::json::Kind::array)
        for (std::size_t at = 0; at < also->size(); ++at)
            if (also->at(at).kind() == tal::json::Kind::string) made.name.also.push_back(also->at(at).string());
    made.now = text_at(record, "now");
    made.target = text_at(record, "target");
    made.length = text_at(record, "length");
    made.episodes = static_cast<std::size_t>(std::max<std::int64_t>(number_at(record, "episodes").value_or(0), 0));

    if (const tal::json::Value* seasons = record.find("seasons"); seasons != nullptr && seasons->kind() == tal::json::Kind::array)
        for (std::size_t at = 0; at < seasons->size(); ++at)
            if (seasons->at(at).kind() == tal::json::Kind::integer && seasons->at(at).integer() >= 0 && seasons->at(at).integer() < 10000)
                made.seasons.push_back(static_cast<int>(seasons->at(at).integer()));

    if (const std::optional<std::int64_t> runtime = number_at(record, "runtime")) made.runtime = std::chrono::minutes{*runtime};

    if (const std::optional<std::int64_t> duration = number_at(record, "duration")) made.duration = std::chrono::seconds{*duration};

    made.described_year = small_at(record, "described_year");
    made.edition = yes_at(record, "edition");
    made.misdescribed = text_at(record, "misdescribed");

    if (const tal::json::Value* known = record.find("known"); known != nullptr && known->kind() == tal::json::Kind::array)
        for (std::size_t at = 0; at < known->size(); ++at)
            if (known->at(at).kind() == tal::json::Kind::object) made.known.push_back(Identity{text_at(known->at(at), "kind"), text_at(known->at(at), "id")});

    if (const tal::json::Value* inside = record.find("inside"); inside != nullptr && inside->kind() == tal::json::Kind::array)
        for (std::size_t at = 0; at < inside->size(); ++at) {
            const tal::json::Value& pair = inside->at(at);

            if (pair.kind() == tal::json::Kind::array && pair.size() == 2 && pair.at(0).kind() == tal::json::Kind::string && pair.at(1).kind() == tal::json::Kind::string)
                made.inside.emplace_back(pair.at(0).string(), pair.at(1).string());
        }

    made.albums = static_cast<std::size_t>(std::max<std::int64_t>(number_at(record, "albums").value_or(0), 0));
    made.artist = text_at(record, "artist");

    if (const tal::json::Value* book = record.find("book"); book != nullptr && book->kind() == tal::json::Kind::object) {
        made.book = ShelvedBook{text_at(*book, "series"), text_at(*book, "volume"), text_at(*book, "narrator"), text_at(*book, "folder"), text_at(*book, "stem"), yes_at(*book, "described"), yes_at(*book, "torn")};

        if (const tal::json::Value* tags = book->find("tags"); tags != nullptr && tags->kind() == tal::json::Kind::array)
            for (std::size_t at = 0; at < tags->size(); ++at)
                if (tags->at(at).kind() == tal::json::Kind::object) made.book->tags.push_back(tags_read(tags->at(at)));
    }

    if (const tal::json::Value* comics = record.find("comics"); comics != nullptr && comics->kind() == tal::json::Kind::object) made.comics = comics_kept(*comics);

    made.format = text_at(record, "format");

    if (const tal::json::Value* order = record.find("order"); order != nullptr && order->kind() == tal::json::Kind::object) {
        const auto pairs = [order](std::string_view key, std::vector<std::pair<int, int>>& into) {
            const tal::json::Value* list = order->find(key);

            for (std::size_t at = 0; list != nullptr && list->kind() == tal::json::Kind::array && at < list->size(); ++at) {
                const tal::json::Value& pair = list->at(at);

                if (pair.kind() == tal::json::Kind::array && pair.size() == 2 && pair.at(0).kind() == tal::json::Kind::integer && pair.at(1).kind() == tal::json::Kind::integer)
                    into.emplace_back(static_cast<int>(pair.at(0).integer()), static_cast<int>(pair.at(1).integer()));
            }
        };

        made.order.absent = static_cast<std::size_t>(std::max<std::int64_t>(number_at(*order, "absent").value_or(0), 0));
        pairs("missing", made.order.missing);
        pairs("repeated", made.order.repeated);
        made.order.discs = small_at(*order, "discs").value_or(1);

        if (const tal::json::Value* twins = order->find("twins"); twins != nullptr && twins->kind() == tal::json::Kind::array)
            for (std::size_t at = 0; at < twins->size(); ++at)
                if (twins->at(at).kind() == tal::json::Kind::object)
                    made.order.twins.push_back(TrackTwin{text_at(twins->at(at), "title"), text_at(twins->at(at), "better"), text_at(twins->at(at), "worse"), yes_at(twins->at(at), "lossless")});
    }

    return made;
}

// The glimpse of `entry` of the library at `root` as it stands now: its place under the library,
// whether it is a folder, its size and time of change; nothing recognized yet.
Glimpse glimpsed(const tal::Path& root, const tal::fs::Entry& entry) {
    Glimpse made;

    made.place = under(root, entry.where);
    made.folder = entry.type == tal::fs::Type::folder;
    made.size = made.folder ? 0 : entry.size;
    made.modified = changed_at(entry);

    return made;
}

// The folder `folder` read beneath an entry of the library at `root`, as it stood then: its place
// under the library (whole when it lies outside) and its time of change.
FolderStamp folder_stamp(const tal::Path& root, const tal::fs::Entry& folder) { return FolderStamp{under(root, folder.where), changed_at(folder)}; }

// Whether the folders `beneath` (`folder_stamp`) of the library at `root` of `files` are still as
// they stood: the folders they lie in are listed, each once, so that a share answers for all the
// folders in one at a time. Not when one of those cannot be listed.
tal::Task<bool> same_beneath(tal::Port<tal::fs::Files> files, tal::Path root, std::vector<FolderStamp> beneath) {
    std::map<std::string, std::vector<const FolderStamp*>> held;

    for (const FolderStamp& one : beneath) {
        const tal::Path whole{one.place};

        held[(whole.absolute() ? whole : root / one.place).parent().text()].push_back(&one);
    }

    for (const auto& [folder, stamps] : held) {
        std::map<std::string, std::int64_t> now;

        try {
            const tal::Path place{folder};

            for (const tal::fs::Entry& one : co_await files->list(place)) now[under(root, one.where)] = changed_at(one);
        } catch (const tal::Trouble&) {
            co_return false;
        }

        for (const FolderStamp* one : stamps)
            if (const auto found = now.find(one->place); found == now.end() || found->second != one->modified) co_return false;
    }

    co_return true;
}

// What the disk said of the entries of the library at `root` of `files`, of the kind and for the
// server of `library` (of memories, for its layout and names), read once asked (`read`).
Seen::Seen(tal::Port<tal::fs::Files> files, tal::Path root, Library library) : files_(std::move(files)), root_(std::move(root)), library_(library) {}

// Reads what the library's file holds, the first time it is asked; a file that is not there, not
// one of glimpses, or one of another kind of library or another server (of films, another titling;
// of memories, another layout or naming), gives none (what is seen
// is a cache of what the disk says, read again whenever it is not there).
tal::Task<void> Seen::read() {
    if (read_) co_return;

    read_ = true;
    held_ = co_await on_disk();
}

// What was seen of the entry `now` stands for, when it is still as it was then: the same place,
// kind, size and time of change; else none.
const Glimpse* Seen::of(const Glimpse& now) const {
    const auto found = held_.find(now.place);

    if (found == held_.end()) return nullptr;

    const Glimpse& kept = found->second;

    return kept.folder == now.folder && kept.size == now.size && kept.modified == now.modified ? &kept : nullptr;
}

// Keeps `one` in place of what was seen at its place; written by `write`.
void Seen::keep(Glimpse one) {
    const std::string place = one.place;

    changed_.insert(place);
    held_[place] = std::move(one);
}

// Writes what was kept anew to the library's file, one write at a time: one asked while another
// goes is made once that one is done, with what was kept meanwhile (`write_changes`).
tal::Task<void> Seen::write() {
    if (writing_) {
        again_ = true;

        co_return;
    }

    writing_ = true;

    try {
        do {
            again_ = false;
            co_await write_changes();
        } while (again_);
    } catch (...) {
        writing_ = false;
        throw;
    }

    writing_ = false;
}

// Writes what was kept since the last write: the file read again first, what another twa wrote
// meanwhile kept beside this, this twa's own over theirs at the same places; beside the file first
// and then renamed onto it, so a write cut short leaves the one there was. What is kept while it
// writes stays to be written; what it could not write too.
tal::Task<void> Seen::write_changes() {
    if (changed_.empty()) co_return;

    const std::set<std::string> places = std::move(changed_);

    changed_.clear();

    try {
        std::map<std::string, Glimpse> merged = co_await on_disk();

        for (const std::string& place : places)
            if (const auto mine = held_.find(place); mine != held_.end()) merged[place] = mine->second;

        for (const auto& [place, one] : held_)
            if (changed_.contains(place)) merged[place] = one;

        tal::json::Value list = tal::json::Value::array();

        for (const auto& [place, one] : merged) list.push(glimpse_saved(one));

        tal::json::Value record = tal::json::Value::object();

        record.put("version", version_for(library_));
        record.put("holding", static_cast<std::int64_t>(library_.holding));
        record.put("server", static_cast<std::int64_t>(library_.server));
        record.put("layout", static_cast<std::int64_t>(library_.layout));
        record.put("dated_names", library_.dated_names);
        record.put("titling", static_cast<std::int64_t>(library_.titling));
        record.put("seen", std::move(list));

        const tal::Path file = seen_file(root_);

        co_await files_->make(file.parent());
        co_await files_->write(file, tal::bytes(tal::json::written(record, false)), tal::fs::Writing{tal::fs::Conflict::replace, true});

        for (auto& [place, one] : merged)
            if (!changed_.contains(place)) held_[place] = std::move(one);
    } catch (...) {
        changed_.insert(places.begin(), places.end());
        throw;
    }
}

// What the library's file holds now; none when there is none, it is not one, or it was written
// by another version of it (what the disk says has grown since) or for another kind of library or
// another server (of films, titled otherwise; of memories, laid out or named otherwise).
tal::Task<std::map<std::string, Glimpse>> Seen::on_disk() const {
    std::map<std::string, Glimpse> made;
    tal::json::Value record;

    try {
        const std::optional<tal::Bytes> bytes = co_await files_->read(seen_file(root_));

        if (!bytes) co_return made;

        record = tal::json::parsed(tal::text::of(*bytes), seen_limits);
    } catch (const tal::Trouble&) {
        co_return made;
    }

    if (record.kind() != tal::json::Kind::object || number_at(record, "version") != version_for(library_)) co_return made;

    if (number_at(record, "holding") != static_cast<std::int64_t>(library_.holding) || number_at(record, "server") != static_cast<std::int64_t>(library_.server)) co_return made;

    if (library_.holding == Holding::films && number_at(record, "titling") != static_cast<std::int64_t>(library_.titling)) co_return made;

    if (library_.holding == Holding::memories && (number_at(record, "layout") != static_cast<std::int64_t>(library_.layout) || yes_at(record, "dated_names") != library_.dated_names)) co_return made;

    const tal::json::Value* list = record.find("seen");

    for (std::size_t at = 0; list != nullptr && list->kind() == tal::json::Kind::array && at < list->size(); ++at)
        if (std::optional<Glimpse> one = glimpse_read(list->at(at))) made[one->place] = std::move(*one);

    co_return made;
}

}
