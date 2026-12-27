#include "founding.hpp"

#include <algorithm>
#include <deque>
#include <string_view>

#include "tal/action.hpp"
#include "tal/key.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "comics.hpp"
#include "comicshelf.hpp"
#include "evidence.hpp"
#include "itempane.hpp"
#include "music.hpp"
#include "said.hpp"
#include "vetting.hpp"
#include "viewport.hpp"

namespace twa {

namespace {

// How many films and episodes the count keeps for the examples of names.
constexpr std::size_t kept_samples = 60;

// How many examples of names the card shows.
constexpr std::size_t shown_examples = 3;

// How many folders the count reads between two tellings of how far it is.
constexpr std::size_t told_every = 25;

// Whether a folder named `name` holds the extra artwork of a film (Kodi's "extrafanart",
// "extrathumbs"), case aside.
bool extra_artwork(std::string_view name) {
    const std::string lowered = tal::text::lowered(name);

    return lowered == "extrafanart" || lowered == "extrathumbs";
}

// How long the sound files of a book are, each, where songs are not.
constexpr std::chrono::minutes spoken_from{20};

// The server for a library that turns from `before` to hold `holding`: the one it has while both
// are of books, or neither, and the new one can be laid out for it; else the default.
Server server_for(Holding holding, const Library& before) {
    const std::vector<Server> able = servers_of(holding);
    const bool kept = of_books(holding) == of_books(before.holding) && std::find(able.begin(), able.end(), before.server) != able.end();

    return kept ? before.server : able.front();
}

// An entry of `text` in the part `part`.
tal::Entry entry_of(std::string text, std::string part = {}) { return tal::Entry{std::move(text), std::move(part), {}, tal::Elide::end, false}; }

}

// The rows of the choices, given whole.
class LibraryChoices::Rows : public tal::Model {
public:
    [[nodiscard]] std::size_t rows() const override { return rows_.size(); }

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override {
        const std::vector<tal::Entry>& one = rows_.at(row);

        return column < one.size() ? one[column] : tal::Entry{};
    }

    // Holds `made` in place of the rows there were.
    void set(std::vector<std::vector<tal::Entry>> made) {
        rows_ = std::move(made);
        tell(tal::Changes{tal::Changes::Kind::reset});
    }

private:
    std::vector<std::vector<tal::Entry>> rows_;
};

// The choices of a library, in the class "library", the same where it is founded and in its
// options: what it holds (films and series, music, memories); for films and music the server whose
// layout of names it keeps (Jellyfin, Plex, Kodi) and whether descriptions go to NFO files, for
// books theirs (Audiobookshelf, Jellyfin, Plex, Kavita) and whether covers and OPF files are
// written, for memories the layout of their folders (by days, months or events, or in place),
// whether they are named by the moment they were taken and whether their dates set right are
// written; then the review: whether what is certain is carried without a plan, of music whether the
// tags of the release chosen are written (`retag`), of books their tags or the packages of their
// EPUB files, of comics what their files say and whether other archives are turned into CBZ
// (`convert`), of films, music and books what it reports,
// under a line of its own (`Reports`, what is uneven only of music and books); the threshold of
// choosing alone (off, 70, 80, 90%) where sources are asked, of all but memories; last the days of
// the library's trash. Each group under its heading, with why where it was guessed; the groups of
// another kind are not shown, their choices kept. Space, Enter or a pick changes a choice and tells
// `LibraryChosen`.
LibraryChoices::LibraryChoices() : rows_(std::make_shared<Rows>()) {
    add_class("library");
    list_ = &children().add<tal::Table>(rows_, std::vector<tal::Heading>{{std::string{}, tal::Share{0, 40}, tal::Edge::start}, {std::string{}, tal::Share{1, 10}, tal::Edge::start}});
    list_->heading = false;
    show(library_, {}, {});

    hooks_.add(list_->on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (forgetting_ && what.key == tal::Key{tal::Code::escape}) {
            what.take();
            withdraw_question();

            return;
        }

        if (what.key != *tal::Key::from_string("Space")) return;

        what.take();
        choose(*list_->current);
    }));
    hooks_.add(list_->on<tal::Changed>([this](tal::Changed& what) {
        if (what.of(list_->current) && forgetting_ && (*list_->current >= lines_.size() || lines_[*list_->current].pick != Pick::forget)) withdraw_question();
    }));
    hooks_.add(list_->on<tal::Picked>([this](tal::Picked& what) {
        what.take();
        choose(what.row);
    }));

    // The marks are glyphs, which change with the skin and with letters only.
    hooks_.add(on<tal::Arranged>([this](tal::Arranged&) {
        if (glyphs_ != glyph("options.on")) show(library_, holding_why_, server_why_);
    }));
}

