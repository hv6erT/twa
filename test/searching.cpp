#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/http.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "countrynames.hpp"
#include "desk.hpp"
#include "episodes.hpp"
#include "library.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "itempane.hpp"
#include "seeking.hpp"
#include "seeksections.hpp"
#include "shelving.hpp"
#include "sources.hpp"
#include "intake.hpp"
#include "intakeform.hpp"
#include "spinner.hpp"
#include "tidying.hpp"

// The search for an item of a library in its pane (W9b): what the sources said already shown at
// once, the results in order of what speaks for them, the details of the one under the cursor, the
// choice that names the item, the next item after it, the kinds sought, and the sources asked only
// once the typing rests.

namespace {

using namespace std::chrono_literals;
using tal::Key;
using tal::Path;
using tal::testing::Scene;
using twa::Standing;
using twa::trial::Desk;
using twa::trial::button_said;
using twa::trial::spinner_first;

// The library of films /Filmy of the disk of `desk`, for Jellyfin, TMDB on with a key: "Heat"
// without a year (two films of the name at the source), "Obsesja" the source knows nothing of, a
// film in place.
void shelve(Desk& desk) {
    desk.make_folder("/Filmy/Alien (1979)");
    desk.write_file("/Filmy/Alien (1979)/Alien (1979).mkv", "a");
    desk.write_file("/Filmy/Heat [1080p].mkv", "h");
    desk.write_file("/Filmy/Obsesja.mkv", "o");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {
        {"/search/movie?include_adult=false&query=Heat", 200,
         R"({"results": [{"id": 949, "title": "Heat", "release_date": "1995-12-15"}, {"id": 10652, "title": "Heat", "release_date": "1986-03-14"}]})"},
        {"/movie/949?append_to_response=credits", 200, R"({"id": 949, "title": "Heat", "release_date": "1995-12-15", "overview": "A thief and a detective.", "genres": [{"name": "Crime"}],
                                       "credits": {"crew": [{"job": "Director", "name": "Michael Mann"}]}})"},
        {"/movie/949?", 200, R"({"runtime": 170})"},
        {"/movie/10652?", 200, R"({"runtime": 101})"},
        {"/search/movie?include_adult=false&query=Obsesja", 200, R"({"results": []})"},
        {"/search/movie?include_adult=false&query=Obsession", 200, R"({"results": [{"id": 4780, "title": "Obsession", "release_date": "1976-08-01"}]})"},
        {"/movie/4780?", 200, R"({"runtime": 98})"},
        {"/search/tv?include_adult=false&query=Obsession", 200, R"({"results": [{"id": 77, "name": "Obsession", "first_air_date": "2023-04-13"}]})"},
        {"/tv/77?", 200, R"({"episode_run_time": [45]})"}};
}

// How many questions to the web `desk` holds whose address holds `piece`.
std::ptrdiff_t asked(const Desk& desk, const std::string& piece) {
    return std::count_if(desk.web->asked.begin(), desk.web->asked.end(), [&piece](const tal::net::Request& one) { return one.url.text().find(piece) != std::string::npos; });
}

// Waits on the loop of `desk` as long as `much` and settles it and the scene after.
void wait_and_settle(Desk& desk, Scene& scene, std::chrono::milliseconds much) {
    tal::wait(desk.loop, [](std::chrono::milliseconds wait) -> tal::Task<void> { co_await tal::after(wait); }(much));
    QUIETED(desk.loop);
    scene.wait(0ms);
}

// A screen over the disk of `desk`, home at `home`, the review of its library open over it (Alt+U),
// shown on `scene`; the review reports no missing pictures, so that it asks the sources nothing of
// its own.
struct Shown {
    Shown(Desk& desk, Scene& scene, Path home = Path{"/Filmy"}) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, std::move(home), std::nullopt,
                                               twa::trial::settings_of(desk, R"({"reports": {"missing": false, "narrow": false}})"));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
        QUIETED(desk.loop);
        scene.press(*Key::from_string("Alt+U"));
        QUIETED(desk.loop);
        scene.wait(0ms);
        window = dynamic_cast<twa::IntakeForm*>(layers->top());

        if (window == nullptr) return;

        intake = window->intake();
        UNTIL(desk.loop, !intake->recognizing());
        scene.wait(0ms);
    }

    // The place of the item named `name` of the review.
    [[nodiscard]] std::size_t at(const std::string& name) const {
        const auto found = std::find_if(intake->items().begin(), intake->items().end(), [&name](const twa::Intake::Item& one) { return one.name == name; });

        return static_cast<std::size_t>(found - intake->items().begin());
    }

    // The item of the review named `name`.
    [[nodiscard]] const twa::Intake::Item& item(const std::string& name) const { return intake->items()[at(name)]; }

    // Enter on the item named `name`: the pane of the window, the focus in its search.
    const twa::ItemPane* seek(Desk& desk, Scene& scene, const std::string& name) {
        window->point(at(name));
        scene.wait(0ms);
        scene.press(Key{tal::Code::enter});
        QUIETED(desk.loop);
        scene.wait(0ms);

        return &window->pane();
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
    twa::IntakeForm* window = nullptr;
    std::shared_ptr<twa::Intake> intake;
};

// The parts of a search in a window of their own over `scene`, showing the seeking of the item
// recognized as `known`, asked through `inquiry` (as the pane shows them): the fields, the results
// and the details of the result under the cursor, all shown anew as the seeking changes.
struct Seen {
    Seen(Scene& scene, twa::Recognized known, std::shared_ptr<twa::Inquiry> inquiry) : document(scene.time()), seeking(std::move(known), twa::Server::jellyfin, twa::Titling::original_latin, std::move(inquiry)) {
        auto form = std::make_shared<tal::Form>("seek");

        seek = &form->body().children().add<twa::SeekSection>();
        results = &form->body().children().add<twa::ResultsSection>();
        detail = &form->body().children().add<twa::DetailSection>();
        seek->bind(&seeking);
        results->bind(&seeking);
        heard = seeking.on<twa::SeekingChanged>([this](twa::SeekingChanged&) { show(); });
        (void)document.children().add<tal::Layers>().open(form);
        scene.show(document);
        show();
        scene.wait(0ms);
    }

    // Every part as the seeking stands.
    void show() {
        seek->show();
        results->show(std::nullopt);
        seeking.point(results->candidate());
        detail->show(seeking, results->candidate(), results->place());
    }

    tal::Document document;
    twa::WorkSeeking seeking;
    twa::SeekSection* seek = nullptr;
    twa::ResultsSection* results = nullptr;
    twa::DetailSection* detail = nullptr;
    tal::Hook heard;
};

}

