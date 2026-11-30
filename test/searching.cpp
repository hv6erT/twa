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
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "library.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "searching.hpp"
#include "shelving.hpp"
#include "sources.hpp"
#include "tidying.hpp"

// The window that searches the sources for an item of a library: what they said already shown at
// once, the results in order of what speaks for them, their details beside them, the choice that
// names the item, the next item after it, the kinds sought, and the sources asked only once the
// typing rests.

namespace {

using namespace std::chrono_literals;
using tal::Key;
using tal::Path;
using tal::testing::Scene;
using twa::SearchForm;
using twa::Standing;
using twa::TidyCard;
using twa::trial::Desk;

// The library of films /Filmy of the disk of `desk`, for Jellyfin, TMDB on with a key: "Heat"
// without a year (two films of the name at the source), "Obsesja" the source knows nothing of, a
// film in place.
void shelved(Desk& desk) {
    desk.folder("/Filmy/Alien (1979)");
    desk.file("/Filmy/Alien (1979)/Alien (1979).mkv", "a");
    desk.file("/Filmy/Heat [1080p].mkv", "h");
    desk.file("/Filmy/Obsesja.mkv", "o");
    tal::wait(desk.loop, twa::founded(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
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
void waited(Desk& desk, Scene& scene, std::chrono::milliseconds much) {
    tal::wait(desk.loop, [](std::chrono::milliseconds wait) -> tal::Task<void> { co_await tal::after(wait); }(much));
    QUIETED(desk.loop);
    scene.wait(0ms);
}

// A screen over the disk of `desk`, home at `home`, its tidying open beside it, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene, Path home = Path{"/Filmy"}) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, std::move(home), std::nullopt, twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begun();
        QUIETED(desk.loop);
        screen->workspace().lay("cols2");
        QUIETED(desk.loop);
        scene.wait(0ms);
        QUIETED(desk.loop);
        scene.press(*Key::from_string("Alt+U"));
        QUIETED(desk.loop);
        scene.wait(0ms);
        card = dynamic_cast<TidyCard*>(screen->workspace().active()->card());
    }

    // The item of the card named `name`.
    [[nodiscard]] const TidyCard::Item& item(const std::string& name) const {
        return *std::find_if(card->items().begin(), card->items().end(), [&name](const TidyCard::Item& one) { return one.name == name; });
    }

    // Enter on the item named `name`: the window it opens on top, or none.
    SearchForm* opened(Desk& desk, Scene& scene, const std::string& name) {
        auto& view = dynamic_cast<twa::TidyView&>(*screen->workspace().active()->view());
        std::size_t row = 0;

        while (row < view.lines().size() && !(view.lines()[row] && card->items()[*view.lines()[row]].name == name)) ++row;

        view.table().current = row;
        scene.press(Key{tal::Code::enter});
        QUIETED(desk.loop);
        scene.wait(0ms);

        return dynamic_cast<SearchForm*>(layers->top());
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
    TidyCard* card = nullptr;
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

// Enter on an item to be decided opens the window with what the sources said of it, unasked: the
// results in order, the dots of their fit; the cursor resting on one asks its details, shown beside
// it with what speaks for it and the name it gives. Enter chooses it: the window closes, the item
// is named by it and chosen, not marked as named by hand; named by hand, then picked by its digit,
// the mark goes again.
TRIAL("Searching: what the sources said shown at once, a result chosen") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    shelved(desk);

    Shown shown{desk, scene};

    OUGHT(shown.card != nullptr);
    SAME(shown.item("Heat [1080p].mkv").known.standing, Standing::deciding);

    const std::ptrdiff_t before = asked(desk, "query=Heat");
    SearchForm* form = shown.opened(desk, scene, "Heat [1080p].mkv");

    OUGHT(form != nullptr);
    SAME(asked(desk, "query=Heat"), before);
    SAME(form->searches(), std::size_t{0});
    SAME(form->order().size(), std::size_t{2});
    SAME(*form->title().text, std::string{"Heat"});
    SAME(*form->year().text, std::string{});
    OUGHT(scene.where(twa::said::search::title("Heat [1080p].mkv")).has_value());
    OUGHT(scene.where("Heat").has_value());
    OUGHT(!form->sources().text->empty());
    SAME(shown.document.focused(), static_cast<tal::Node*>(&form->results()));

    const std::size_t first = form->order().front();

    SAME(form->found().candidates[first].id, std::string{"949"});
    OUGHT(form->target().text->find("Heat (1995)/Heat (1995).mkv") != std::string::npos);
    OUGHT(form->about().text->empty());

    waited(desk, scene, 400ms);

    OUGHT(form->about().text->find("Michael Mann") != std::string::npos);
    OUGHT(form->about().text->find("A thief and a detective.") != std::string::npos);
    OUGHT(scene.where(twa::said::search::directed("Michael Mann")).has_value());

    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(shown.item("Heat [1080p].mkv").known.standing, Standing::moving);
    SAME(shown.item("Heat [1080p].mkv").known.target, std::string{"Heat (1995)/Heat (1995).mkv"});
    OUGHT(shown.item("Heat [1080p].mkv").chosen);
    OUGHT(!shown.item("Heat [1080p].mkv").manual);

    shown.card->name("Heat [1080p].mkv", "Heat (1986)");

    OUGHT(shown.item("Heat [1080p].mkv").manual);

    const auto heat = std::find_if(shown.card->items().begin(), shown.card->items().end(), [](const TidyCard::Item& one) { return one.name == "Heat [1080p].mkv"; });

    shown.card->pick(static_cast<std::size_t>(heat - shown.card->items().begin()), 0);

    OUGHT(!shown.item("Heat [1080p].mkv").manual);
}

// An item the sources know nothing of: the window asks them at once and says it found nothing,
// with the ways on. The sources are asked only once the typing rests, once for what was typed by
// then; Enter in the field asks at once. Ctrl+F turns to series, then to both, each asked anew.
// "Leave unrecognized" closes the window and leaves the item as it was.
TRIAL("Searching: asked once the typing rests, the kinds, nothing found") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    shelved(desk);

    Shown shown{desk, scene};
    const Standing was = shown.item("Obsesja.mkv").known.standing;
    SearchForm* form = shown.opened(desk, scene, "Obsesja.mkv");

    OUGHT(form != nullptr);
    OUGHT(form->order().empty());
    SAME(form->searches(), std::size_t{1});
    OUGHT(scene.where(twa::said::search::none()).has_value());
    SAME(shown.document.focused(), static_cast<tal::Node*>(&form->title()));

    form->title().text = std::string{"Obse"};
    form->title().text = std::string{"Obsession"};
    QUIETED(desk.loop);

    SAME(asked(desk, "query=Obse&"), std::ptrdiff_t{0});
    SAME(asked(desk, "query=Obsession"), std::ptrdiff_t{0});

    waited(desk, scene, 500ms);

    SAME(asked(desk, "query=Obse&"), std::ptrdiff_t{0});
    SAME(asked(desk, "search/movie?include_adult=false&query=Obsession"), std::ptrdiff_t{1});
    SAME(form->order().size(), std::size_t{1});
    OUGHT(!scene.where(twa::said::search::none()).has_value());
    OUGHT(scene.where(twa::said::search::form_film()).has_value());

    form->year().text = std::string{"1976"};
    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(form->searches(), std::size_t{3});
    OUGHT(form->target().text->find("Obsession (1976)") != std::string::npos);

    scene.press(*Key::from_string("Ctrl+F"));
    UNTIL(desk.loop, !form->searching());
    scene.wait(0ms);

    SAME(form->seeking(), twa::Seeking::series);
    SAME(asked(desk, "search/tv?include_adult=false&query=Obsession"), std::ptrdiff_t{1});
    SAME(form->found().candidates.size(), std::size_t{1});
    SAME(form->found().candidates.front().form, twa::Form::series);

    scene.press(*Key::from_string("Ctrl+F"));
    UNTIL(desk.loop, !form->searching());
    scene.wait(0ms);

    SAME(form->seeking(), twa::Seeking::all);
    SAME(form->found().candidates.size(), std::size_t{2});
    SAME(form->found().judged.certainties.size(), std::size_t{2});

    form->title().text = std::string{"Obsesja"};
    scene.press(Key{tal::Code::enter});
    UNTIL(desk.loop, !form->searching());
    scene.wait(0ms);

    OUGHT(form->order().empty());
    OUGHT(scene.where(twa::said::search::again()).has_value());

    scene.click(*scene.where(twa::said::search::leave()));
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(shown.item("Obsesja.mkv").known.standing, was);
    OUGHT(was == Standing::unknown || was == Standing::deciding);
}

// "Choose and next" (Ctrl+Enter) names the item and opens the window for the next item still to
// be decided or unrecognized, once this one closed; chosen there too, none is left to open.
TRIAL("Searching: chosen, then the next item") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    shelved(desk);

    Shown shown{desk, scene};
    SearchForm* form = shown.opened(desk, scene, "Heat [1080p].mkv");

    OUGHT(form != nullptr);

    scene.press(*Key::from_string("Ctrl+Enter"));
    waited(desk, scene, 20ms);

    SAME(shown.item("Heat [1080p].mkv").known.standing, Standing::moving);

    auto* next = dynamic_cast<SearchForm*>(shown.layers->top());

    OUGHT(next != nullptr);
    SAME(next->name(), std::string{"Obsesja.mkv"});
    SAME(shown.card->next_open("Obsesja.mkv"), std::optional<std::string>{});
    SAME(shown.card->next_open("Alien (1979)"), std::optional<std::string>{"Obsesja.mkv"});

    next->title().text = std::string{"Obsession"};
    scene.press(Key{tal::Code::enter});
    UNTIL(desk.loop, !next->searching());
    scene.wait(0ms);
    scene.press(Key{tal::Code::tab});
    scene.press(*Key::from_string("Ctrl+Enter"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(shown.item("Obsesja.mkv").known.target, std::string{"Obsession (1976)/Obsession (1976).mkv"});
}

// A series opens (→) on its seasons, asked of the source as it first opens, the season the file
// names opened with it and the cursor on its episode, marked as the one of the name; ← closes a
// season, and on an episode goes to its season. The episode chosen names the item by it.
TRIAL("Searching: a series, its seasons and the episode of the file name") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {
        {"/search/tv?include_adult=false&query=Breaking", 200, R"({"results": [{"id": 1396, "name": "Breaking Bad", "first_air_date": "2008-01-20"}]})"},
        {"/tv/1396?append_to_response=alternative_titles", 200, R"({"episode_run_time": [47]})"},
        {"/tv/1396/season/1?", 200, R"({"episodes": [{"episode_number": 1, "name": "Pilot"}]})"},
        {"/tv/1396/season/2?", 200, R"({"episodes": [{"episode_number": 4, "name": "Down"}, {"episode_number": 5, "name": "Breakage"}]})"},
        {"/tv/1396?", 200, R"({"seasons": [{"season_number": 1}, {"season_number": 2}]})"}};

    auto inquiry = std::make_shared<twa::Inquiry>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, std::vector<std::shared_ptr<twa::Source>>{std::make_shared<twa::TmdbSource>()});
    twa::Recognized known;

    known.standing = Standing::unknown;
    known.now = "Breaking.Bad.S02E05.mkv";
    known.name = twa::named(Path{"Breaking.Bad.S02E05.mkv"}, 2026);

    SAME(known.name.season, std::optional<int>{2});

    tal::Document document{scene.time()};
    tal::Layers& layers = document.children().add<tal::Layers>();
    auto form = std::make_shared<SearchForm>("Breaking.Bad.S02E05.mkv", known, twa::Server::jellyfin, inquiry);
    std::optional<twa::Recognized> named;
    const tal::Hook heard = form->on<twa::Identified>([&named](twa::Identified& what) { named = what.known; });

    (void)layers.open(form);
    scene.show(document);
    form->focused();
    UNTIL(desk.loop, !form->searching());
    scene.wait(0ms);

    SAME(form->seeking(), twa::Seeking::series);
    SAME(form->lines().size(), std::size_t{1});
    OUGHT(scene.where("▸ Breaking Bad").has_value());

    form->results().focus();
    scene.press(tal::Key{tal::Code::right});
    UNTIL(desk.loop, form->lines().size() == std::size_t{5});
    scene.wait(0ms);

    OUGHT(scene.where("▾ Breaking Bad").has_value());
    OUGHT(scene.where("▸ " + twa::said::search::season("1")).has_value());
    OUGHT(scene.where("▾ " + twa::said::search::season("2")).has_value());
    OUGHT(scene.where("5  Breakage  " + twa::said::search::from_name()).has_value());
    OUGHT(!scene.where("4  Down  " + twa::said::search::from_name()).has_value());
    SAME(form->lines()[*form->results().current].episode, std::optional<std::size_t>{2});
    OUGHT(form->target().text->find("Breaking Bad (2008)/Season 02/") != std::string::npos);

    form->results().current = 3;
    scene.wait(0ms);

    OUGHT(form->target().text->find("S02E04") != std::string::npos);

    scene.press(tal::Key{tal::Code::left});
    scene.wait(0ms);

    SAME(*form->results().current, std::size_t{2});

    scene.press(tal::Key{tal::Code::left});
    scene.wait(0ms);

    SAME(form->lines().size(), std::size_t{3});

    scene.press(tal::Key{tal::Code::right});
    scene.wait(0ms);
    form->results().current = 0;
    scene.press(tal::Key{tal::Code::left});
    scene.wait(0ms);

    SAME(form->lines().size(), std::size_t{1});

    scene.press(tal::Key{tal::Code::right});
    scene.wait(0ms);

    SAME(form->lines().size(), std::size_t{5});

    form->results().current = 3;
    scene.press(tal::Key{tal::Code::enter});
    scene.wait(0ms);

    OUGHT(named.has_value());
    SAME(named->name.episode, std::optional<int>{4});
    SAME(named->name.episode_title, std::string{"Down"});
    OUGHT(named->target.find("S02E04") != std::string::npos);
    OUGHT(layers.top() == nullptr || layers.top() != form.get());
}

// In a library of music Enter on an album to be decided opens the window that searches for an
// album, by the artist and the album of its tags, asked of MusicBrainz at once; the release chosen
// names the album "Artist - Album (Year)", not marked as named by hand.
TRIAL("Searching: an album of a library of music") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    desk.folder("/Muzyka/Pół");
    desk.file("/Muzyka/Pół/a.mp3", twa::trial::mp3({{"TPE2", "Band"}, {"TALB", "Jeden"}, {"TIT2", "a"}, {"TRCK", "1"}}));
    desk.file("/Muzyka/Pół/b.mp3", twa::trial::mp3({{"TPE2", "Band"}, {"TALB", "Dwa"}, {"TIT2", "b"}, {"TRCK", "2"}}));
    tal::wait(desk.loop, twa::founded(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Muzyka"}, twa::Library{twa::Holding::music}));
    desk.web->script = {
        {"/ws/2/release/?", 200, R"({"releases": [{"id": "r-9"}]})"},
        {"/ws/2/release/r-9?", 200,
         R"({"id": "r-9", "title": "Jeden", "date": "2003", "artist-credit": [{"name": "Band"}], "release-group": {"id": "g-9", "first-release-date": "2003"},
             "media": [{"position": 1, "format": "CD", "tracks": [{"position": 1, "title": "a", "recording": {"id": "x-1"}}, {"position": 2, "title": "b", "recording": {"id": "x-2"}}]}]})"}};

    Shown shown{desk, scene, Path{"/Muzyka"}};

    OUGHT(shown.card != nullptr);

    if (shown.card == nullptr) return;

    SAME(shown.item("Pół").known.standing, Standing::deciding);

    auto& view = dynamic_cast<twa::TidyView&>(*shown.screen->workspace().active()->view());
    std::size_t row = 0;

    while (row < view.lines().size() && !(view.lines()[row] && shown.card->items()[*view.lines()[row]].name == "Pół")) ++row;

    view.table().current = row;
    scene.press(tal::Key{tal::Code::enter});
    scene.wait(0ms);

    auto* form = dynamic_cast<twa::AlbumSearchForm*>(shown.layers->top());

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    UNTIL(desk.loop, !form->searching());
    scene.wait(0ms);

    SAME(*form->artist().text, std::string{"Band"});
    SAME(form->found().size(), std::size_t{1});
    SAME(shown.document.focused(), static_cast<tal::Node*>(&form->results()));

    scene.press(tal::Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(shown.item("Pół").known.standing, Standing::moving);
    OUGHT(shown.item("Pół").known.inside.front().second.starts_with("Band/Jeden (2003)/"));
    OUGHT(!shown.item("Pół").manual);
}

// A search under way is not asked again while it goes: what is typed meanwhile is asked once it
// ended, once. The details of a result that come once the results changed are not kept, and those
// of the result under the cursor are asked then.
TRIAL("Searching: what is typed while the sources are asked, asked after") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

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

    tal::Document document{scene.time()};
    tal::Layers& layers = document.children().add<tal::Layers>();
    auto form = std::make_shared<SearchForm>("Gorączka.mkv", known, twa::Server::jellyfin, inquiry);

    (void)layers.open(form);
    scene.show(document);
    form->focused();
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(form->searching());
    SAME(asked(desk, "query=Gor"), std::ptrdiff_t{1});

    form->title().text = std::string{"Heat"};
    scene.press(tal::Key{tal::Code::enter});
    QUIETED(desk.loop);

    SAME(asked(desk, "query=Heat"), std::ptrdiff_t{0});

    desk.web->release();
    UNTIL(desk.loop, !form->searching());
    scene.wait(0ms);

    SAME(asked(desk, "query=Heat"), std::ptrdiff_t{1});
    SAME(form->searches(), std::size_t{1});
    SAME(form->order().size(), std::size_t{1});

    desk.web->hold();
    waited(desk, scene, 400ms);

    SAME(asked(desk, "/movie/949?append_to_response=credits"), std::ptrdiff_t{1});

    desk.web->pass();
    form->title().text = std::string{"Obsession"};
    form->title().focus();
    scene.press(tal::Key{tal::Code::enter});
    UNTIL(desk.loop, !form->searching());
    desk.web->release();
    waited(desk, scene, 400ms);

    SAME(form->found().candidates.front().id, std::string{"4780"});
    OUGHT(form->about().text->find("Michael Mann") == std::string::npos);
}