// Shows `library`, with `holding_why` and `server_why` beside what it holds and its server, the
// list at least as high as its lines.
void LibraryChoices::show(const Library& library, std::string holding_why, std::string server_why) {
    library_ = library;
    holding_why_ = std::move(holding_why);
    server_why_ = std::move(server_why);
    lines_ = {
        Line{std::nullopt, said::library::holds(), holding_why_},
        Line{Pick::films, said::library::films(), {}, true},
        Line{Pick::music, said::library::music(), {}, true},
        Line{Pick::audiobooks, said::library::audiobooks(), said::library::audiobooks_hint(), true},
        Line{Pick::ebooks, said::library::ebooks(), said::library::ebooks_hint(), true},
        Line{Pick::comics, said::library::comics(), said::library::comics_hint(), true},
        Line{Pick::memories, said::library::memories(), said::library::memories_hint(), true},
    };

    const bool memories = library_.holding == Holding::memories;
    const bool books = of_books(library_.holding);
    const bool comics = library_.holding == Holding::comics;

    if (memories) {
        lines_.push_back(Line{std::nullopt, said::library::layout(), {}});
        lines_.push_back(Line{Pick::by_days, said::library::by_days(), said::library::by_days_hint(), true});
        lines_.push_back(Line{Pick::by_months, said::library::by_months(), said::library::by_months_hint(), true});
        lines_.push_back(Line{Pick::by_events, said::library::by_events(), said::library::by_events_hint(), true});
        lines_.push_back(Line{Pick::in_place, said::library::in_place(), said::library::in_place_hint(), true});
        lines_.push_back(Line{std::nullopt, said::library::names(), {}});
        lines_.push_back(Line{Pick::dated_names, said::library::dated_names(), said::library::dated_names_hint()});
        lines_.push_back(Line{std::nullopt, said::library::dates(), {}});
        lines_.push_back(Line{Pick::write_dates, said::library::write_dates(), said::library::write_dates_hint()});
    } else if (books) {
        lines_.push_back(Line{std::nullopt, said::library::server(), said::library::server_hint_books()});

        for (const Server one : servers_of(library_.holding)) {
            switch (one) {
                case Server::audiobookshelf:
                    lines_.push_back(Line{Pick::audiobookshelf, "Audiobookshelf", library_.holding == Holding::audiobooks ? said::library::layout_audiobookshelf() : said::library::layout_audiobookshelf_ebooks(), true});
                    break;
                case Server::jellyfin: lines_.push_back(Line{Pick::jellyfin, "Jellyfin", said::library::layout_jellyfin_books(), true}); break;
                case Server::plex: lines_.push_back(Line{Pick::plex, "Plex", said::library::layout_plex_books(), true}); break;
                case Server::kavita: lines_.push_back(Line{Pick::kavita, "Kavita", said::library::layout_kavita(), true}); break;
                case Server::komga:
                case Server::kodi: break;
            }
        }

        // Kavita reads what is inside the files alone, and Jellyfin the tags of recordings, so that
        // the description beside one is for twa itself.
        if (library_.server != Server::kavita) {
            const bool described = library_.server != Server::plex;

            lines_.push_back(Line{std::nullopt, said::library::description(), {}});
            lines_.push_back(Line{Pick::nfo, described ? said::library::book_files() : said::library::book_cover(), described && !(library_.server == Server::jellyfin && library_.holding == Holding::audiobooks) ? said::library::nfo_hint() : std::string{}});
        }
    } else if (comics) {
        lines_.push_back(Line{std::nullopt, said::library::server(), {}});
        lines_.push_back(Line{Pick::kavita, "Kavita", said::library::layout_kavita_comics(), true});
        lines_.push_back(Line{Pick::komga, "Komga", said::library::layout_komga(), true});
    } else {
        lines_.push_back(Line{std::nullopt, said::library::server(), said::library::server_hint()});
        lines_.push_back(Line{Pick::jellyfin, "Jellyfin", server_why_, true});
        lines_.push_back(Line{Pick::plex, "Plex", {}, true});
        lines_.push_back(Line{Pick::kodi, "Kodi", {}, true});
        lines_.push_back(Line{std::nullopt, said::library::description(), {}});
        lines_.push_back(Line{Pick::nfo, said::library::nfo(), said::library::nfo_hint()});
    }

    lines_.push_back(Line{std::nullopt, said::library::tidying(), {}});
    lines_.push_back(Line{Pick::certain, said::library::certain(), said::library::certain_hint()});

    if (library_.holding == Holding::music) lines_.push_back(Line{Pick::retag, said::library::retag(), said::library::retag_hint()});
    else if (library_.holding == Holding::audiobooks) lines_.push_back(Line{Pick::retag, said::library::retag_audiobooks(), said::library::retag_audiobooks_hint()});
    else if (books) lines_.push_back(Line{Pick::retag, said::library::retag_ebooks(), said::library::retag_ebooks_hint()});
    else if (comics) {
        lines_.push_back(Line{Pick::retag, said::library::retag_comics(), said::library::retag_comics_hint()});
        lines_.push_back(Line{Pick::convert, said::library::convert(), said::library::convert_hint()});
    }

    if (!memories) {
        lines_.push_back(Line{std::nullopt, said::library::reports(), {}, false, true});
        lines_.push_back(Line{Pick::report_misplaced, said::library::report_misplaced(), {}});

        if (books) {
            const bool recorded = library_.holding == Holding::audiobooks;

            if (recorded || library_.server != Server::kavita) {
                lines_.push_back(Line{Pick::report_missing, recorded ? said::library::report_missing_audiobooks() : said::library::report_missing_ebooks(), {}});
                lines_.push_back(Line{Pick::report_narrow, said::library::report_narrow_cover(), said::library::report_narrow_hint()});
            }

            if (recorded) lines_.push_back(Line{Pick::report_albums, said::library::report_audiobooks(), said::library::report_audiobooks_hint()});
            else lines_.push_back(Line{Pick::report_albums, said::library::report_ebooks(), said::library::report_ebooks_hint()});
        } else if (comics) {
            lines_.push_back(Line{Pick::report_albums, said::library::report_comics(), said::library::report_comics_hint()});
            lines_.push_back(Line{Pick::report_missing, said::library::report_missing_comics(), said::library::report_missing_comics_hint()});
            lines_.push_back(Line{Pick::report_broken, said::library::report_broken(), said::library::report_broken_hint()});
        } else {
            lines_.push_back(Line{Pick::report_missing, said::library::report_missing(), {}});
            lines_.push_back(Line{Pick::report_narrow, said::library::report_narrow(), said::library::report_narrow_hint()});
        }

        lines_.push_back(Line{Pick::report_junk, said::library::report_junk(), said::library::report_junk_hint()});

        if (library_.holding == Holding::films && lessons_) {
            const std::size_t taught = lessons_->first + lessons_->second;

            lines_.push_back(Line{std::nullopt, said::library::lessons(),
                                  taught > 0 ? said::library::lessons_hint(taught, std::to_string(taught), std::to_string(lessons_->first), std::to_string(lessons_->second)) : said::library::lessons_none(), false, true});
            lines_.push_back(Line{Pick::forget, forgetting_ ? said::library::forget_sure(taught, std::to_string(taught)) : said::library::forget(),
                                  forgetting_ ? said::library::forget_sure_hint() : said::library::forget_hint()});
        }

        if (library_.holding == Holding::music) {
            lines_.push_back(Line{Pick::report_albums, said::library::report_albums(), said::library::report_albums_hint()});
            lines_.push_back(Line{Pick::report_lossless, said::library::report_lossless(), said::library::report_lossless_hint()});
        }
    }

    if (library_.holding == Holding::films) {
        lines_.push_back(Line{std::nullopt, said::library::titling(), said::library::titling_hint()});
        lines_.push_back(Line{Pick::titling_latin, said::library::titling_latin(), said::library::titling_latin_hint(), true});
        lines_.push_back(Line{Pick::titling_own, said::library::titling_own(), {}, true});
        lines_.push_back(Line{Pick::titling_original, said::library::titling_original(), {}, true});
    }

    if (!memories) {
        lines_.push_back(Line{std::nullopt, said::library::choosing(), said::library::choosing_hint()});
        lines_.push_back(Line{Pick::choose_off, said::library::choosing_off(), {}, true});

        for (const Pick one : {Pick::choose70, Pick::choose80, Pick::choose90}) lines_.push_back(Line{one, std::to_string(threshold_of(one)) + "%", {}, true});
    }

    lines_.push_back(Line{std::nullopt, said::library::trash(), said::library::trash_hint()});
    lines_.push_back(Line{Pick::trash7, said::library::days("7"), {}, true});
    lines_.push_back(Line{Pick::trash30, said::library::days("30"), {}, true});
    lines_.push_back(Line{Pick::trash90, said::library::days("90"), {}, true});
    lines_.push_back(Line{Pick::trash_never, said::library::trash_never(), {}, true});

    std::vector<std::vector<tal::Entry>> made;

    glyphs_ = std::string{glyph("options.on")};

    for (const Line& one : lines_) {
        if (!one.pick) {
            made.push_back({one.sub ? entry_of("  " + one.text, "hint") : entry_of(one.text, "group"), entry_of(one.hint, "hint")});

            continue;
        }

        if (*one.pick == Pick::forget) {
            const bool none = !lessons_ || lessons_->first + lessons_->second == 0;

            made.push_back({entry_of("  ↺ " + one.text, none ? "hint" : std::string{}), entry_of(one.hint, "hint")});

            continue;
        }

        const std::string mark = std::string{glyph(one.radio ? (picked(*one.pick) ? "options.picked" : "options.unpicked") : (picked(*one.pick) ? "options.on" : "options.off"))} + " ";

        made.push_back({entry_of("  " + mark + one.text), entry_of(one.hint, "hint")});
    }

    const std::size_t at = *list_->current;

    rows_->set(std::move(made));
    list_->set_share(tal::Share{1, static_cast<int>(lines_.size())});

    if (at == 0 || at >= lines_.size()) list_->current = std::size_t{1};
}

