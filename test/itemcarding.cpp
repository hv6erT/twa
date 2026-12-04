#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/meta.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "info.hpp"
#include "properties.hpp"
#include "item.hpp"
#include "itemforms.hpp"
#include "journal.hpp"
#include "library.hpp"
#include "mediasaid.hpp"
#include "nfo.hpp"
#include "pictures.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "searching.hpp"
#include "sources.hpp"

// The card of an item of a library of films: its description changed in its rows, written by Ctrl+S
// with what twa does not know kept and taken back by the journal; made where the library keeps
// descriptions, refused where it keeps none or where the description is a release's; filled from
// the source once its changes were seen; a series with its seasons counted against the source, an
// episode named anew and taken back; the posters of the source chosen, kept and taken back; and
// the thumbnails of the candidates beside a decision of the tidying.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::Field;
using twa::Journal;
using twa::PropertiesCard;
using twa::SheetRow;
using twa::trial::Desk;

// The key of TMDB the trials keep in the store; never a real one.
constexpr std::string_view trial_key = "0123456789abcdef0123456789abcdef";

// The description of Blade Runner on the disk, with what twa does not know: a comment, a rating.
constexpr std::string_view blade_nfo = "<?xml version=\"1.0\"?>\n<movie>\n  <!-- by hand -->\n  <title>Łowca androidów</title>\n  <year>1982</year>\n"
                                       "  <rating max=\"10\">8.1</rating>\n  <uniqueid type=\"tmdb\">78</uniqueid>\n</movie>\n";

// The text of the file `where` on the disk of `desk`.
std::string text_at(Desk& desk, const std::string& where) { return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{where}))); }

// Whether `where` is on the disk of `desk`.
bool on_disk(Desk& desk, const std::string& where) {
    try {
        (void)tal::wait(desk.loop, desk.memory->look(Path{where}));
    } catch (const tal::Trouble&) {
        return false;
    }

    return true;
}

// The names in the folder `where` of the disk of `desk`.
std::vector<std::string> names_in(Desk& desk, const std::string& where) {
    std::vector<std::string> made;

    for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->list(Path{where}))) made.emplace_back(one.where.name());

    std::sort(made.begin(), made.end());

    return made;
}

// The library of films /Filmy (keeping descriptions when `nfo`): Blade Runner in its folder with
// its description, subtitles and poster; Heat loose without a description; a release's NFO
// beside Ronin; Poirot, a series of two seasons.
void shelved(Desk& desk, bool nfo = true) {
    desk.folder("/Filmy/Blade Runner (1982)");
    desk.file("/Filmy/Blade Runner (1982)/Blade Runner (1982).mkv", "bbbbbbbb");
    desk.file("/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo", blade_nfo);
    desk.file("/Filmy/Blade Runner (1982)/Blade Runner (1982).pl.srt", "1");
    desk.file("/Filmy/Blade Runner (1982)/poster.jpg", "old poster");
    desk.file("/Filmy/Heat (1995).mkv", "h");
    desk.file("/Filmy/Heat (1995).pl.srt", "1");
    desk.folder("/Filmy/Ronin (1998)");
    desk.file("/Filmy/Ronin (1998)/Ronin (1998).mkv", "r");
    desk.file("/Filmy/Ronin (1998)/Ronin (1998).nfo", "Ronin.1998.1080p.BluRay\nhttps://www.imdb.com/title/tt0122690/");
    desk.folder("/Filmy/Poirot (1989)/Season 01");
    desk.folder("/Filmy/Poirot (1989)/Season 02");
    desk.file("/Filmy/Poirot (1989)/tvshow.nfo", "<tvshow><title>Poirot</title><uniqueid type=\"imdb\">tt0096555</uniqueid></tvshow>");
    desk.file("/Filmy/Poirot (1989)/Season 01/Poirot (1989) S01E01 - The Adventure of the Clapham Cook.mkv", "1");
    desk.file("/Filmy/Poirot (1989)/Season 01/Poirot (1989) S01E02 - Murder in Mews.mkv", "2");
    desk.file("/Filmy/Poirot (1989)/Season 01/Poirot (1989) S01E02 - Murder in Mews.pl.srt", "s");
    desk.file("/Filmy/Poirot (1989)/Season 01/Poirot (1989) S01E02 - Murder in Mews.nfo", "<episodedetails><title>Murder in Mews</title><season>1</season></episodedetails>");
    desk.file("/Filmy/Poirot (1989)/Season 01/Poirot (1989) S01E02 - Murder in Mews notes.txt", "n");
    desk.file("/Filmy/Poirot (1989)/Season 02/Poirot (1989) S02E01 - Peril at End House.mkv", "3");

    twa::Library library;

    library.nfo = nfo;
    tal::wait(desk.loop, twa::founded(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, library));
}

