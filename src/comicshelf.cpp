#include "comicshelf.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <map>
#include <regex>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

#include "tal/archive.hpp"
#include "tal/meta.hpp"
#include "tal/pixels.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "comicfiles.hpp"
#include "said.hpp"

// Comics on the disk: read out of files and folders, laid out in the folders of their series, and
// put together into what a library shows of a series. An archive is read by what it is, whatever
// its ending says (many a .cbr is a zip), and only as far as its table and its ComicInfo.xml.

namespace twa {

namespace {

// Whether `one` is a folder or a link to one.
bool folder_like(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// How deep below an entry comics are looked for.
constexpr int deepest = 4;

// The folder of the longest name of a series of `folders` the name `name` of a file begins with, as
// words are compared; empty when none.
std::string folder_begun(std::string_view name, const SeriesFolders& folders) {
    const std::string key = series_key(name);
    std::string made;
    std::size_t longest = 0;

    for (const auto& [series, all] : folders)
        if (series.size() > longest && key.size() > series.size() && key.starts_with(series) && !all.empty()) {
            made = all.front().name;
            longest = series.size();
        }

    return made;
}

// How large the first page of a comic may be to be its cover.
constexpr std::uint64_t most_covering = std::uint64_t{32} << 20;

// How much of a page is read for its size.
constexpr std::size_t page_glance = std::size_t{64} << 10;

// The comic in the file `entry`, `folder` the name of the series its folder is of; none for a
// plain archive that is no comic: the pictures in it are not most of its files. One that cannot be
// opened, or has no pages, is broken.
tal::Task<std::optional<ComicFound>> comic_read(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, std::string folder, int now) {
    const bool sure = comic_bound(entry.where.name());
    ComicFound made;

    made.entry = entry;
    made.ending = tal::text::lowered(entry.where.extension());
    made.comic = comic_named(entry.where.stem(), folder, now);

    made.sealed = true;

    if (made.ending == "pdf") {
        try {
            const tal::meta::Description told = co_await tal::meta::described(entry.where, files);

            if (told.document) made.pages = told.document->pages;
        } catch (const tal::Trouble&) {
        }

        co_return made;
    }

    try {
        const std::optional<Unbound> opened = co_await comic_opened(files, entry.where);

        if (!opened) co_return sure ? std::optional<ComicFound>{std::move(made)} : std::nullopt;

        std::size_t others = 0;
        std::optional<std::size_t> told;

        for (std::size_t at = 0; at < opened->listed->members.size(); ++at) {
            const tal::archive::Member& one = opened->listed->members[at];

            if (one.type != tal::fs::Type::file) continue;

            if (paged(one)) ++made.pages;
            else ++others;

            if (describes(one)) told = at;
        }

        if (!sure && made.pages <= others) co_return std::nullopt;

        made.ending = opened->ending;
        made.broken = made.pages == 0;
        made.sealed = !rewritable(*opened->listed);

        if (told) {
            std::vector<std::size_t> wanted;

            wanted.push_back(*told);

            const std::map<std::size_t, tal::Bytes> read = co_await members_read(*opened, std::move(wanted), most_told);

            if (const auto held = read.find(*told); held != read.end())
                if (const std::optional<ComicTold> said_so = comic_told(tal::text::of(held->second), now)) {
                    made.comic = agreed(std::move(made.comic), *said_so, volume_marked(entry.where.stem()));
                    made.manga = said_so->manga();
                    made.told = *said_so;
                }
        }
    } catch (const tal::Trouble& why) {
        if (!sure) co_return std::nullopt;

        made.broken = why.kind() == tal::Kind::malformed;
    }

    co_return made;
}

// Whether the folder `name` in that of a series only sorts what is in it ("Specials", "Tom 1",
// "CBZ"), so that its series is that of the folder above.
bool sorting(std::string_view name) {
    static const std::regex plain{R"(^\s*(?:specials?|extras?|dodatki|annuals?|(?:tomy?|vol(?:ume)?s?|v|t|zeszyty?|issues?|chapters?)?[\s.]*\d*(?:\s*-\s*\d+)?|cb[zr7t]|skany?|scans?|komiksy?|comics?|manga)\s*$)",
                                  std::regex::icase};

    return name.size() < 64 && std::regex_match(std::string{name}, plain);
}

// The comics in the folder `folder`, `series` the name of the series the folder above it is of, as
// `comics_read` tells, to the depth `depth` more.
tal::Task<ComicsFound> folder_read(tal::Port<tal::fs::Files> files, tal::Path folder, std::string series, int now, int depth, std::vector<tal::fs::Entry>& folders) {
    const std::vector<tal::fs::Entry> inside = co_await files->list(folder);
    const std::string its = sorting(folder.name()) && !series.empty() ? series : std::string{folder.name()};
    ComicsFound made;
    std::vector<tal::fs::Entry> inner;

    for (const tal::fs::Entry& one : inside) {
        const std::string_view name = one.where.name();

        if (name == den || name == aside) continue;

        if (folder_like(one)) {
            inner.push_back(one);

            continue;
        }

        std::optional<ComicFound> found;

        if (comic(name)) found = co_await comic_read(files, one, its, now);

        if (found) made.all.push_back(std::move(*found));
        else made.rest.push_back(one);

        if (page(name)) ++made.scans;
    }

    // Beside the numbered comics of the series of the folder, one of another name without a number
    // is of it too, only which one is not said.
    const std::string key = series_key(series_named(its, now).series);
    const bool numbered = std::any_of(made.all.begin(), made.all.end(), [&key](const ComicFound& one) { return one.comic.form != ComicForm::alone && series_key(one.comic.series) == key; });

    for (ComicFound& one : made.all) {
        if (!numbered || one.comic.form != ComicForm::alone || series_key(one.comic.series) == key) continue;

        one.comic.title = std::exchange(one.comic.series, series_named(its, now).series);
        one.guessed = true;
    }

    if (depth > 0)
        for (const tal::fs::Entry& one : inner) {
            folders.push_back(one);

            ComicsFound deeper = co_await folder_read(files, one.where, its, now, depth - 1, folders);

            if (deeper.all.empty()) {
                made.rest.push_back(one);
                made.scans += deeper.scans;

                continue;
            }

            made.all.insert(made.all.end(), std::make_move_iterator(deeper.all.begin()), std::make_move_iterator(deeper.all.end()));
            made.rest.insert(made.rest.end(), std::make_move_iterator(deeper.rest.begin()), std::make_move_iterator(deeper.rest.end()));
        }

    co_return made;
}

// `name` without the year in curly brackets at its end.
std::string_view undated(std::string_view name) {
    const std::size_t at = name.rfind(" {");

    return at != std::string_view::npos && name.size() == at + 7 && name.back() == '}' ? name.substr(0, at) : name;
}

// The first component of the path `place`.
std::string first_of(const std::string& place) { return place.substr(0, place.find('/')); }

// The places of the comics `all`, each in the folder of `folders` for it (none: it goes nowhere),
// no two one place: of more of one number the one that lies there already keeps it, and the others
// go beside it with " (2)" and on (`untaken`), as they are where they have that already.
void place(std::vector<ShelvedVolume>& all, const std::vector<std::string>& folders) {
    std::set<std::string> taken;
    std::vector<std::string> plain(all.size());

    for (std::size_t at = 0; at < all.size(); ++at) {
        if (folders[at].empty()) continue;

        const ComicPlace its = comic_placed(all[at].comic, folders[at]);

        plain[at] = its.folder + "/" + its.stem + "." + (all[at].cbz ? std::string{"cbz"} : tal::text::lowered(all[at].format));

        if (all[at].from == plain[at]) all[at].to = untaken(plain[at], taken);
    }

    const auto beside = [&taken](const std::string& from, const std::string& to) {
        const std::size_t dot = to.rfind('.');
        const std::size_t ending = to.size() - dot;

        if (!taken.contains(tal::text::lowered(to)) || from.size() < to.size() + 4 || from.compare(0, dot + 2, to.substr(0, dot) + " (") != 0 || from.compare(from.size() - ending - 1, ending + 1, ")" + to.substr(dot)) != 0) return false;

        const std::string number = from.substr(dot + 2, from.size() - ending - dot - 3);

        return !number.empty() && std::all_of(number.begin(), number.end(), [](char one) { return one >= '0' && one <= '9'; });
    };

    for (std::size_t at = 0; at < all.size(); ++at)
        if (!plain[at].empty() && all[at].from != plain[at]) all[at].to = untaken(beside(all[at].from, plain[at]) ? all[at].from : plain[at], taken);
}

// `text` in capitals, of letters without marks.
std::string capitals(std::string text) {
    for (char& one : text)
        if (one >= 'a' && one <= 'z') one = static_cast<char>(one - 'a' + 'A');

    return text;
}

// Whether `one` comes before `other` in its series: volumes, issues, specials, each by number.
bool before(const ShelvedVolume& one, const ShelvedVolume& other) {
    static const tal::text::Collation collation;

    if (one.comic.form != other.comic.form) return one.comic.form < other.comic.form;

    return collation.compare(one.comic.within + " " + one.comic.number, other.comic.within + " " + other.comic.number) == std::strong_ordering::less;
}

}

// The place `to` of a comic, with " (2)" and on before its ending while it is `taken` (any case),
// taken from now on.
std::string untaken(std::string to, std::set<std::string>& taken) {
    const std::size_t dot = to.rfind('.');
    std::string made = to;

    for (int number = 2; !taken.insert(tal::text::lowered(made)).second; ++number) made = to.substr(0, dot) + " (" + std::to_string(number) + ")" + to.substr(dot);

    return made;
}

// The comics `known` holds, without where they lie.
std::vector<Comic> comics_of(const Recognized& known) {
    std::vector<Comic> made;

    if (known.comics)
        for (const ShelvedVolume& one : known.comics->all) made.push_back(one.comic);

    return made;
}

// What the comics `known` of one series say of it to the sources (`comics_judged`).
ComicClues comic_clues(const Recognized& known) {
    ComicClues made;

    if (!known.comics || known.comics->all.empty()) return made;

    made.held = comics_of(known);
    made.series = made.held.front().series;
    made.began = made.held.front().began;
    made.manga = std::any_of(known.comics->all.begin(), known.comics->all.end(), [](const ShelvedVolume& one) { return one.manga; });

    return made;
}

// What a decision about the comic at `place` in the library is kept by.
std::string comic_decision_key(const std::string& place) { return "comic:" + tal::text::folded(place); }

// The comics of `entry`, a file or a folder, `above` it the names of the folders it lies in under
// the library, the outermost first (none outside one): a file is a comic of its own; a folder holds
// those right in it and in the folders in it. Each is what its ComicInfo.xml says, then its name,
// then the folder of its series. What else lies there comes too, with how many pictures lie loose:
// scans not bound yet. The folders read come into `folders`.
tal::Task<ComicsFound> comics_read(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, std::vector<std::string> above, int now, std::vector<tal::fs::Entry>& folders) {
    std::string series;

    for (const std::string& one : above)
        if (series.empty() || !sorting(one)) series = one;

    if (folder_like(entry)) co_return co_await folder_read(files, entry.where, std::move(series), now, deepest, folders);

    ComicsFound made;

    if (comic(entry.where.name()))
        if (std::optional<ComicFound> one = co_await comic_read(files, entry, std::move(series), now)) made.all.push_back(std::move(*one));

    co_return made;
}

// The folders at the root `root` of a library of comics by the series they are of (`series_key`):
// each with the year its series began in where its name says it, clean when it is named as twa
// names it.
tal::Task<SeriesFolders> series_folders(tal::Port<tal::fs::Files> files, tal::Path root, int now) {
    SeriesFolders made;

    for (const tal::fs::Entry& one : co_await files->list(root)) {
        const std::string name{one.where.name()};

        if (!folder_like(one) || name == den || name == aside) continue;

        const Comic its = series_named(name, now);
        const std::string key = series_key(its.series);

        made[key].push_back(SeriesFolder{name, its.began, series_key(undated(name)) == key, its.began.has_value()});
    }

    co_return made;
}

// The folder of the library the comic `one` goes into: the one of its series there, a clean one,
// that began when it says, else one that does not say when, else a new one, which says the year
// when another series of that name has a folder. One that does not know when its series began goes
// into the folder without a year, or the only one.
std::string folder_among(const Comic& one, const SeriesFolders& folders) {
    const auto found = folders.find(series_key(one.series));

    if (found == folders.end()) return comic_folder(one, false);

    const std::vector<SeriesFolder>& all = found->second;
    const SeriesFolder* open = nullptr;
    bool other = false;

    for (const SeriesFolder& its : all) {
        other = other || (its.began && one.began && its.began != one.began);

        if (!its.clean) continue;

        if (its.began && its.began == one.began) return its.name;

        if ((!its.began || !one.began) && (open == nullptr || (open->began && !its.began))) open = &its;
    }

    if (open != nullptr) return open->name;

    return comic_folder(one, other);
}

// The folder of the library at `root` the comic `one` goes into (`folder_among` of `folders`).
// Where it depends on when the series of a folder began, which its name does not say, a comic in it
// is asked.
tal::Task<std::string> comic_home(tal::Port<tal::fs::Files> files, tal::Path root, Comic one, std::shared_ptr<SeriesFolders> folders, int now) {
    const std::string key = series_key(one.series);

    if (one.began && folders->contains(key)) {
        const std::size_t many = folders->at(key).size();

        for (std::size_t at = 0; at < many; ++at) {
            if (folders->at(key)[at].asked) continue;

            const std::string name = folders->at(key)[at].name;
            std::optional<int> began;

            try {
                const std::vector<tal::fs::Entry> inside = co_await files->list(root / name);
                const auto first = std::find_if(inside.begin(), inside.end(), [](const tal::fs::Entry& other) { return !folder_like(other) && comic_bound(other.where.name()); });

                if (first != inside.end())
                    if (const std::optional<ComicFound> read = co_await comic_read(files, *first, name, now)) began = read->comic.began;
            } catch (const tal::Trouble&) {
            }

            // Noted only once it is known: another comic of the series read meanwhile asks for
            // itself.
            folders->at(key)[at].began = began;
            folders->at(key)[at].asked = true;
        }
    }

    co_return folder_among(one, *folders);
}

// What a library shows of `comics`, those of the entry at `now` (its place under the library, or
// its whole path outside), a folder of them when `foldered`: of one comic its title, its number and
// its pages; of a series how many there are; of several series how many of those. In place when
// every file is where it is to be, to be moved otherwise; to be decided when nothing says which
// series it is or which comic of it, or when it cannot be opened.
Recognized comics_shelved(std::string now, bool foldered, ShelvedComics comics) {
    Recognized made;
    std::set<std::string> series;
    std::set<std::string> formats;
    bool still = true;
    bool open = false;

    std::stable_sort(comics.all.begin(), comics.all.end(), before);
    made.now = std::move(now);

    for (const ShelvedVolume& one : comics.all) {
        series.insert(tal::text::folded(first_of(one.to)));
        open = open || one.guessed || one.comic.series.empty() || (!foldered && one.broken);

        if (formats.insert(one.format).second) made.format += (made.format.empty() ? "" : ", ") + one.format;
    }

    if (comics.all.empty()) {
        made.comics = std::move(comics);

        return made;
    }

    const Comic& first = comics.all.front().comic;
    const std::size_t many = comics.all.size();
    const bool issues = std::all_of(comics.all.begin(), comics.all.end(), [](const ShelvedVolume& one) { return one.comic.form == ComicForm::issue; });

    for (const ShelvedVolume& one : comics.all)
        if (!one.to.empty()) made.inside.emplace_back(one.from, one.to);

    if (series.size() == 1) made.inside.insert(made.inside.end(), comics.rest.begin(), comics.rest.end());

    for (const auto& [from, to] : made.inside) still = still && from == to;

    if (series.size() > 1) {
        made.name.title = std::string{tal::Path{made.now}.name()};
        made.albums = series.size();
        made.length = said::comics::series(series.size(), std::to_string(series.size()));
    } else if (foldered) {
        made.name.title = first.series;

        if (many == 1) made.name.year = first.year;

        made.length = issues ? said::comics::issues(many, std::to_string(many)) : said::comics::volumes(many, std::to_string(many));
        made.target = first_of(comics.all.front().to);
    } else {
        made.name.title = first.title.empty() ? first.series : first.title;
        made.name.year = first.year;

        if (const std::size_t pages = comics.all.front().pages; pages > 0) made.length = said::comics::pages(pages, std::to_string(pages));

        made.target = comics.all.front().to;
    }

    made.standing = open ? Standing::deciding : still ? Standing::placed : Standing::moving;
    made.comics = std::move(comics);

    return made;
}

// `found`, comics of the library at `root`, those the person named there before under the names
// they gave (`decisions`, `comic_decision_key`), whatever their files say.
ComicsFound comics_decided(ComicsFound found, const tal::Path& root, const Decisions& decisions, int now) {
    if (decisions.empty()) return found;

    for (ComicFound& one : found.all) {
        const auto decided = decisions.find(comic_decision_key(under(root, one.entry.where)));

        if (decided == decisions.end()) continue;

        if (std::optional<Comic> as = comic_typed(decided->second.title, now)) {
            one.comic = std::move(*as);
            one.guessed = false;
            one.decided = true;
        }
    }

    return found;
}

// What the disk says of `entry` in the library of comics at `root`, `found` what was read of it,
// each comic in the folder of its series (`comic_home`, `folders`); one named as a comic of a
// series the library has ("Thorgal - Ponad Krainą Cieni") is of it, only which one is not said. A
// folder of loose pictures goes as one CBZ, to be decided until the person names it; anything else
// without a comic is unknown. An archive of another kind goes as a CBZ too where the library
// turns them into those (`converting`).
tal::Task<Recognized> comics_recognized(tal::Port<tal::fs::Files> files, tal::Path root, tal::fs::Entry entry, ComicsFound found, std::shared_ptr<SeriesFolders> folders, bool converting, int now) {
    const std::string its = under(root, entry.where);
    const bool foldered = folder_like(entry);
    ShelvedComics comics;
    std::vector<std::string> homes;

    comics.scans = found.scans;

    if (found.all.empty()) {
        if (found.scans == 0) co_return Recognized{Standing::unknown};

        ShelvedVolume volume;

        volume.comic = comic_named(entry.where.name(), {}, now);
        volume.from = its;
        volume.format = "CBZ";
        volume.pages = found.scans;
        volume.guessed = true;
        volume.scans = true;

        const std::string folder = volume.comic.series.empty() ? std::string{} : co_await comic_home(files, root, volume.comic, folders, now);

        homes.push_back(folder);
        comics.all.push_back(std::move(volume));
        place(comics.all, homes);

        co_return comics_shelved(its, false, std::move(comics));
    }

    for (ComicFound& one : found.all) {
        ShelvedVolume volume{std::move(one.comic), under(root, one.entry.where), {}, capitals(one.ending), one.pages, one.broken, one.guessed, one.manga, one.sealed, false, converting && !one.sealed && !one.broken && one.ending != "cbz", one.entry.size, std::move(one.told)};
        Comic& comic = volume.comic;

        // "Thorgal 3 Trzech starców" is of the series the library has, and has a number then.
        if (!one.decided && !foldered && comic.form == ComicForm::alone && comic == comic_named(one.entry.where.stem(), {}, now))
            if (const std::string home = folder_begun(one.entry.where.stem(), *folders); !home.empty())
                if (Comic of_it = comic_named(one.entry.where.stem(), home, now); of_it.form != ComicForm::alone) comic = std::move(of_it);

        if (const std::size_t dash = comic.series.find(" - "); !one.decided && comic.form == ComicForm::alone && dash != std::string::npos && folders->contains(series_key(comic.series.substr(0, dash)))) {
            comic.title = comic.series.substr(dash + 3);
            comic.series.resize(dash);
            volume.guessed = true;
        }

        if (!comic.series.empty()) {
            const std::string folder = co_await comic_home(files, root, comic, folders, now);

            // The library's own spelling of the series.
            if (std::string named = series_named(folder, now).series; series_key(named) == series_key(comic.series)) comic.series = std::move(named);

            homes.push_back(folder);
        } else {
            homes.emplace_back();
        }

        comics.all.push_back(std::move(volume));
    }

    place(comics.all, homes);

    const std::string home = first_of(comics.all.front().to);

    for (const tal::fs::Entry& one : found.rest) comics.rest.emplace_back(under(root, one.where), home + "/" + std::string{one.where.name()});

    co_return comics_shelved(its, foldered, std::move(comics));
}

// The comics `known` named `given` by hand (`comic_typed`): one of them whole; of more, only their
// series, each keeping its number and its title. None for what says no series, or names nothing.
std::optional<Recognized> comics_retitled(Recognized known, const SeriesFolders& folders, const std::string& given, int now) {
    const std::optional<Comic> as = comic_typed(given, now);

    if (!as || !known.comics || known.comics->all.empty() || known.albums > 0) return std::nullopt;

    std::vector<Comic> all = comics_of(known);

    for (Comic& one : all) {
        if (all.size() == 1) {
            one = *as;
        } else {
            one.series = as->series;
            one.began = as->began;
        }
    }

    for (ShelvedVolume& one : known.comics->all) one.guessed = false;

    Recognized made = comics_renamed(std::move(known), std::move(all), folders);

    if (made.standing == Standing::deciding) made.standing = Standing::moving;

    return made;
}

// The comics `known`, each now the one of `as` in its place, laid out anew among `folders`: one of
// which nothing said which of its series it is stays so while it has no number, and a folder of
// scans until the person names it.
Recognized comics_renamed(Recognized known, std::vector<Comic> as, const SeriesFolders& folders) {
    ShelvedComics comics = std::move(*known.comics);
    const bool foldered = known.now != comics.all.front().from;
    std::vector<std::string> homes;

    for (std::size_t at = 0; at < comics.all.size(); ++at) {
        ShelvedVolume& one = comics.all[at];

        one.guessed = one.guessed && (one.scans || as[at].form == ComicForm::alone);
        one.comic = std::move(as[at]);

        const std::string folder = one.comic.series.empty() ? std::string{} : folder_among(one.comic, folders);

        // The library's own spelling of the series.
        if (std::string named{undated(folder)}; !folder.empty() && folders.contains(series_key(named)) && series_key(named) == series_key(one.comic.series)) one.comic.series = std::move(named);

        homes.push_back(folder);
    }

    place(comics.all, homes);

    const std::string home = first_of(comics.all.front().to);

    for (auto& [from, to] : comics.rest) to = home + "/" + to.substr(to.rfind('/') + 1);

    return comics_shelved(known.now, foldered, std::move(comics));
}

// The comic `known`, a single one, beside another of its number there: with " (N)" after its name.
Recognized comics_doubled(Recognized known, int number) {
    if (!known.comics || known.comics->all.size() != 1) return known;

    std::string& to = known.comics->all.front().to;
    const std::string was = to;
    const std::size_t dot = to.rfind('.');

    to.insert(dot, " (" + std::to_string(number) + ")");

    for (auto& [from, its] : known.inside)
        if (its == was) its = to;

    if (known.target == was) known.target = to;

    return known;
}

// Whether `known` is a folder of scans the person has not named yet: it goes nowhere until then.
bool unnamed_scans(const Recognized& known) { return known.comics && known.albums == 0 && !known.comics->all.empty() && known.comics->all.front().scans && known.comics->all.front().guessed; }

// What `known` is headed by: "Thorgal, tom 3 – Trzech starców z krainy Aran", "Naruto · tomy 1–4";
// a folder of scans not named yet by its own name.
std::string comics_titled(const Recognized& known) {
    if (!known.comics || known.comics->all.empty() || known.albums > 0) return known.name.title;

    if (unnamed_scans(known)) return std::string{tal::Path{known.now}.name()};

    const std::vector<Comic> all = comics_of(known);
    const std::string numbers = numbers_said(all);
    const std::string& title = all.front().title;

    return all.front().series + (numbers.empty() ? std::string{} : " · " + numbers) + (all.size() > 1 || title.empty() ? std::string{} : " – " + title);
}

// The comics in the folder `folder` of the library at `root`, as their names say, none read.
tal::Task<std::vector<ShelvedVolume>> volumes_there(tal::Port<tal::fs::Files> files, tal::Path root, std::string folder, int now) {
    std::vector<ShelvedVolume> made;

    try {
        for (const tal::fs::Entry& one : co_await files->list(root / folder)) {
            if (folder_like(one) || !comic(one.where.name())) continue;

            const std::string place = under(root, one.where);

            made.push_back(ShelvedVolume{comic_named(one.where.stem(), folder, now), place, place, capitals(tal::text::lowered(one.where.extension())), 0, false, false, false, false, false, false, one.size, std::nullopt});
        }
    } catch (const tal::Trouble&) {
    }

    co_return made;
}

// The cover of the comic at `where`, its first page, of a folder of scans too; empty for a PDF, and
// for what cannot be opened or has none.
tal::Task<tal::Bytes> comic_cover(tal::Port<tal::fs::Files> files, tal::Path where) {
    try {
        if (!comic(where.name())) {
            const std::vector<tal::fs::Entry> scans = co_await scans_in(files, where);

            if (scans.empty() || scans.front().size > most_covering) co_return tal::Bytes{};

            const std::optional<tal::Bytes> read = co_await files->read(scans.front().where);

            co_return read.value_or(tal::Bytes{});
        }

        const std::optional<Unbound> opened = co_await comic_opened(files, where);

        if (!opened) co_return tal::Bytes{};

        const std::vector<std::size_t> pages = pages_in_order(*opened->listed);

        if (pages.empty() || opened->listed->members[pages.front()].size > most_covering) co_return tal::Bytes{};

        std::vector<std::size_t> wanted;

        wanted.push_back(pages.front());

        std::map<std::size_t, tal::Bytes> read = co_await members_read(*opened, std::move(wanted), static_cast<std::size_t>(most_covering));

        if (const auto held = read.find(pages.front()); held != read.end()) co_return std::move(held->second);
    } catch (const tal::Trouble&) {
    }

    co_return tal::Bytes{};
}

// What the ComicInfo.xml of the comic at `where` says; none without one, or where it cannot be
// read.
tal::Task<std::optional<ComicTold>> comic_info(tal::Port<tal::fs::Files> files, tal::Path where, int now) {
    try {
        const std::optional<Unbound> opened = co_await comic_opened(files, where);

        if (!opened) co_return std::nullopt;

        std::vector<std::size_t> wanted;

        for (std::size_t at = 0; at < opened->listed->members.size(); ++at)
            if (describes(opened->listed->members[at])) wanted.push_back(at);

        if (wanted.empty()) co_return std::nullopt;

        const std::map<std::size_t, tal::Bytes> read = co_await members_read(*opened, std::move(wanted), most_told);

        if (!read.empty()) co_return comic_told(tal::text::of(read.begin()->second), now);
    } catch (const tal::Trouble&) {
    }

    co_return std::nullopt;
}

// How many pages the comic at `where`, a file or a folder of scans, has and how large they are: the
// middle one in width of the first, the one half way and the last. Nothing for a PDF but its pages,
// nor for what cannot be opened.
tal::Task<ComicPages> comic_pages(tal::Port<tal::fs::Files> files, tal::Path where) {
    ComicPages made;

    try {
        if (tal::text::lowered(where.extension()) == "pdf") {
            const tal::meta::Description told = co_await tal::meta::described(where, files);

            if (told.document) made.count = told.document->pages;

            co_return made;
        }

        if (!comic(where.name())) {
            const std::vector<tal::fs::Entry> scans = co_await scans_in(files, where);
            const tal::fs::Range glance{0, page_glance};

            made.count = scans.size();

            if (scans.empty()) co_return made;

            const std::optional<tal::Bytes> read = co_await files->read(scans[scans.size() / 2].where, glance);
            const std::optional<tal::media::Size> size = read ? tal::media::size_of(*read) : std::nullopt;

            if (size) {
                made.wide = static_cast<int>(size->width);
                made.high = static_cast<int>(size->height);
            }

            co_return made;
        }

        const std::optional<Unbound> opened = co_await comic_opened(files, where);

        if (!opened) co_return made;

        const std::vector<std::size_t> pages = pages_in_order(*opened->listed);

        made.count = pages.size();

        if (pages.empty()) co_return made;

        std::vector<std::size_t> wanted;

        for (const std::size_t at : {std::size_t{0}, pages.size() / 2, pages.size() - 1})
            if (std::find(wanted.begin(), wanted.end(), pages[at]) == wanted.end()) wanted.push_back(pages[at]);

        const std::map<std::size_t, tal::Bytes> read = co_await members_read(*opened, std::move(wanted), page_glance);
        std::vector<std::pair<int, int>> sizes;

        for (const auto& [which, bytes] : read)
            if (const std::optional<tal::media::Size> size = tal::media::size_of(bytes)) sizes.emplace_back(static_cast<int>(size->width), static_cast<int>(size->height));

        std::sort(sizes.begin(), sizes.end());

        if (!sizes.empty()) std::tie(made.wide, made.high) = sizes[sizes.size() / 2];
    } catch (const tal::Trouble&) {
    }

    co_return made;
}

// The comics `entry` is, a file or the folder of a series of the library at `root`, as their card
// shows them: a file read whole (what its ComicInfo.xml says, its pages), a folder by the names in
// it, so that a long series costs one listing; none for what is no comic and for a folder that
// holds none itself.
tal::Task<std::optional<ComicThere>> comic_there(tal::Port<tal::fs::Files> files, tal::Path root, tal::fs::Entry entry, bool converting, int now) {
    if (!entry.where.within(root) || entry.where.same(root)) co_return std::nullopt;

    ComicThere made;

    if (folder_like(entry)) {
        const tal::Path above = entry.where.parent();
        ShelvedComics comics;

        comics.all = co_await volumes_there(files, above, std::string{entry.where.name()}, now);

        if (comics.all.empty()) co_return std::nullopt;

        made.first = above / comics.all.front().from;
        made.known = comics_shelved(std::string{entry.where.name()}, true, std::move(comics));
        made.first = above / made.known.comics->all.front().from;

        co_return made;
    }

    if (!comic(entry.where.name())) co_return std::nullopt;

    std::vector<std::string> names;
    std::vector<tal::fs::Entry> read;
    Decisions decisions;

    for (tal::Path up = entry.where.parent(); up.within(root) && !up.same(root); up = up.parent()) names.insert(names.begin(), std::string{up.name()});

    try {
        if (const std::optional<tal::Bytes> kept = co_await files->read(root / den / decisions_file)) decisions = decisions_read(tal::text::of(*kept));
    } catch (const tal::Trouble&) {
    }

    ComicsFound found = comics_decided(co_await comics_read(files, entry, std::move(names), now, read), root, decisions, now);

    if (found.all.empty()) co_return std::nullopt;

    SeriesFolders there = co_await series_folders(files, root, now);

    made.first = entry.where;
    made.known = co_await comics_recognized(files, root, entry, std::move(found), std::make_shared<SeriesFolders>(std::move(there)), converting, now);
    made.told = co_await comic_info(files, entry.where, now);
    made.pages = co_await comic_pages(files, entry.where);

    co_return made;
}

// The numbers of the comics `all` of one series, runs of them joined: "tomy 1–4", "tom 3", "#1–6",
// "tomy 1–3, SP1"; empty for one alone.
std::string numbers_said(const std::vector<Comic>& all) {
    std::set<int> volumes;
    std::set<int> issues;
    std::vector<std::string> others;
    const auto whole = [](const std::string& number) { return !number.empty() && std::all_of(number.begin(), number.end(), [](char one) { return one >= '0' && one <= '9'; }); };

    for (const Comic& one : all) {
        if (one.form == ComicForm::volume && whole(one.number)) volumes.insert(std::stoi(one.number));
        else if (one.form == ComicForm::issue && one.within.empty() && whole(one.number)) issues.insert(std::stoi(one.number));
        else if (one.form != ComicForm::alone) others.push_back(one.form == ComicForm::volume ? said::comics::volume(one.number) : number_said(one));
    }

    const auto runs = [](const std::set<int>& numbers) {
        std::string made;

        for (auto at = numbers.begin(); at != numbers.end();) {
            const int from = *at;
            int to = from;

            for (++at; at != numbers.end() && *at == to + 1; ++at) ++to;

            made += (made.empty() ? "" : ", ") + std::to_string(from) + (to > from ? "–" + std::to_string(to) : std::string{});
        }

        return made;
    };
    std::vector<std::string> parts;

    if (volumes.size() == 1) parts.push_back(said::comics::volume(runs(volumes)));
    else if (!volumes.empty()) parts.push_back(said::comics::volumes_of(runs(volumes)));

    if (!issues.empty()) parts.push_back("#" + runs(issues));

    constexpr std::size_t most = 3;

    for (std::size_t at = 0; at < others.size() && at < most; ++at) parts.push_back(others[at]);

    if (others.size() > most) parts.emplace_back("…");

    std::string made;

    for (const std::string& one : parts) made += (made.empty() ? "" : ", ") + one;

    return made;
}

// The name of the field `field` of a comic.
std::string comic_field_said(ComicField field) {
    switch (field) {
        case ComicField::title: return said::comics::title_field();
        case ComicField::series: return said::comics::series_field();
        case ComicField::number: return said::comics::number_field();
        case ComicField::volume: return said::comics::volume_field();
        case ComicField::format: return said::comics::format_field();
        case ComicField::year: return said::comics::year_field();
        case ComicField::writer: return said::comics::writer_row();
        case ComicField::artist: return said::comics::artist_row();
        case ComicField::translator: return said::comics::translator_row();
        case ComicField::publisher: return said::comics::publisher_row();
        case ComicField::language: return said::comics::language_row();
        case ComicField::reading: return said::comics::reading_field();
    }

    return {};
}

// `value` of the field `field` as it is shown: the direction a manga is read in by words, the rest
// as it is.
std::string field_value_said(ComicField field, const std::string& value) {
    if (field != ComicField::reading) return value;

    if (value == "YesAndRightToLeft") return said::comics::right_to_left();

    return value == "No" || value == "Yes" ? said::comics::left_to_right() : value;
}

// What the files `all` are to say otherwise, each field once in its order: what they say and are to
// say where that is one thing, else that it differs from file to file.
std::vector<ComicChange> changes_together(const std::map<std::string, std::vector<ComicChange>>& all) {
    std::map<ComicField, ComicChange> made;
    std::vector<ComicChange> listed;

    for (const auto& [place, changes] : all)
        for (const ComicChange& one : changes) {
            const auto [held, fresh] = made.emplace(one.field, one);

            if (fresh) continue;

            if (held->second.was != one.was) held->second.was = said::comics::varied();

            if (held->second.as != one.as) held->second.as = said::comics::varied();
        }

    for (auto& [field, one] : made) listed.push_back(std::move(one));

    return listed;
}

// What a series misses by its `gaps`: "brak 1, 4, 7–9"; empty when it misses nothing.
std::string gaps_said(const ComicGaps& gaps) {
    constexpr std::size_t most = 4;
    std::string numbers;
    std::size_t told = 0;

    for (const auto& [runs, sign] : std::initializer_list<std::pair<const std::vector<std::pair<int, int>>*, const char*>>{{&gaps.volumes, ""}, {&gaps.issues, "#"}})
        for (const auto& [from, to] : *runs) {
            if (told++ == most) numbers += ", …";

            if (told > most) continue;

            numbers += (numbers.empty() ? "" : ", ") + std::string{sign} + std::to_string(from) + (to > from ? "–" + std::to_string(to) : std::string{});
        }

    return numbers.empty() ? std::string{} : said::comics::missing(numbers);
}

// The numbers from `from` to `to` that a series misses, as a column shows them: "4", "5–12", "#7".
std::string gap_numbers(ComicForm form, int from, int to) { return (form == ComicForm::issue ? "#" : "") + std::to_string(from) + (to > from ? "–" + std::to_string(to) : std::string{}); }

// The row of what a series misses from the number `from` to `to`: "brak tomu 4", "brak tomów 5–12".
std::string gap_said(ComicForm form, int from, int to) {
    const std::string numbers = gap_numbers(form, from, to);

    if (form == ComicForm::issue) return to > from ? said::comics::absent_issues(numbers) : said::comics::absent_issue(numbers);

    return to > from ? said::comics::absent_volumes(numbers) : said::comics::absent_volume(numbers);
}

// What is out of order in a series by its `gaps`, in words, a chip each: what it misses and what it
// holds twice.
std::vector<std::string> unevenness_said(const ComicGaps& gaps) {
    constexpr std::size_t most = 4;
    std::vector<std::string> made;
    std::string twice;

    if (std::string missing = gaps_said(gaps); !missing.empty()) made.push_back(std::move(missing));

    for (std::size_t at = 0; at < gaps.repeated.size() && at < most; ++at) twice += (twice.empty() ? "" : ", ") + gaps.repeated[at];

    if (gaps.repeated.size() > most) twice += ", …";

    if (!twice.empty()) made.push_back(said::comics::repeated(twice));

    return made;
}

}