// The fit of a candidate in three dots, by its share; the candidates in order of their shares, all
// of them; a candidate chosen by hand is certain, with its own share.
TRIAL("Searching: the fit in dots, the results in order, a choice certain") {
    SAME(twa::fit_said(1.0), std::string{"●●●"});
    SAME(twa::fit_said(0.5), std::string{"●●○"});
    SAME(twa::fit_said(0.2), std::string{"●○○"});
    SAME(twa::fit_said(0.0), std::string{"○○○"});

    twa::Consulted said;

    said.candidates.resize(11);
    said.judged.certainties = {0.1, 0.6, 0.3, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.05};

    const std::vector<std::size_t> order = twa::ordered(said);

    SAME(order.size(), std::size_t{11});
    SAME(order[0], std::size_t{1});
    SAME(order[1], std::size_t{2});
    SAME(order[2], std::size_t{0});
    SAME(order[3], std::size_t{10});

    const twa::Consulted chosen = twa::chosen_of(said, 2);

    SAME(chosen.judged.best, std::size_t{2});
    SAME(chosen.judged.verdict, twa::Verdict::certain);
    SAME(chosen.judged.certainty, 0.3);
}

// Enter on an item to be decided puts the focus in the search of its pane, what the sources said of
// it shown unasked: the results in order, the dots of their fit, the keys of the search at the
// foot. Tab goes to the year and on to the results; the cursor resting on a result asks its
// details, shown under the results. Enter chooses it: the item is named by it and chosen, not
// marked as named by hand, the list standing where it was (the cursor on Obsesja, still to be
// decided); back on it, the result marked ✔ and the head saying where it goes; named by hand, then
// picked by its digit, the mark goes again.
TRIAL("Searching: what the sources said shown at once, a result chosen") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    shelve(desk);

    Shown shown{desk, scene};

    OUGHT(shown.intake != nullptr);
    SAME(shown.item("Heat [1080p].mkv").found.standing, Standing::deciding);
    OUGHT(shown.item("Heat [1080p].mkv").undecided);

    const std::ptrdiff_t before = asked(desk, "query=Heat");
    const twa::ItemPane* pane = shown.seek(desk, scene, "Heat [1080p].mkv");
    const twa::WorkSeeking* seeking = pane->seeking();

    OUGHT(seeking != nullptr);

    if (seeking == nullptr) return;

    SAME(asked(desk, "query=Heat"), before);
    SAME(seeking->searches(), std::size_t{0});
    SAME(seeking->order().size(), std::size_t{2});
    SAME(*pane->seek().title().text, std::string{"Heat"});
    SAME(*pane->seek().year().text, std::string{});
    OUGHT(!pane->seek().sources().text->empty());
    SAME(shown.document.focused(), static_cast<tal::Node*>(&pane->seek().title()));
    OUGHT(shown.window->keys().starts_with(twa::said::intake::keys_seek()));

    const std::size_t first = seeking->order().front();

    SAME(seeking->found().candidates[first].id, std::string{"949"});
    OUGHT(pane->result().about().empty());

    scene.press(Key{tal::Code::tab});
    scene.press(Key{tal::Code::tab});
    scene.wait(0ms);

    SAME(shown.document.focused(), static_cast<tal::Node*>(&pane->results().results()));
    OUGHT(shown.window->keys().starts_with(twa::said::intake::keys_result()));

    wait_and_settle(desk, scene, 400ms);

    OUGHT(pane->result().facts().find("Michael Mann") != std::string::npos);
    OUGHT(pane->result().about().find("A thief and a detective.") != std::string::npos);
    OUGHT(scene.where(twa::said::search::directed("Michael Mann")).has_value());
    OUGHT(scene.where("── " + twa::said::search::result("1", "Heat (1995)")).has_value());

    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.window);
    SAME(shown.item("Heat [1080p].mkv").known.standing, Standing::moving);
    SAME(shown.item("Heat [1080p].mkv").known.target, std::string{"Heat (1995)/Heat (1995).mkv"});
    OUGHT(shown.item("Heat [1080p].mkv").chosen);
    OUGHT(!shown.item("Heat [1080p].mkv").manual);
    SAME(shown.window->item(), std::optional<std::size_t>{shown.at("Obsesja.mkv")});

    shown.window->point(shown.at("Heat [1080p].mkv"));
    scene.wait(0ms);

    SAME(pane->results().results().model().entry(0, 1).text, std::string{"✔"});
    SAME(pane->head().whither(), std::string{"Heat (1995)/Heat (1995).mkv"});

    OUGHT(shown.intake->name(shown.at("Heat [1080p].mkv"), "Heat (1986)"));

    OUGHT(shown.item("Heat [1080p].mkv").manual);

    shown.intake->pick(shown.at("Heat [1080p].mkv"), 0);

    OUGHT(!shown.item("Heat [1080p].mkv").manual);
}

// An item to be decided picked by the digit of its first candidate leaves the group to be decided
// for its own, a ✓ after its name, and the list stands where it was: the cursor on the row it was
// on, another item now.
TRIAL("Searching: a candidate picked by its digit, the list standing") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    shelve(desk);

    Shown shown{desk, scene};

    OUGHT(shown.intake != nullptr);

    if (shown.intake == nullptr) return;

    const std::size_t heat = shown.at("Heat [1080p].mkv");

    SAME(shown.intake->bound(heat), twa::Bound::deciding);
    OUGHT(!shown.intake->offered(heat).empty());

    shown.window->list().focus();
    shown.window->point(heat);
    scene.wait(0ms);

    const std::size_t row = *shown.window->list().current;

    scene.press(Key{U'1'});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.intake->bound(heat) != twa::Bound::deciding && !shown.item("Heat [1080p].mkv").undecided);
    OUGHT(shown.window->item() != std::optional<std::size_t>{heat});
    OUGHT(*shown.window->list().current == row || *shown.window->list().current == row + 1);

    const std::vector<std::optional<std::size_t>>& rows = shown.window->rows();
    const auto decided = std::find(rows.begin(), rows.end(), std::optional<std::size_t>{heat});

    OUGHT(decided != rows.end());

    if (decided == rows.end()) return;

    OUGHT(shown.window->list().model().entry(static_cast<std::size_t>(decided - rows.begin()), 2).text.ends_with(" ✓"));
}