// The episodes of Poirot as TVmaze gives them: three in the first season, one in the second.
constexpr std::string_view poirot_episodes = R"json([
  {"season": 1, "number": 1, "name": "The Adventure of the Clapham Cook", "type": "regular"},
  {"season": 1, "number": 2, "name": "Murder in the Mews", "type": "regular"},
  {"season": 1, "number": 3, "name": "The Adventure of Johnnie Waverly", "type": "regular"},
  {"season": 2, "number": 1, "name": "Peril at End House", "type": "regular"}
])json";

// A screen over the disk of `desk`, home at /Filmy, in two columns, shown on `scene`, with
// `settings` (else those of the desk).
struct Shown {
    Shown(Desk& desk, Scene& scene, std::shared_ptr<tal::Settings> settings = nullptr) : document(scene.time()), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/Filmy"}, std::nullopt, settings != nullptr ? settings : twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begun();
        settled();
        screen->workspace().lay("cols2");
        settled();
    }

    // Settles the loop of the desk and then the scene, twice.
    void settled() const {
        QUIETED(desk_.loop);
        scene_.wait(0ms);
        QUIETED(desk_.loop);
        scene_.wait(0ms);
    }

    // Points the folder card at `name` and opens the card of its properties beside, which becomes
    // active.
    void opened(std::string_view name) const {
        screen->workspace().activate(*screen->workspace().panes()[0]);
        folder().point(name);
        scene_.press(Key{U'i', Mods{.alt = true}});
        settled();
        screen->workspace().activate(*screen->workspace().panes()[1]);
        settled();
    }

    // The folder card of the first pane.
    [[nodiscard]] twa::FolderCard& folder() const { return dynamic_cast<twa::FolderCard&>(*screen->workspace().panes()[0]->card()); }

    // The card of properties of the second pane.
    [[nodiscard]] PropertiesCard& card() const { return dynamic_cast<PropertiesCard&>(*screen->workspace().panes()[1]->card()); }

    // The view of the card of the second pane.
    [[nodiscard]] twa::PropertiesView& view() const { return dynamic_cast<twa::PropertiesView&>(*screen->workspace().panes()[1]->view()); }

    // Whether the card has a row of `key`.
    [[nodiscard]] bool has(const std::string& key) const { return twa::row_in(card().sheet(), key) != nullptr; }

    // The row of `key` of the card; the trial fails without one.
    [[nodiscard]] SheetRow row(const std::string& key) const {
        const SheetRow* one = twa::row_in(card().sheet(), key);

        OUGHT(one != nullptr);

        return one != nullptr ? *one : SheetRow{};
    }

    // Changes the row of `key` to `text` in its field, with Enter; the change waits.
    void changed(const std::string& key, const std::string& text) const {
        view().go_to(key);
        scene_.press(Key{Code::enter});
        scene_.wait(0ms);

        OUGHT(view().editor() != nullptr);

        if (view().editor() == nullptr) return;

        view().editor()->text = text;
        scene_.press(Key{Code::enter});
        settled();
    }

    // Ctrl+S: what waits is saved.
    void saved() const {
        scene_.press(Key{U's', Mods{.ctrl = true}});
        settled();
    }

    // Presses Enter on the row of `key`.
    void picked(const std::string& key) const {
        view().go_to(key);
        scene_.press(Key{Code::enter});
        settled();
    }

    // The window on top of the screen, of the type `W`, or none.
    template <typename W>
    [[nodiscard]] W* top() const {
        return dynamic_cast<W*>(layers->top());
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;

private:
    Desk& desk_;
    Scene& scene_;
};

}