// The cursor on the kind picked, when it stands on a kind.
void LibraryChoices::point_at_kind() {
    const std::size_t at = *list_->current;

    if (at == 0 || at >= lines_.size() || !lines_[at].pick || *lines_[at].pick > Pick::memories) return;

    for (std::size_t row = 1; row < lines_.size(); ++row)
        if (lines_[row].pick && *lines_[row].pick <= Pick::memories && picked(*lines_[row].pick)) list_->current = row;
}

// The threshold of choosing alone that the choice `one` sets: 70, 80 or 90; 0 (off) for the rest.
int LibraryChoices::threshold_of(Pick one) {
    if (one == Pick::choose70) return choosing_thresholds[1];

    if (one == Pick::choose80) return choosing_thresholds[2];

    return one == Pick::choose90 ? choosing_thresholds[3] : choosing_thresholds[0];
}

// Whether the choice `one` is on.
bool LibraryChoices::picked(Pick one) const {
    switch (one) {
        case Pick::films: return library_.holding == Holding::films;
        case Pick::music: return library_.holding == Holding::music;
        case Pick::audiobooks: return library_.holding == Holding::audiobooks;
        case Pick::ebooks: return library_.holding == Holding::ebooks;
        case Pick::comics: return library_.holding == Holding::comics;
        case Pick::memories: return library_.holding == Holding::memories;
        case Pick::jellyfin: return library_.server == Server::jellyfin;
        case Pick::plex: return library_.server == Server::plex;
        case Pick::kodi: return library_.server == Server::kodi;
        case Pick::audiobookshelf: return library_.server == Server::audiobookshelf;
        case Pick::kavita: return library_.server == Server::kavita;
        case Pick::komga: return library_.server == Server::komga;
        case Pick::nfo: return library_.nfo;
        case Pick::by_days: return library_.layout == MemoryLayout::days;
        case Pick::by_months: return library_.layout == MemoryLayout::months;
        case Pick::by_events: return library_.layout == MemoryLayout::events;
        case Pick::in_place: return library_.layout == MemoryLayout::kept;
        case Pick::dated_names: return library_.dated_names;
        case Pick::write_dates: return library_.write_dates;
        case Pick::certain: return library_.certain;
        case Pick::retag: return library_.retag;
        case Pick::convert: return library_.convert;
        case Pick::report_misplaced: return library_.reports.misplaced;
        case Pick::report_missing: return library_.reports.missing;
        case Pick::report_narrow: return library_.reports.narrow;
        case Pick::report_junk: return library_.reports.junk;
        case Pick::report_albums: return library_.reports.albums;
        case Pick::report_lossless: return library_.reports.lossless;
        case Pick::report_broken: return library_.reports.broken;
        case Pick::choose_off:
        case Pick::choose70:
        case Pick::choose80:
        case Pick::choose90: return library_.choosing == threshold_of(one);
        case Pick::titling_latin: return library_.titling == Titling::original_latin;
        case Pick::titling_own: return library_.titling == Titling::own;
        case Pick::titling_original: return library_.titling == Titling::original;
        case Pick::trash7: return library_.trash_days == 7;
        case Pick::trash30: return library_.trash_days == 30;
        case Pick::trash90: return library_.trash_days == 90;
        case Pick::trash_never: return library_.trash_days == 0;
        case Pick::forget: return false;
    }

    return false;
}