// An item the sources know nothing of: its results say so. The sources are asked only once the
// typing rests, once for what was typed by then; Enter in the field asks at once. Ctrl+F turns to
// series, then to both, each asked anew. Esc goes back to the items, the item left as it was.
TRIAL("Searching: asked once the typing rests, the kinds, nothing found") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    shelve(desk);

    Shown shown{desk, scene};
    const Standing was = shown.item("Obsesja.mkv").known.standing;
    const twa::ItemPane* pane = shown.seek(desk, scene, "Obsesja.mkv");
    const twa::WorkSeeking* seeking = pane->seeking();

    OUGHT(seeking != nullptr);

    if (seeking == nullptr) return;

    OUGHT(seeking->order().empty());
    OUGHT(seeking->answered());
    OUGHT(scene.where(twa::said::search::none()).has_value());
    SAME(shown.document.focused(), static_cast<tal::Node*>(&pane->seek().title()));

    pane->seek().title().text = std::string{"Obse"};
    pane->seek().title().text = std::string{"Obsession"};
    QUIETED(desk.loop);

    SAME(asked(desk, "query=Obse&"), std::ptrdiff_t{0});
    SAME(asked(desk, "query=Obsession"), std::ptrdiff_t{0});

    wait_and_settle(desk, scene, 500ms);

    SAME(asked(desk, "query=Obse&"), std::ptrdiff_t{0});
    SAME(asked(desk, "search/movie?include_adult=false&query=Obsession"), std::ptrdiff_t{1});
    UNTIL(desk.loop, !seeking->searching());
    scene.wait(0ms);
    SAME(seeking->order().size(), std::size_t{1});
    OUGHT(!scene.where(twa::said::search::none()).has_value());
    OUGHT(scene.where(twa::said::search::form_film()).has_value());

    pane->seek().year().text = std::string{"1976"};
    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(seeking->searches(), std::size_t{2});
    OUGHT(seeking->chosen(seeking->order().front()).target.find("Obsession (1976)") != std::string::npos);

    scene.press(*Key::from_string("Ctrl+F"));
    UNTIL(desk.loop, !seeking->searching());
    scene.wait(0ms);

    SAME(seeking->seeking(), twa::Seeking::series);
    SAME(asked(desk, "search/tv?include_adult=false&query=Obsession"), std::ptrdiff_t{1});
    SAME(seeking->found().candidates.size(), std::size_t{1});
    SAME(seeking->found().candidates.front().form, twa::Form::series);

    scene.press(*Key::from_string("Ctrl+F"));
    UNTIL(desk.loop, !seeking->searching());
    scene.wait(0ms);

    SAME(seeking->seeking(), twa::Seeking::all);
    SAME(seeking->found().candidates.size(), std::size_t{2});
    SAME(seeking->found().judged.certainties.size(), std::size_t{2});

    pane->seek().title().text = std::string{"Obsesja"};
    scene.press(Key{tal::Code::enter});
    UNTIL(desk.loop, !seeking->searching());
    scene.wait(0ms);

    OUGHT(seeking->order().empty());
    OUGHT(scene.where(twa::said::search::none()).has_value());

    scene.press(Key{tal::Code::escape});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.window);
    SAME(shown.document.focused(), static_cast<tal::Node*>(&shown.window->list()));
    SAME(shown.item("Obsesja.mkv").known.standing, was);
    OUGHT(was == Standing::unknown || was == Standing::deciding);
}

// Ctrl+Enter in the results names the item and goes on to the next item still to be decided or
// unrecognized, the focus in its search; chosen there too, none is left to go on to.
TRIAL("Searching: chosen, then the next item") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    shelve(desk);

    Shown shown{desk, scene};
    const twa::ItemPane* pane = shown.seek(desk, scene, "Heat [1080p].mkv");

    OUGHT(pane->seeking() != nullptr);

    scene.press(Key{tal::Code::tab});
    scene.press(Key{tal::Code::tab});
    scene.press(*Key::from_string("Ctrl+Enter"));
    wait_and_settle(desk, scene, 20ms);

    SAME(shown.item("Heat [1080p].mkv").known.standing, Standing::moving);
    SAME(shown.window->item(), std::optional<std::size_t>{shown.at("Obsesja.mkv")});
    SAME(shown.document.focused(), static_cast<tal::Node*>(&pane->seek().title()));
    SAME(shown.intake->next_open(shown.at("Obsesja.mkv")), std::optional<std::size_t>{});
    SAME(shown.intake->next_open(shown.at("Alien (1979)")), std::optional<std::size_t>{shown.at("Obsesja.mkv")});

    pane->seek().title().text = std::string{"Obsession"};
    scene.press(Key{tal::Code::enter});
    UNTIL(desk.loop, !pane->seeking()->searching());
    scene.wait(0ms);
    scene.press(Key{tal::Code::tab});
    scene.press(Key{tal::Code::tab});
    scene.press(*Key::from_string("Ctrl+Enter"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.window);
    SAME(shown.item("Obsesja.mkv").known.target, std::string{"Obsession (1976)/Obsession (1976).mkv"});
}

// A series chosen for a file whose name says its episode names the file by that episode; before
// the sources are asked, nothing is found and nothing said.
TRIAL("Searching: a series chosen takes the episode its file names") {
    Desk desk;

    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/search/tv?include_adult=false&query=Breaking", 200, R"({"results": [{"id": 1396, "name": "Breaking Bad", "first_air_date": "2008-01-20"}]})"},
                        {"/tv/1396?append_to_response=alternative_titles", 200, R"({"episode_run_time": [47]})"}};

    auto inquiry = std::make_shared<twa::Inquiry>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, std::vector<std::shared_ptr<twa::Source>>{std::make_shared<twa::TmdbSource>()});
    twa::Recognized known;

    known.standing = Standing::unknown;
    known.now = "Breaking.Bad.S02E05.mkv";
    known.name = twa::named(Path{"Breaking.Bad.S02E05.mkv"}, 2026);

    twa::WorkSeeking seeking{known, twa::Server::jellyfin, twa::Titling::original_latin, inquiry};

    SAME(seeking.seeking(), twa::Seeking::series);
    OUGHT(!seeking.answered());
    OUGHT(seeking.order().empty());

    seeking.search();
    UNTIL(desk.loop, !seeking.searching());

    SAME(seeking.order().size(), std::size_t{1});

    const twa::Recognized made = seeking.chosen(seeking.order().front());

    SAME(made.name.season, std::optional<int>{2});
    SAME(made.name.episode, std::optional<int>{5});
    OUGHT(made.target.find("Breaking Bad (2008)/Season 02/Breaking Bad S02E05") != std::string::npos);
}