// A film in its folder: its state, its description in its fields, its number, its files and its
// poster. A title changed in its row waits, and Ctrl+S writes it into the description, the comment
// and the rating kept; a year that is no year is refused; the journal says the properties were
// changed and Ctrl+Z gives back the description there was, word for word, Ctrl+Y the new one.
TRIAL("Item: the card of a film, its description changed in its rows and taken back") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    shelved(desk);

    Shown shown{desk, scene};

    shown.opened("Blade Runner (1982)");

    OUGHT(shown.card().item().has_value());
    OUGHT(shown.card().sheet().sections.front().id == "nfo");
    SAME(shown.row("nfo.title").value, std::string{"Łowca androidów"});
    SAME(shown.row("nfo.year").value, std::string{"1982"});
    OUGHT(shown.row("nfo.director").value.empty());
    OUGHT(shown.row("nfo.title").kind == twa::RowKind::text && shown.row("nfo.title").locked.empty());
    SAME(shown.row("identity.tmdb").raw, std::string{"tmdb:78"});
    SAME(shown.row("files./Filmy/Blade Runner (1982)/Blade Runner (1982).pl.srt").label, twa::said::item::subtitles());
    SAME(shown.row("poster").value, std::string{"poster.jpg"});
    OUGHT(shown.has("file.name"));

    shown.changed("nfo.year", "82");

    OUGHT(shown.view().editor() != nullptr && shown.view().wrong());
    SAME(shown.view().note(), "✗ " + twa::said::item::year_wrong());

    scene.press(Key{Code::escape});
    shown.settled();
    shown.changed("nfo.title", "Blade Runner");

    OUGHT(shown.view().editor() == nullptr);
    SAME(text_at(desk, "/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo"), std::string{blade_nfo});
    SAME(shown.card().pending().size(), std::size_t{1});
    SAME(shown.row("nfo.title").aside, twa::said::sheet::was("Łowca androidów"));

    shown.saved();

    const std::string written = text_at(desk, "/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo");

    OUGHT(written.find("<title>Blade Runner</title>") != std::string::npos);
    OUGHT(written.find("<!-- by hand -->") != std::string::npos);
    OUGHT(written.find("<rating max=\"10\">8.1</rating>") != std::string::npos);
    SAME(shown.row("nfo.title").value, std::string{"Blade Runner"});
    OUGHT(shown.card().pending().empty());
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    OUGHT(shown.screen->journal().records()[0].act == Journal::Act::alter);
    SAME(shown.screen->journal().entry(0, 1).text, twa::said::journal::alter_named("Blade Runner (1982).nfo"));

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settled();

    SAME(text_at(desk, "/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo"), std::string{blade_nfo});

    scene.press(Key{U'y', Mods{.ctrl = true}});
    shown.settled();

    SAME(text_at(desk, "/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo"), written);
}

