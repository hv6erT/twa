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
#include "prints.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "seeking.hpp"
#include "sources.hpp"
#include "suggestions.hpp"

// The card of an item of a library of films: its description changed in its rows, written by Ctrl+S
// with what twa does not know kept and taken back by the journal; made where the library keeps
// descriptions, refused where it keeps none or where the description is a release's; a series
// with its seasons counted against the source, an episode named anew and taken back; the print of
// a film, its whole counted from the card.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::Journal;
using twa::PropertiesCard;
using twa::SheetRow;
using twa::trial::Desk;
using twa::trial::button_said;
using twa::trial::spot_of;

// The key of TMDB the trials keep in the store; never a real one.
constexpr std::string_view trial_key = "0123456789abcdef0123456789abcdef";

// The description of Blade Runner on the disk, with what twa does not know: a comment, a rating.
constexpr std::string_view blade_nfo = "<?xml version=\"1.0\"?>\n<movie>\n  <!-- by hand -->\n  <title>Łowca androidów</title>\n  <year>1982</year>\n"
                                       "  <rating max=\"10\">8.1</rating>\n  <uniqueid type=\"tmdb\">78</uniqueid>\n</movie>\n";

// The text of the file `where` on the disk of `desk`.
std::string text_at(Desk& desk, const std::string& where) { return tal::text::of(tal::wait(desk.loop, desk.memory->read(Path{where})).value()); }