// In a library of music an album whose tracks disagree is to be decided, the release the sources
// find close for it chosen and checked already. Its pane seeks it (W9d): the artist and the album of
// its tags in the fields, the release in "Wydania" marked ✔, its tracks paired with the files
// under it with what speaks for it. Enter on the item takes the focus to the album, Tab on to the
// releases; Enter there names the album "Artist - Album (Year)" and its tracks, not by hand. A digit
// on the list chooses a release too; Enter in a field searches again.
TRIAL("Searching: an album of a library of music") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    desk.make_folder("/Muzyka/Pół");
    desk.write_file("/Muzyka/Pół/a.mp3", twa::trial::mp3({{"TPE2", "Band"}, {"TALB", "Jeden"}, {"TIT2", "a"}, {"TRCK", "1"}}));
    desk.write_file("/Muzyka/Pół/b.mp3", twa::trial::mp3({{"TPE2", "Band"}, {"TALB", "Dwa"}, {"TIT2", "b"}, {"TRCK", "2"}}));
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));
    desk.web->script = {
        {"/ws/2/release/?", 200, R"({"releases": [{"id": "r-9"}]})"},
        {"/ws/2/release/r-9?", 200,
         R"({"id": "r-9", "title": "Jeden", "date": "2003", "country": "PL", "artist-credit": [{"name": "Band"}], "release-group": {"id": "g-9", "first-release-date": "2003"},
             "media": [{"position": 1, "format": "CD", "tracks": [{"position": 1, "title": "a", "length": 192000, "recording": {"id": "x-1"}}, {"position": 2, "title": "b", "recording": {"id": "x-2"}}]}]})"}};

    Shown shown{desk, scene, Path{"/Muzyka"}};

    OUGHT(shown.intake != nullptr);

    if (shown.intake == nullptr) return;

    OUGHT(shown.item("Pół").undecided);
    SAME(shown.item("Pół").known.standing, Standing::moving);
    OUGHT(shown.item("Pół").chosen);

    const twa::ItemPane* pane = shown.seek(desk, scene, "Pół");
    twa::AlbumSeeking* seeking = pane->album();

    OUGHT(seeking != nullptr);
    OUGHT(pane->seeking() == nullptr);

    if (seeking == nullptr) return;

    SAME(*pane->album_seek().artist().text, std::string{"Band"});
    SAME(shown.document.focused(), static_cast<tal::Node*>(&pane->album_seek().album()));
    SAME(seeking->found().size(), std::size_t{1});
    SAME(seeking->searches(), std::size_t{0});

    const tal::Table& releases = pane->releases().results();

    SAME(releases.model().rows(), std::size_t{1});
    SAME(releases.model().entry(0, 1).text, std::string{"✔"});
    SAME(releases.model().entry(0, 2).text, std::string{"Jeden · Band"});
    SAME(releases.model().entry(0, 5).text, "CD · " + twa::country_named("PL"));
    SAME(pane->tracks().named(), "── " + twa::said::search::tracks("1") + " ");
    SAME(pane->tracks().tracks().model().rows(), std::size_t{2});
    SAME(pane->tracks().tracks().model().entry(0, 0).text, std::string{"✓"});
    SAME(pane->tracks().tracks().model().entry(0, 1).text, std::string{"a.mp3"});
    SAME(pane->tracks().tracks().model().entry(0, 4).text, std::string{"3:12"});
    OUGHT(pane->tracks().evidence().starts_with(twa::said::search::evidence()));

    scene.press(Key{tal::Code::tab});
    scene.wait(0ms);

    SAME(shown.document.focused(), static_cast<tal::Node*>(&pane->releases().results()));

    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.window);
    SAME(shown.item("Pół").known.standing, Standing::moving);
    OUGHT(shown.item("Pół").known.inside.front().second.starts_with("Band/Jeden (2003)/"));
    OUGHT(!shown.item("Pół").manual);
    OUGHT(!shown.item("Pół").undecided);

    shown.window->list().focus();
    scene.press(Key{U'1'});
    QUIETED(desk.loop);

    OUGHT(shown.item("Pół").known.inside.front().second.starts_with("Band/Jeden (2003)/"));

    (void)shown.seek(desk, scene, "Pół");
    scene.press(Key{tal::Code::enter});
    UNTIL(desk.loop, !seeking->searching());
    scene.wait(0ms);

    SAME(seeking->searches(), std::size_t{1});
    SAME(releases.model().rows(), std::size_t{1});
}

// A search under way is not asked again while it goes: what is typed meanwhile is asked once it
// ended, once. The details of a result that come once the results changed are not kept, and those
// of the result pointed at are asked then.
TRIAL("Searching: what is typed while the sources are asked, asked after") {
    Desk desk;
    const auto rested = [&desk](std::chrono::milliseconds much) {
        tal::wait(desk.loop, [](std::chrono::milliseconds wait) -> tal::Task<void> { co_await tal::after(wait); }(much));
        QUIETED(desk.loop);
    };

    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/search/movie?include_adult=false&query=Heat", 200, R"({"results": [{"id": 949, "title": "Heat", "release_date": "1995-12-15"}]})"},
                        {"/search/movie?include_adult=false&query=Obsession", 200, R"({"results": [{"id": 4780, "title": "Obsession", "release_date": "1976-08-01"}]})"},
                        {"/movie/949?append_to_response=credits", 200, R"({"id": 949, "title": "Heat", "credits": {"crew": [{"job": "Director", "name": "Michael Mann"}]}})"},
                        {"/movie/949?", 200, R"({"runtime": 170})"},
                        {"/movie/4780?", 200, R"({"runtime": 98})"}};

    auto inquiry = std::make_shared<twa::Inquiry>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, std::vector<std::shared_ptr<twa::Source>>{std::make_shared<twa::TmdbSource>()});
    twa::Recognized known;

    known.standing = Standing::unknown;
    known.now = "Gorączka.mkv";
    known.name = twa::named(Path{"Gorączka.mkv"}, 2026);
    desk.web->hold();

    twa::WorkSeeking seeking{known, twa::Server::jellyfin, twa::Titling::original_latin, inquiry};

    seeking.search();
    QUIETED(desk.loop);

    OUGHT(seeking.searching());
    SAME(asked(desk, "query=Gor"), std::ptrdiff_t{1});

    seeking.take_typed("Heat", "");
    seeking.search();
    QUIETED(desk.loop);

    SAME(asked(desk, "query=Heat"), std::ptrdiff_t{0});

    desk.web->release();
    UNTIL(desk.loop, !seeking.searching());

    SAME(asked(desk, "query=Heat"), std::ptrdiff_t{1});
    SAME(seeking.searches(), std::size_t{1});
    SAME(seeking.order().size(), std::size_t{1});

    desk.web->hold();
    seeking.point(seeking.order().front());
    rested(400ms);

    SAME(asked(desk, "/movie/949?append_to_response=credits"), std::ptrdiff_t{1});
    OUGHT(seeking.detailing());

    desk.web->pass();
    seeking.take_typed("Obsession", "");
    seeking.search();
    UNTIL(desk.loop, !seeking.searching());
    desk.web->release();
    rested(400ms);

    SAME(seeking.found().candidates.front().id, std::string{"4780"});

    const std::optional<twa::Details>* details = seeking.details(seeking.order().front());

    OUGHT(details == nullptr || !details->has_value() || (*details)->directors.empty());
}