// A film without a description: its head keeps an empty frame for its poster (W8d); where the
// library keeps them, its fields say a field changed makes one, and a title changed and saved makes it, of Kodi, Ctrl+Z taking it away. A release's
// NFO is said to be one, its fields locked, and is not written over.
TRIAL("Item: a film without a description, made where the library keeps them") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    shelved(desk);

    Shown shown{desk, scene};

    shown.opened("Heat (1995).mkv");

    SAME(shown.row("nfo.state").value, twa::said::item::nfo_made());
    OUGHT(shown.row("nfo.title").value.empty());
    SAME(shown.row("identity").value, twa::said::item::no_numbers());
    SAME(shown.row("poster").value, twa::said::item::no_poster());
    OUGHT(scene.where(twa::said::item::no_cover()).has_value());
    SAME(shown.row("files./Filmy/Heat (1995).pl.srt").value, std::string{"Heat (1995).pl.srt"});

    shown.changed("nfo.title", "Gorączka");
    shown.saved();

    const std::optional<twa::Nfo> made = twa::Nfo::read(text_at(desk, "/Filmy/Heat (1995).nfo"));

    OUGHT(made.has_value());
    SAME(made->kind(), twa::NfoKind::movie);
    SAME(made->value("title"), std::string{"Gorączka"});
    SAME(shown.screen->journal().records().size(), std::size_t{1});

    Journal read;

    OUGHT(read.read(shown.screen->journal().written()));
    OUGHT(read.records()[0].steps == shown.screen->journal().records()[0].steps);
    OUGHT(read.records()[0].steps[0].trace.before.content == std::optional<std::optional<std::string>>{std::optional<std::string>{}});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settled();

    OUGHT(!on_disk(desk, "/Filmy/Heat (1995).nfo"));

    shown.opened("Ronin (1998)");

    SAME(shown.row("nfo.state").value, twa::said::item::foreign());
    SAME(shown.row("nfo.title").locked, twa::said::sheet::locked::foreign());
    OUGHT(!shown.has("nfo.fill") && !shown.has("nfo.identify"));
    SAME(shown.row("identity.imdb").raw, std::string{"imdb:tt0122690"});
    OUGHT(shown.card().give(shown.row("nfo.title"), "Ronin").has_value());

    shown.card().describe({{Field::nfo_title, "Ronin"}});
    shown.settled();

    SAME(shown.card().trouble(), twa::said::item::foreign_kept());

    SAME(text_at(desk, "/Filmy/Ronin (1998)/Ronin (1998).nfo"), std::string{"Ronin.1998.1080p.BluRay\nhttps://www.imdb.com/title/tt0122690/"});
}

// Where the library keeps no descriptions, the card of a film without one says so, its fields are
// locked and none is made.
TRIAL("Item: a film without a description where the library keeps none") {
    Desk bare;
    Scene other{{.screen = {140, 44}}};

    shelved(bare, false);

    Shown without{bare, other};

    without.opened("Heat (1995).mkv");

    SAME(without.row("nfo.state").value, twa::said::item::nfo_off());
    SAME(without.row("nfo.title").locked, twa::said::sheet::locked::off());

    without.card().describe({{Field::nfo_title, "Gorączka"}});
    without.settled();

    OUGHT(!on_disk(bare, "/Filmy/Heat (1995).nfo"));
}

// "Fill from the source" asks TMDB for the details of the film, keeps the answer and shows each
// field that changes as now → from the source, the fields that agree left out; written only once
// accepted, with the numbers of IMDb and Wikidata; asked again, the answer kept says it agrees.
TRIAL("Item: the description filled from the source once its changes were seen") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    shelved(desk);
    desk.secrets->held[std::string{twa::tmdb_secret}] = std::string{trial_key};
    desk.web->script = {{"/movie/78?append_to_response=credits", 200,
                         R"json({"id": 78, "title": "Łowca androidów", "original_title": "Blade Runner", "release_date": "1982-06-25", "runtime": 117,
                                 "overview": "Los Angeles, rok 2019.", "genres": [{"name": "Sci-Fi"}, {"name": "Thriller"}],
                                 "credits": {"crew": [{"job": "Writer", "name": "Hampton Fancher"}, {"job": "Director", "name": "Ridley Scott"}]},
                                 "external_ids": {"imdb_id": "tt0083658", "wikidata_id": "Q184843"}})json"}};

    Shown shown{desk, scene};

    shown.opened("Blade Runner (1982)");
    shown.picked("nfo.fill");

    twa::FillForm* form = shown.top<twa::FillForm>();

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    SAME(form->lines(), (std::vector<std::string>{twa::said::item::fill_row(twa::said::item::original(), "—", "Blade Runner"),
                                                  twa::said::item::fill_row(twa::said::item::director(), "—", "Ridley Scott"),
                                                  twa::said::item::fill_row(twa::said::item::genre(), "—", "Sci-Fi, Thriller"),
                                                  twa::said::item::fill_row(twa::said::item::runtime(), "—", "117"),
                                                  twa::said::item::fill_row(twa::said::item::plot(), "—", "Los Angeles, rok 2019.")}));
    OUGHT(text_at(desk, "/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo") == blade_nfo);
    OUGHT(on_disk(desk, "/Filmy/.twa/sources/tmdb.json"));

    scene.press(Key{Code::enter});
    shown.settled();

    OUGHT(shown.top<twa::FillForm>() == nullptr);

    const std::optional<twa::Nfo> filled = twa::Nfo::read(text_at(desk, "/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo"));

    OUGHT(filled.has_value());
    SAME(filled->value("director"), std::string{"Ridley Scott"});
    SAME(filled->values("genre"), (std::vector<std::string>{"Sci-Fi", "Thriller"}));
    SAME(filled->value("runtime"), std::string{"117"});
    SAME(filled->value("rating"), std::string{"8.1"});
    SAME(filled->identities(), (std::vector<twa::Identity>{{"tmdb", "78"}, {"imdb", "tt0083658"}, {"wikidata", "Q184843"}}));
    SAME(shown.screen->journal().records().size(), std::size_t{1});

    const std::size_t asked = desk.web->asked.size();

    shown.picked("nfo.fill");

    OUGHT(shown.top<twa::FillForm>() != nullptr);
    SAME(desk.web->asked.size(), asked);
    OUGHT(scene.where(twa::said::item::fill_same()).has_value());

    scene.press(Key{Code::escape});
    shown.settled();
}