// How many lessons the review of the library learned, that it keeps and that it removes: shown
// under its reports, with the row that forgets them (a library of films only).
void LibraryChoices::show_lessons(std::size_t kept, std::size_t removed) {
    lessons_ = {kept, removed};
    forgetting_ = false;
    show(library_, holding_why_, server_why_);
}

// The question whether to forget the lessons taken back, the row as it was.
void LibraryChoices::withdraw_question() {
    forgetting_ = false;
    show(library_, holding_why_, server_why_);
}

// The choice on `row` taken: a kind, a server or a layout chosen, a box turned over; a heading does
// nothing. A kind chosen shows its own groups, the cursor staying on it. Forgetting the lessons
// asks first, in its row; taken again, it is told (`LessonsForgotten`); without lessons it does
// nothing.
void LibraryChoices::choose(std::size_t row) {
    if (row >= lines_.size() || !lines_[row].pick) return;

    if (*lines_[row].pick == Pick::forget) {
        if (!lessons_ || lessons_->first + lessons_->second == 0) return;

        if (!forgetting_) {
            forgetting_ = true;
            show(library_, holding_why_, server_why_);

            return;
        }

        forgetting_ = false;

        LessonsForgotten telling;

        notify(telling);

        return;
    }

    Library made = library_;

    switch (*lines_[row].pick) {
        case Pick::films: made.holding = Holding::films; break;
        case Pick::music: made.holding = Holding::music; break;
        case Pick::audiobooks: made.holding = Holding::audiobooks; break;
        case Pick::ebooks: made.holding = Holding::ebooks; break;
        case Pick::comics: made.holding = Holding::comics; break;
        case Pick::memories: made.holding = Holding::memories; break;
        case Pick::jellyfin: made.server = Server::jellyfin; break;
        case Pick::plex: made.server = Server::plex; break;
        case Pick::kodi: made.server = Server::kodi; break;
        case Pick::audiobookshelf: made.server = Server::audiobookshelf; break;
        case Pick::kavita: made.server = Server::kavita; break;
        case Pick::komga: made.server = Server::komga; break;
        case Pick::nfo: made.nfo = !made.nfo; break;
        case Pick::by_days: made.layout = MemoryLayout::days; break;
        case Pick::by_months: made.layout = MemoryLayout::months; break;
        case Pick::by_events: made.layout = MemoryLayout::events; break;
        case Pick::in_place: made.layout = MemoryLayout::kept; break;
        case Pick::dated_names: made.dated_names = !made.dated_names; break;
        case Pick::write_dates: made.write_dates = !made.write_dates; break;
        case Pick::certain: made.certain = !made.certain; break;
        case Pick::retag: made.retag = !made.retag; break;
        case Pick::convert: made.convert = !made.convert; break;
        case Pick::report_misplaced: made.reports.misplaced = !made.reports.misplaced; break;
        case Pick::report_missing: made.reports.missing = !made.reports.missing; break;
        case Pick::report_narrow: made.reports.narrow = !made.reports.narrow; break;
        case Pick::report_junk: made.reports.junk = !made.reports.junk; break;
        case Pick::report_albums: made.reports.albums = !made.reports.albums; break;
        case Pick::report_lossless: made.reports.lossless = !made.reports.lossless; break;
        case Pick::report_broken: made.reports.broken = !made.reports.broken; break;
        case Pick::choose_off:
        case Pick::choose70:
        case Pick::choose80:
        case Pick::choose90: made.choosing = threshold_of(*lines_[row].pick); break;
        case Pick::titling_latin: made.titling = Titling::original_latin; break;
        case Pick::titling_own: made.titling = Titling::own; break;
        case Pick::titling_original: made.titling = Titling::original; break;
        case Pick::trash7: made.trash_days = 7; break;
        case Pick::trash30: made.trash_days = 30; break;
        case Pick::trash90: made.trash_days = 90; break;
        case Pick::trash_never: made.trash_days = 0; break;
        case Pick::forget: break;
    }

    if (made.holding != library_.holding) made.server = server_for(made.holding, library_);

    show(made, holding_why_, server_why_);

    LibraryChosen telling{made};

    notify(telling);
}