// A recording of a service: the search shows its title without the tail and the date, and says
// so; the kind of films lit, the year empty with its hint; the line of the sources with how many
// results each gave; the results with the original title apart and their sources by letter, the
// columns of films; the details of the one under the cursor (its director, its genres faint, what
// speaks for it in one line). The keys of the search stand at the foot of the window; a click on
// the kind of series turns it; Esc goes back to the items. The item, chosen already, is marked ✔.
TRIAL("Searching: the search as its design, its keys at the foot of the window") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};
    const std::string recording = "Obsesja - filmy fabularne, Oglądaj na TVP VOD_2026-11-26_18-56-24.mp4";

    desk.make_folder("/Filmy");
    desk.write_file("/Filmy/" + recording, "o");
    shelve(desk);
    desk.web->script.insert(desk.web->script.begin(),
                            {{"/search/movie?include_adult=false&query=Obsesja", 200,
                              R"({"results": [{"id": 4780, "title": "Obsesja", "original_title": "Obsession", "release_date": "1976-08-01"}]})"},
                             {"/movie/4780?append_to_response=credits", 200,
                              R"({"id": 4780, "title": "Obsesja", "overview": "Biznesmen traci żonę i córkę w nieudanym okupie, a po latach spotyka we Florencji kobietę łudząco podobną do zmarłej żony; zaczyna się gra, w której nikt nie jest tym, za kogo się podaje, i która kończy się dopiero na lotnisku.", "genres": [{"name": "Thriller"}, {"name": "Dramat"}], "credits": {"crew": [{"job": "Director", "name": "Brian De Palma"}]}})"},
                             {"/movie/4780?", 200, R"({"runtime": 98})"}});

    Shown shown{desk, scene};
    const twa::ItemPane* pane = shown.seek(desk, scene, recording);
    const twa::WorkSeeking* seeking = pane->seeking();

    OUGHT(seeking != nullptr);

    if (seeking == nullptr) return;

    wait_and_settle(desk, scene, 400ms);

    const twa::SeekSection& seek = pane->seek();
    const tal::Table& results = pane->results().results();

    SAME(*seek.title().text, std::string{"Obsesja"});
    OUGHT(seek.clues().text->find(twa::said::search::without_both("filmy fabularne, Oglądaj na TVP VOD")) != std::string::npos);
    SAME(*seek.year().hint, std::string{"—"});
    OUGHT(seek.chips()[0]->has_class("lit"));
    OUGHT(!seek.chips()[1]->has_class("lit"));
    OUGHT(seek.sources().text->starts_with(twa::said::search::answered(twa::said::sources::tmdb(), "1")));
    SAME(seek.sources().marks->front().part, std::string{"ok"});
    SAME(seeking->heard().front(), twa::WorkSeeking::Heard::answered);
    SAME(results.columns->size(), std::size_t{7});
    SAME(results.columns->back().title, twa::said::search::column_source());

    const tal::Entry title = results.model().entry(0, 2);

    SAME(title.text, std::string{"Obsesja Obsession"});
    SAME(title.marks.size(), std::size_t{1});
    SAME(title.marks.front().part, std::string{"original"});
    SAME(results.model().entry(0, 1).text, std::string{"✔"});
    SAME(results.model().entry(0, 6).text, std::string{"T"});
    OUGHT(scene.where("── " + twa::said::search::result("1", "Obsesja (1976)")).has_value());
    OUGHT(pane->result().facts().find("Brian De Palma") != std::string::npos);
    OUGHT(pane->result().evidence().starts_with(twa::said::search::evidence() + " "));
    OUGHT(scene.where(twa::said::search::evidence() + " ✓").has_value());
    SAME(shown.window->keys(), twa::said::intake::keys_seek() + " · " + twa::said::intake::keys_kind() + " · " + twa::said::intake::keys_tab() + " · " + twa::said::intake::keys_manual() + " · " +
                                   twa::said::intake::keys_back());

    scene.click(*seek.chips()[1]);
    UNTIL(desk.loop, !seeking->searching());
    scene.wait(0ms);

    SAME(seeking->seeking(), twa::Seeking::series);
    OUGHT(seek.chips()[1]->has_class("lit"));

    scene.press(Key{tal::Code::escape});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.window);
    SAME(shown.document.focused(), static_cast<tal::Node*>(&shown.window->list()));
}

// Found nothing: the results say so in one line, no table, the keys say how to name it by hand.
// Alt+R asks for the name in the pane in place of the search (W9e), from what is typed in the
// search, the results staying under it; Esc goes back to the search, and the name set there names
// the item by hand, the search back in its place.
TRIAL("Searching: nothing found, the name typed by hand in the pane") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    shelve(desk);

    Shown shown{desk, scene};
    const twa::ItemPane* pane = shown.seek(desk, scene, "Obsesja.mkv");

    OUGHT(pane->seeking() != nullptr);
    OUGHT(scene.where(twa::said::search::none()).has_value());
    OUGHT(!scene.where(twa::said::search::column_title()).has_value());
    OUGHT(shown.window->keys().find(twa::said::intake::keys_manual()) != std::string::npos);

    scene.press(*Key::from_string("Alt+R"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    tal::Field& named = pane->manual().field();

    OUGHT(pane->naming());
    SAME(*named.text, std::string{"Obsesja"});
    SAME(shown.document.focused(), static_cast<tal::Node*>(&named));
    OUGHT(scene.where("── " + twa::said::search::manual_heading()).has_value());
    OUGHT(!scene.where("── " + twa::said::search::seek()).has_value());
    OUGHT(scene.where(twa::said::search::none()).has_value());
    SAME(shown.window->keys(), twa::said::intake::keys_name() + " · " + twa::said::intake::keys_return());

    scene.press(Key{tal::Code::escape});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(!pane->naming());
    OUGHT(shown.layers->top() == shown.window);
    SAME(shown.document.focused(), static_cast<tal::Node*>(&pane->seek().title()));

    pane->seek().year().text = std::string{"1976"};
    scene.press(*Key::from_string("Alt+R"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(*named.text, std::string{"Obsesja (1976)"});

    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(!pane->naming());
    OUGHT(scene.where("── " + twa::said::search::seek()).has_value());
    OUGHT(shown.item("Obsesja.mkv").manual);
    SAME(shown.item("Obsesja.mkv").known.target, std::string{"Obsesja (1976)/Obsesja (1976).mkv"});
}

// Series sought: the count of episodes in place of the runtime and no kind; the name chosen is
// spelled as the source spells it, though the file has it in small letters.
TRIAL("Searching: a series counted in episodes, spelled as the source spells it") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/search/tv?include_adult=false&query=breaking", 200, R"({"results": [{"id": 1396, "name": "Breaking Bad", "first_air_date": "2008-01-20"}]})"},
                        {"/tv/1396?append_to_response=alternative_titles", 200, R"({"episode_run_time": [47], "number_of_episodes": 62})"}};

    auto inquiry = std::make_shared<twa::Inquiry>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, std::vector<std::shared_ptr<twa::Source>>{std::make_shared<twa::TmdbSource>()});
    twa::Recognized known;

    known.standing = Standing::unknown;
    known.now = "breaking.bad.S01E01.mkv";
    known.name = twa::named(Path{known.now}, 2026);

    Seen seen{scene, known, inquiry};

    seen.seeking.search();
    UNTIL(desk.loop, !seen.seeking.searching());
    scene.wait(0ms);

    const tal::Table& results = seen.results->results();

    SAME(results.columns->size(), std::size_t{6});
    SAME((*results.columns)[4].title, twa::said::search::column_episodes());
    SAME(results.model().entry(0, 4).text, std::string{"62"});
    OUGHT(seen.seeking.chosen(seen.seeking.order().front()).target.find("Breaking Bad (2008)/Season 01/Breaking Bad S01E01") != std::string::npos);
}