// "Identify…" opens the window that searches the sources for the film, named as its file says (the
// size of its picture among what the file says), with no name to give; the result chosen gives it
// its numbers and the description of the source (the fields it fills), written at once, and the
// file keeps its name. A film with a description is sought by the title and the year it gives.
TRIAL("Item: identified through the search of the sources") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    shelved(desk);
    desk.secrets->held[std::string{twa::tmdb_secret}] = std::string{trial_key};
    desk.web->script = {{"/search/movie?include_adult=false&query=Heat", 200, R"({"results": [{"id": 949, "title": "Heat", "release_date": "1995-12-15"}]})"},
                        {"/movie/949?append_to_response=credits", 200,
                         R"json({"id": 949, "title": "Gorączka", "original_title": "Heat", "release_date": "1995-12-15", "runtime": 170,
                                 "credits": {"crew": [{"job": "Director", "name": "Michael Mann"}]}, "external_ids": {"imdb_id": "tt0113277"}})json"},
                        {"/movie/949?", 200, R"({"runtime": 170})"}};

    desk.file("/Filmy/Heat (1995).mkv", twa::trial::film_mkv());

    const tal::meta::Description film = tal::wait(desk.loop, tal::meta::described(Path{"/Filmy/Heat (1995).mkv"}, tal::Port<tal::fs::Files>{desk.memory}));
    const tal::meta::Stream* picture = twa::picture_of(film);

    OUGHT(picture != nullptr && picture->width && picture->height);

    Shown shown{desk, scene};

    shown.opened("Heat (1995).mkv");
    shown.picked("nfo.identify");
    UNTIL(desk.loop, shown.top<twa::SearchForm>() == nullptr || !shown.top<twa::SearchForm>()->searching());
    shown.settled();

    twa::SearchForm* form = shown.top<twa::SearchForm>();

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    SAME(*form->title().text, std::string{"Heat"});
    SAME(*form->year().text, std::string{"1995"});
    OUGHT(picture == nullptr || form->clues().text->find(std::to_string(*picture->width) + "×" + std::to_string(*picture->height)) != std::string::npos);
    SAME(form->order().size(), std::size_t{1});
    OUGHT(form->target().text->empty());

    scene.press(Key{Code::enter});
    shown.settled();

    OUGHT(shown.top<twa::SearchForm>() == nullptr);
    OUGHT(on_disk(desk, "/Filmy/Heat (1995).mkv"));

    const std::optional<twa::Nfo> made = twa::Nfo::read(text_at(desk, "/Filmy/Heat (1995).nfo"));

    OUGHT(made.has_value());

    if (!made) return;

    SAME(made->value("title"), std::string{"Gorączka"});
    SAME(made->value("director"), std::string{"Michael Mann"});
    SAME(made->identities(), (std::vector<twa::Identity>{{"tmdb", "949"}, {"imdb", "tt0113277"}}));

    shown.opened("Blade Runner (1982)");
    shown.picked("nfo.identify");

    form = shown.top<twa::SearchForm>();

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    SAME(*form->title().text, std::string{"Łowca androidów"});
    SAME(*form->year().text, std::string{"1982"});

    scene.press(Key{Code::escape});
    shown.settled();
}