// The card that founds a library at `root` of `files`: it reads what `.twa` there says, then counts
// the films, the sound and the NFO files under it, a folder at a time, guessing what the library
// holds from that until a choice is made.
FoundingCard::FoundingCard(tal::Port<tal::fs::Files> files, tal::Path root) : files_(std::move(files)), root_(std::move(root)) { reads_.run(look_at_root()); }

// Its reading and founding end with it.
FoundingCard::~FoundingCard() {
    works_.cancel();
    reads_.cancel();
}

// "New library: <folder>".
std::string FoundingCard::title() const { return said::library::new_title(root_.name().empty() ? root_.text() : std::string{root_.name()}); }

// A view of the card for a pane.
std::shared_ptr<View> FoundingCard::viewed() { return std::make_shared<FoundingView>(std::static_pointer_cast<FoundingCard>(shared_from_this())); }

// The choices `given`, made by hand: the guess no longer changes them.
void FoundingCard::set_library(Library given) {
    chosen_ = true;
    library_ = given;
    look_for_books();
    tell_restated();
}

// Up to three examples of names, each as it lies now and where tidying puts it as chosen: of films
// and episodes counted, where the layout of the server puts them, those that would move first (an
// episode with nowhere to go left out); of music, the first tracks read, where their tags put them;
// of memories, the first photos read, where their layout and names put them by when they were
// taken, or nowhere (an empty place) where nothing says it.
std::vector<std::pair<std::string, std::string>> FoundingCard::examples() const {
    std::vector<std::pair<std::string, std::string>> moving;
    std::vector<std::pair<std::string, std::string>> staying;
    const int year = this_year(tal::Port<tal::Clock>{});

    if (of_books(library_.holding)) {
        if (books_of_ != library_.holding) return moving;

        for (const BookFound& one : books_)
            if (const Recognized made = book_recognized(root_, one, library_, AuthorFolders{}, false); !made.inside.empty() && !made.target.empty()) moving.push_back(made.inside.front());

        return moving;
    }

    if (library_.holding == Holding::comics) return books_of_ == Holding::comics ? strips_ : moving;

    if (library_.holding != Holding::films) {
        for (const auto& [one, told] : described_) {
            const std::string now = under(root_, one);

            if (library_.holding == Holding::music && sound(one.name())) {
                const Track track = track_tidied(track_of(one, told, year));

                moving.emplace_back(now, track_placed(track, track.discs.value_or(1) > 1 || track.disc.value_or(1) > 1, tal::text::lowered(one.extension())));
            } else if (library_.holding == Holding::memories && photo(one.name())) {
                const std::optional<Taken> taken = taken_from(witnesses_local(told, one.stem()));

                moving.emplace_back(now, taken ? memory_placed(now, taken->at, library_.layout, library_.dated_names) : std::string{});
            }
        }

        return moving;
    }

    for (const tal::Path& one : census_.samples) {
        const std::string now = under(root_, one);
        const std::string after = marks_kept(placed(named(one, year), library_.server, one.extension()), now);

        if (after.empty()) continue;

        (now == after ? staying : moving).emplace_back(now, after);
    }

    for (std::pair<std::string, std::string>& one : staying) {
        if (moving.size() >= shown_examples) break;

        moving.push_back(std::move(one));
    }

    if (moving.size() > shown_examples) moving.resize(shown_examples);

    return moving;
}

