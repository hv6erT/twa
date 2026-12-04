#include "screen.hpp"

#include <algorithm>
#include <utility>

#include "tal/clock.hpp"
#include "tal/layout.hpp"
#include "tal/trouble.hpp"

#include "evidence.hpp"
#include "library.hpp"
#include "mediasaid.hpp"
#include "shelving.hpp"
#include "tidying.hpp"
#include "item.hpp"
#include "nfo.hpp"
#include "said.hpp"
#include "searching.hpp"
#include "web.hpp"

namespace twa {

// What the card of an item asks of the screen: the window of its posters, of its description
// from the sources, or of the search that identifies it.
void Screen::item_asked(const ItemAsked& what) {
    PropertiesCard& info = what.card;

    switch (what.what) {
        case ItemAsked::What::poster:
            if (info.item()) posters_shown(info.files(), *info.item(), info.inquiry(), info.identities());

            break;
        case ItemAsked::What::fill: filling(info); break;
        case ItemAsked::What::identify: identifying(info); break;
    }
}

// "Poster from the source": the window of the posters of the item the card of properties active
// shows, of the covers of the album the album card active shows (`AlbumCard::ask_cover`), or of the
// posters of the item under the cursor of the folder card active (`postering_from`).
void Screen::postering() {
    Pane* pane = workspace_->active();

    if (auto* info = pane != nullptr ? dynamic_cast<PropertiesCard*>(pane->card()) : nullptr) {
        if (info->item()) posters_shown(info->files(), *info->item(), info->inquiry(), info->identities());

        return;
    }

    if (auto* album = pane != nullptr ? dynamic_cast<AlbumCard*>(pane->card()) : nullptr) {
        album->ask_cover();

        return;
    }

    FolderCard* card = folder_card();
    const std::optional<tal::fs::Entry> under = card != nullptr ? card->current() : std::nullopt;

    if (!under) return;

    works_.run(postering_from(std::static_pointer_cast<FolderCard>(card->shared_from_this()), *under));
}

// The item of `entry` of the folder card `card` read (`item_of`); the window of its posters, by
// the numbers of its description and of the recognition of the card. Nothing for what is no item.
tal::Task<void> Screen::postering_from(std::weak_ptr<FolderCard> card, tal::fs::Entry entry) {
    tal::Port<tal::fs::Files> files;

    if (const std::shared_ptr<FolderCard> one = card.lock()) files = one->files();
    else co_return;

    std::optional<Item> item = co_await item_of(files, std::move(entry), this_year(tal::Port<tal::Clock>{}));
    const std::shared_ptr<FolderCard> one = card.lock();

    if (!item || one == nullptr) co_return;

    const Recognition* known = one->recognition();

    posters_shown(files, *item, known != nullptr ? known->inquiry() : nullptr, item_identities(*item, known));
}

// The window of the posters of `item` (on `files`), from TMDB: asked of `inquiry` by `known` in
// the background (`postered`), the thumbnails of a page fetched as it is shown (`thumbed`), the
// poster chosen fetched in full and kept as the item's (`poster_taken`). Without an inquiry (no
// source on) the sources are silent; nothing for an item without a poster (an episode).
void Screen::posters_shown(tal::Port<tal::fs::Files> files, Item item, std::shared_ptr<Inquiry> inquiry, std::vector<Identity> known) {
    if (item.poster.empty()) return;

    tal::Layers* above = layers();

    if (above == nullptr) return;

    auto form = std::make_shared<PosterForm>(std::string{item.where.name()}, std::string{source_named("tmdb")}, std::string{item.poster.name()});
    const std::weak_ptr<PosterForm> held = form;
    const Form kind = item.kind == NfoKind::tvshow ? Form::series : Form::film;

    hooks_.add(form->on<PostersPaged>([this, held](PostersPaged& what) { works_.run(thumbed(held, what.first)); }));
    hooks_.add(form->on<PosterChosen>([this, held, files, item](PosterChosen& what) {
        const std::shared_ptr<PosterForm> window = held.lock();

        if (window == nullptr || what.chosen >= window->posters().size()) return;

        works_.run(poster_taken(held, files, item, window->posters()[what.chosen].large));
    }));

    (void)above->open(form);

    if (inquiry == nullptr) form->silent();
    else works_.run(postered(held, std::move(inquiry), kind, std::move(known)));
}

// The posters of the film or the series (`kind`) known by `known` asked of `inquiry` for the
// window `form`: shown with the thumbnails of the first page (`thumbed`), or none, or the sources
// silent; the answers kept.
tal::Task<void> Screen::postered(std::weak_ptr<PosterForm> form, std::shared_ptr<Inquiry> inquiry, Form kind, std::vector<Identity> known) {
    std::vector<Poster> got;
    bool silent = false;

    try {
        got = co_await inquiry->posters(kind, std::move(known));
    } catch (const tal::Trouble&) {
        silent = true;
    }

    try {
        co_await inquiry->kept();
    } catch (const tal::Trouble&) {
    }

    const std::shared_ptr<PosterForm> window = form.lock();

    if (window == nullptr) co_return;

    if (silent) {
        window->silent();

        co_return;
    }

    window->offered(std::move(got));
    co_await thumbed(form, 0);
}

// The thumbnails of the page from `first` of the window `form` fetched one by one, each shown as
// it comes; one that fails stays blank. Stops once the window closes or shows another page.
tal::Task<void> Screen::thumbed(std::weak_ptr<PosterForm> form, std::size_t first) {
    for (std::size_t at = first; at < first + PosterForm::on_page; ++at) {
        std::string address;

        {
            const std::shared_ptr<PosterForm> window = form.lock();

            if (window == nullptr || window->first() != first || at >= window->posters().size()) co_return;

            address = window->posters()[at].small;
        }

        tal::Bytes picture;

        try {
            picture = co_await picture_from(tal::Port<Web>{}, std::move(address));
        } catch (const tal::Trouble&) {
            continue;
        }

        if (const std::shared_ptr<PosterForm> window = form.lock()) window->pictured(at, std::move(picture));
    }
}

// The poster at `address` fetched in full and kept as the poster of `item` (on `files`) where
// the server wants it, the poster there was put aside so that the journal takes it back
// (`replaced`); the cards showing the item look again and the window `form` closes, or says why
// the poster was not fetched or kept.
tal::Task<void> Screen::poster_taken(std::weak_ptr<PosterForm> form, tal::Port<tal::fs::Files> files, Item item, std::string address) {
    std::vector<Operation::Trace> traces;
    std::string why;

    try {
        tal::Bytes picture = co_await picture_from(tal::Port<Web>{}, std::move(address));

        traces = co_await replaced(files, item.root, item.poster, std::move(picture));
    } catch (const tal::Trouble& trouble) {
        why = trouble.what();
    }

    const std::shared_ptr<PosterForm> window = form.lock();

    if (!why.empty()) {
        if (window != nullptr) window->refused(why);

        co_return;
    }

    journal_->noted(Journal::Act::rewrite, std::move(traces));

    for (Card* one : workspace_->cards()) {
        if (auto* info = dynamic_cast<PropertiesCard*>(one); info != nullptr && info->item() && info->item()->where.same(item.where)) info->relook();

        if (auto* folder = dynamic_cast<FolderCard*>(one); folder != nullptr && folder->folder().same(item.poster.parent())) folder->refresh();
    }

    if (window != nullptr) window->close();
}

// The window of the covers of the album `card` shows, from the Cover Art Archive: asked of its
// inquiry by the release chosen and its group in the background (`covered`), the thumbnails of a
// page fetched as it is shown (`thumbed`), the cover chosen fetched in full and kept as cover.jpg
// of the album (`cover_taken`). Without an inquiry, or a release to ask by, the sources are
// silent.
void Screen::covers_shown(AlbumCard& card) {
    tal::Layers* above = layers();

    if (above == nullptr || !card.folder()) return;

    auto form = std::make_shared<PosterForm>(std::string{card.folder()->name()}, said::album::cover_source(), "cover.jpg", true);
    const std::weak_ptr<PosterForm> held = form;
    const std::weak_ptr<AlbumCard> album = std::static_pointer_cast<AlbumCard>(card.shared_from_this());
    std::vector<Identity> known = card.identities();

    hooks_.add(form->on<PostersPaged>([this, held](PostersPaged& what) { works_.run(thumbed(held, what.first)); }));
    hooks_.add(form->on<PosterChosen>([this, held, album](PosterChosen& what) {
        const std::shared_ptr<PosterForm> window = held.lock();

        if (window == nullptr || what.chosen >= window->posters().size()) return;

        works_.run(cover_taken(held, album, window->posters()[what.chosen].large));
    }));

    (void)above->open(form);

    if (card.inquiry() == nullptr || known.empty()) form->silent();
    else works_.run(covered(held, card.inquiry(), std::move(known)));
}

// The covers of the album known by `known` asked of `inquiry` for the window `form`: shown with
// the thumbnails of the first page (`thumbed`), or none, or the sources silent; the answers kept.
tal::Task<void> Screen::covered(std::weak_ptr<PosterForm> form, std::shared_ptr<Inquiry> inquiry, std::vector<Identity> known) {
    std::vector<Poster> got;
    bool silent = false;

    try {
        got = co_await inquiry->covers(std::move(known));
    } catch (const tal::Trouble&) {
        silent = true;
    }

    try {
        co_await inquiry->kept();
    } catch (const tal::Trouble&) {
    }

    const std::shared_ptr<PosterForm> window = form.lock();

    if (window == nullptr) co_return;

    if (silent) {
        window->silent();

        co_return;
    }

    if (got.empty()) {
        window->none();

        co_return;
    }

    window->offered(std::move(got));
    co_await thumbed(form, 0);
}

// The cover at `address` fetched in full and kept as cover.jpg of the album `card` shows, the one
// there was put aside so that the journal takes it back (`replaced`); the card and the folder
// cards there look again and the window `form` closes, or says why the cover was not kept.
tal::Task<void> Screen::cover_taken(std::weak_ptr<PosterForm> form, std::weak_ptr<AlbumCard> card, std::string address) {
    std::vector<Operation::Trace> traces;
    std::string why;
    tal::Port<tal::fs::Files> files;
    tal::Path root;
    tal::Path folder;

    if (const std::shared_ptr<AlbumCard> one = card.lock(); one != nullptr && one->folder()) {
        files = one->files();
        root = one->root();
        folder = *one->folder();
    } else {
        co_return;
    }

    try {
        tal::Bytes picture = co_await picture_from(tal::Port<Web>{}, std::move(address));
        const tal::Path cover = folder / "cover.jpg";

        traces = co_await replaced(files, root, cover, std::move(picture));
    } catch (const tal::Trouble& trouble) {
        why = trouble.what();
    }

    const std::shared_ptr<PosterForm> window = form.lock();

    if (!why.empty()) {
        if (window != nullptr) window->refused(why);

        co_return;
    }

    journal_->noted(Journal::Act::rewrite, std::move(traces));

    for (Card* one : workspace_->cards()) {
        if (auto* album = dynamic_cast<AlbumCard*>(one); album != nullptr && album->folder() && album->folder()->same(folder)) album->relook();

        if (auto* listing = dynamic_cast<FolderCard*>(one); listing != nullptr && listing->folder().same(folder)) listing->refresh();
    }

    if (window != nullptr) window->close();
}

// The window of the description of the item `info` shows from the sources: the details asked in
// the background (`filled`); "Write NFO" writes the fields that change, with the numbers of the
// sources, and closes it. Without an inquiry (no source on) the sources are silent.
void Screen::filling(PropertiesCard& info) {
    const std::optional<Item>& item = info.item();
    const std::shared_ptr<Inquiry> inquiry = info.inquiry();

    if (!item) return;

    auto form = std::make_shared<FillForm>(std::string{item->where.name()});
    const std::weak_ptr<FillForm> held = form;
    const std::weak_ptr<PropertiesCard> card = std::static_pointer_cast<PropertiesCard>(info.shared_from_this());
    tal::Layers* above = layers();

    if (above == nullptr) return;

    (void)above->open(form);

    if (inquiry == nullptr) form->silent();
    else works_.run(filled(held, card, inquiry));
}

namespace {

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

}

// The details of the item of `info` asked of `inquiry` for the window `form`: each field of its
// description the source fills or says otherwise, as "name: now → from the source"; none when the
// sources know nothing, the same when nothing changes, silent when they all failed. Accepted, the
// fields go to the description with the numbers of the sources (`PropertiesCard::describe`) and the
// window closes.
tal::Task<void> Screen::filled(std::weak_ptr<FillForm> form, std::weak_ptr<PropertiesCard> info, std::shared_ptr<Inquiry> inquiry) {
    std::optional<Details> got;
    bool silent = false;
    Form kind = Form::film;
    std::vector<Identity> known;

    if (const std::shared_ptr<PropertiesCard> card = info.lock()) {
        if (card->item() && card->item()->kind == NfoKind::tvshow) kind = Form::series;

        known = card->identities();
    }

    try {
        got = co_await inquiry->details(kind, std::move(known));
    } catch (const tal::Trouble&) {
        silent = true;
    }

    try {
        co_await inquiry->kept();
    } catch (const tal::Trouble&) {
    }

    const std::shared_ptr<FillForm> window = form.lock();
    const std::shared_ptr<PropertiesCard> card = info.lock();

    if (window == nullptr || card == nullptr || !card->item()) co_return;

    if (silent) {
        window->silent();

        co_return;
    }

    if (!got) {
        window->none();

        co_return;
    }

    const Item& item = *card->item();
    std::vector<std::pair<Field, std::string>> fields;
    std::vector<std::string> lines;

    for (const Field one : nfo_fields(item.kind)) {
        const std::string now = item.described ? nfo_value(*item.described, one) : std::string{};
        const std::string offered = detail_of(*got, one);

        if (offered.empty() || offered == now) continue;

        fields.emplace_back(one, offered);
        lines.push_back(said::item::fill_row(field_said(one), now.empty() ? std::string{"—"} : now, offered));
    }

    if (fields.empty()) {
        window->same();

        co_return;
    }

    window->offered(std::move(lines));

    const std::weak_ptr<PropertiesCard> asked = card;
    const std::vector<Identity> numbers = got->known;

    hooks_.add(window->on<FillAccepted>([form, asked, fields, numbers](FillAccepted&) {
        if (const std::shared_ptr<PropertiesCard> one = asked.lock()) one->describe(fields, numbers);

        if (const std::shared_ptr<FillForm> shown = form.lock()) shown->close();
    }));
}

// "Search…" in the card `album`: the window that searches the sources of music for
// it, by its artist, its title and its tracks; the release chosen goes to the card for the tags
// (`AlbumCard::take`), and "Type it…" only closes the window, as the tags are typed in the card.
void Screen::album_searching(AlbumCard& album) {
    if (album.inquiry() == nullptr) return;

    const std::string album_title = album.known().name.title.empty() && !album.tracks().empty() ? album.tracks().front().album : album.known().name.title;
    const std::string name = album.folder() ? std::string{album.folder()->name()} : album_title;
    auto form = std::make_shared<AlbumSearchForm>(name, AlbumClues{album.known().artist, album_title, album.known().name.year, album.tracks()}, album.inquiry());
    const std::weak_ptr<AlbumSearchForm> held = form;
    const std::weak_ptr<AlbumCard> card = std::static_pointer_cast<AlbumCard>(album.shared_from_this());

    hooks_.add(form->on<AlbumIdentified>([card](AlbumIdentified& what) {
        if (const std::shared_ptr<AlbumCard> one = card.lock()) one->take(std::move(what.release));
    }));
    hooks_.add(form->on<ManualAsked>([held](ManualAsked&) {
        if (const std::shared_ptr<AlbumSearchForm> window = held.lock()) window->close();
    }));

    if (shown(form)) form->focused();
}

// "Identify…" in the card `info`: the window that searches the sources for its item, named as its
// file and its description say (with the size of its picture, when the card read the file), a
// series sought for a series; nothing is renamed. The result
// chosen gives the item its numbers and description (`identified`); "Type it…" only closes the
// window, as the description is typed in the card itself. Without an inquiry nothing opens.
void Screen::identifying(PropertiesCard& info) {
    const std::optional<Item>& item = info.item();
    const std::shared_ptr<Inquiry> inquiry = info.inquiry();

    if (!item || inquiry == nullptr) return;

    Recognized known;
    const tal::Path file = item->video.empty() ? item->where : item->video;

    known.standing = Standing::unknown;
    known.now = std::string{file.name()};
    known.name = named(file, this_year(tal::Port<tal::Clock>{}));
    known.episodes = item->kind == NfoKind::tvshow ? std::max<std::size_t>(item->episodes.size(), 1) : 0;

    if (info.described().size() == 1 && info.described().front())
        if (const tal::meta::Stream* picture = picture_of(*info.described().front()); picture != nullptr && picture->width && picture->height)
            known.picture = std::to_string(*picture->width) + "×" + std::to_string(*picture->height);

    if (item->described) {
        const std::string described_title = nfo_value(*item->described, Field::nfo_title);
        const std::string year = nfo_value(*item->described, Field::nfo_year);

        if (!described_title.empty()) known.name.title = described_title;

        if (year.size() == 4 && std::all_of(year.begin(), year.end(), [](char one) { return one >= '0' && one <= '9'; })) known.name.year = std::stoi(year);
    }

    auto form = std::make_shared<SearchForm>(std::string{item->where.name()}, known, item->library.server, inquiry, false);
    const std::weak_ptr<SearchForm> held = form;
    const std::weak_ptr<PropertiesCard> card = std::static_pointer_cast<PropertiesCard>(info.shared_from_this());

    hooks_.add(form->on<Identified>([this, card, inquiry](Identified& what) { works_.run(identified(card, inquiry, std::move(what.known))); }));
    hooks_.add(form->on<ManualAsked>([held](ManualAsked&) {
        if (const std::shared_ptr<SearchForm> window = held.lock()) window->close();
    }));

    if (shown(form)) form->focused();
}

// The item of `info` identified as `made` says (its candidate chosen): the details of that
// candidate asked of `inquiry`, the fields of its description they fill or change, and its numbers
// at the sources (the candidate's alone when the sources give no details), given to the card
// (`PropertiesCard::describe`).
tal::Task<void> Screen::identified(std::weak_ptr<PropertiesCard> info, std::shared_ptr<Inquiry> inquiry, Recognized made) {
    const Candidate* best = made.consulted ? made.consulted->best() : nullptr;

    if (best == nullptr) co_return;

    const Identity number{best->source, best->id};
    std::optional<Details> got;

    try {
        tal::Task<std::optional<Details>> asking = inquiry->details(best->form, {number});

        got = co_await std::move(asking);
    } catch (const tal::Trouble&) {
    }

    try {
        tal::Task<void> keeping = inquiry->kept();

        co_await std::move(keeping);
    } catch (const tal::Trouble&) {
    }

    const std::shared_ptr<PropertiesCard> card = info.lock();

    if (card == nullptr || !card->item()) co_return;

    const Item& item = *card->item();
    std::vector<std::pair<Field, std::string>> fields;

    if (got)
        for (const Field one : nfo_fields(item.kind)) {
            const std::string now = item.described ? nfo_value(*item.described, one) : std::string{};
            const std::string offered = detail_of(*got, one);

            if (!offered.empty() && offered != now) fields.emplace_back(one, offered);
        }

    std::vector<Identity> numbers = got ? got->known : std::vector<Identity>{};

    if (std::none_of(numbers.begin(), numbers.end(), [&number](const Identity& one) { return one == number; })) numbers.insert(numbers.begin(), number);

    card->describe(std::move(fields), std::move(numbers));
}

// Entries `entries` copied or moved (`kind`) through `files` into the folder `to`: into a library
// (of films, asking the sources; of music, by the tags), from one folder outside it, the window of
// their coming in (`IntakeForm`), every entry weighed there before anything moves; anything else
// straight into the queue as before.
tal::Task<void> Screen::arriving(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> entries, tal::Path to) {
    std::optional<std::pair<tal::Path, Shelf>> found;

    try {
        found = co_await shelf_of(files, to);
    } catch (const tal::Trouble&) {
    }

    const bool library = found && found->second.found == Found::library;
    const bool music = library && found->second.library.holding == Holding::music;
    const tal::Path from = entries.empty() ? tal::Path{} : entries.front().where.parent();
    bool coming = library && !entries.empty();

    for (const tal::fs::Entry& one : entries)
        if (one.where.within(found->first) || !one.where.parent().same(from)) coming = false;

    if (!coming) {
        (void)operations_->add(kind, files, std::move(entries), to);

        co_return;
    }

    auto recognition = std::make_shared<Recognition>(files, found->first, found->second.library);

    if (!music) recognition->consult(consulted(false));

    recognition->start(from, entries);

    auto intake = std::make_shared<Intake>(files, found->first, found->second.library, kind, from, std::move(entries), options_->vetting(), recognition);

    intaken(intake);
}

// The window of the coming in `intake`: Enter on an item asks its title and year over it
// (`intake_titling`). The intake is held while the window is open and, once it carries in, until
// its steps go to the queue, the foot of the screen saying how it goes (`FileActions::shelving`),
// or why they could not be worked out.
void Screen::intaken(const std::shared_ptr<Intake>& intake) {
    auto form = std::make_shared<IntakeForm>(intake);
    const std::weak_ptr<Intake> held = intake;

    hooks_.add(form->on<TitleAsked>([this, held](TitleAsked& what) { intake_titling(held, what.item, what.typed); }));
    hooks_.add(intake->on<ShelveAsked>([this, held](ShelveAsked& what) {
        const std::shared_ptr<Operation> made = operations_->shelve(what.kind, what.files, what.shelving);
        const std::optional<tal::Key> key = commands_.find("queue")->key();

        actions_->shelving(made, what.items, key ? tal::to_string(*key) : std::string{});
        intake_done(held);
    }));
    hooks_.add(intake->on<IntakeStopped>([this, held](IntakeStopped& what) {
        actions_->noted(said::intake::stopped(what.why));
        intake_done(held);
    }));
    hooks_.add(form->on<tal::Closed>([this, held](tal::Closed&) {
        const std::shared_ptr<Intake> one = held.lock();

        if (one != nullptr && !one->running()) intake_done(held);
    }));
    intakes_.push_back(intake);

    if (tal::Layers* above = layers()) {
        (void)above->open(form);
        form->focused();
    }
}

// The coming in `intake` let go, once its steps are told, in a turn of its own: it is telling them.
void Screen::intake_done(std::weak_ptr<Intake> intake) { works_.run(intake_let_go(std::move(intake))); }

// Lets go of the coming in `intake` once the turn that told its end is over.
tal::Task<void> Screen::intake_let_go(std::weak_ptr<Intake> intake) {
    co_await tal::after(std::chrono::milliseconds{0});

    const std::shared_ptr<Intake> one = intake.lock();

    std::erase(intakes_, one);
}

// The title and year of the item `item` of the coming in `intake` asked by hand over its window,
// holding `typed`: set there, or the window says that it wants a year and stays (an album wants
// none).
void Screen::intake_titling(std::weak_ptr<Intake> intake, std::size_t item, std::string typed) {
    const std::shared_ptr<Intake> one = intake.lock();

    if (one == nullptr || item >= one->items().size()) return;

    auto form = std::make_shared<TitleForm>(one->items()[item].name, std::move(typed));
    const std::weak_ptr<TitleForm> held = form;

    hooks_.add(form->on<TitleGiven>([intake, held, item](TitleGiven& what) {
        const std::shared_ptr<TitleForm> window = held.lock();
        const std::shared_ptr<Intake> asked = intake.lock();

        if (window == nullptr || asked == nullptr) return;

        if (!asked->name(item, what.text)) {
            window->refused(said::tidy::unparsed());

            return;
        }

        window->close();
    }));

    if (tal::Layers* above = layers()) {
        (void)above->open(form);
        form->focused();
    }
}

}