// A series: its seasons count the episodes on the disk against those TVmaze gives (TMDB without a
// key passed), the first saying which is missing; → opens a season with its episodes, the title
// at the source beside one named otherwise and the one missing; a title changed in its row and
// saved names the episode, its subtitles and its description anew (a file only beginning with its
// name stays) and changes the title in the description, one record of the journal that Ctrl+Z
// takes back.
TRIAL("Item: a series with an episode missing, an episode named anew and taken back") {
    Desk desk;
    Scene scene{{.screen = {140, 50}}};

    shelved(desk);
    desk.web->script = {{"lookup/shows?imdb=tt0096555", 200, R"({"id": 5, "name": "Poirot"})"}, {"/shows/5/episodes?specials=1", 200, std::string{poirot_episodes}}};

    Shown shown{desk, scene};

    shown.opened("Poirot (1989)");

    SAME(shown.card().item()->kind, twa::NfoKind::tvshow);
    SAME(shown.card().telecasts().size(), std::size_t{4});
    SAME(shown.row("season.1").value, twa::said::item::counted("2", "3") + " · " + twa::said::item::missing_in("S01E03"));
    SAME(shown.row("season.2").value, twa::said::item::counted("1", "1"));
    OUGHT(!shown.has("episode.S01E02"));

    shown.view().go_to("season.1");
    scene.press(Key{Code::left});
    shown.settled();

    OUGHT(!shown.has("episode.S01E02"));

    scene.press(Key{Code::right});
    shown.settled();
    scene.press(Key{Code::right});
    shown.settled();

    SAME(shown.row("episode.S01E02").value, std::string{"Murder in Mews"});
    SAME(shown.row("episode.S01E02").aside, twa::said::item::sourced("Murder in the Mews"));
    SAME(shown.row("missing.S01E03").value, twa::said::item::absent("The Adventure of Johnnie Waverly"));

    shown.changed("episode.S01E02", "Murder in the Mews");
    shown.saved();

    SAME(names_in(desk, "/Filmy/Poirot (1989)/Season 01"),
         (std::vector<std::string>{"Poirot (1989) S01E01 - The Adventure of the Clapham Cook.mkv", "Poirot (1989) S01E02 - Murder in Mews notes.txt", "Poirot S01E02 - Murder in the Mews.mkv",
                                   "Poirot S01E02 - Murder in the Mews.nfo", "Poirot S01E02 - Murder in the Mews.pl.srt"}));
    SAME(twa::Nfo::read(text_at(desk, "/Filmy/Poirot (1989)/Season 01/Poirot S01E02 - Murder in the Mews.nfo"))->value("title"), std::string{"Murder in the Mews"});
    SAME(twa::Nfo::read(text_at(desk, "/Filmy/Poirot (1989)/Season 01/Poirot S01E02 - Murder in the Mews.nfo"))->value("season"), std::string{"1"});
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    OUGHT(shown.screen->journal().records()[0].act == Journal::Act::alter);
    SAME(shown.row("episode.S01E02").value, std::string{"Murder in the Mews"});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settled();

    SAME(names_in(desk, "/Filmy/Poirot (1989)/Season 01"),
         (std::vector<std::string>{"Poirot (1989) S01E01 - The Adventure of the Clapham Cook.mkv", "Poirot (1989) S01E02 - Murder in Mews notes.txt", "Poirot (1989) S01E02 - Murder in Mews.mkv",
                                   "Poirot (1989) S01E02 - Murder in Mews.nfo", "Poirot (1989) S01E02 - Murder in Mews.pl.srt"}));
    SAME(twa::Nfo::read(text_at(desk, "/Filmy/Poirot (1989)/Season 01/Poirot (1989) S01E02 - Murder in Mews.nfo"))->value("title"), std::string{"Murder in Mews"});

    shown.view().go_to("season.1");
    scene.press(Key{Code::left});
    shown.settled();

    OUGHT(!shown.has("episode.S01E02"));
}