// Founds the library as chosen: setting aside the `.twa` of the old twa first, which the button
// of that card says it does; the card asks to be closed once it is done (`CloseAsked`), or says
// why it was not.
void FoundingCard::found_as_chosen() {
    if (founding_ || shelf_.found == Found::library) return;

    founding_ = true;
    trouble_.clear();
    tell_restated();
    works_.run(carry_out_founding());
}

// Asks to close the card (`CloseAsked`); the count stops with it.
void FoundingCard::cancel() {
    CloseAsked asked{*this};

    tell(asked);
}

// What `.twa` at the root says, then the count.
tal::Task<void> FoundingCard::look_at_root() {
    tal::Task<Shelf> reading = shelf_at(files_, root_);

    shelf_ = co_await std::move(reading);

    if (shelf_.found == Found::library) library_ = shelf_.library;

    tell_restated();

    tal::Task<void> counting = count();

    co_await std::move(counting);
}

// Counts the folders, films, sound, photos and NFO files under the root, folder after folder,
// `.twa` and what is hidden aside, the videos whose names say when they were taken among the films,
// and neither the artwork of films nor of music among the photos; a folder that cannot be read is
// passed by. The guess of what the library holds follows the count until a choice is made by hand.
// Last, the first photos and sound files are read for the examples of names.
tal::Task<void> FoundingCard::count() {
    std::deque<tal::Path> waiting{root_};

    while (!waiting.empty()) {
        const tal::Path here = std::move(waiting.front());
        std::vector<tal::fs::Entry> found;

        waiting.pop_front();

        try {
            tal::Task<std::vector<tal::fs::Entry>> listing = files_->list(here);

            found = co_await std::move(listing);
        } catch (const tal::Trouble&) {
        }

        std::sort(found.begin(), found.end(), [](const tal::fs::Entry& one, const tal::fs::Entry& other) { return one.where.text() < other.where.text(); });

        for (const tal::fs::Entry& one : found) {
            const std::string_view name = one.where.name();

            if (name.starts_with(".")) continue;

            if (one.type == tal::fs::Type::folder) {
                waiting.push_back(one.where);
            } else if (video(name)) {
                ++census_.videos;

                if (moment_named(one.where.stem())) ++census_.dated;

                if (census_.samples.size() < kept_samples) census_.samples.push_back(one.where);
            } else if (comic_bound(name)) {
                ++census_.comics;

                if (census_.strips.size() < shown_examples) census_.strips.push_back(one.where);
            } else if (ebook(name)) {
                ++census_.readable;

                if (tal::text::lowered(one.where.extension()) == "pdf") ++census_.printed;

                if (census_.volumes.size() < shown_examples) census_.volumes.push_back(one.where);
            } else if (spoken(name) && !sound(name)) {
                ++census_.chaptered;

                if (census_.songs.size() < shown_examples) census_.songs.push_back(one.where);
            } else if (sound(name)) {
                ++census_.sounds;

                if (census_.songs.size() < shown_examples) census_.songs.push_back(one.where);
            } else if (photo(name) && !artwork_named(tal::text::lowered(one.where.stem())) && !extra_artwork(here.name())) {
                ++census_.photos;

                if (census_.pictures.size() < shown_examples) census_.pictures.push_back(one.where);
            } else if (tal::text::lowered(one.where.extension()) == "nfo") {
                ++census_.nfos;
            }
        }

        ++census_.folders;

        if (!chosen_ && shelf_.found != Found::library) {
            library_.holding = guessed(census_);
            library_.server = server_for(library_.holding, Library{});
        }

        if (census_.folders % told_every == 0) tell_restated();
    }

    for (const std::vector<tal::Path>* samples : {&census_.pictures, &census_.songs}) {
        for (const tal::Path& one : *samples) {
            try {
                tal::Task<tal::meta::Description> reading = tal::meta::described(one, files_);

                described_.emplace_back(one, co_await std::move(reading));
            } catch (const tal::Trouble&) {
                described_.emplace_back(one, tal::meta::Description{});
            }
        }
    }

    if (!chosen_ && shelf_.found != Found::library && library_.holding == Holding::music && long_recordings()) {
        library_.holding = Holding::audiobooks;
        library_.server = server_for(library_.holding, Library{});
    }

    counting_ = false;
    look_for_books();
    tell_restated();
}

// Whether the sound files read as samples are long as those of books are, not as songs: more than
// `spoken_from` each.
bool FoundingCard::long_recordings() const {
    std::size_t sounds = 0;
    std::size_t lasting = 0;

    for (const auto& [one, told] : described_)
        if (spoken(one.name())) {
            ++sounds;

            if (told.properties.duration && *told.properties.duration >= spoken_from) ++lasting;
        }

    return sounds > 0 && lasting == sounds;
}

// Reads the first books or comics for the examples of names, once the count is over and the library
// is one of them, once for each kind.
void FoundingCard::look_for_books() {
    if (counting_ || books_of_ == library_.holding) return;

    if (of_books(library_.holding)) reads_.run(read_books());
    else if (library_.holding == Holding::comics) reads_.run(read_comics());
}