// The sources are asked one after another: while one is asked the line says so, the results that
// it is asking, and the line shows how many results each gave once it answered; one not asked
// stands by its name alone.
TRIAL("Searching: the line of the sources as they answer") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/search/movie?include_adult=false&query=Heat", 200,
                         R"({"results": [{"id": 949, "title": "Heat", "release_date": "1995-12-15"}, {"id": 10652, "title": "Heat", "release_date": "1986-03-14"}]})"},
                        {"/search/movie?include_adult=false&query=Ronin", 200, R"({"results": [{"id": 8195, "title": "Ronin", "release_date": "1998-09-25"}]})"},
                        {"/movie/949?", 200, R"({"runtime": 170})"},
                        {"/movie/10652?", 200, R"({"runtime": 101})"},
                        {"/movie/8195?", 200, R"({"runtime": 122})"}};

    auto inquiry = std::make_shared<twa::Inquiry>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"},
                                                  std::vector<std::shared_ptr<twa::Source>>{std::make_shared<twa::TmdbSource>(), std::make_shared<twa::WikidataSource>()});
    twa::Recognized known;

    known.standing = Standing::unknown;
    known.now = "Heat.mkv";
    known.name = twa::named(Path{known.now}, 2026);
    desk.web->hold();

    Seen seen{scene, known, inquiry};

    OUGHT(scene.where(twa::said::search::unasked()).has_value());

    seen.seeking.search();
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(seen.seeking.heard().front(), twa::WorkSeeking::Heard::asking);
    SAME(seen.seeking.heard().back(), twa::WorkSeeking::Heard::waiting);
    OUGHT(spinner_first(*seen.seek->sources().text) && seen.seek->sources().text->substr(twa::spinner_frame(0).size() + 1).starts_with(twa::said::search::asking(twa::said::sources::tmdb()) + "   "));
    SAME(seen.seek->sources().marks->front().part, std::string{"busy"});
    OUGHT(spinner_first(*seen.results->note().text) && seen.results->note().text->ends_with(" " + twa::said::search::asking_all()));

    desk.web->release();
    UNTIL(desk.loop, !seen.seeking.searching());
    scene.wait(0ms);

    SAME(seen.seeking.heard().front(), twa::WorkSeeking::Heard::answered);
    SAME(seen.seeking.heard().back(), twa::WorkSeeking::Heard::silent);
    SAME(*seen.seek->sources().text, twa::said::search::answered(twa::said::sources::tmdb(), "2") + "   " + twa::said::search::silent(twa::said::sources::wikidata()));
    SAME(seen.seek->sources().marks->back().part, std::string{"bad"});

    seen.seek->title().text = std::string{"Ronin"};
    seen.seek->year().text = std::string{"1998"};
    seen.seek->title().focus();
    scene.press(Key{tal::Code::enter});
    UNTIL(desk.loop, !seen.seeking.searching());
    scene.wait(0ms);

    SAME(seen.seeking.found().judged.verdict, twa::Verdict::certain);
    SAME(seen.seeking.heard().back(), twa::WorkSeeking::Heard::waiting);
    OUGHT(seen.seek->sources().text->ends_with("   " + twa::said::sources::wikidata()));
    SAME(seen.seek->sources().marks->back().upto, seen.seek->sources().text->size());

    seen.seeking.seek(twa::Seeking::all);
    UNTIL(desk.loop, !seen.seeking.searching());
    scene.wait(0ms);

    SAME(seen.seeking.heard().front(), twa::WorkSeeking::Heard::answered);
}

// What the sources said already shows at once: the sources that answered with how many results
// each knows, and the results with every source that knows them by letter.
TRIAL("Searching: what was said before, the sources of each result by letter") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};
    auto inquiry = std::make_shared<twa::Inquiry>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"},
                                                  std::vector<std::shared_ptr<twa::Source>>{std::make_shared<twa::TmdbSource>(), std::make_shared<twa::WikidataSource>(),
                                                                                            std::make_shared<twa::TvmazeSource>()});
    twa::Recognized known;
    twa::Consulted said;

    said.candidates = {twa::Candidate{"tmdb", "949", twa::Form::film, "Heat", {}, {}, {1995}, {}, {}, {}, {"wikidata"}},
                       twa::Candidate{"tvmaze", "12", twa::Form::series, "Heat", {}, {}, {2004}, {}, {}, {}, {}}};
    said.answered = {"tmdb", "wikidata", "tvmaze"};
    said.judged = twa::judged(twa::Clues{"Heat", {}, false, {}}, said.candidates, 2026);
    known.standing = Standing::deciding;
    known.now = "Heat.mkv";
    known.name = twa::named(Path{known.now}, 2026);
    known.consulted = said;

    Seen seen{scene, known, inquiry};

    SAME(seen.seeking.searches(), std::size_t{0});
    SAME(*seen.seek->sources().text, twa::said::search::answered(twa::said::sources::tmdb(), "1") + "   " + twa::said::search::answered(twa::said::sources::wikidata(), "1") + "   " +
                                         twa::said::search::answered(twa::said::sources::tvmaze(), "1"));

    const tal::Table& results = seen.results->results();
    std::vector<std::string> letters;

    for (std::size_t row = 0; row < results.model().rows(); ++row) letters.push_back(results.model().entry(row, 6).text);

    std::sort(letters.begin(), letters.end());

    SAME(letters, (std::vector<std::string>{"T W", "V"}));
}