// P in the card of a film: the window of the posters of TMDB, in Polish first, then without words,
// then in English, four a page with their thumbnails fetched as the page is shown; → and PgDn
// choose and page, Enter keeps the poster chosen, large, as poster.jpg, the poster there was in
// the library's trash, and the card shows it; Ctrl+Z gives the old one back. The command of the
// folder card opens the same window for the item under its cursor.
TRIAL("Item: the posters of the source chosen, kept and taken back") {
    Desk desk;
    Scene scene{{.screen = {140, 50}}};

    shelved(desk);
    desk.secrets->held[std::string{twa::tmdb_secret}] = std::string{trial_key};
    desk.web->script = {{"/movie/78/images?include_image_language=pl,null,en", 200,
                         R"json({"posters": [{"file_path": "/en1.jpg", "iso_639_1": "en", "width": 1000, "height": 1500},
                                             {"file_path": "/pl1.jpg", "iso_639_1": "pl", "width": 2000, "height": 3000},
                                             {"file_path": "/none1.jpg", "iso_639_1": null, "width": 1000, "height": 1500},
                                             {"file_path": "/en2.jpg", "iso_639_1": "en", "width": 680, "height": 1000},
                                             {"file_path": "/en3.jpg", "iso_639_1": "en", "width": 680, "height": 1000}]})json"},
                        {"/t/p/w185/", 200, std::string{twa::pictures::tmdb}},
                        {"/t/p/w780/none1.jpg", 200, "new poster"}};

    Shown shown{desk, scene};
    const auto asked_for = [&desk](std::string_view piece) {
        return static_cast<std::size_t>(std::count_if(desk.web->asked.begin(), desk.web->asked.end(), [piece](const tal::net::Request& one) { return one.url.text().find(piece) != std::string::npos; }));
    };

    shown.opened("Blade Runner (1982)");

    SAME(shown.card().poster_picture(), tal::bytes("old poster"));
    SAME(asked_for("/t/p/"), std::size_t{0});

    scene.press(Key{U'p'});
    shown.settled();

    twa::PosterForm* form = shown.top<twa::PosterForm>();

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    SAME(form->posters().size(), std::size_t{5});
    SAME(form->posters()[0].language, std::string{"pl"});
    SAME(form->posters()[1].language, std::string{});
    SAME(form->posters()[0].large, std::string{"https://image.tmdb.org/t/p/w780/pl1.jpg"});
    SAME(asked_for("/t/p/w185/"), std::size_t{4});
    OUGHT(scene.where(twa::said::item::posters_hint("TMDB", "1", "5").substr(0, 12)).has_value());

    scene.press(Key{Code::pagedown});
    shown.settled();

    SAME(form->chosen(), std::size_t{4});
    SAME(form->first(), std::size_t{4});
    SAME(asked_for("/t/p/w185/"), std::size_t{5});

    scene.press(Key{Code::pageup});
    scene.press(Key{Code::right});
    shown.settled();

    SAME(form->chosen(), std::size_t{1});
    SAME(asked_for("/t/p/w185/"), std::size_t{9});

    scene.press(Key{Code::enter});
    shown.settled();

    OUGHT(shown.top<twa::PosterForm>() == nullptr);
    SAME(text_at(desk, "/Filmy/Blade Runner (1982)/poster.jpg"), std::string{"new poster"});
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    OUGHT(shown.screen->journal().records()[0].act == Journal::Act::rewrite);
    SAME(shown.card().poster_picture(), tal::bytes("new poster"));

    const std::vector<std::string> trash = names_in(desk, "/Filmy/.twa/trash");

    SAME(trash.size(), std::size_t{1});
    OUGHT(!trash.empty() && trash.front().find("-was-poster.jpg") != std::string::npos);
    SAME(text_at(desk, "/Filmy/.twa/trash/" + trash.front()), std::string{"old poster"});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settled();

    SAME(text_at(desk, "/Filmy/Blade Runner (1982)/poster.jpg"), std::string{"old poster"});

    shown.screen->workspace().activate(*shown.screen->workspace().panes()[0]);
    shown.folder().point("Blade Runner (1982)");
    scene.press(Key{U'k', Mods{.alt = true}});
    shown.settled();

    OUGHT(shown.top<twa::PosterForm>() != nullptr);
    SAME(shown.top<twa::PosterForm>()->posters().size(), std::size_t{5});

    scene.press(Key{Code::escape});
    shown.settled();
}