// Whether `where` is on the disk of `desk`.
bool on_disk(Desk& desk, const std::string& where) {
    return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value();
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
void shelve(Desk& desk, bool nfo = true) {
    desk.make_folder("/Filmy/Blade Runner (1982)");
    desk.write_file("/Filmy/Blade Runner (1982)/Blade Runner (1982).mkv", "bbbbbbbb");
    desk.write_file("/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo", blade_nfo);
    desk.write_file("/Filmy/Blade Runner (1982)/Blade Runner (1982).pl.srt", "1");
    desk.write_file("/Filmy/Blade Runner (1982)/poster.jpg", "old poster");
    desk.write_file("/Filmy/Heat (1995).mkv", "h");
    desk.write_file("/Filmy/Heat (1995).pl.srt", "1");
    desk.make_folder("/Filmy/Ronin (1998)");
    desk.write_file("/Filmy/Ronin (1998)/Ronin (1998).mkv", "r");
    desk.write_file("/Filmy/Ronin (1998)/Ronin (1998).nfo", "Ronin.1998.1080p.BluRay\nhttps://www.imdb.com/title/tt0122690/");
    desk.make_folder("/Filmy/Poirot (1989)/Season 01");
    desk.make_folder("/Filmy/Poirot (1989)/Season 02");
    desk.write_file("/Filmy/Poirot (1989)/tvshow.nfo", "<tvshow><title>Poirot</title><uniqueid type=\"imdb\">tt0096555</uniqueid></tvshow>");
    desk.write_file("/Filmy/Poirot (1989)/Season 01/Poirot (1989) S01E01 - The Adventure of the Clapham Cook.mkv", "1");
    desk.write_file("/Filmy/Poirot (1989)/Season 01/Poirot (1989) S01E02 - Murder in Mews.mkv", "2");
    desk.write_file("/Filmy/Poirot (1989)/Season 01/Poirot (1989) S01E02 - Murder in Mews.pl.srt", "s");
    desk.write_file("/Filmy/Poirot (1989)/Season 01/Poirot (1989) S01E02 - Murder in Mews.nfo", "<episodedetails><title>Murder in Mews</title><season>1</season></episodedetails>");
    desk.write_file("/Filmy/Poirot (1989)/Season 01/Poirot (1989) S01E02 - Murder in Mews notes.txt", "n");
    desk.write_file("/Filmy/Poirot (1989)/Season 02/Poirot (1989) S02E01 - Peril at End House.mkv", "3");

    twa::Library library;

    library.nfo = nfo;
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, library));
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
        screen->begin();
        settle();
        screen->workspace().lay("cols2");
        settle();
    }

    // Settles the loop of the desk and then the scene, twice.
    void settle() const {
        QUIETED(desk_.loop);
        scene_.wait(0ms);
        QUIETED(desk_.loop);
        scene_.wait(0ms);
    }

    // Points the folder card at `name` and opens the card of its properties beside, which becomes
    // active.
    void open_card(std::string_view name) const {
        screen->workspace().activate(*screen->workspace().panes()[0]);
        folder().point(name);
        scene_.press(Key{U'i', Mods{.alt = true}});
        settle();
        screen->workspace().activate(*screen->workspace().panes()[1]);
        settle();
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
    void change(const std::string& key, const std::string& text) const {
        view().go_to(key);
        scene_.press(Key{Code::enter});
        scene_.wait(0ms);

        OUGHT(view().editor() != nullptr);

        if (view().editor() == nullptr) return;

        view().editor()->text = text;
        scene_.press(Key{Code::enter});
        settle();
    }

    // Ctrl+S: what waits is saved.
    void save() const {
        scene_.press(Key{U's', Mods{.ctrl = true}});
        settle();
    }

    // Presses Enter on the row of `key`.
    void pick(const std::string& key) const {
        view().go_to(key);
        scene_.press(Key{Code::enter});
        settle();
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

    shelve(desk);

    Shown shown{desk, scene};

    shown.open_card("Blade Runner (1982)");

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

    shown.change("nfo.year", "82");

    OUGHT(shown.view().editor() != nullptr && shown.view().wrong());
    SAME(shown.view().note(), "✗ " + twa::said::item::year_wrong());

    scene.press(Key{Code::escape});
    shown.settle();
    shown.change("nfo.title", "Blade Runner");

    OUGHT(shown.view().editor() == nullptr);
    SAME(text_at(desk, "/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo"), std::string{blade_nfo});
    SAME(shown.card().pending().size(), std::size_t{1});
    SAME(shown.row("nfo.title").aside, twa::said::sheet::was("Łowca androidów"));

    shown.save();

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
    shown.settle();

    SAME(text_at(desk, "/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo"), std::string{blade_nfo});

    scene.press(Key{U'y', Mods{.ctrl = true}});
    shown.settle();

    SAME(text_at(desk, "/Filmy/Blade Runner (1982)/Blade Runner (1982).nfo"), written);
}

// A film without a description: its head keeps an empty frame for its poster (W8d); where the
// library keeps them, its fields say a field changed makes one, and a title changed and saved makes it, of Kodi, Ctrl+Z taking it away. A release's
// NFO is said to be one, its fields locked, and is not written over.
TRIAL("Item: a film without a description, made where the library keeps them") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    shelve(desk);

    Shown shown{desk, scene};

    shown.open_card("Heat (1995).mkv");

    SAME(shown.row("nfo.state").value, twa::said::item::nfo_made());
    OUGHT(shown.row("nfo.title").value.empty());
    SAME(shown.row("identity").value, twa::said::item::no_numbers());
    SAME(shown.row("poster").value, twa::said::item::no_poster());
    OUGHT(scene.where(twa::said::item::no_cover()).has_value());
    SAME(shown.row("files./Filmy/Heat (1995).pl.srt").value, std::string{"Heat (1995).pl.srt"});

    shown.change("nfo.title", "Gorączka");
    shown.save();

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
    shown.settle();

    OUGHT(!on_disk(desk, "/Filmy/Heat (1995).nfo"));

    shown.open_card("Ronin (1998)");

    SAME(shown.row("nfo.state").value, twa::said::item::foreign());
    SAME(shown.row("nfo.title").locked, twa::said::sheet::locked::foreign());
    SAME(shown.row("identity.imdb").raw, std::string{"imdb:tt0122690"});
    OUGHT(shown.card().give(shown.row("nfo.title"), "Ronin").has_value());
    OUGHT(shown.card().pending().empty());
    SAME(text_at(desk, "/Filmy/Ronin (1998)/Ronin (1998).nfo"), std::string{"Ronin.1998.1080p.BluRay\nhttps://www.imdb.com/title/tt0122690/"});
}