// The first comics, each as it lies now and where tidying puts it.
tal::Task<void> FoundingCard::read_comics() {
    const int year = this_year(tal::Port<tal::Clock>{});
    const auto folders = std::make_shared<SeriesFolders>();
    std::vector<std::pair<std::string, std::string>> made;

    for (const tal::Path& one : census_.strips) {
        try {
            const std::optional<tal::fs::Entry> entry = co_await files_->look(one);

            if (!entry) continue;

            std::vector<std::string> above;
            std::vector<tal::fs::Entry> read;

            for (tal::Path up = one.parent(); up.within(root_) && !up.same(root_); up = up.parent()) above.insert(above.begin(), std::string{up.name()});

            ComicsFound found = co_await comics_read(files_, *entry, std::move(above), year, read);
            const Recognized known = co_await comics_recognized(files_, root_, *entry, std::move(found), folders, library_.convert, year);

            if (!known.inside.empty()) made.push_back(known.inside.front());
        } catch (const tal::Trouble&) {
        }
    }

    if (library_.holding != Holding::comics) co_return;

    strips_ = std::move(made);
    books_of_ = Holding::comics;
    tell_restated();
}

// The first books of the kind the library holds, each in its folder or in its file alone.
tal::Task<void> FoundingCard::read_books() {
    const Holding holding = library_.holding;
    std::vector<BookFound> found;
    std::vector<tal::Path> read;

    for (const tal::Path& one : holding == Holding::audiobooks ? census_.songs : census_.volumes) {
        const tal::Path folder = one.parent();
        const bool alone = folder.same(root_);
        tal::fs::Entry entry;
        std::vector<std::string> above;
        std::vector<tal::fs::Entry> folders;

        entry.where = alone ? one : folder;
        entry.type = alone ? tal::fs::Type::file : tal::fs::Type::folder;

        if (std::any_of(read.begin(), read.end(), [&entry](const tal::Path& other) { return other.same(entry.where); })) continue;

        read.push_back(entry.where);

        for (tal::Path up = entry.where.parent(); up.within(root_) && !up.same(root_); up = up.parent()) above.insert(above.begin(), std::string{up.name()});

        try {
            tal::Task<std::vector<BookFound>> reading = books_read(files_, entry, holding, above, true, this_year(tal::Port<tal::Clock>{}), folders);
            std::vector<BookFound> made = co_await std::move(reading);

            found.insert(found.end(), std::make_move_iterator(made.begin()), std::make_move_iterator(made.end()));
        } catch (const tal::Trouble&) {
        }
    }

    if (library_.holding != holding) co_return;

    if (found.size() > shown_examples) found.resize(shown_examples);

    books_ = std::move(found);
    books_of_ = holding;
    tell_restated();
}

// Founds the library (`found_on`) and asks to close the card. Refused for want of rights, it asks
// for those of an administrator (`ask_rights`) and goes on with them; a trouble on the way stays on
// the card.
tal::Task<void> FoundingCard::carry_out_founding() {
    std::optional<tal::Trouble> met;

    try {
        tal::Task<void> founding = found_on(files_);

        co_await std::move(founding);
    } catch (const tal::Trouble& why) {
        met = why;
    }

    if (met) {
        tal::Task<Lending> asking = ask_rights(title(), files_, *met, met->where().empty() ? root_ / den : tal::Path{met->where()});
        const Lending lent = co_await std::move(asking);

        trouble_ = lent.refusal;

        if (lent.files) {
            try {
                tal::Task<void> founding = found_on(*lent.files);

                co_await std::move(founding);
            } catch (const tal::Trouble& why) {
                trouble_ = why.what();
            }
        }
    }

    founding_ = false;

    if (trouble_.empty()) {
        cancel();

        co_return;
    }

    tell_restated();
}

// Sets the old `.twa` aside when there is one (once, however many times it is tried) and founds the
// library, on `files`.
tal::Task<void> FoundingCard::found_on(tal::Port<tal::fs::Files> files) {
    if (shelf_.found == Found::old && !set_aside_) {
        tal::Task<tal::Path> moving = set_aside(files, root_);

        (void)co_await std::move(moving);
        set_aside_ = true;
    }

    tal::Task<void> making = found_library(files, root_, library_);

    co_await std::move(making);
}

// The views are told the card changed (`Restated`).
void FoundingCard::tell_restated() {
    Restated made;

    tell(made);
}