// Without a key of TMDB, the windows of the posters and of the description from the source say
// the sources are silent and where the key goes; nothing is asked of TMDB and nothing written.
TRIAL("Item: without a key the windows of the source say where to get one") {
    Desk keyless;
    Scene other{{.screen = {140, 50}}};

    shelved(keyless);

    Shown without{keyless, other};

    without.opened("Blade Runner (1982)");
    other.press(Key{U'p'});
    without.settled();

    OUGHT(without.top<twa::PosterForm>() != nullptr);
    OUGHT(other.where(twa::said::item::posters_silent().substr(0, 20)).has_value());

    other.press(Key{Code::escape});
    without.settled();
    without.picked("nfo.fill");

    OUGHT(without.top<twa::FillForm>() != nullptr);
    OUGHT(other.where(twa::said::item::posters_silent().substr(0, 20)).has_value());

    other.press(Key{Code::enter});
    without.settled();

    SAME(text_at(keyless, "/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo"), std::string{blade_nfo});
    OUGHT(std::none_of(keyless.web->asked.begin(), keyless.web->asked.end(), [](const tal::net::Request& one) { return one.url.text().find("tmdb.org") != std::string::npos; }));
}

// With every source off there is nothing to ask: the windows of the posters and of the description
// from the source say the sources are silent, at once.
TRIAL("Item: with no source on the windows of the source say so at once") {
    Desk desk;
    Scene scene{{.screen = {140, 50}}};

    shelved(desk);

    Shown shown{desk, scene, twa::trial::settings_of(desk, R"({"sources": {"order": ["tmdb", "wikidata", "tvmaze", "anilist", "imdb"], "off": ["tmdb", "wikidata", "tvmaze", "anilist", "imdb"]}})")};

    shown.opened("Blade Runner (1982)");

    OUGHT(shown.card().inquiry() == nullptr);

    scene.press(Key{U'p'});
    shown.settled();

    OUGHT(shown.top<twa::PosterForm>() != nullptr);
    OUGHT(scene.where(twa::said::item::posters_silent().substr(0, 20)).has_value());
    SAME(desk.web->asked.size(), std::size_t{0});
}


// A season TMDB does not give: its row says the source gave no episodes, beside those on the disk,
// and the season that came is counted as before.
TRIAL("Item: a season the source did not give") {
    Desk desk;
    Scene scene{{.screen = {140, 50}}};

    shelved(desk);
    desk.secrets->held[std::string{twa::tmdb_secret}] = std::string{trial_key};
    desk.web->script = {{"/find/tt0096555?external_source=imdb_id", 200, R"({"tv_results": [{"id": 790}]})"},
                        {"/tv/790/season/1?", 200, R"({"episodes": [{"episode_number": 1, "name": "A"}, {"episode_number": 2, "name": "B"}, {"episode_number": 3, "name": "C"}]})"},
                        {"/tv/790/season/2?", 500, ""},
                        {"/tv/790?", 200, R"({"seasons": [{"season_number": 1}, {"season_number": 2}]})"}};

    Shown shown{desk, scene};

    shown.opened("Poirot (1989)");

    SAME(shown.row("season.1").value, twa::said::item::counted("2", "3") + " · " + twa::said::item::missing_in("S01E03"));
    SAME(shown.row("season.2").value, std::string{"1"} + " · " + twa::said::item::unlisted());
}