// Where the library keeps no descriptions, the card of a film without one says so, its fields are
// locked and none is made.
TRIAL("Item: a film without a description where the library keeps none") {
    Desk bare;
    Scene other{{.screen = {140, 44}}};

    shelve(bare, false);

    Shown without{bare, other};

    without.open_card("Heat (1995).mkv");

    SAME(without.row("nfo.state").value, twa::said::item::nfo_off());
    SAME(without.row("nfo.title").locked, twa::said::sheet::locked::off());
    OUGHT(without.card().give(without.row("nfo.title"), "Gorączka").has_value());
    OUGHT(without.card().pending().empty());
    OUGHT(!on_disk(bare, "/Filmy/Heat (1995).nfo"));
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

    shelve(desk);
    desk.web->script = {{"lookup/shows?imdb=tt0096555", 200, R"({"id": 5, "name": "Poirot"})"}, {"/shows/5/episodes?specials=1", 200, std::string{poirot_episodes}}};

    Shown shown{desk, scene};

    shown.open_card("Poirot (1989)");

    SAME(shown.card().item()->kind, twa::NfoKind::tvshow);
    SAME(shown.card().telecasts().size(), std::size_t{4});
    SAME(shown.row("season.1").value, twa::said::item::counted("2", "3") + " · " + twa::said::item::missing_in("S01E03"));
    SAME(shown.row("season.2").value, twa::said::item::counted("1", "1"));
    OUGHT(!shown.has("episode.S01E02"));

    shown.view().go_to("season.1");
    scene.press(Key{Code::left});
    shown.settle();

    OUGHT(!shown.has("episode.S01E02"));

    scene.press(Key{Code::right});
    shown.settle();
    scene.press(Key{Code::right});
    shown.settle();

    SAME(shown.row("episode.S01E02").value, std::string{"Murder in Mews"});
    SAME(shown.row("episode.S01E02").aside, twa::said::item::sourced("Murder in the Mews"));
    SAME(shown.row("missing.S01E03").value, twa::said::item::absent("The Adventure of Johnnie Waverly"));

    shown.change("episode.S01E02", "Murder in the Mews");
    shown.save();

    SAME(names_in(desk, "/Filmy/Poirot (1989)/Season 01"),
         (std::vector<std::string>{"Poirot (1989) S01E01 - The Adventure of the Clapham Cook.mkv", "Poirot (1989) S01E02 - Murder in Mews notes.txt", "Poirot S01E02 - Murder in the Mews.mkv",
                                   "Poirot S01E02 - Murder in the Mews.nfo", "Poirot S01E02 - Murder in the Mews.pl.srt"}));
    SAME(twa::Nfo::read(text_at(desk, "/Filmy/Poirot (1989)/Season 01/Poirot S01E02 - Murder in the Mews.nfo"))->value("title"), std::string{"Murder in the Mews"});
    SAME(twa::Nfo::read(text_at(desk, "/Filmy/Poirot (1989)/Season 01/Poirot S01E02 - Murder in the Mews.nfo"))->value("season"), std::string{"1"});
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    OUGHT(shown.screen->journal().records()[0].act == Journal::Act::alter);
    SAME(shown.row("episode.S01E02").value, std::string{"Murder in the Mews"});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();

    SAME(names_in(desk, "/Filmy/Poirot (1989)/Season 01"),
         (std::vector<std::string>{"Poirot (1989) S01E01 - The Adventure of the Clapham Cook.mkv", "Poirot (1989) S01E02 - Murder in Mews notes.txt", "Poirot (1989) S01E02 - Murder in Mews.mkv",
                                   "Poirot (1989) S01E02 - Murder in Mews.nfo", "Poirot (1989) S01E02 - Murder in Mews.pl.srt"}));
    SAME(twa::Nfo::read(text_at(desk, "/Filmy/Poirot (1989)/Season 01/Poirot (1989) S01E02 - Murder in Mews.nfo"))->value("title"), std::string{"Murder in Mews"});

    shown.view().go_to("season.1");
    scene.press(Key{Code::left});
    shown.settle();

    OUGHT(!shown.has("episode.S01E02"));
}

// A season TMDB does not give: its row says the source gave no episodes, beside those on the disk,
// and the season that came is counted as before.
TRIAL("Item: a season the source did not give") {
    Desk desk;
    Scene scene{{.screen = {140, 50}}};

    shelve(desk);
    desk.secrets->held[std::string{twa::tmdb_secret}] = std::string{trial_key};
    desk.web->script = {{"/find/tt0096555?external_source=imdb_id", 200, R"({"tv_results": [{"id": 790}]})"},
                        {"/tv/790/season/1?", 200, R"({"episodes": [{"episode_number": 1, "name": "A"}, {"episode_number": 2, "name": "B"}, {"episode_number": 3, "name": "C"}]})"},
                        {"/tv/790/season/2?", 500, ""},
                        {"/tv/790?", 200, R"({"seasons": [{"season_number": 1}, {"season_number": 2}]})"}};

    Shown shown{desk, scene};

    shown.open_card("Poirot (1989)");

    SAME(shown.row("season.1").value, twa::said::item::counted("2", "3") + " · " + twa::said::item::missing_in("S01E03"));
    SAME(shown.row("season.2").value, std::string{"1"} + " · " + twa::said::item::unlisted());
}

