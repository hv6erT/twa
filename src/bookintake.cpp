#include <algorithm>
#include <map>
#include <set>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/pixels.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "books.hpp"
#include "bookshelf.hpp"
#include "booktags.hpp"
#include "editions.hpp"
#include "intake.hpp"
#include "options.hpp"
#include "said.hpp"
#include "tidying.hpp"
#include "vetting.hpp"

// What comes into a library of books, or is under review there: the editions its sources know of
// each book, the one that names it, and what the book is furnished with.

namespace twa {

namespace {

// After how many answers the files of the answers are written while more books are asked of, so
// that they are not written whole for each.
constexpr std::size_t answers_between = 20;

// How many covers of Open Library are tried for a book at most.
constexpr std::size_t most_covers = 3;

// The name of the file at `place`, a path of names parted by "/", when it lies right in `folder`;
// empty when it does not.
std::string name_in(const std::string& place, const std::string& folder) {
    if (!place.starts_with(folder + "/")) return {};

    const std::string rest = place.substr(folder.size() + 1);

    return rest.find('/') == std::string::npos ? rest : std::string{};
}

// What the disk says of the book `known`, for its editions to be weighed by.
BookClues clues_of(const Recognized& known, Holding holding) {
    const Book book = book_of(known);

    return BookClues{holding, book.author, book.title, book.narrator, known.duration, book.year};
}

// How wide the picture `one` is; none for what is no picture.
std::optional<int> width_of(const tal::Bytes& one) {
    const std::optional<tal::media::Size> size = tal::media::size_of(one);

    return size ? std::optional<int>{static_cast<int>(size->width)} : std::nullopt;
}

}

// Whether the sources are asked of the book `one`: one that is a single book with a title, not
// asked yet. Under review only where their answer is of use: it is to be decided or moved, or lacks
// a cover or a narrator; and behind the rest, nothing waiting for it, where only its length is to
// be checked.
Intake::Asks Intake::asks_book(const Item& one) const {
    if (item_sources_.empty() || one.book || !one.found.book || one.found.albums > 0 || one.found.name.title.empty()) return Asks::none;

    if (!reviewing_ || one.undecided || one.known.standing == Standing::moving) return Asks::now;

    const bool recorded = library_.holding == Holding::audiobooks;
    const bool measured = reports_.albums && recorded && one.found.duration && !one.found.book->narrator.empty();

    const std::vector<std::pair<std::string, std::string>>& inside = one.found.inside;
    const bool pictured = std::any_of(inside.begin(), inside.end(), [](const auto& pair) { return picture_named(pair.first); });

    const bool lacking = reports_.missing && ((library_.nfo && library_.server != Server::kavita && !pictured) || (recorded && one.found.book->narrator.empty()));

    return lacking ? Asks::now : measured ? Asks::behind : Asks::none;
}

// What the sources say of the book `item`, once the gate lets it: the editions of its author and
// title, weighed by what the disk says of it (`editions_judged`). The item, still there, takes them
// (`take_book`). The trouble of a source is kept to say.
tal::Task<void> Intake::inquire_book(std::size_t item) {
    co_await gate_->pass();

    const Item before = items_[item];
    const std::shared_ptr<Inquiry> inquiry = item_inquiry();
    BookInquired made;

    made.clues = clues_of(before.known, library_.holding);

    const BookAsked asked{library_.holding, made.clues.author, made.clues.title};

    try {
        made.heard = co_await inquiry->books(asked);
    } catch (const tal::Trouble& why) {
        made.heard.why = why.what();
    }

    if (inquiring_ + checking_ == 1 || ++books_heard_ % answers_between == 0) {
        try {
            co_await inquiry->keep();
        } catch (const tal::Trouble&) {
        }
    }

    made.judged = editions_judged(made.clues, made.heard.editions);
    made.behind = before.book && before.book->behind;
    made.done = true;

    const bool behind = made.behind;

    const bool there = item < items_.size() && items_[item].name == before.name && items_[item].book;

    if (there) take_book(item, std::move(made));

    --(behind ? checking_ : inquiring_);

    if (there && !behind) recall(item);

    tell_changed();
}

// The item `item` takes what was inquired of its book, `made`. One the person chose an edition for
// meanwhile takes it (`choose_edition`); else one nobody touched that goes somewhere, or is still
// to be decided, takes the best one when its book is certain, or, to be decided, close: then it
// stays to be decided unless it chooses alone (`alone_at`); so does one whose parts name more
// books. One left as it was is weighed anew (`examine`), for what it is furnished with; one asked
// behind the rest only learns whether it is too short.
void Intake::take_book(std::size_t item, BookInquired made) {
    Item& one = items_[item];
    std::optional<BookEdition> wanted = std::move(one.book->wanted);

    made.wanted.reset();
    one.book = std::move(made);

    const BookJudged judged = one.book->judged;
    const Verdict verdict = one.book->heard.editions.empty() ? Verdict::none : judged.verdict;
    bool named = false;

    if (wanted) {
        named = choose_edition(item, std::move(*wanted));
    } else if (!one.touched && one.kept == Kept::none && (one.undecided || one.known.standing == Standing::moving)) {
        const bool torn = one.found.book && one.found.book->torn;
        const bool undecided = one.undecided;

        if (verdict == Verdict::certain || (verdict == Verdict::close && undecided)) named = apply_edition(item, judged.best, judged.exact);

        // Named by twa's own choice, not the person's: a decision of theirs from before still goes
        // over it (`recall`).
        if (named) {
            one.touched = false;
            one.automatic = true;
        }

        if (named && undecided && verdict == Verdict::certain && !torn) one.undecided = false;

        if (named && one.undecided) one.alone = alone_at(judged.books, library_.choosing);

        if (one.alone) one.undecided = false;

        if (one.undecided) one.chosen = false;
    }

    one.whole = whole_length(clues_of(one.known, library_.holding), one.book->heard.editions, one.book->judged);

    if (one.book->behind) {
        if (one.whole && !running_) note_flaws(item);
    } else if (!named && one.kept == Kept::none) {
        examine(item);
    }
}

// The edition `edition` of those of the item `item` names it (`book_by`, from what the disk says of
// it): laid out anew, its folder and its files with it (`book_renamed`), it goes in when it moves,
// compared anew with what is there. False, nothing changed, without such an edition.
bool Intake::apply_edition(std::size_t item, std::size_t edition, bool exact) {
    Item& one = items_[item];

    if (!one.book || edition >= one.book->heard.editions.size() || !one.found.book) return false;

    const Book as = book_by(book_of(one.found), one.book->heard.editions[edition], exact);

    if (as.author.empty() || as.title.empty()) return false;

    one.book->edition = edition;
    one.known = book_renamed(one.found, library_, as, recognition_->authors());
    one.picked.reset();
    one.manual = false;
    one.chosen = one.known.standing == Standing::moving;
    one.touched = true;
    one.automatic = false;
    one.toggled = false;
    one.clash.reset();
    examine(item);

    return true;
}

// The edition `edition` chosen in the pane of the book `item`, decided now by the person: it names
// the book, and the recording by its readers too, whatever the disk says of them. Before the
// sources answered it waits for them. False when it cannot be taken.
bool Intake::choose_edition(std::size_t item, BookEdition edition) {
    if (running_ || item >= items_.size() || items_[item].kept != Kept::none || !items_[item].found.book) return false;

    Item& one = items_[item];

    if (!one.book || !one.book->done) {
        if (!one.book) {
            one.book.emplace();
            ++inquiring_;
            works_.run(inquire_book(item));
        }

        one.book->wanted = std::move(edition);
        one.touched = true;
        one.automatic = false;
        tell_changed();

        return true;
    }

    BookInquired& book = *one.book;
    std::vector<BookEdition>& all = book.heard.editions;
    const auto found = std::find_if(all.begin(), all.end(), [&edition](const BookEdition& other) { return other.source == edition.source && other.id == edition.id; });
    const auto at = static_cast<std::size_t>(found - all.begin());

    if (found == all.end()) {
        all.push_back(std::move(edition));
        book.judged = editions_judged(book.clues, all);
    }

    if (!apply_edition(item, at, true)) return false;

    Book as = book_of(one.known);

    if (const std::vector<std::string>& readers = all[at].readers; !readers.empty()) {
        std::string joined;

        for (const std::string& reader : readers) joined += (joined.empty() ? "" : ", ") + reader;

        as.narrator = narrator_tidied(joined);
        one.known = book_renamed(std::move(one.known), library_, as, recognition_->authors());
        one.chosen = one.known.standing == Standing::moving;
    }

    one.undecided = false;
    one.alone.reset();
    one.decided = Decision{all[at].source, all[at].id, book_written(as), false, {}};
    one.remembered = false;
    one.whole = whole_length(clues_of(one.known, library_.holding), all, book.judged);
    tell_changed();

    return true;
}

// Notes of each book under review that another one is the same (`Item::same_at`): of one author and
// title in two places, a recording also read by the same narrator. Weighed as the survey ends.
void Intake::note_same_books() {
    if (!reviewing_ || !reports_.albums || !of_books(library_.holding)) return;

    std::map<std::string, std::vector<std::size_t>> held;

    for (std::size_t at = 0; at < items_.size(); ++at) {
        const Item& one = items_[at];

        if (one.container || one.thrown || one.kept != Kept::none || !one.known.book || one.known.albums > 0) continue;

        const Book book = book_of(one.known);

        if (book.title.empty() || book.author.empty() || (library_.holding == Holding::audiobooks && book.narrator.empty())) continue;

        held[author_key(book.author) + "\n" + words_key(book.title) + "\n" + author_key(book.narrator)].push_back(at);
    }

    for (const auto& [key, all] : held) {
        if (all.size() < 2) continue;

        for (const std::size_t one : all) {
            items_[one].same_at = under(root_, items_[one == all.front() ? all[1] : all.front()].entry.where);

            if (items_[one].examined) note_flaws(one);
        }
    }
}

// The first file of the book `one` that may hold its cover: of a recording its first part, of an
// e-book an EPUB; none when it has none.
tal::Task<std::optional<tal::Path>> Intake::covering_file(Item one) const {
    const auto holds = [this](const tal::fs::Entry& file) {
        return library_.holding == Holding::audiobooks ? spoken(file.where.name()) : tal::text::lowered(file.where.extension()) == "epub";
    };

    if (!one.foldered) co_return holds(one.entry) ? std::optional<tal::Path>{one.entry.where} : std::nullopt;

    std::optional<tal::Path> made;

    for (const tal::fs::Entry& file : co_await laid_of(files_, one.entry))
        if (file.type == tal::fs::Type::file && holds(file) && (!made || file.where.text() < made->text())) made = file.where;

    co_return made;
}

// The cover the sources know for the book `one`, as wide at least as `wide`: of the edition that
// names it, else of the best one when its book is certain; none when there is none.
tal::Task<std::optional<tal::Bytes>> Intake::cover_known(Item one, int wide) {
    if (!one.book || !one.book->done || one.book->heard.editions.empty()) co_return std::nullopt;

    const BookInquired& book = *one.book;

    if (!book.edition && book.judged.verdict != Verdict::certain) co_return std::nullopt;

    const std::vector<std::string> covers = book.heard.editions[book.edition.value_or(book.judged.best)].covers;

    for (std::size_t at = 0; at < covers.size() && at < most_covers; ++at) {
        // An edition without a cover answers that there is none: no trouble to tell.
        std::string missed;
        Poster poster;

        poster.large = cover_address(covers[at]);

        std::optional<tal::Bytes> picture = co_await drawn(std::vector<Poster>(1, poster), missed);

        if (picture && width_of(*picture).value_or(0) >= std::max(wide, 1)) co_return picture;
    }

    co_return std::nullopt;
}

// What the book `one` is described by beside it: what it is named, and of the edition that names it
// (or of `there`, the description there is already) its publisher, language and ISBN, and all its
// readers when they are those of the book.
BookDescription Intake::book_description(const Item& one, const std::optional<BookDescription>& there) const {
    BookDescription made;

    if (there) made = *there;

    made.book = book_of(one.known);

    const std::string& narrator = made.book.narrator;

    if (there && there->book.narrator != narrator) made.readers.clear();

    if (one.book && one.book->edition) {
        const BookEdition& edition = one.book->heard.editions[*one.book->edition];

        if (!edition.publisher.empty()) made.publisher = edition.publisher;

        if (!edition.language.empty()) made.language = edition.language;

        if (!edition.isbn.empty()) made.isbn = edition.isbn;

        if (read_by(edition, narrator)) made.readers = edition.readers;
    }

    if (made.readers.empty() && narrator != said::books::ensemble()) made.readers = narrators_in(narrator);

    return made;
}

// What the book `one` is furnished with (`made`), when the library writes covers and descriptions:
// its cover, that of its own files before that of the sources, unless a picture lies with it, a
// narrow one giving way to a wider under review; and the description its server reads
// (`description_named`), unless one of another program is there: one twa wrote is written anew once
// the book is named otherwise. Nothing for books that share a folder. What it lacks all the same is
// told (`lacking`), of a recording its narrator too.
tal::Task<void> Intake::find_book_adds(Item one, Furnished& made) {
    if (!one.known.book || one.known.albums > 0 || (one.book && !one.book->done && !one.book->behind)) co_return;

    const bool in_place = reviewing_ && one.known.standing == Standing::placed;
    const bool missing = !reviewing_ || reports_.missing;
    const std::string& folder = one.known.book->folder;

    if (missing && library_.holding == Holding::audiobooks && one.known.book->narrator.empty()) made.lacking.emplace_back(lacking_narrator);

    if (one.book && one.book->heard.editions.empty() && !one.book->heard.why.empty()) made.why = one.book->heard.why;

    const bool shared = library_.server == Server::kavita;

    if (!library_.nfo || shared || (in_place && !one.foldered)) co_return;

    const tal::Path there = joined_under(root_, folder);

    // What lies in the folder of the book already, and what comes into it.
    std::vector<tal::fs::Entry> beside;
    std::vector<tal::fs::Entry> coming;

    try {
        beside = co_await files_->list(there);
    } catch (const tal::Trouble&) {
    }

    if (one.foldered && !in_place)
        for (const tal::fs::Entry& file : co_await laid_of(files_, one.entry)) {
            const std::string from = under(root_, file.where);
            const auto goes = std::find_if(one.known.inside.begin(), one.known.inside.end(), [&from](const auto& pair) { return pair.first == from; });

            if (goes != one.known.inside.end() && !name_in(goes->second, folder).empty()) coming.push_back(file);
        }

    std::vector<tal::fs::Entry> all = beside;

    all.insert(all.end(), coming.begin(), coming.end());

    const auto pictured = std::find_if(all.begin(), all.end(), [](const tal::fs::Entry& file) { return file.type == tal::fs::Type::file && picture_named(file.where.name()); });
    const bool cover_there = pictured != all.end();
    const bool only = cover_there && tal::text::lowered(pictured->where.stem()) == "cover";
    std::optional<int> wide;

    if (only && in_place && reports_.narrow) wide = co_await picture_wide(files_, pictured->where);

    const bool narrow = wide && *wide < narrow_picture;

    if (missing && !cover_there) made.lacking.emplace_back("cover.jpg");

    if ((missing && !cover_there) || narrow) {
        std::optional<tal::Bytes> picture;
        std::string from;

        if (const std::optional<tal::Path> holder = co_await covering_file(one)) {
            picture = co_await cover_within(files_, *holder);
            from = library_.holding == Holding::audiobooks ? said::intake::cover_from_tags() : said::intake::cover_from_epub();
        }

        const int own = picture ? width_of(*picture).value_or(0) : 0;

        if (own < narrow_picture)
            if (std::optional<tal::Bytes> known = co_await cover_known(one, std::max(own, wide.value_or(0)) + 1)) {
                picture = std::move(known);
                from = said::intake::cover_from_open_library();
            }

        const int found = picture ? width_of(*picture).value_or(0) : 0;
        const std::string named = picture && tal::media::format_of(*picture) == tal::media::Format::png ? "cover.png" : "cover.jpg";

        if (found > wide.value_or(0)) {
            if (narrow) made.narrow = *wide;

            made.adds.push_back(Furnishing{there / named, std::move(*picture), narrow ? said::intake::wider_cover(std::to_string(found), from) : from, narrow ? pictured->where : tal::Path{}, {}});
        }
    }

    const std::string_view named = description_named(library_);

    if (named.empty() || one.known.artist.empty() || one.known.name.title.empty()) co_return;

    const std::optional<BookDescription> described = co_await description_there(files_, all, this_year(clock_));

    if (described && !described->own) co_return;

    const BookDescription wanted = book_description(one, described);

    if (described && described->book == wanted.book) co_return;

    if (!described && !missing) co_return;

    if (!described) made.lacking.emplace_back(named);

    const auto old = std::find_if(all.begin(), all.end(), [](const tal::fs::Entry& file) { return tal::text::lowered(file.where.extension()) == "opf"; });
    const bool arrives = described && std::any_of(coming.begin(), coming.end(), [&old](const tal::fs::Entry& file) { return file.where.same(old->where); });
    const std::string from = described ? said::intake::book_from_name() : one.book && one.book->edition ? said::intake::book_from(source_named(one.book->heard.editions[*one.book->edition].source)) : said::intake::book_from_files();

    made.adds.push_back(Furnishing{there / named, tal::bytes(opf_written(wanted)), from, described && !arrives ? old->where : tal::Path{}, arrives ? old->where : tal::Path{}});
}

// What the files of the book `one` are to say otherwise of it once it is carried in, where the
// library corrects tags (`Library::retag`): nothing for one kept out, for a folder of more books
// and for a book without an author or a title.
BookChanges Intake::tags_changed(const Item& one) const {
    if (!library_.retag || !of_books(library_.holding) || one.kept != Kept::none || !one.known.book || one.known.albums > 0) return {};

    const Book book = book_of(one.known);

    return book.author.empty() || book.title.empty() ? BookChanges{} : book_changes(one.known.book->tags, book);
}

// What the person decided of the book `one`, or twa itself as it goes in where nothing beside it
// will say its name (a server that reads no description, one of another program there), kept by its
// place in the library, there now and where it goes, so that it is not named by its files again.
void Intake::note_book_decision(const Item& one) {
    if (!one.known.book || one.known.albums > 0 || one.known.artist.empty() || one.known.name.title.empty()) return;

    const std::string written = book_written(book_of(one.known));
    std::optional<Decision> decision = one.decided;

    if (!decision) {
        const bool described = std::any_of(one.known.inside.begin(), one.known.inside.end(), [](const auto& pair) { return tal::text::lowered(tal::Path{pair.first}.extension()) == "opf"; });
        const bool told = library_.nfo && !description_named(library_).empty() && !described;

        if (told || !running_ || !one.chosen || book_of(one.known) == book_of(one.found)) return;

        decision = Decision{{}, {}, {}, false, {}};
    } else if (!reviewing_) {
        if (const std::optional<std::string> key = decision_key_of(one)) keep_decision(*key, *decision);
    }

    decision->title = written;

    if (reviewing_) keep_decision(book_decision_key(root_, one.entry.where), *decision);

    if (one.known.standing != Standing::moving || (!running_ && !one.chosen)) return;

    if (library_.server == Server::kavita && !one.known.book->series.empty()) {
        for (const auto& [from, to] : one.known.inside)
            if (ebook(to)) keep_decision(book_decision_key(root_, joined_under(root_, to)), *decision);
    } else {
        keep_decision(book_decision_key(root_, joined_under(root_, one.known.book->folder)), *decision);
    }
}

}