// The episodes paired with files at first: a file whose name says its number takes that episode;
// the rest, in order, the next episodes from the first that no file took and the library does not
// hold; none past the last. The season first paired in is the one a name says, else the first
// with room for every file, else the one with most room; the specials last. Episodes said in runs.
TRIAL("Episodes: the first pairs, the first season, runs of episodes") {
    std::vector<twa::Telecast> aired;

    for (int season = 1; season <= 2; ++season)
        for (int number = 1; number <= 4; ++number) aired.push_back(twa::Telecast{season, number, "E" + std::to_string(number), std::nullopt});

    aired.push_back(twa::Telecast{0, 1, "Special", std::nullopt});

    const std::vector<twa::EpisodeFile> three{{0, "a", {}, {}, {}}, {1, "b", {}, {}, 3}, {2, "c", {}, {}, {}}};
    const auto numbers = [&aired](const std::vector<std::optional<std::size_t>>& pairs) {
        std::vector<int> made;

        for (const std::optional<std::size_t>& one : pairs) made.push_back(one ? aired[*one].number : 0);

        return made;
    };

    SAME(twa::seasons_of(aired), (std::vector<int>{1, 2, 0}));
    SAME(twa::first_season(three, aired, {}), 1);
    SAME(numbers(twa::paired(three, aired, 1, {})), (std::vector<int>{1, 3, 2}));
    SAME(numbers(twa::paired(three, aired, 1, {{1, 1}})), (std::vector<int>{2, 3, 4}));
    SAME(numbers(twa::paired(three, aired, 1, {{1, 1}, {1, 2}})), (std::vector<int>{4, 3, 0}));
    SAME(twa::first_season(three, aired, {{1, 1}, {1, 2}}), 2);
    SAME(twa::first_season(std::vector<twa::EpisodeFile>{{0, "a", {}, 2, 1}}, aired, {}), 2);
    SAME(twa::first_season(three, std::vector<twa::Telecast>{}, {}), 1);
    SAME(twa::runs_said({{1, 4}, {1, 5}, {1, 6}, {2, 1}, {1, 9}}), std::string{"S01E04–S01E06, S01E09, S02E01"});
    SAME(twa::episode_code(12, 105), std::string{"S12E105"});
}

namespace {

// The library /Filmy of `desk`, Alien (1979) in its place and three files of the series "Lalka"
// whose names do not say their episodes; TMDB, with a key, knows the series, its first season with
// four episodes (two with their lengths) when it is `listed`, without its episodes otherwise.
void stock_lalka(Desk& desk, bool listed) {
    desk.make_folder("/Filmy/Alien (1979)");
    desk.write_file("/Filmy/Alien (1979)/Alien (1979).mkv", "a");

    for (const char* one : {"Lalka - odc.avi", "Lalka - odc(1).avi", "Lalka - odc(2).avi"}) desk.write_file(std::string{"/Filmy/"} + one, one);

    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {{"/search/tv?include_adult=false&query=Lalka", 200, R"({"results": [{"id": 500, "name": "Lalka", "first_air_date": "1978-01-15"}]})"},
                        {"/search/movie?include_adult=false&query=Lalka", 200, R"({"results": []})"}};

    if (!listed) {
        desk.web->script.push_back({"/tv/500?", 200, R"({"episode_run_time": [60], "seasons": []})"});

        return;
    }

    desk.web->script.push_back({"/tv/500?", 200, R"({"episode_run_time": [60], "seasons": [{"season_number": 1}]})"});
    desk.web->script.push_back({"/tv/500/season/1?", 200,
                                R"({"episodes": [{"episode_number": 1, "name": "Odcinek 1", "runtime": 61}, {"episode_number": 2, "name": "Odcinek 2", "runtime": 60},
                                                 {"episode_number": 3, "name": "Odcinek 3"}, {"episode_number": 4, "name": "Odcinek 4"}]})"});
}

// The numbers the files of `pairing` are given, 0 for one left out or without a number.
std::vector<int> numbers_of(const twa::EpisodesPairing& pairing) {
    std::vector<int> made;

    for (const twa::EpisodesPairing::Pair& one : pairing.pairs()) made.push_back(one.on && one.number ? *one.number : 0);

    return made;
}

// In the review `shown` on `scene`, the series Lalka chosen in the search of the first of its files
// (asked when its sources did not say it yet): the pairing of the pane, or none.
twa::EpisodesPairing* choose_lalka(Desk& desk, Scene& scene, Shown& shown) {
    const twa::ItemPane* pane = shown.seek(desk, scene, "Lalka - odc.avi");
    const twa::WorkSeeking* seeking = pane->seeking();

    if (seeking == nullptr) return nullptr;

    if (seeking->order().empty()) {
        scene.press(Key{tal::Code::enter});
        UNTIL(desk.loop, !seeking->searching());
        scene.wait(0ms);
    }

    for (std::size_t at = 0; at < seeking->order().size(); ++at)
        if (seeking->found().candidates[seeking->order()[at]].id == "500") pane->results().results().current = at;

    pane->results().results().focus();
    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    return pane->pairing();
}

// Whether `line` is among the lines of the pane of the window of `shown`.
bool detailed(const Shown& shown, const std::string& line) {
    const std::vector<std::string>& detail = shown.window->detail();

    return std::any_of(detail.begin(), detail.end(), [&line](const std::string& one) { return one.find(line) != std::string::npos; });
}

}