// W8f: the card of a film of a library has the section of its print: its samples as the library
// keeps them (none before anything printed it), its whole not counted, with the button that counts
// it beside the bar. Enter on the row counts it, keeps it in the prints of the library with what
// they knew of the film, and the button goes; a film the library has no print of is counted from
// the button, kept as its name says; a series has no print.
TRIAL("Item: the print of a film, its whole counted from the card") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};
    const tal::Port<tal::fs::Files> files{desk.memory};

    shelve(desk);

    twa::Prints known{files, Path{"/Filmy"}};
    twa::Printed heat;

    tal::wait(desk.loop, known.read());
    heat.print = tal::wait(desk.loop, twa::print_of(files, Path{"/Filmy/Heat (1995).mkv"}));
    heat.place = "Heat (1995).mkv";
    heat.title = "Gorączka";
    heat.year = 1995;
    known.keep(heat);
    tal::wait(desk.loop, known.write());

    Shown shown{desk, scene};

    shown.open_card("Heat (1995).mkv");

    SAME(shown.row("print.samples").value, heat.print.samples.substr(0, 4) + " " + heat.print.samples.substr(4, 4) + " " + heat.print.samples.substr(8, 4) + " " + heat.print.samples.substr(12, 4));
    SAME(shown.row("print.whole").value, twa::said::prints::uncounted());
    SAME(shown.row("print.twin").value, twa::said::prints::none());
    OUGHT(shown.view().counting_shown() && scene.where(twa::said::prints::count()).has_value());

    shown.pick("print.whole");

    twa::Prints after{files, Path{"/Filmy"}};

    tal::wait(desk.loop, after.read());

    const twa::Printed* counted = after.at("Heat (1995).mkv");

    OUGHT(counted != nullptr && counted->print.whole.size() == 64 && counted->print.samples == heat.print.samples);
    SAME(counted->title, std::string{"Gorączka"});
    SAME(shown.row("print.whole").value, counted->print.whole.substr(0, 4) + " " + counted->print.whole.substr(4, 4) + " " + counted->print.whole.substr(8, 4) + " " + counted->print.whole.substr(12, 4));
    OUGHT(shown.row("print.whole").kind == twa::RowKind::read && !shown.view().counting_shown());

    shown.open_card("Blade Runner (1982)");

    SAME(shown.row("print.samples").value, twa::said::prints::none());
    OUGHT(shown.view().counting_shown());

    const tal::Button* count = button_said(shown.view(), twa::said::prints::count());

    OUGHT(count != nullptr);

    if (count != nullptr) scene.click(spot_of(*count));

    shown.settle();

    twa::Prints again{files, Path{"/Filmy"}};

    tal::wait(desk.loop, again.read());

    const twa::Printed* blade = again.at("Blade Runner (1982)/Blade Runner (1982).mkv");

    OUGHT(blade != nullptr && !blade->print.whole.empty());
    SAME(blade->title, std::string{"Blade Runner"});
    SAME(blade->year, std::optional<int>{1982});
    OUGHT(again.at("Heat (1995).mkv") != nullptr && !again.at("Heat (1995).mkv")->print.whole.empty());
    OUGHT(!shown.view().counting_shown());

    shown.open_card("Poirot (1989)");

    OUGHT(!shown.has("print.whole") && !shown.view().counting_shown());
}

// The version of a film in its place marked the best possible from its card: Enter puts the mark
// on, by the print the review takes of its folder, and takes it off; once a file of it changes the
// mark no longer holds, and Enter marks it anew in place of the old. A series in its place has the
// row too; a film loose in the library, not in its place, has none.
TRIAL("Item: the version of a film marked the best possible from its card") {
    Desk desk;
    Scene scene{{.screen = {140, 44}}};

    shelve(desk);

    Shown shown{desk, scene};
    const tal::Port<tal::fs::Files> files{desk.memory};
    const auto marks = [&desk] { return twa::review_memory_read(on_disk(desk, "/Filmy/.twa/suggestions.json") ? text_at(desk, "/Filmy/.twa/suggestions.json") : std::string{}).marks; };

    shown.open_card("Blade Runner (1982)");

    SAME(shown.row("review.best").value, twa::said::info::no());
    SAME(shown.row("review.best").aside, twa::said::sheet::best_mark());

    shown.pick("review.best");

    const std::string print = tal::wait(desk.loop, twa::item_printed(files, Path{"/Filmy"}, Path{"/Filmy/Blade Runner (1982)"}, true));

    SAME(shown.row("review.best").value, twa::said::info::yes());
    SAME(shown.row("review.best").aside, twa::said::sheet::best_unmark());
    SAME(marks().size(), std::size_t{1});
    OUGHT(marks().front().mark == twa::Mark::best && marks().front().place == "Blade Runner (1982)" && marks().front().print == print && marks().front().suggestion.empty());

    desk.write_file("/Filmy/Blade Runner (1982)/Blade Runner (1982).pl.srt", "12");
    shown.open_card("Ronin (1998)");
    shown.open_card("Blade Runner (1982)");

    SAME(shown.row("review.best").value, twa::said::info::no());

    shown.pick("review.best");

    SAME(shown.row("review.best").value, twa::said::info::yes());
    SAME(marks().size(), std::size_t{1});
    OUGHT(marks().front().print != print);

    shown.pick("review.best");

    SAME(shown.row("review.best").value, twa::said::info::no());
    OUGHT(marks().empty());

    shown.open_card("Heat (1995).mkv");

    OUGHT(shown.card().item().has_value());
    OUGHT(!shown.has("review.best"));
}
