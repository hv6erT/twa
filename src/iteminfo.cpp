#include "info.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/clock.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "evidence.hpp"
#include "folder.hpp"
#include "options.hpp"
#include "said.hpp"
#include "shelving.hpp"

// The item of a library in an Info card: its state, its description (NFO) changed in its rows, its
// numbers at the sources, the files that go with it, its poster and, for a series, its seasons
// with the episodes counted against a source.
namespace twa {

namespace {

// The most a poster's picture shown in the card weighs: a poster larger is not read.
constexpr std::size_t poster_bytes = std::size_t{8} << 20;

// The element of a description of Kodi that the field `one` changes; empty for another field.
std::string_view tag_of(Field one) {
    switch (one) {
        case Field::nfo_title: return "title";
        case Field::nfo_original: return "originaltitle";
        case Field::nfo_year: return "year";
        case Field::nfo_director: return "director";
        case Field::nfo_genre: return "genre";
        case Field::nfo_runtime: return "runtime";
        case Field::nfo_plot: return "plot";
        default: return {};
    }
}

// Whether the field `one` holds many values parted by commas (the directors, the genres).
bool many_valued(Field one) { return one == Field::nfo_director || one == Field::nfo_genre; }

// What a file of an item is, as its row names it.
std::string belonging_said(Belonging one) {
    switch (one) {
        case Belonging::video: return said::item::video();
        case Belonging::subtitles: return said::item::subtitles();
        case Belonging::nfo: return said::item::nfo();
        case Belonging::poster: return said::item::picture();
        case Belonging::fanart: return said::item::background();
        case Belonging::extra: return said::item::extra();
        case Belonging::other: return said::item::other();
    }

    return said::item::other();
}

// The key of the episode `number` of the season `season`, as its rows name it: "S01E02".
std::string episode_key(int season, int number) {
    char made[16];

    (void)std::snprintf(made, sizeof made, "S%02dE%02d", season, number);

    return made;
}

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

// The fields a description of `kind` shows, in order.
std::vector<Field> nfo_fields(NfoKind kind) {
    switch (kind) {
        case NfoKind::movie: return {Field::nfo_title, Field::nfo_original, Field::nfo_year, Field::nfo_director, Field::nfo_genre, Field::nfo_runtime, Field::nfo_plot};
        case NfoKind::tvshow: return {Field::nfo_title, Field::nfo_original, Field::nfo_year, Field::nfo_genre, Field::nfo_plot};
        case NfoKind::episode: return {Field::nfo_title, Field::nfo_plot};
    }

    return {};
}

// What the description `nfo` holds in the field `one`: the values of a field of many joined by
// ", "; empty for none.
std::string nfo_value(const Nfo& nfo, Field one) {
    const std::string_view tag = tag_of(one);

    return many_valued(one) ? joined(nfo.values(tag)) : nfo.value(tag);
}

// The inquiry of the sources of the library of the folder card followed, or none.
std::shared_ptr<Inquiry> InfoCard::inquiry() const {
    const FolderCard* from = source();
    const Recognition* known = from != nullptr ? from->recognition() : nullptr;

    return known != nullptr ? known->inquiry() : nullptr;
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

// The numbers of the item shown at the sources (`item_identities`), by the recognition of the
// folder card followed; none without an item.
std::vector<Identity> InfoCard::identities() const {
    if (!item_) return {};

    const FolderCard* from = source();

    return item_identities(*item_, from != nullptr ? from->recognition() : nullptr);
}

// Opens or closes the season `season` of the series shown (`Moved`).
void InfoCard::toggle_season(int season) {
    if (!open_seasons_.erase(season)) open_seasons_.insert(season);

    Moved made;

    told(made);
}

// Asks for the file `key` of the item (the path of one of its files) to be opened
// (`FileOpenAsked`), as a folder card opens it.
void InfoCard::open(const std::string& key) {
    if (!item_) return;

    for (const Companion& one : item_->files)
        if (one.where.text() == key) {
            tal::fs::Entry entry;

            entry.where = one.where;
            entry.type = one.belonging == Belonging::extra && !video(one.where.name()) ? tal::fs::Type::folder : tal::fs::Type::file;

            FileOpenAsked asked{files_, std::move(entry)};

            told(asked);

            return;
        }
}

// Asks for the posters of the item, or for its description from the sources (`ItemAsked`).
void InfoCard::ask_item(ItemAsked::What what) {
    ItemAsked made{*this, what};

    told(made);
}

// Gives the fields `fields` of the item's description the values with them, and keeps the numbers
// `known` in it, in the background (`described_anew`).
void InfoCard::describe(std::vector<std::pair<Field, std::string>> fields, std::vector<Identity> known) { writes_.run(described_anew(std::move(fields), std::move(known))); }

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

// The item of `entry` read in the background with its poster's picture (`item_read`), as long as
// nothing else is shown meanwhile (`generation`); for a series, then its episodes as the sources
// give them. The views hear `Moved` after each.
tal::Task<void> InfoCard::itemized(tal::fs::Entry entry, std::uint64_t generation) {
    tal::Task<Itemized> reading = item_read(files_, std::move(entry));
    Itemized found = co_await std::move(reading);

    if (generation != generation_) co_return;

    item_ = std::move(found.item);
    telecasts_.clear();

    tal::Bytes picture = std::move(found.poster);

    if (picture != poster_picture_) {
        poster_picture_ = std::move(picture);
        ++pictured_;
    }

    Moved made;

    told(made);

    const std::shared_ptr<Inquiry> asking = inquiry();

    if (!item_ || item_->kind != NfoKind::tvshow || asking == nullptr) co_return;

    std::vector<Telecast> got;

    try {
        got = co_await asking->telecasts(identities());
    } catch (const tal::Trouble&) {
    }

    if (generation != generation_) co_return;

    telecasts_ = std::move(got);

    Moved again;

    told(again);
}

// Writes the item's description anew with `fields` given and the numbers `known` kept in it, the
// version there was put aside so that the journal takes it back (`replaced`, `Journaled`); then
// the item is read again. A description that is no description of Kodi is not written over, nor
// is one made where the library keeps none; a write that fails says why in the row.
tal::Task<void> InfoCard::described_anew(std::vector<std::pair<Field, std::string>> fields, std::vector<Identity> known) {
    if (!item_ || fields.empty()) co_return;

    const Item item = *item_;
    const Field first = fields.front().first;
    const std::string given = fields.front().second;

    if (item.nfo_there && !item.described) {
        refused(first, given, said::item::foreign_kept());

        co_return;
    }

    if (!item.nfo_there && !item.library.nfo) {
        refused(first, given, said::item::nfo_off());

        co_return;
    }

    Nfo nfo = item.described ? *item.described : Nfo{item.kind};

    for (const auto& [field, text] : fields) {
        const std::string_view tag = tag_of(field);

        if (tag.empty()) continue;

        if (many_valued(field)) nfo.set(tag, listed(text));
        else nfo.set(tag, text);
    }

    for (const Identity& one : known) nfo.identity(one);

    std::vector<Operation::Trace> traces;
    std::string why;

    try {
        traces = co_await replaced(files_, item.root, item.nfo, tal::bytes(nfo.written()));
    } catch (const tal::Trouble& trouble) {
        why = trouble.what();
    }

    if (!why.empty()) {
        refused(first, given, why);

        co_return;
    }

    journaled(Journal::Act::rewrite, std::move(traces));
    relook();
}

// Gives the episode `key` ("S01E02") the title `title`: the file and those that go with it (of its
// name: subtitles, its description, its picture) named anew as the layout of the server names an
// episode, and the title in its description changed too; one record of the journal. A name taken
// or a disk that refuses says why in the row, what was done kept in the journal.
tal::Task<void> InfoCard::episode_named(std::string key, std::string title) {
    if (!item_) co_return;

    const Item item = *item_;
    const auto found = std::find_if(item.episodes.begin(), item.episodes.end(), [&key](const DiskEpisode& one) { return episode_key(one.season, one.number) == key; });

    if (found == item.episodes.end()) co_return;

    const tal::Path from = found->where;
    Named name = named(from, this_year(tal::Port<tal::Clock>{}));

    name.episode_title = title;

    const std::string target = placed(name, item.library.server, from.extension());
    const std::string last = target.substr(target.rfind('/') + 1);
    const tal::Path to = from.parent() / last;

    if (to.same(from)) co_return;

    const std::string old_stem{from.stem()};
    const std::string new_stem{to.stem()};
    std::vector<Operation::Trace> traces;
    std::string why;

    try {
        const std::vector<tal::fs::Entry> beside = co_await files_->list(from.parent());

        for (const tal::fs::Entry& one : beside) {
            const std::string own{one.where.name()};

            if (own.size() <= old_stem.size() || own.compare(0, old_stem.size(), old_stem) != 0) continue;

            const char after = own[old_stem.size()];

            if (after != '.' && after != '-') continue;

            const tal::Path renamed = from.parent() / (new_stem + own.substr(old_stem.size()));

            co_await files_->move(one.where, renamed);
            traces.push_back(Operation::Trace{Operation::Deed::moved, one.where, renamed, {}, {}, {}});
        }

        const tal::Path nfo = from.parent() / (new_stem + ".nfo");
        std::optional<Nfo> described;

        try {
            const tal::Bytes bytes = co_await files_->read(nfo);

            described = Nfo::read(tal::text::of(bytes));
        } catch (const tal::Trouble&) {
        }

        if (described) {
            described->set("title", title);

            const std::vector<Operation::Trace> written = co_await replaced(files_, item.root, nfo, tal::bytes(described->written()));

            traces.insert(traces.end(), written.begin(), written.end());
        }
    } catch (const tal::Trouble& trouble) {
        why = trouble.what();
    }

    if (!traces.empty()) journaled(Journal::Act::rename, std::move(traces));

    if (!why.empty()) refused(Field::episode, title, why, key);

    relook();
}

// Tells `Journaled`: the journal is to note `traces` as `act`.
void InfoCard::journaled(Journal::Act act, std::vector<Operation::Trace> traces) {
    Journaled made{act, std::move(traces)};

    told(made);
}

// The state of the item shown as the recognition of the folder card followed has it
// (`item_standing`); nothing without an item.
std::string InfoCard::standing_said() const {
    if (!item_) return {};

    const FolderCard* from = source();

    return item_standing(*item_, from != nullptr ? from->recognition() : nullptr);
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

// The rows of the item: its state (and the file it is the twin of, or the place its print says it
// had); its description, each field changing in its row where a description can be written (and
// "fill from the source" where there are numbers to ask by, "identify" to search the sources for
// it), or that its description is a
// release's; its numbers at the sources; its files; its poster; for a series its seasons, each with
// its episodes on the disk against those of the source (saying so of a season whose episodes the
// source did not give) and, open, the episodes (their titles changing in their rows) and those
// missing.
std::vector<Property> InfoCard::item_properties() const {
    std::vector<Property> made;

    if (!item_) return made;

    const Item& item = *item_;
    const FolderCard* from = source();
    const Recognition* known = from != nullptr ? from->recognition() : nullptr;
    const Recognized* one = known != nullptr && known->folder().same(item.where.parent()) ? known->of(item.where.name()) : nullptr;
    const bool writable = item.described.has_value() || (!item.nfo_there && item.library.nfo);
    const std::vector<Identity> numbers = identities();

    made.push_back(Property{Field::item, one != nullptr ? std::string{standing_sign(one->standing)} : std::string{"·"}, standing_said(), false, {}});

    if (one != nullptr && !one->twin.empty()) made.push_back(Property{Field::twin, std::string{twin_sign}, said::prints::twin(one->twin), false, {}});

    if (one != nullptr && !one->printed.empty()) made.push_back(Property{Field::twin, {}, said::prints::from(one->printed), false, {}});
    made.push_back(Property{Field::group, said::item::description(), {}, false, {}});

    if (item.nfo_there && !item.described) {
        made.push_back(Property{Field::nfo_foreign, said::item::nfo(), said::item::foreign(), false, {}});
    } else if (!item.nfo_there && !item.library.nfo) {
        made.push_back(Property{Field::nfo_foreign, said::item::nfo(), said::item::nfo_off(), false, {}});
    } else {
        if (!item.nfo_there) made.push_back(Property{Field::nfo_foreign, said::item::nfo(), said::item::nfo_made(), false, {}});

        for (const Field field : nfo_fields(item.kind)) {
            const std::string value = item.described ? nfo_value(*item.described, field) : std::string{};

            made.push_back(Property{field, field_said(field), value.empty() ? std::string{"—"} : value, writable, {}});
        }
    }

    if (writable && !numbers.empty()) made.push_back(Property{Field::nfo_fill, {}, said::item::fill(), false, {}});

    if (writable) made.push_back(Property{Field::nfo_identify, {}, said::item::identify(), false, {}});

    made.push_back(Property{Field::group, said::item::numbers(), {}, false, {}});

    for (const Identity& number : numbers) made.push_back(Property{Field::identity, source_named(number.kind), number.id, false, number.kind + ":" + number.id});

    if (numbers.empty()) made.push_back(Property{Field::identity, {}, said::item::no_numbers(), false, {}});

    made.push_back(Property{Field::group, said::item::files(), {}, false, {}});

    for (const Companion& file : item.files) made.push_back(Property{Field::companion, belonging_said(file.belonging), std::string{file.where.name()}, false, file.where.text()});

    if (item.kind != NfoKind::episode) {
        made.push_back(Property{Field::group, said::item::poster_heading(), {}, false, {}});
        made.push_back(Property{Field::poster, said::item::picture(), item.poster_there ? std::string{item.poster.name()} : said::item::no_poster(), false, {}});
    }

    if (item.kind != NfoKind::tvshow) return made;

    std::map<int, std::vector<const DiskEpisode*>> disk;
    std::map<int, std::vector<const Telecast*>> listed_by_source;
    std::set<int> seasons;
    std::set<int> unlisted;

    for (const DiskEpisode& episode : item.episodes) {
        disk[episode.season].push_back(&episode);
        seasons.insert(episode.season);
    }

    for (const Telecast& episode : telecasts_) {
        seasons.insert(episode.season);

        if (episode.number == 0) unlisted.insert(episode.season);
        else listed_by_source[episode.season].push_back(&episode);
    }

    made.push_back(Property{Field::group, said::item::seasons(), {}, false, {}});

    for (const int season : seasons) {
        const std::vector<const DiskEpisode*>& have = disk[season];
        const std::vector<const Telecast*>& listed_here = listed_by_source[season];
        std::vector<const Telecast*> missing;

        for (const Telecast* episode : listed_here)
            if (std::none_of(have.begin(), have.end(), [episode](const DiskEpisode* mine) { return mine->number == episode->number; })) missing.push_back(episode);

        const bool open_one = open_seasons_.contains(season);
        const std::string named_season = season == 0 ? said::item::specials() : "Season " + std::string(season < 10 ? "0" : "") + std::to_string(season);
        std::string value = listed_here.empty() ? std::to_string(have.size()) : said::item::counted(std::to_string(have.size()), std::to_string(listed_here.size()));

        if (unlisted.contains(season)) value += " · " + said::item::unlisted();

        if (!missing.empty()) value += " · " + said::item::missing_in(episode_key(season, missing.front()->number)) + (missing.size() > 1 ? " +" + std::to_string(missing.size() - 1) : std::string{});

        made.push_back(Property{Field::season, std::string{open_one ? "▾ " : "▸ "} + named_season, value, false, std::to_string(season)});

        if (!open_one) continue;

        for (const DiskEpisode* episode : have) {
            const std::string key = episode_key(episode->season, episode->number);
            const auto sourced = std::find_if(listed_here.begin(), listed_here.end(), [episode](const Telecast* told) { return told->number == episode->number; });

            made.push_back(Property{Field::episode, "  ✔ " + key, episode->title.empty() ? std::string{"—"} : episode->title, true, key});

            if (sourced != listed_here.end() && !(*sourced)->title.empty() && (*sourced)->title != episode->title) made.push_back(Property{Field::missing, {}, said::item::sourced((*sourced)->title), false, key});
        }

        for (const Telecast* episode : missing) {
            const std::string key = episode_key(episode->season, episode->number);

            made.push_back(Property{Field::missing, "  · " + key, said::item::absent(episode->title), false, key});
        }
    }

    return made;
}

}