// Files of a review whose names do not say their episodes ("Lalka - odc", "Lalka - odc(1)") are of
// a series with nowhere to go, to be decided, their chips saying how many such files there are. The
// series chosen in the search of one pairs them in its pane with its episodes, in the order of
// their names, the focus there and the keys saying how; each file is given its episode at once,
// the files of the pane showing where they go. ← and → change an episode: one standing twice is
// given to neither, which wait for their numbers; digits type a number, Alt+N numbers the files
// from the cursor on, Space leaves a file out, taken back as it was found.
TRIAL("Searching: a series chosen for files without their episodes pairs them in the pane") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    stock_lalka(desk, true);

    Shown shown{desk, scene};

    OUGHT(shown.intake != nullptr);
    OUGHT(shown.item("Lalka - odc(1).avi").found.name.episodic);
    SAME(shown.item("Lalka - odc(1).avi").found.name.title, std::string{"Lalka"});
    SAME(shown.intake->bound(shown.at("Lalka - odc(1).avi")), twa::Bound::deciding);
    SAME(shown.intake->unnumbered(shown.at("Lalka - odc(2).avi")),
         (std::vector<std::size_t>{shown.at("Lalka - odc.avi"), shown.at("Lalka - odc(1).avi"), shown.at("Lalka - odc(2).avi")}));
    OUGHT(shown.intake->unnumbered(shown.at("Alien (1979)")).empty());

    shown.window->point(shown.at("Lalka - odc.avi"));
    scene.wait(0ms);

    const std::vector<std::string> chips = shown.window->pane().head().chips();

    OUGHT(std::find(chips.begin(), chips.end(), twa::said::intake::unnumbered_chip(3, "3")) != chips.end());

    twa::EpisodesPairing* pairing = choose_lalka(desk, scene, shown);

    OUGHT(pairing != nullptr);

    if (pairing == nullptr) return;

    UNTIL(desk.loop, !pairing->asking());
    QUIETED(desk.loop);
    scene.wait(0ms);

    const twa::ItemPane& pane = shown.window->pane();
    tal::Table& files = pane.episodes().files();

    SAME(shown.document.focused(), static_cast<tal::Node*>(&files));
    OUGHT(shown.window->keys().starts_with(twa::said::intake::keys_file()));
    SAME(pane.episodes().named(), "── " + twa::said::episodes::heading("TMDB") + " ");
    SAME(pairing->season(), 1);
    SAME(numbers_of(*pairing), (std::vector<int>{1, 2, 3}));
    OUGHT(pane.episodes().summary().text->find("S01E01–S01E03") != std::string::npos);
    OUGHT(scene.where(twa::said::episodes::minutes("61")).has_value());
    SAME(shown.item("Lalka - odc.avi").known.target, std::string{"Lalka (1978)/Season 01/Lalka S01E01 - Odcinek 1.avi"});
    SAME(shown.item("Lalka - odc(2).avi").known.target, std::string{"Lalka (1978)/Season 01/Lalka S01E03 - Odcinek 3.avi"});
    OUGHT(detailed(shown, "→ Lalka (1978)/Season 01/Lalka S01E02 - Odcinek 2.avi"));

    files.current = 1;
    scene.press(Key{tal::Code::right});
    scene.wait(0ms);

    SAME(numbers_of(*pairing), (std::vector<int>{1, 3, 3}));
    OUGHT(pairing->doubled(1) && pairing->doubled(2));
    OUGHT(!shown.item("Lalka - odc(1).avi").known.name.numbered());
    OUGHT(detailed(shown, twa::said::episodes::waiting()));

    scene.press(Key{tal::Code::left});
    files.current = 0;
    scene.press(Key{U'2'});
    scene.press(*Key::from_string("Alt+N"));
    scene.wait(0ms);

    SAME(numbers_of(*pairing), (std::vector<int>{2, 3, 4}));

    files.current = 2;
    scene.press(Key{U' '});
    scene.wait(0ms);

    SAME(numbers_of(*pairing), (std::vector<int>{2, 3, 0}));
    OUGHT(!shown.item("Lalka - odc(2).avi").known.name.numbered());
    OUGHT(!shown.item("Lalka - odc(2).avi").chosen);

    scene.press(Key{U' '});
    files.current = 0;
    scene.press(Key{U'1'});
    scene.press(*Key::from_string("Alt+N"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(numbers_of(*pairing), (std::vector<int>{1, 2, 3}));
    SAME(shown.item("Lalka - odc.avi").known.target, std::string{"Lalka (1978)/Season 01/Lalka S01E01 - Odcinek 1.avi"});
    SAME(shown.item("Lalka - odc(1).avi").known.target, std::string{"Lalka (1978)/Season 01/Lalka S01E02 - Odcinek 2.avi"});
    SAME(shown.item("Lalka - odc(2).avi").known.target, std::string{"Lalka (1978)/Season 01/Lalka S01E03 - Odcinek 3.avi"});
    SAME(shown.item("Lalka - odc(2).avi").known.standing, Standing::moving);
    OUGHT(!shown.intake->twin(shown.at("Lalka - odc(2).avi")));
    OUGHT(shown.intake->unnumbered(shown.at("Lalka - odc.avi")).empty());
    OUGHT(!shown.item("Lalka - odc(1).avi").undecided);
    SAME(shown.intake->bound(shown.at("Lalka - odc(1).avi")), twa::Bound::coming);

    scene.press(Key{tal::Code::escape});
    scene.wait(0ms);

    SAME(shown.document.focused(), static_cast<tal::Node*>(&shown.window->list()));
}

// A series whose source gives no episodes: while the episodes are asked the pane says so; then the
// files are numbered by hand, in a season of their own, the episodes named by their codes alone:
// the season and the number stand as fields, the caret in the number of the current file while it
// has none or one is typed there; digits give a file its number, Alt+N numbers the rest after it,
// Alt+→ turns the season.
TRIAL("Searching: episodes the source does not give, numbered by hand") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    stock_lalka(desk, false);

    Shown shown{desk, scene};

    OUGHT(shown.intake != nullptr);

    const twa::ItemPane* pane = shown.seek(desk, scene, "Lalka - odc.avi");

    if (pane->seeking() != nullptr && pane->seeking()->order().empty()) {
        scene.press(Key{tal::Code::enter});
        UNTIL(desk.loop, !pane->seeking()->searching());
        scene.wait(0ms);
    }

    pane->results().results().focus();
    desk.web->hold();
    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    twa::EpisodesPairing* pairing = pane->pairing();

    OUGHT(pairing != nullptr && pairing->asking());
    const std::optional<tal::Spot> asking = scene.where(twa::said::episodes::asking());

    OUGHT(asking.has_value() && spinner_first(scene.at(tal::Spot{asking->x - 2, asking->y}).cluster));

    desk.web->release();

    if (pairing == nullptr) return;

    UNTIL(desk.loop, !pairing->asking());
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(!pairing->listed());
    SAME(pane->episodes().named(), "── " + twa::said::episodes::heading(twa::said::episodes::by_hand()) + " ");
    SAME(numbers_of(*pairing), (std::vector<int>{0, 0, 0}));
    OUGHT(pane->episodes().season().text->find(twa::said::episodes::unlisted()) != std::string::npos);

    tal::Table& files = pane->episodes().files();

    files.current = 0;
    scene.wait(0ms);

    const std::optional<tal::Caret> empty = scene.caret();

    SAME(shown.document.focused(), static_cast<tal::Node*>(&files));
    SAME(files.model().entry(0, 2), (tal::Entry{" 1", "field", {}, tal::Elide::end, false}));
    SAME(files.model().entry(0, 3), (tal::Entry{" ", "field", {}, tal::Elide::end, false}));
    OUGHT(empty.has_value());

    scene.press(Key{U'1'});
    scene.wait(0ms);

    const std::optional<tal::Caret> typing = scene.caret();

    SAME(numbers_of(*pairing), (std::vector<int>{1, 0, 0}));
    SAME(files.model().entry(0, 3).text, std::string{" 1"});
    OUGHT(empty && typing && typing->at.y == empty->at.y && typing->at.x == empty->at.x + 1);
    SAME(shown.item("Lalka - odc.avi").known.target, std::string{"Lalka (1978)/Season 01/Lalka S01E01.avi"});
    OUGHT(!shown.item("Lalka - odc(1).avi").known.name.numbered());

    scene.press(*Key::from_string("Alt+N"));
    scene.press(Key{tal::Code::right, tal::Mods{.alt = true}});
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(numbers_of(*pairing), (std::vector<int>{1, 2, 3}));
    OUGHT(!scene.caret().has_value());
    SAME(pairing->season(), 2);
    SAME(*pane->episodes().summary().text, twa::said::episodes::numbered("3", "3") + " · " + twa::said::episodes::once());
    SAME(shown.item("Lalka - odc(2).avi").known.target, std::string{"Lalka (1978)/Season 02/Lalka S02E03.avi"});
}