// The view of founding a library, in the class "founding": its heading, what `.twa` there says
// (the old twa's, set aside on founding; a library already, whose settings are in the options; a
// broken one, written anew), the choices, the examples of names and the buttons "Found" (or "Set
// aside and found") and "Cancel". ↓ off the last choice goes to the buttons, ↑ back, ← → between
// them. All of it scrolls in a view taller than the room, following the cursor of the choices and
// the button with the focus, a bar beside it.
FoundingView::FoundingView(std::shared_ptr<FoundingCard> card) : View(card) {
    add_class("founding");

    tal::Row& row = children().add<tal::Row>();
    Viewport& view = row.children().add<Viewport>();

    view.set_share(tal::Share{1, 0});

    tal::Column& column = view.children().add<tal::Column>();

    heading_ = &column.children().add<tal::Label>();
    heading_->add_class("heading");
    note_ = &column.children().add<tal::Label>();
    note_->wrap = true;
    choices_ = &column.children().add<LibraryChoices>();
    examples_heading_ = &column.children().add<tal::Label>(said::library::examples());
    examples_heading_->add_class("heading");
    examples_ = &column.children().add<tal::Column>();
    hint_ = &column.children().add<tal::Label>(said::library::founding_hint());
    hint_->add_class("hint");
    hint_->wrap = true;

    tal::Row& buttons = column.children().add<tal::Row>(2);

    found_ = &buttons.children().add<tal::Button>(std::make_shared<tal::Action>(said::library::found()));
    found_->primary = true;
    cancel_ = &buttons.children().add<tal::Button>(std::make_shared<tal::Action>(said::library::cancel()));
    (void)row.children().add<PaneScroll>(view);
    view.watch(choices_->list());
    view.watch(*found_);
    view.watch(*cancel_);
    show();

    hooks_.add(card->on<Restated>([this](Restated&) { show(); }));
    hooks_.add(choices_->on<LibraryChosen>([this](LibraryChosen& what) { founding_card().set_library(what.library); }));
    hooks_.add(found_->action().on<tal::Run>([this](tal::Run&) { founding_card().found_as_chosen(); }));
    hooks_.add(cancel_->action().on<tal::Run>([this](tal::Run&) { founding_card().cancel(); }));
    hooks_.add(choices_->list().on<tal::KeyEvent>([this](tal::KeyEvent& what) {
        if (what.key != tal::Key{tal::Code::down} || *choices_->list().current + 1 < choices_->list().model().rows()) return;

        what.take();
        found_->focus();
    }));

    for (tal::Button* one : {found_, cancel_})
        hooks_.add(one->on<tal::KeyEvent>([this, one](tal::KeyEvent& what) {
            const tal::Code code = what.key.mods() == tal::Mods{} ? what.key.code() : tal::Code::none;

            if (code == tal::Code::up) choices_->list().focus();
            else if (code == tal::Code::left || code == tal::Code::right) (one == found_ ? cancel_ : found_)->focus();
            else return;

            what.take();
        }));
}

// The focus goes to the choices.
void FoundingView::focus_in() { choices_->list().focus(); }

// The card it shows.
FoundingCard& FoundingView::founding_card() const { return static_cast<FoundingCard&>(card()); }

// Shows the card as it stands: the heading, the note of what is there or of the count, the choices
// with why (once counted, the cursor on the kind guessed where it stands on a kind and nothing was
// chosen by hand), the examples, the button that founds (disabled for a library already, or while
// founding) and a trouble when founding failed.
void FoundingView::show() {
    const FoundingCard& card = founding_card();
    const Census& census = card.census();
    const Shelf& shelf = card.shelf();

    heading_->text = card.root().text();

    std::string note;

    if (shelf.found == Found::old) note = said::library::old();
    else if (shelf.found == Found::library) note = said::library::already();
    else if (shelf.found == Found::broken) note = shelf.trouble + " " + said::library::rewritten_on_founding();

    if (!card.trouble().empty()) note = said::library::unfounded(card.trouble());

    note_->text = note;

    const std::string counted = said::library::counted(std::to_string(census.videos), std::to_string(census.sounds + census.chaptered), std::to_string(census.readable), std::to_string(census.comics), std::to_string(census.photos), std::to_string(census.nfos));
    const std::string holding_why = card.counting() ? said::library::counting(std::to_string(census.folders)) + " · " + counted : counted;
    const std::string server_why = census.nfos > 0 ? said::library::nfo_seen() : said::library::server_default();

    choices_->show(card.library(), holding_why, server_why);

    if (!card.counting() && !pointed_) {
        pointed_ = true;

        if (!card.chosen()) choices_->point_at_kind();
    }

    examples_->children().clear();

    const std::vector<std::pair<std::string, std::string>> examples = card.examples();

    const Holding holding = card.library().holding;

    if (examples.empty() && (holding == Holding::films || !card.looking())) {
        examples_->children().add<tal::Label>(holding == Holding::music ? said::library::no_music() : holding == Holding::memories ? said::library::no_memories() : holding == Holding::audiobooks ? said::library::no_audiobooks()
                                                                                                                                                           : holding == Holding::ebooks ? said::library::no_ebooks() : holding == Holding::comics ? said::library::no_comics() : said::library::no_films())
            .add_class("hint");
    }

    for (const auto& [now, after] : examples) {
        examples_->children().add<tal::Label>("  " + now).add_class("hint");

        if (after.empty()) examples_->children().add<tal::Label>("  · " + said::library::undated()).add_class("hint");
        else examples_->children().add<tal::Label>((now == after ? "  ✔ " : "  → ") + after);
    }

    found_->action().set_text(shelf.found == Found::old ? said::library::set_aside_and_found() : said::library::found());
    found_->action().enable(shelf.found != Found::library && !card.busy());
}

}
