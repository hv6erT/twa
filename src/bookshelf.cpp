#include "bookshelf.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <regex>
#include <set>
#include <utility>

#include "tal/archive.hpp"
#include "tal/meta.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "said.hpp"

// The books of a library: read from the disk (the recordings of one with its discs, an e-book in
// its formats, the folders of authors and of series that hold them) and laid out, file by file, as
// the server of the library wants them.

namespace twa {

namespace {

// How deep the folders of authors and of series are gone into: an author, a series, a book, and a
// folder of a collection above them.
constexpr int deepest = 4;

// How much of a MOBI file is read for its header, and of a file beside a book at most.
constexpr std::uint64_t mobi_head = std::uint64_t{128} << 10;

constexpr std::uint64_t most_beside = std::uint64_t{1} << 20;

// How long a picture of a cover inside an EPUB may be.
constexpr std::uint64_t most_picture = std::uint64_t{32} << 20;

// Whether `one` is a folder or a link to one.
bool folder_like(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// A file of a recording: its track, and the book its tags say it is of.
struct Spoken {
    Track track;
    Book book;
};

// The value most of `all` hold (the first of them in order when some are as common), the empty ones
// passed, and how many hold it, compared by `key`.
template <typename Key>
std::pair<std::string, std::size_t> commonest_by(const std::vector<std::string>& all, Key key) {
    std::map<std::string, std::pair<std::string, std::size_t>> counted;
    std::pair<std::string, std::size_t> made;

    for (const std::string& one : all) {
        if (one.empty()) continue;

        auto& [first, many] = counted[key(one)];

        if (many++ == 0) first = one;
    }

    for (const auto& [same, one] : counted)
        if (one.second > made.second) made = one;

    return made;
}

// `title` without the number of a part at its end ("Potop cz. 2", "Potop (CD 2)", "Potop - part
// 2").
std::string unparted(const std::string& title) {
    static const std::regex part{R"(^(.*\S)[\s,\-(]+(?:cz(?:ęść|\.)?|part|pt\.?|cd|disc|disk|p(?:ł|l)yta)\s*\d{1,3}\)?$)", std::regex::icase};
    std::smatch found;

    return std::regex_match(title, found, part) ? found.str(1) : title;
}

// What the bytes of `where` say it holds, or none when they cannot be read.
tal::Task<std::optional<tal::meta::Description>> told_of(tal::Port<tal::fs::Files> files, tal::Path where) {
    try {
        co_return co_await tal::meta::described(where, files);
    } catch (const tal::Trouble&) {
    }

    co_return std::nullopt;
}

// The member of the zip `listed`, open as `file`, whose name is `name`; empty when there is none or
// it is longer than `most`.
tal::Task<tal::Bytes> member_read(std::shared_ptr<const tal::archive::Listed> listed, tal::fs::File file, std::string name, std::uint64_t most) {
    const auto found = std::find_if(listed->members.begin(), listed->members.end(), [&name](const tal::archive::Member& one) { return one.name.text() == name || one.stored == name; });
    tal::Bytes made;

    if (found == listed->members.end() || found->size > most) co_return made;

    std::vector<std::size_t> wanted;

    wanted.push_back(static_cast<std::size_t>(found - listed->members.begin()));

    const std::shared_ptr<tal::archive::Archiving> archiving = tal::archive::Archiving::builtin();
    const std::unique_ptr<tal::archive::Unpacking> unpacking = co_await archiving->unpacked(listed, file, std::move(wanted));

    if (!(co_await unpacking->next())) co_return made;

    while (std::optional<tal::Bytes> more = co_await unpacking->more()) {
        made.insert(made.end(), more->begin(), more->end());

        if (made.size() > most) co_return tal::Bytes{};
    }

    co_return made;
}

// What an EPUB holds: the file of it open, its list, the place of its package in it and what that
// says of the book.
struct Epub {
    tal::fs::File file;
    std::shared_ptr<const tal::archive::Listed> listed;
    std::string package;
    BookDescription described;
};

// The EPUB at `where` by the package its container names (`opf_read`); none for what is no EPUB.
tal::Task<std::optional<Epub>> epub_opened(tal::Port<tal::fs::Files> files, tal::Path where, int now) {
    try {
        const tal::fs::File file = co_await files->open(where, tal::fs::Mode::read);
        const std::shared_ptr<tal::archive::Archiving> archiving = tal::archive::Archiving::builtin();
        const std::shared_ptr<const tal::archive::Listed> listed = co_await archiving->listed(file, where, tal::archive::Format::zip, std::nullopt);
        const tal::Bytes container = co_await member_read(listed, file, "META-INF/container.xml", most_beside);
        const std::string package = package_named(tal::text::of(container));
        const tal::Bytes told = co_await member_read(listed, file, package, most_beside);

        if (std::optional<BookDescription> described = opf_read(tal::text::of(told), now)) co_return Epub{file, listed, package, std::move(*described)};
    } catch (const tal::Trouble&) {
    }

    co_return std::nullopt;
}

// `reference` of the package at `package` in an EPUB as the name of a member: relative to the
// folder of the package, "%20" and the like in it decoded.
std::string member_named(const std::string& package, const std::string& reference) {
    std::string made = package.substr(0, package.rfind('/') + 1);
    const auto digit = [](char one) { return one >= '0' && one <= '9' ? one - '0' : one >= 'a' && one <= 'f' ? one - 'a' + 10 : one >= 'A' && one <= 'F' ? one - 'A' + 10 : -1; };

    if (package.find('/') == std::string::npos) made.clear();

    for (std::size_t at = 0; at < reference.size(); ++at) {
        if (reference[at] == '%' && at + 2 < reference.size() && digit(reference[at + 1]) >= 0 && digit(reference[at + 2]) >= 0) {
            made += static_cast<char>(digit(reference[at + 1]) * 16 + digit(reference[at + 2]));
            at += 2;
        } else {
            made += reference[at];
        }
    }

    for (std::size_t up = made.find("/../"); up != std::string::npos; up = made.find("/../")) {
        const std::size_t before = up == 0 ? std::string::npos : made.rfind('/', up - 1);

        made.erase(before == std::string::npos ? 0 : before + 1, up + 4 - (before == std::string::npos ? 0 : before + 1));
    }

    return made;
}

// The book the e-book `where` says it is by what is inside it; an empty one when nothing does.
tal::Task<Book> ebook_told(tal::Port<tal::fs::Files> files, tal::Path where, int now) {
    const std::string ending = tal::text::lowered(where.extension());

    if (ending == "epub") {
        const std::optional<Epub> opened = co_await epub_opened(files, where, now);

        co_return opened ? opened->described.book : Book{};
    }

    if (ending == "pdf") {
        const std::optional<tal::meta::Description> told = co_await told_of(files, where);

        co_return told ? document_book(*told, now) : Book{};
    }

    try {
        const tal::fs::Range head{0, mobi_head};
        const std::optional<tal::Bytes> read = co_await files->read(where, head);

        if (read) co_return mobi_read(*read, now).value_or(Book{});
    } catch (const tal::Trouble&) {
    }

    co_return Book{};
}

// The text of the file at `where`, empty when it cannot be read.
tal::Task<std::string> text_there(tal::Port<tal::fs::Files> files, tal::Path where) {
    try {
        if (const std::optional<tal::Bytes> read = co_await files->read(where)) co_return tal::text::of(*read);
    } catch (const tal::Trouble&) {
    }

    co_return std::string{};
}

// `told`, what the files of a book say of it, under what lies `beside` them: a description twa
// wrote is the book as it was named, whatever the files say; one of another program goes before
// them, as the servers read it; the narrator of `reader.txt` only fills in. `own` says whether twa
// wrote it.
tal::Task<Book> told_beside(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> beside, Book told, int now, bool& own) {
    const std::optional<BookDescription> described = co_await description_there(files, beside, now);

    own = described && described->own && !described->book.title.empty();

    if (own) co_return described->book;

    Book made = described ? completed(described->book, told) : std::move(told);

    if (!made.narrator.empty()) co_return made;

    for (const tal::fs::Entry& one : beside)
        if (!folder_like(one) && one.size <= most_beside && tal::text::lowered(one.where.name()) == "reader.txt") {
            const std::string text = co_await text_there(files, one.where);

            made.narrator = narrator_tidied(text.substr(0, text.find_first_of("\r\n")));
        }

    co_return made;
}

// The recording at `where`: its track as its tags say it, tidied (`track_tidied`), and its book.
tal::Task<Spoken> spoken_read(tal::Port<tal::fs::Files> files, tal::Path where, int now) {
    Spoken made;

    made.track.where = where;

    if (const std::optional<tal::meta::Description> told = co_await told_of(files, where)) {
        made.track = track_of(where, *told, now);
        made.book = book_tagged(*told, now);
    }

    made.track = track_tidied(std::move(made.track));

    co_return made;
}

// What most of the recordings `all` say their book is; `torn` when fewer than three in five agree
// on its title. Titles that differ in the number of a part alone are one title (`unparted`).
Book agreed(const std::vector<Spoken>& all, bool& torn) {
    std::vector<std::string> authors;
    std::vector<std::string> titles;
    std::vector<std::string> narrators;
    std::vector<std::string> years;
    std::vector<std::string> series;

    for (const Spoken& one : all) {
        authors.push_back(one.book.author);
        titles.push_back(one.book.title);
        narrators.push_back(one.book.narrator);
        years.push_back(one.book.year ? std::to_string(*one.book.year) : std::string{});
        series.push_back(one.book.series.empty() ? std::string{} : one.book.series + "\n" + one.book.volume);
    }

    std::pair<std::string, std::size_t> title = commonest_by(titles, words_key);

    if (title.second < all.size()) {
        for (std::string& one : titles) one = unparted(one);

        title = commonest_by(titles, words_key);
    }

    Book made;
    const std::string year = commonest_by(years, words_key).first;
    const std::string placed = commonest_by(series, words_key).first;

    made.author = commonest_by(authors, author_key).first;
    made.title = title.first;
    made.narrator = commonest_by(narrators, author_key).first;

    if (!year.empty()) made.year = std::stoi(year);

    if (const std::size_t line = placed.find('\n'); line != std::string::npos) {
        made.series = placed.substr(0, line);
        made.volume = placed.substr(line + 1);
    }

    torn = title.second > 0 && title.second * 10 < all.size() * 6;

    return made;
}

// The folders `above` a book as the author and the series they name: in the library (`shelved`) as
// they are; outside it only what reads as an author counts, a folder that names him with a series
// ("Henryk Sienkiewicz - Trylogia") as the two. The author the files name (`author`) is the one.
std::vector<std::string> people_above(const std::vector<std::string>& above, const std::string& author, bool shelved, int now) {
    std::vector<std::string> made = above;

    if (made.empty()) return made;

    if (!shelved && !person_like(made.front())) {
        const Book outer = book_named(made.front(), std::vector<std::string>{}, now);
        const bool named = person_like(outer.author) || (!author.empty() && author_key(outer.author) == author_key(author));

        if (!named) {
            made.clear();
        } else {
            made.front() = outer.author;

            if (made.size() == 1) made.push_back(outer.series.empty() ? outer.title : outer.series);
        }
    }

    if (!author.empty()) {
        if (made.empty()) made.emplace_back();

        made.front() = author;
    }

    return made;
}

// The book named `name` in the folders `above` it, as its files say (`told`), completed by its name
// and by those folders; `guessed` when nothing but a folder outside the library (`shelved`) whose
// name reads as a person's names its author.
Book named_so(Book told, std::string_view name, const std::vector<std::string>& above, bool shelved, int now, bool& guessed) {
    const Book own = book_named(name, std::vector<std::string>{}, now);
    const std::string author = !told.author.empty() ? told.author : !shelved ? own.author : std::string{};
    Book made = completed(std::move(told), book_named(name, people_above(above, author, shelved, now), now));

    guessed = !shelved && author.empty() && !made.author.empty() && person_like(above.front());

    return made;
}

// The names `above` with that of a folder in them, `name`.
std::vector<std::string> beneath(std::vector<std::string> above, std::string_view name) {
    above.emplace_back(name);

    return above;
}

// The files among `entries` that go with the file at `where` by its name ("Potop.jpg" with
// "Potop.epub").
std::vector<tal::fs::Entry> going_with(const tal::Path& where, const std::vector<tal::fs::Entry>& entries) {
    const std::string stem = tal::text::lowered(where.stem());
    std::vector<tal::fs::Entry> made;

    for (const tal::fs::Entry& one : entries)
        if (!folder_like(one) && !one.where.same(where) && tal::text::lowered(one.where.stem()) == stem) made.push_back(one);

    return made;
}

// The books in the folder `folder`, `above` it the folders of the library or of what comes in: read
// as `books_read` tells, to the depth `depth` more.
tal::Task<std::vector<BookFound>> folder_read(tal::Port<tal::fs::Files> files, tal::Path folder, Holding holding, std::vector<std::string> above, bool shelved, int now, int depth,
                                              std::vector<tal::fs::Entry>& folders) {
    const std::vector<tal::fs::Entry> inside = co_await files->list(folder);
    const std::string name{folder.name()};
    std::vector<BookFound> made;
    std::vector<std::pair<tal::Path, std::optional<int>>> sounds;
    std::vector<tal::fs::Entry> readable;
    std::vector<tal::fs::Entry> rest;
    std::vector<tal::fs::Entry> inner;
    const bool recorded = holding == Holding::audiobooks;
    bool discs = false;

    for (const tal::fs::Entry& one : inside) {
        const std::string_view its = one.where.name();

        if (its == den || its == aside) continue;

        if (folder_like(one)) {
            const std::optional<int> disc = recorded ? disc_named(its) : std::nullopt;

            if (!disc) {
                inner.push_back(one);

                continue;
            }

            folders.push_back(one);

            for (const tal::fs::Entry& file : co_await files->list(one.where)) {
                if (!folder_like(file) && spoken(file.where.name())) {
                    sounds.emplace_back(file.where, disc);
                    discs = true;
                } else {
                    rest.push_back(file);
                }
            }
        } else if (recorded && spoken(its)) {
            sounds.emplace_back(one.where, std::nullopt);
        } else if (!recorded && ebook(its)) {
            readable.push_back(one);
        } else {
            rest.push_back(one);
        }
    }

    std::vector<BookFound> deeper;

    if (depth > 0)
        for (const tal::fs::Entry& one : inner) {
            folders.push_back(one);

            std::vector<BookFound> found = co_await folder_read(files, one.where, holding, beneath(above, name), shelved, now, depth - 1, folders);

            deeper.insert(deeper.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
        }

    const tal::text::Collation collation;

    std::sort(sounds.begin(), sounds.end(), [&collation](const auto& one, const auto& other) { return collation.compare(one.first.text(), other.first.text()) == std::strong_ordering::less; });
    std::sort(readable.begin(), readable.end(), [](const tal::fs::Entry& one, const tal::fs::Entry& other) { return one.where.text() < other.where.text(); });

    // Each group is a book: of recordings, all of them, or in files with chapters (M4B) those of
    // one title; of e-books, those of one author and title, or of one name.
    if (!sounds.empty()) {
        std::vector<Spoken> all;

        for (const auto& [where, disc] : sounds) {
            Spoken one = co_await spoken_read(files, where, now);

            if (!one.track.disc && disc) one.track.disc = disc;

            all.push_back(std::move(one));
        }

        std::map<std::string, std::vector<Spoken>> titled;
        const bool whole = !discs && std::all_of(all.begin(), all.end(), [](const Spoken& one) { return tal::text::lowered(one.track.where.extension()) == "m4b"; });

        for (const Spoken& one : all)
            titled[whole ? words_key(unparted(one.book.title.empty() ? book_named(one.track.where.stem(), std::vector<std::string>{}, now).title : one.book.title)) : std::string{}].push_back(one);

        const bool alone = titled.size() == 1 && deeper.empty();

        for (auto& [title, group] : titled) {
            BookFound found;

            found.book = agreed(group, found.torn);
            found.foldered = alone;
            found.where = alone ? folder : group.front().track.where;

            if (alone) {
                Book told = co_await told_beside(files, rest, std::move(found.book), now, found.own);

                found.book = named_so(std::move(told), name, above, shelved, now, found.guessed);
                found.rest = rest;
                found.rest.insert(found.rest.end(), inner.begin(), inner.end());
            } else {
                found.book = named_so(std::move(found.book), found.where.stem(), beneath(above, name), shelved, now, found.guessed);
                found.rest = going_with(found.where, rest);
            }

            for (Spoken& one : group) found.parts.push_back(std::move(one.track));

            made.push_back(std::move(found));
        }
    }

    if (!readable.empty()) {
        struct Group {
            std::vector<tal::fs::Entry> files;
            Book book;
            std::set<std::string> stems;
        };

        std::vector<Group> groups;

        for (const tal::fs::Entry& one : readable) {
            Book told = co_await ebook_told(files, one.where, now);
            const std::string stem = tal::text::lowered(one.where.stem());
            const std::string key = told.title.empty() ? std::string{} : author_key(told.author) + "\n" + words_key(told.title);
            const auto same = std::find_if(groups.begin(), groups.end(), [&](const Group& other) {
                return other.stems.contains(stem) || (!key.empty() && !other.book.title.empty() && author_key(other.book.author) + "\n" + words_key(other.book.title) == key);
            });

            if (same == groups.end()) {
                Group group;

                group.files.push_back(one);
                group.book = std::move(told);
                group.stems.insert(stem);
                groups.push_back(std::move(group));

                continue;
            }

            same->files.push_back(one);
            same->book = completed(std::move(same->book), told);
            same->stems.insert(stem);
        }

        const bool alone = groups.size() == 1 && deeper.empty();

        for (Group& group : groups) {
            BookFound found;

            found.foldered = alone;
            found.where = alone ? folder : group.files.front().where;

            if (alone) {
                Book told = co_await told_beside(files, rest, std::move(group.book), now, found.own);

                // Without an author in what it holds, a file named with one says more than its
                // folder ("nowe/Henryk Sienkiewicz - Potop.epub").
                if (told.author.empty())
                    if (Book own = book_named(group.files.front().where.stem(), std::vector<std::string>{}, now); !own.author.empty()) told = completed(std::move(told), own);

                found.book = named_so(std::move(told), name, above, shelved, now, found.guessed);

                found.rest = rest;
                found.rest.insert(found.rest.end(), inner.begin(), inner.end());
            } else {
                found.book = named_so(std::move(group.book), found.where.stem(), beneath(above, name), shelved, now, found.guessed);
                found.rest = going_with(found.where, rest);
            }

            found.formats = std::move(group.files);
            made.push_back(std::move(found));
        }
    }

    made.insert(made.end(), std::make_move_iterator(deeper.begin()), std::make_move_iterator(deeper.end()));

    co_return made;
}

}

// The description beside a book among the files `beside` it: the OPF package named as the servers
// read it (`metadata.opf`, `content.opf`), else any other; none when there is none that says
// anything.
tal::Task<std::optional<BookDescription>> description_there(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> beside, int now) {
    const auto named = [](const tal::fs::Entry& one) {
        const std::string name = tal::text::lowered(one.where.name());

        return name == "metadata.opf" || name == "content.opf";
    };

    std::erase_if(beside, [](const tal::fs::Entry& one) { return folder_like(one) || one.size > most_beside || tal::text::lowered(one.where.extension()) != "opf"; });
    std::stable_partition(beside.begin(), beside.end(), named);

    for (const tal::fs::Entry& one : beside) {
        const std::string text = co_await text_there(files, one.where);

        if (std::optional<BookDescription> made = opf_read(text, now)) co_return made;
    }

    co_return std::nullopt;
}

// The picture of the cover the file `book` of a book holds: the front one of the tags of a
// recording (else their first), or the one the package of an EPUB names; none when it holds none.
tal::Task<std::optional<tal::Bytes>> cover_within(tal::Port<tal::fs::Files> files, tal::Path book) {
    try {
        if (spoken(book.name())) {
            const std::optional<tal::meta::Description> told = co_await told_of(files, book);

            if (!told || told->pictures.empty()) co_return std::nullopt;

            const auto front = std::find_if(told->pictures.begin(), told->pictures.end(), [](const tal::meta::Picture& one) { return one.role == tal::meta::Role::front; });
            const std::size_t which = front != told->pictures.end() ? static_cast<std::size_t>(front - told->pictures.begin()) : 0;
            tal::Bytes made = co_await tal::meta::pictured(book, which, files);

            co_return made;
        }

        if (tal::text::lowered(book.extension()) == "epub") {
            const std::optional<Epub> opened = co_await epub_opened(files, book, 9999);

            if (!opened || opened->described.cover.empty()) co_return std::nullopt;

            tal::Bytes made = co_await member_read(opened->listed, opened->file, member_named(opened->package, opened->described.cover), most_picture);

            if (!made.empty()) co_return made;
        }
    } catch (const tal::Trouble&) {
    }

    co_return std::nullopt;
}

// The name of the description twa writes beside a book of `library`, as its server reads it; empty
// where it reads none (Plex takes tags, Kavita what is inside the files).
std::string_view description_named(const Library& library) {
    if (library.server == Server::audiobookshelf) return "metadata.opf";

    if (library.server == Server::jellyfin) return library.holding == Holding::audiobooks ? "content.opf" : "metadata.opf";

    return {};
}

// The numbers the parts `parts` of a recording miss between the first and the last of each disc,
// and those two of them share, by their tags (else their names); nothing when they hold no order of
// that kind: a part without a number, or more gaps and repeats than one part in five.
AlbumOrder part_order(const std::vector<Track>& parts) {
    AlbumOrder made;
    std::map<int, std::map<int, int>> held;

    for (const Track& one : parts) {
        if (!one.number || *one.number <= 0) return made;

        ++held[one.disc.value_or(1)][*one.number];
    }

    AlbumOrder found;
    const std::size_t most = std::max<std::size_t>(parts.size() / 5, 1);

    for (const auto& [disc, numbers] : held) {
        int next = 1;

        for (const auto& [number, many] : numbers) {
            if (static_cast<std::size_t>(number - next) + found.missing.size() > most) return made;

            for (; next < number; ++next) found.missing.emplace_back(disc, next);

            if (many > 1) found.repeated.emplace_back(disc, number);

            next = number + 1;
        }
    }

    if (found.repeated.size() > most) return made;

    found.discs = static_cast<int>(held.size());

    return found;
}

namespace {

// The numbers the parts of a book take within their discs: those of their tags when every one has
// its own, else their order (`parts` come in the order of their names).
std::vector<int> part_numbers(const std::vector<Track>& parts) {
    std::set<std::pair<int, int>> held;
    std::map<int, int> counted;
    std::vector<int> made;
    bool whole = true;

    for (const Track& one : parts) whole = whole && one.number && held.emplace(one.disc.value_or(1), *one.number).second;

    for (const Track& one : parts) made.push_back(whole ? *one.number : ++counted[one.disc.value_or(1)]);

    return made;
}

// The name of the part `one` numbered `number`, `wide` digits: "01 - Rozdział 1", or its number
// alone where its title says nothing more ("track 01").
std::string part_named(const Track& one, int number, int wide) {
    static const std::regex bare{R"(^(?:(?:track|part|cz(?:ęść|\.)?|plik|utw(?:ó|o)r|(?:ś|s)cie(?:ż|z)ka)[\s._-]*)?\d*$)", std::regex::icase};
    char digits[16];

    (void)std::snprintf(digits, sizeof digits, "%0*d", wide, number);

    const std::string title = file_safe(one.title);

    return std::regex_match(title, bare) ? std::string{digits} : std::string{digits} + " - " + title;
}

// The formats of `endings` in capitals, each once, in their order: "EPUB, MOBI".
std::string formats_joined(const std::vector<std::string>& endings) {
    std::string made;
    std::set<std::string> held;

    for (const std::string& one : endings) {
        std::string ending = tal::text::lowered(one);

        if (ending.empty() || !held.insert(ending).second) continue;

        for (char& letter : ending)
            if (letter >= 'a' && letter <= 'z') letter = static_cast<char>(letter - 'a' + 'A');

        made += (made.empty() ? "" : ", ") + ending;
    }

    return made;
}

// The ending of `where` with its dot, in small letters.
std::string ending_of(const tal::Path& where) { return where.extension().empty() ? std::string{} : "." + tal::text::lowered(where.extension()); }

// `name` under a place it does not meet among `taken` (any case): with " (2)" and on before its
// ending when it does.
std::string untaken(const std::string& folder, const std::string& stem, const std::string& ending, std::set<std::string>& taken) {
    std::string made = folder + "/" + stem + ending;

    for (int number = 2; !taken.insert(tal::text::lowered(made)).second; ++number) made = folder + "/" + stem + " (" + std::to_string(number) + ")" + ending;

    return made;
}

// The files of `known` moved from the folder and the names it gave them (`Recognized::book`) to
// those of `place`; it goes there, or lies there already.
void replaced(Recognized& known, const BookPlace& place) {
    ShelvedBook& book = *known.book;
    const std::string before = book.folder + "/";
    const bool foldered = known.inside.front().first != known.now;
    bool still = true;

    const auto moved = [&](std::string to) {
        if (!to.starts_with(before)) return to;

        std::string name = to.substr(before.size());

        if (name.starts_with(book.stem) && (name.size() == book.stem.size() || std::string_view{".- "}.find(name[book.stem.size()]) != std::string_view::npos))
            name = place.stem + name.substr(book.stem.size());

        return place.folder + "/" + name;
    };

    for (auto& [from, to] : known.inside) {
        to = moved(std::move(to));
        still = still && from == to;
    }

    known.target = foldered && !place.shared ? place.folder : known.inside.front().second;
    known.standing = still ? Standing::placed : Standing::moving;
    book.folder = place.folder;
    book.stem = place.stem;
}

}

// The books of `entry`, a file or a folder of a library that holds `holding`, or of what comes into
// one; `above` it the names of the folders it lies in under the library, when it is `shelved`
// there. A file is a book of its own. A folder with recordings, or with those of its discs in it,
// is one book, and so is one with the formats of one e-book; one with more (books in files with
// chapters, a pack of e-books) holds each, as does a folder of an author or of a series, with those
// in the folders in it. A book is what the description beside it says (`told_beside`), then its
// files (tags, the metadata of an e-book), then its name and those of the folders above it. The
// folders read come into `folders`.
tal::Task<std::vector<BookFound>> books_read(tal::Port<tal::fs::Files> files, tal::fs::Entry entry, Holding holding, std::vector<std::string> above, bool shelved, int now,
                                             std::vector<tal::fs::Entry>& folders) {
    if (folder_like(entry)) co_return co_await folder_read(files, entry.where, holding, above, shelved, now, deepest, folders);

    std::vector<BookFound> made;
    BookFound found;
    const std::string_view name = entry.where.name();

    found.where = entry.where;

    if (holding == Holding::audiobooks && spoken(name)) {
        Spoken one = co_await spoken_read(files, entry.where, now);

        found.book = std::move(one.book);
        found.parts.push_back(std::move(one.track));
    } else if (holding == Holding::ebooks && ebook(name)) {
        found.book = co_await ebook_told(files, entry.where, now);
        found.formats.push_back(entry);
    } else {
        co_return made;
    }

    // In the folder of its own book a file is not of a series of that name, and a part that names
    // no book ("01 - Rozdział 1") is of it.
    if (shelved && above.size() > 1) {
        std::vector<std::string> outer(above.begin(), above.end() - (disc_named(above.back()) ? 2 : 1));
        const std::string its{above[outer.size()]};
        const Book folder = book_named(its, outer, now);
        const bool part = !found.parts.empty() && found.book.title.empty() && !name.empty() && name.front() >= '0' && name.front() <= '9';

        if (part || words_key(folder.title) == words_key(found.book.title.empty() ? book_named(entry.where.stem(), above, now).title : found.book.title)) {
            found.book = named_so(std::move(found.book), part ? std::string_view{its} : entry.where.stem(), outer, shelved, now, found.guessed);
            found.book = completed(std::move(found.book), folder);
            made.push_back(std::move(found));

            co_return made;
        }

        // Under a title of its own it is still of the book the description in the folder names.
        const tal::Path within = disc_named(above.back()) ? entry.where.parent().parent() : entry.where.parent();

        for (const std::string_view named : {std::string_view{"metadata.opf"}, std::string_view{"content.opf"}}) {
            const std::string text = co_await text_there(files, within / named);
            const std::optional<BookDescription> described = opf_read(text, now);

            if (!described || words_key(described->book.title) != words_key(folder.title)) continue;

            found.book = named_so(described->own ? described->book : completed(described->book, found.book), its, outer, shelved, now, found.guessed);
            made.push_back(std::move(found));

            co_return made;
        }
    }

    found.book = named_so(std::move(found.book), entry.where.stem(), above, shelved, now, found.guessed);
    made.push_back(std::move(found));

    co_return made;
}

// The folders at the root `root` of a library of books by the authors they are of (`author_key`),
// so that an author who has one goes into it however his name is written; the one written first
// names first, else the first by name, when two are of one author.
tal::Task<AuthorFolders> author_folders(tal::Port<tal::fs::Files> files, tal::Path root) {
    AuthorFolders made;
    std::vector<std::string> names;

    for (const tal::fs::Entry& one : co_await files->list(root))
        if (folder_like(one) && one.where.name() != den && one.where.name() != aside) names.emplace_back(one.where.name());

    std::sort(names.begin(), names.end(), [](const std::string& one, const std::string& other) {
        const bool turned = one.find(',') != std::string::npos;
        const bool turned_other = other.find(',') != std::string::npos;

        return turned != turned_other ? !turned : one < other;
    });

    for (const std::string& one : names) (void)made.emplace(author_key(one), one);

    co_return made;
}

// Who reads the recording in the folder `folder`, as the first file of it says (or the first in the
// folder of a disc); empty when it does not say, none when no recording is there.
tal::Task<std::optional<std::string>> narrator_there(tal::Port<tal::fs::Files> files, tal::Path folder, int now) {
    std::vector<tal::Path> waiting{folder};

    for (std::size_t at = 0; at < waiting.size(); ++at) {
        const tal::Path here = waiting[at];
        std::vector<tal::fs::Entry> inside;

        try {
            inside = co_await files->list(here);
        } catch (const tal::Trouble&) {
        }

        for (const tal::fs::Entry& one : inside) {
            if (folder_like(one)) {
                if (at == 0 && disc_named(one.where.name())) waiting.push_back(one.where);
            } else if (spoken(one.where.name())) {
                const Spoken first = co_await spoken_read(files, one.where, now);

                co_return first.book.narrator.empty() ? book_named(folder.name(), std::vector<std::string>{}, now).narrator : first.book.narrator;
            }
        }
    }

    co_return std::nullopt;
}

// The book `found` under the root `root` as `library` lays it out (`book_placed`): its author in
// the folder he has there (`authors`); every file of it with its place: the parts of a recording by
// their numbers and titles, in folders of discs when it has many, a recording of one file and the
// formats of an e-book under the title; what else lies with it under its own name, before which the
// name of the book goes where the folder is not its own. In place when nothing moves, also where
// two recordings are told apart by their narrators (`narrated`) or it needs no telling; to be
// decided without an author or a title (with nowhere to go), when its parts disagree on the title,
// or when its author is only guessed.
Recognized book_recognized(const tal::Path& root, const BookFound& found, const Library& library, const AuthorFolders& authors, bool narrated) {
    const Book& book = found.book;
    const bool recorded = library.holding == Holding::audiobooks;
    const auto laid = [&](bool told_apart) {
        BookPlace place = book_placed(book, library.holding, library.server, told_apart);

        if (const auto known = authors.find(author_key(book.author)); known != authors.end() && !book.author.empty()) place.folder = known->second + place.folder.substr(file_safe(book.author).size());

        return place;
    };
    const std::string now = under(root, found.where);
    BookPlace place = laid(narrated);

    if (const BookPlace other = laid(!narrated); found.foldered && now == other.folder) place = other;

    Recognized made;
    std::set<std::string> taken;
    std::vector<std::string> endings;
    std::chrono::milliseconds length{0};
    const auto put = [&made, &root](const tal::Path& from, std::string to) { made.inside.emplace_back(under(root, from), std::move(to)); };

    if (recorded) {
        const std::vector<int> numbers = part_numbers(found.parts);
        const bool whole = found.parts.size() == 1 && found.parts.front().numbers.value_or(1) <= 1;
        const bool discs = std::any_of(found.parts.begin(), found.parts.end(), [](const Track& one) { return one.disc.value_or(1) > 1; });
        const int wide = found.parts.size() > 999 ? 4 : found.parts.size() > 99 ? 3 : 2;

        for (std::size_t at = 0; at < found.parts.size(); ++at) {
            const Track& one = found.parts[at];
            const std::string folder = place.folder + (discs ? "/Disc " + std::to_string(one.disc.value_or(1)) : std::string{});

            endings.emplace_back(one.where.extension());
            length += one.length.value_or(std::chrono::milliseconds{0});
            put(one.where, untaken(folder, whole ? place.stem : part_named(one, numbers[at], wide), ending_of(one.where), taken));
        }
    } else {
        for (const tal::fs::Entry& one : found.formats) {
            endings.emplace_back(one.where.extension());
            put(one.where, untaken(place.folder, place.stem, ending_of(one.where), taken));
        }
    }

    const auto readable = std::count_if(found.rest.begin(), found.rest.end(), [](const tal::fs::Entry& one) { return !folder_like(one) && ebook(one.where.name()); });

    for (const tal::fs::Entry& one : found.rest) {
        const tal::Path within = one.where.parent();
        std::string folder = place.folder;

        // What lies in the folder of a disc goes with its parts.
        if (const auto beside = std::find_if(found.parts.begin(), found.parts.end(), [&within](const Track& part) { return part.where.parent().same(within); });
            found.foldered && !within.same(found.where)) {
            if (beside == found.parts.end()) {
                folder += "/" + std::string{within.name()};
            } else {
                const std::string& to = made.inside[static_cast<std::size_t>(beside - found.parts.begin())].second;

                folder = to.substr(0, to.rfind('/'));
            }
        }

        const std::string ending{folder_like(one) || one.where.extension().empty() ? std::string{} : "." + std::string{one.where.extension()}};
        std::string stem{folder_like(one) ? one.where.name() : one.where.stem()};

        if (recorded && readable == 1 && !folder_like(one) && ebook(one.where.name())) stem = place.stem;
        else if (place.shared && !tal::text::lowered(stem).starts_with(tal::text::lowered(place.stem))) stem = place.stem + "-" + stem;

        put(one.where, untaken(folder, stem, ending, taken));
    }

    made.name.title = book.title;
    made.name.year = book.year;
    made.artist = book.author;
    made.now = now;
    made.format = formats_joined(endings);
    made.length = recorded ? (length.count() > 0 ? clock_of(std::chrono::duration_cast<std::chrono::seconds>(length)) : std::string{})
                           : said::books::files(found.formats.size(), std::to_string(found.formats.size()));

    if (recorded) made.order = part_order(found.parts);

    if (recorded && length.count() > 0) made.duration = std::chrono::duration_cast<std::chrono::seconds>(length);

    made.book = ShelvedBook{book.series, book.volume, book.narrator, place.folder, place.stem, found.own, found.torn};

    // A part alone lies in its place in the folder of its book, whatever its number there.
    if (!found.foldered && found.parts.size() == 1)
        for (const BookPlace& one : {laid(false), laid(true)})
            if (const std::size_t slash = now.rfind('/'); slash != std::string::npos)
                if (const std::string folder = now.substr(0, slash); folder == one.folder || (folder.starts_with(one.folder + "/") && disc_named(folder.substr(one.folder.size() + 1)))) made.inside.front().second = now;

    const bool still = std::all_of(made.inside.begin(), made.inside.end(), [](const auto& pair) { return pair.first == pair.second; });

    if (book.author.empty() || book.title.empty()) {
        made.standing = Standing::deciding;

        return made;
    }

    made.target = found.foldered && !place.shared ? place.folder : made.inside.front().second;
    made.standing = still ? Standing::placed : found.torn || found.guessed ? Standing::deciding : Standing::moving;

    return made;
}

// The folder `folder` under the root `root` that holds the books `all`: of an author, of a series
// or a pack, in place when every book is, else to be moved with those that are not; what is still
// to be decided of them is not moved with it.
Recognized books_recognized(const tal::Path& root, const tal::Path& folder, const std::vector<Recognized>& all) {
    Recognized made;
    std::vector<std::string> formats;
    bool placed = true;

    made.name.title = std::string{folder.name()};
    made.artist = made.name.title;
    made.now = under(root, folder);
    made.albums = all.size();
    made.length = said::books::books(all.size(), std::to_string(all.size()));

    for (const Recognized& one : all) {
        for (std::size_t from = 0; from < one.format.size();) {
            const std::size_t end = std::min(one.format.find(", ", from), one.format.size());

            formats.push_back(one.format.substr(from, end - from));
            from = end + 2;
        }

        if (one.standing == Standing::placed) continue;

        placed = false;

        if (one.standing == Standing::moving) made.inside.insert(made.inside.end(), one.inside.begin(), one.inside.end());
    }

    made.format = formats_joined(formats);
    made.standing = placed ? Standing::placed : made.inside.empty() ? Standing::deciding : Standing::moving;

    return made;
}

// The book that was recognized as `known`.
Book book_of(const Recognized& known) {
    Book made{known.artist, known.name.title, known.name.year};

    if (known.book) {
        made.series = known.book->series;
        made.volume = known.book->volume;
        made.narrator = known.book->narrator;
    }

    return made;
}

// The book `known`, a single one, named `as` and laid out anew by `library`: to be moved there, or
// in place already; its author in the folder he has in the library (`authors`), told apart from
// another recording by its narrator when it was.
Recognized book_renamed(Recognized known, const Library& library, const Book& as, const AuthorFolders& authors) {
    if (!known.book || known.inside.empty()) return known;

    const bool told_apart = library.server != Server::audiobookshelf && known.book->folder.ends_with('}');
    BookPlace place = book_placed(as, library.holding, library.server, told_apart);

    if (const auto its = authors.find(author_key(as.author)); its != authors.end()) place.folder = its->second + place.folder.substr(file_safe(as.author).size());

    known.name.title = as.title;
    known.name.year = as.year;
    known.artist = as.author;
    known.book->series = as.series;
    known.book->volume = as.volume;
    known.book->narrator = as.narrator;
    replaced(known, place);

    return known;
}

// What a decision about the book at `where` in the library at `root` is kept by: its place there.
std::string book_decision_key(const tal::Path& root, const tal::Path& where) { return "book:" + tal::text::folded(under(root, where)); }

// `known`, the book at `where` in the library at `root`, under the name the person gave it there
// before (`book_decision_key`), whatever its files say, unless twa wrote its name beside it;
// anything else as it is.
Recognized book_decided(Recognized known, const tal::Path& root, const tal::Path& where, const Library& library, const Decisions& decisions, const AuthorFolders& authors, int now) {
    if (decisions.empty() || !known.book || known.book->described || known.albums > 0 || !where.within(root)) return known;

    const auto decided = decisions.find(book_decision_key(root, where));

    if (decided == decisions.end()) return known;

    const std::optional<Book> as = book_typed(decided->second.title, now);

    return as ? book_renamed(std::move(known), library, *as, authors) : known;
}

// The one book `entry` is, a file or a folder of the library `library` at `root`, as its card shows
// it: what was read of it and how it lies; none for a folder of more, or of none.
tal::Task<std::optional<BookThere>> book_there(tal::Port<tal::fs::Files> files, tal::Path root, Library library, tal::fs::Entry entry, int now) {
    if (!entry.where.within(root) || entry.where.same(root)) co_return std::nullopt;

    std::vector<std::string> above;
    std::vector<tal::fs::Entry> folders;

    for (tal::Path up = entry.where.parent(); up.within(root) && !up.same(root); up = up.parent()) above.insert(above.begin(), std::string{up.name()});

    std::vector<BookFound> found = co_await books_read(files, entry, library.holding, above, true, now, folders);

    if (found.size() != 1) co_return std::nullopt;

    const AuthorFolders authors = co_await author_folders(files, root);
    Decisions decisions;

    try {
        if (const std::optional<tal::Bytes> kept = co_await files->read(root / den / decisions_file)) decisions = decisions_read(tal::text::of(*kept));
    } catch (const tal::Trouble&) {
    }

    Recognized known = book_decided(book_recognized(root, found.front(), library, authors, false), root, found.front().where, library, decisions, authors, now);

    co_return BookThere{std::move(found.front()), std::move(known)};
}

// The book `known` under the name `given` typed by hand (`book_typed`), laid out anew by `library`:
// to be moved there, or in place already. None for a name without an author or a title, and for
// what is no single book.
std::optional<Recognized> book_retitled(Recognized known, const Library& library, const std::string& given, int now) {
    const std::optional<Book> book = book_typed(given, now);

    if (!book || !known.book || known.albums > 0 || known.inside.empty()) return std::nullopt;

    return book_renamed(std::move(known), library, *book, {});
}

// The place in the library of `library` at `root` where the book `known`, coming in, is already,
// though another year of publication or another form of its series lays it elsewhere: a folder of
// its title in the folder of its author, or in that of its series there, or, where the books of a
// series share a folder, the files of its title. A recording is the same only of the same narrator,
// or where one of the two names none. None when it is not there.
tal::Task<std::optional<BookPlace>> book_home(tal::Port<tal::fs::Files> files, tal::Path root, Recognized known, Library library) {
    if (!known.book || known.target.empty()) co_return std::nullopt;

    const Book book = book_of(known);
    const std::string author = known.book->folder.substr(0, known.book->folder.find('/'));
    const std::string title = words_key(book.title);
    std::vector<std::string> waiting{author};
    std::vector<tal::fs::Entry> inside;

    for (std::size_t at = 0; at < waiting.size(); ++at) {
        const std::string folder = waiting[at];

        inside.clear();

        try {
            const tal::Path here = root / folder;

            inside = co_await files->list(here);
        } catch (const tal::Trouble&) {
        }

        for (const tal::fs::Entry& one : inside) {
            const bool deeper = folder_like(one);
            const std::string name{deeper ? one.where.name() : one.where.stem()};

            if (!deeper && (at == 0 || library.server != Server::kavita || !ebook(one.where.name()))) continue;

            std::vector<std::string> above;

            above.push_back(book.author);

            if (at > 0) above.push_back(book.series);

            const Book there = book_named(name, above, 9999);
            const bool read_so = there.narrator.empty() || book.narrator.empty() || author_key(there.narrator) == author_key(book.narrator);

            if (words_key(there.title) == title && read_so) co_return deeper ? BookPlace{folder + "/" + name, file_safe(book.title), false} : BookPlace{folder, name, true};

            if (deeper && at == 0 && !book.series.empty() && words_key(name) == words_key(book.series)) waiting.push_back(folder + "/" + name);
        }
    }

    co_return std::nullopt;
}

// The book `known` laid out at `place`.
Recognized book_settled(Recognized known, const BookPlace& place) {
    if (known.book && !known.inside.empty()) replaced(known, place);

    return known;
}

// The book `known` beside another of its name there: the folder of a recording, or the files of an
// e-book, with " (N)" after the name.
Recognized book_doubled(Recognized known, int number) {
    if (!known.book || known.inside.empty()) return known;

    const bool recorded = std::any_of(known.inside.begin(), known.inside.end(), [](const auto& pair) { return spoken(pair.first); });
    BookPlace place{known.book->folder, known.book->stem, known.target != known.book->folder};

    (recorded ? place.folder : place.stem) += " (" + std::to_string(number) + ")";
    replaced(known, place);

    return known;
}

}
