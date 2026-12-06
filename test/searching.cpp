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
#include "episodesform.hpp"
#include "library.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "searching.hpp"
#include "shelving.hpp"
#include "sources.hpp"
#include "intake.hpp"
#include "intakeform.hpp"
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
using twa::trial::Desk;
using twa::trial::button_said;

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
        screen->begun();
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

    // Ctrl+F on the item named `name`: the window it opens on top, or none.
    template <typename F = SearchForm>
    F* opened(Desk& desk, Scene& scene, const std::string& name) {
        window->point(at(name));
        scene.press(*Key::from_string("Ctrl+F"));
        QUIETED(desk.loop);
        scene.wait(0ms);

        return dynamic_cast<F*>(layers->top());
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
    twa::IntakeForm* window = nullptr;
    std::shared_ptr<twa::Intake> intake;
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

    OUGHT(shown.intake != nullptr);
    SAME(shown.item("Heat [1080p].mkv").found.standing, Standing::deciding);
    OUGHT(shown.item("Heat [1080p].mkv").undecided);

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

    OUGHT(form->facts().text->find("Michael Mann") != std::string::npos);
    OUGHT(form->about().text->find("A thief and a detective.") != std::string::npos);
    OUGHT(scene.where(twa::said::search::directed("Michael Mann")).has_value());

    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.window);
    SAME(shown.item("Heat [1080p].mkv").known.standing, Standing::moving);
    SAME(shown.item("Heat [1080p].mkv").known.target, std::string{"Heat (1995)/Heat (1995).mkv"});
    OUGHT(shown.item("Heat [1080p].mkv").chosen);
    OUGHT(!shown.item("Heat [1080p].mkv").manual);

    OUGHT(shown.intake->name(shown.at("Heat [1080p].mkv"), "Heat (1986)"));

    OUGHT(shown.item("Heat [1080p].mkv").manual);

    shown.intake->pick(shown.at("Heat [1080p].mkv"), 0);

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
    UNTIL(desk.loop, !form->searching());
    scene.wait(0ms);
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

    OUGHT(shown.layers->top() == shown.window);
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
    SAME(shown.intake->next_open(shown.at("Obsesja.mkv")), std::optional<std::size_t>{});
    SAME(shown.intake->next_open(shown.at("Alien (1979)")), std::optional<std::size_t>{shown.at("Obsesja.mkv")});

    next->title().text = std::string{"Obsession"};
    scene.press(Key{tal::Code::enter});
    UNTIL(desk.loop, !next->searching());
    scene.wait(0ms);
    scene.press(Key{tal::Code::tab});
    scene.press(*Key::from_string("Ctrl+Enter"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.window);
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

// A click on the mark of a series or of a season opens it or closes it, as → and ← do; a click
// elsewhere on the line only moves the cursor. While the source is asked for the episodes the
// series says so under it, and a series the source gives no episodes of says that.
TRIAL("Searching: a series opened and closed by a click on its mark, the episodes asked said") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {
        {"/search/tv?include_adult=false&query=Breaking", 200,
         R"({"results": [{"id": 1396, "name": "Breaking Bad", "first_air_date": "2008-01-20"}, {"id": 7, "name": "Breaking Point", "first_air_date": "2011-01-01"}]})"},
        {"/tv/1396?append_to_response=alternative_titles", 200, R"({"episode_run_time": [47]})"},
        {"/tv/7?append_to_response=alternative_titles", 200, R"({})"},
        {"/tv/1396/season/1?", 200, R"({"episodes": [{"episode_number": 1, "name": "Pilot"}]})"},
        {"/tv/1396?", 200, R"({"seasons": [{"season_number": 1}]})"},
        {"/tv/7?", 200, R"({"seasons": []})"}};

    auto inquiry = std::make_shared<twa::Inquiry>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, std::vector<std::shared_ptr<twa::Source>>{std::make_shared<twa::TmdbSource>()});
    twa::Recognized known;

    known.standing = Standing::unknown;
    known.now = "Breaking.mkv";
    known.name = twa::named(Path{"Breaking.mkv"}, 2026);

    tal::Document document{scene.time()};
    tal::Layers& layers = document.children().add<tal::Layers>();
    auto form = std::make_shared<SearchForm>("Breaking.mkv", known, twa::Server::jellyfin, inquiry);

    (void)layers.open(form);
    scene.show(document);
    form->focused();
    form->seek(twa::Seeking::series);
    UNTIL(desk.loop, !form->searching());
    scene.wait(0ms);

    const std::optional<tal::Spot> bad = scene.where("▸ Breaking Bad");

    OUGHT(bad.has_value());

    if (!bad) return;

    scene.click(tal::Spot{bad->x + 4, bad->y});
    scene.wait(0ms);

    OUGHT(scene.where("▸ Breaking Bad").has_value());
    SAME(form->lines()[*form->results().current].candidate, form->lines()[0].candidate);

    scene.wait(1s);
    scene.click(*bad);
    scene.wait(0ms);

    OUGHT(scene.where("▾ Breaking Bad").has_value());
    OUGHT(scene.where(twa::said::search::episodes_asking()).has_value());

    UNTIL(desk.loop, form->lines().size() >= std::size_t{3} && !form->lines()[1].note);
    scene.wait(0ms);

    OUGHT(!scene.where(twa::said::search::episodes_asking()).has_value());

    const std::optional<tal::Spot> season = scene.where("▸ " + twa::said::search::season("1"));

    OUGHT(season.has_value());

    if (season) {
        scene.wait(1s);
        scene.click(*season);
        scene.wait(0ms);

        OUGHT(scene.where("1  Pilot").has_value());

        scene.wait(1s);
        scene.click(*season);
        scene.wait(0ms);

        OUGHT(!scene.where("1  Pilot").has_value());
    }

    scene.wait(1s);
    scene.click(*bad);
    scene.wait(0ms);

    OUGHT(scene.where("▸ Breaking Bad").has_value());

    const std::optional<tal::Spot> point = scene.where("▸ Breaking Point");

    OUGHT(point.has_value());

    if (!point) return;

    scene.wait(1s);
    scene.click(*point);
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::search::episodes_none()).has_value());

    form->results().current = form->lines().size() - 1;
    scene.press(tal::Key{tal::Code::right});
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::search::episodes_none()).has_value());
}

// In a library of music an album whose tracks disagree is to be decided, the release the sources
// find close for it chosen and checked already. Enter on it opens the window that searches for an
// album, by the artist and the album of its tags, asked of MusicBrainz at once; the release chosen
// names the album "Artist - Album (Year)" and its tracks, not marked as named by hand.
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

    OUGHT(shown.intake != nullptr);

    if (shown.intake == nullptr) return;

    OUGHT(shown.item("Pół").undecided);
    SAME(shown.item("Pół").known.standing, Standing::moving);
    OUGHT(shown.item("Pół").chosen);

    auto* form = shown.opened<twa::AlbumSearchForm>(desk, scene, "Pół");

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

    OUGHT(shown.layers->top() == shown.window);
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

// A recording of a service: the window shows its title without the tail and the date, and says
// so; the chip of films lit, the year empty with its hint; the line of the sources with how many
// results each gave; the results with the original title apart and their sources by letter, the
// columns of films; the details of the one under the cursor (its director, its genres faint,
// three lines of what it is about and that the rest is in the card, what speaks for it a line
// each, the name it gives); "Choose" the default at the foot. The keys of the window stand at the
// foot of the screen while it is open, the commands again once it closed.
TRIAL("Searching: the window as its design, its keys at the foot of the screen") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};
    const std::string recording = "Obsesja - filmy fabularne, Oglądaj na TVP VOD_2026-11-26_18-56-24.mp4";

    desk.folder("/Filmy");
    desk.file("/Filmy/" + recording, "o");
    shelved(desk);
    desk.web->script.insert(desk.web->script.begin(),
                            {{"/search/movie?include_adult=false&query=Obsesja", 200,
                              R"({"results": [{"id": 4780, "title": "Obsesja", "original_title": "Obsession", "release_date": "1976-08-01"}]})"},
                             {"/movie/4780?append_to_response=credits", 200,
                              R"({"id": 4780, "title": "Obsesja", "overview": "Biznesmen traci żonę i córkę w nieudanym okupie, a po latach spotyka we Florencji kobietę łudząco podobną do zmarłej żony; zaczyna się gra, w której nikt nie jest tym, za kogo się podaje, i która kończy się dopiero na lotnisku.", "genres": [{"name": "Thriller"}, {"name": "Dramat"}], "credits": {"crew": [{"job": "Director", "name": "Brian De Palma"}]}})"},
                             {"/movie/4780?", 200, R"({"runtime": 98})"}});

    Shown shown{desk, scene};
    SearchForm* form = shown.opened(desk, scene, recording);

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    UNTIL(desk.loop, !form->searching());
    waited(desk, scene, 400ms);

    SAME(*form->title().text, std::string{"Obsesja"});
    OUGHT(form->clues().text->find(twa::said::search::without_both("filmy fabularne, Oglądaj na TVP VOD")) != std::string::npos);
    SAME(*form->year().hint, std::string{"—"});
    OUGHT(form->chips()[0]->has_class("lit"));
    OUGHT(!form->chips()[1]->has_class("lit"));
    OUGHT(form->sources().text->starts_with(twa::said::search::answered(twa::said::sources::tmdb(), "1")));
    SAME(form->sources().marks->front().part, std::string{"ok"});
    SAME(form->heard().front(), SearchForm::Heard::answered);
    SAME(form->results().columns->size(), std::size_t{6});
    SAME(form->results().columns->back().title, twa::said::search::column_source());

    const tal::Entry title = form->results().model().entry(0, 1);

    SAME(title.text, std::string{"  Obsesja Obsession"});
    SAME(title.marks.size(), std::size_t{1});
    SAME(title.marks.front().part, std::string{"original"});
    SAME(form->results().model().entry(0, 5).text, std::string{"T"});
    SAME(*form->heading().text, std::string{"Obsesja (1976)"});
    OUGHT(form->facts().text->find("Brian De Palma") != std::string::npos);
    OUGHT(std::any_of(form->facts().marks->begin(), form->facts().marks->end(), [](const tal::Mark& one) { return one.part == "faint"; }));
    SAME(*form->about().most_lines, 3);
    SAME(*form->more().text, twa::said::search::more());
    OUGHT(form->evidence().text->starts_with(twa::said::search::evidence() + "\n"));
    OUGHT(std::any_of(form->evidence().marks->begin(), form->evidence().marks->end(), [](const tal::Mark& one) { return one.part == "ok"; }));
    OUGHT(form->target().text->starts_with(twa::said::search::target() + " Obsesja (1976)/Obsesja (1976).mp4"));
    SAME(form->target().marks->front().part, std::string{"faint"});
    OUGHT(scene.where("Obsesja (1976)/Obsesja (1976).mp4").has_value());
    OUGHT(form->year().area().size.wide >= 8);

    const tal::Button* pick = button_said(*form, twa::said::search::pick());

    OUGHT(pick != nullptr && *pick->primary);
    OUGHT(button_said(*form, twa::said::search::manual()) != nullptr && !*button_said(*form, twa::said::search::manual())->primary);
    SAME(form->keys(), twa::said::search::keys());
    OUGHT(scene.row(43).starts_with(twa::said::search::keys().substr(0, 20)));
    OUGHT(!scene.where(twa::said::commands::palette()).has_value());

    scene.click(*form->chips()[1]);
    UNTIL(desk.loop, !form->searching());
    scene.wait(0ms);

    SAME(form->seeking(), twa::Seeking::series);
    OUGHT(form->chips()[1]->has_class("lit"));

    scene.press(Key{tal::Code::escape});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.window);
    OUGHT(scene.where(twa::said::commands::palette()).has_value());
}

// Found nothing: the middle of the window says so with no results, the foot holds "Search again",
// "Type it…" (the default) and "Leave unrecognized", and the keys say how to search again. Alt+R
// asks for the title over the window, from what is typed in it; "Back to the search" goes back to
// it, and the title set there names the item by hand and closes both.
TRIAL("Searching: nothing found, the title typed by hand over the window") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    shelved(desk);

    Shown shown{desk, scene};
    SearchForm* form = shown.opened(desk, scene, "Obsesja.mkv");

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    OUGHT(form->empty());
    OUGHT(scene.where(twa::said::search::none()).has_value());
    OUGHT(scene.where(twa::said::search::none())->x > form->area().at.x + 20);
    OUGHT(!scene.where(twa::said::search::column_title()).has_value());
    OUGHT(button_said(*form, twa::said::search::again()) != nullptr);
    OUGHT(button_said(*form, twa::said::search::leave()) != nullptr);
    OUGHT(*button_said(*form, twa::said::search::manual())->primary);
    OUGHT(button_said(*form, twa::said::search::pick()) == nullptr);
    SAME(form->keys(), twa::said::search::keys_none());

    scene.press(*Key::from_string("Alt+R"));
    QUIETED(desk.loop);
    scene.wait(0ms);

    auto* titling = dynamic_cast<twa::TitleForm*>(shown.layers->top());

    OUGHT(titling != nullptr);

    if (titling == nullptr) return;

    SAME(*titling->field().text, std::string{"Obsesja"});
    OUGHT(scene.where(twa::said::tidy::back()).has_value());

    scene.click(*scene.where(twa::said::tidy::back()));
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == form);

    scene.press(*Key::from_string("Alt+R"));
    QUIETED(desk.loop);
    scene.wait(0ms);
    titling = dynamic_cast<twa::TitleForm*>(shown.layers->top());

    OUGHT(titling != nullptr);

    if (titling == nullptr) return;

    SAME(*titling->field().text, std::string{"Obsesja"});

    scene.press(Key{tal::Code::escape});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == form);

    form->year().text = std::string{"1976"};
    scene.press(*Key::from_string("Alt+R"));
    QUIETED(desk.loop);
    scene.wait(0ms);
    titling = dynamic_cast<twa::TitleForm*>(shown.layers->top());

    OUGHT(titling != nullptr);

    if (titling == nullptr) return;

    SAME(*titling->field().text, std::string{"Obsesja (1976)"});

    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(shown.layers->top() == shown.window);
    OUGHT(shown.item("Obsesja.mkv").manual);
    SAME(shown.item("Obsesja.mkv").known.target, std::string{"Obsesja (1976)/Obsesja (1976).mkv"});
}

// Series sought: the count of episodes in place of the runtime and no kind; an episode across its
// row with the mark of the name; a season the source does not give says its episodes are unknown,
// and is asked again the next time, the seasons that came kept; the name chosen is spelled as the
// source spells it, though the file has it in small letters; on the series, how → and ← go.
TRIAL("Searching: a series counted in episodes, a season the source did not give") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {
        {"/search/tv?include_adult=false&query=breaking", 200, R"({"results": [{"id": 1396, "name": "Breaking Bad", "first_air_date": "2008-01-20"}]})"},
        {"/tv/1396?append_to_response=alternative_titles", 200, R"({"episode_run_time": [47], "number_of_episodes": 62})"},
        {"/tv/1396/season/1?", 200, R"({"episodes": [{"episode_number": 1, "name": "Pilot"}, {"episode_number": 2, "name": "Cat's in the Bag..."}]})"},
        {"/tv/1396/season/2?", 500, "", {}, 1},
        {"/tv/1396/season/2?", 200, R"({"episodes": [{"episode_number": 1, "name": "Seven Thirty-Seven"}]})"},
        {"/tv/1396?", 200, R"({"seasons": [{"season_number": 1}, {"season_number": 2}]})"}};

    auto inquiry = std::make_shared<twa::Inquiry>(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, std::vector<std::shared_ptr<twa::Source>>{std::make_shared<twa::TmdbSource>()});
    twa::Recognized known;

    known.standing = Standing::unknown;
    known.now = "breaking.bad.S01E01.mkv";
    known.name = twa::named(Path{known.now}, 2026);

    tal::Document document{scene.time()};
    tal::Layers& layers = document.children().add<tal::Layers>();
    auto form = std::make_shared<SearchForm>(known.now, known, twa::Server::jellyfin, inquiry);

    (void)layers.open(form);
    scene.show(document);
    form->focused();
    UNTIL(desk.loop, !form->searching());
    scene.wait(0ms);

    SAME(form->results().columns->size(), std::size_t{5});
    SAME((*form->results().columns)[3].title, twa::said::search::column_episodes());
    SAME(form->results().model().entry(0, 3).text, std::string{"62"});
    SAME(*form->turning().text, twa::said::search::turning());
    SAME(form->keys(), twa::said::search::keys_series());

    form->results().focus();
    scene.press(Key{tal::Code::right});
    UNTIL(desk.loop, form->lines().size() == std::size_t{5});
    scene.wait(0ms);

    SAME(form->results().model().entry(4, 3).text, twa::said::search::episodes_unknown());

    const tal::Entry episode = form->results().model().entry(2, 1);

    OUGHT(episode.spans);
    OUGHT(episode.text.find("1  Pilot") != std::string::npos);
    SAME(episode.marks.size(), std::size_t{1});
    SAME(episode.marks.front().part, std::string{"named"});
    SAME(*form->results().current, std::size_t{2});
    OUGHT(form->target().text->find("Breaking Bad (2008)/Season 01/Breaking Bad S01E01") != std::string::npos);
    SAME(*form->turning().text, std::string{});
    SAME(asked(desk, "/tv/1396/season/1?"), std::ptrdiff_t{1});

    auto again = std::make_shared<SearchForm>(known.now, known, twa::Server::jellyfin, inquiry);

    form->close();
    (void)layers.open(again);
    scene.wait(0ms);
    again->focused();
    UNTIL(desk.loop, !again->searching());
    again->results().focus();
    scene.press(Key{tal::Code::right});
    UNTIL(desk.loop, again->lines().size() == std::size_t{5});
    scene.wait(0ms);

    SAME(asked(desk, "/tv/1396/season/1?"), std::ptrdiff_t{2});
    SAME(again->results().model().entry(4, 3).text, twa::said::search::episodes("1"));
}

// The sources are asked one after another: while one is asked the line says so, and the window
// shows how many results it gave once it answered.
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

    tal::Document document{scene.time()};
    tal::Layers& layers = document.children().add<tal::Layers>();
    auto form = std::make_shared<SearchForm>(known.now, known, twa::Server::jellyfin, inquiry);

    (void)layers.open(form);
    scene.show(document);
    QUIETED(desk.loop);
    scene.wait(0ms);

    SAME(form->heard().front(), SearchForm::Heard::asking);
    SAME(form->heard().back(), SearchForm::Heard::waiting);
    OUGHT(form->sources().text->starts_with(twa::said::search::asking(twa::said::sources::tmdb()) + "   "));
    SAME(form->sources().marks->front().part, std::string{"busy"});

    desk.web->release();
    UNTIL(desk.loop, !form->searching());
    scene.wait(0ms);

    SAME(form->heard().front(), SearchForm::Heard::answered);
    SAME(form->heard().back(), SearchForm::Heard::silent);
    SAME(*form->sources().text, twa::said::search::answered(twa::said::sources::tmdb(), "2") + "   " + twa::said::search::silent(twa::said::sources::wikidata()));
    SAME(form->sources().marks->back().part, std::string{"bad"});

    form->title().text = std::string{"Ronin"};
    form->year().text = std::string{"1998"};
    form->title().focus();
    scene.press(Key{tal::Code::enter});
    UNTIL(desk.loop, !form->searching());
    scene.wait(0ms);

    SAME(form->found().judged.verdict, twa::Verdict::certain);
    SAME(form->heard().back(), SearchForm::Heard::waiting);
    OUGHT(form->sources().text->ends_with(twa::said::search::unasked(twa::said::sources::wikidata())));
    SAME(form->sources().marks->back().upto, form->sources().text->size());

    form->seek(twa::Seeking::all);
    UNTIL(desk.loop, !form->searching());
    scene.wait(0ms);

    SAME(form->heard().front(), SearchForm::Heard::answered);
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

    tal::Document document{scene.time()};
    tal::Layers& layers = document.children().add<tal::Layers>();
    auto form = std::make_shared<SearchForm>(known.now, known, twa::Server::jellyfin, inquiry);

    (void)layers.open(form);
    scene.show(document);
    scene.wait(0ms);

    SAME(form->searches(), std::size_t{0});
    SAME(*form->sources().text, twa::said::search::answered(twa::said::sources::tmdb(), "1") + "   " + twa::said::search::answered(twa::said::sources::wikidata(), "1") + "   " +
                                    twa::said::search::answered(twa::said::sources::tvmaze(), "1"));

    std::vector<std::string> letters;

    for (std::size_t row = 0; row < form->results().model().rows(); ++row) letters.push_back(form->results().model().entry(row, 5).text);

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

// Files of a review whose names do not say their episodes ("Lalka - odc", "Lalka - odc(1)") are of
// a series with nowhere to go, to be decided. The search for one says how many such files there
// are; the series chosen there opens the window of their episodes, paired in the order of their
// names: ← and → change an episode (one standing twice holds "Assign" back), Ctrl moves the rest
// with it, Space leaves a file out. Assigned, each goes as its episode of the series.
TRIAL("Searching: a series chosen for files without their episodes gives them their episodes") {
    Desk desk;
    Scene scene{{.screen = {160, 44}}};

    desk.folder("/Filmy/Alien (1979)");
    desk.file("/Filmy/Alien (1979)/Alien (1979).mkv", "a");

    for (const char* one : {"Lalka - odc.avi", "Lalka - odc(1).avi", "Lalka - odc(2).avi"}) desk.file(std::string{"/Filmy/"} + one, one);

    tal::wait(desk.loop, twa::founded(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
    desk.secrets->held[std::string{twa::tmdb_secret}] = "0123456789abcdef0123456789abcdef";
    desk.web->script = {
        {"/search/tv?include_adult=false&query=Lalka", 200, R"({"results": [{"id": 500, "name": "Lalka", "first_air_date": "1978-01-15"}]})"},
        {"/search/movie?include_adult=false&query=Lalka", 200, R"({"results": []})"},
        {"/tv/500?", 200, R"({"episode_run_time": [60], "seasons": [{"season_number": 1}]})"},
        {"/tv/500/season/1?", 200,
         R"({"episodes": [{"episode_number": 1, "name": "Odcinek 1", "runtime": 61}, {"episode_number": 2, "name": "Odcinek 2", "runtime": 60},
                          {"episode_number": 3, "name": "Odcinek 3"}, {"episode_number": 4, "name": "Odcinek 4"}]})"}};

    Shown shown{desk, scene};

    OUGHT(shown.intake != nullptr);
    OUGHT(shown.item("Lalka - odc(1).avi").found.name.episodic);
    SAME(shown.item("Lalka - odc(1).avi").found.name.title, std::string{"Lalka"});
    SAME(shown.intake->bound(shown.at("Lalka - odc(1).avi")), twa::Bound::deciding);
    SAME(shown.intake->unnumbered(shown.at("Lalka - odc(2).avi")),
         (std::vector<std::size_t>{shown.at("Lalka - odc.avi"), shown.at("Lalka - odc(1).avi"), shown.at("Lalka - odc(2).avi")}));
    OUGHT(shown.intake->unnumbered(shown.at("Alien (1979)")).empty());

    SearchForm* form = shown.opened(desk, scene, "Lalka - odc.avi");

    OUGHT(form != nullptr);
    UNTIL(desk.loop, !form->searching());
    scene.wait(0ms);
    OUGHT(form->unnumbered() != nullptr && *form->unnumbered()->text == twa::said::search::unnumbered(3, "3", "Lalka"));

    std::optional<std::size_t> row;

    for (std::size_t at = 0; at < form->lines().size(); ++at)
        if (!form->lines()[at].season && !form->lines()[at].episode && form->found().candidates[form->lines()[at].candidate].id == "500") row = at;

    OUGHT(row.has_value());

    form->results().current = *row;
    form->choose(false);
    QUIETED(desk.loop);
    scene.wait(0ms);

    auto* episodes = dynamic_cast<twa::EpisodesForm*>(shown.layers->top());

    OUGHT(episodes != nullptr);

    if (episodes == nullptr) return;

    const auto numbers = [episodes] {
        std::vector<int> made;

        for (std::size_t file = 0; file < episodes->pairs().size(); ++file)
            made.push_back(episodes->switched()[file] && episodes->pairs()[file] ? episodes->telecasts()[*episodes->pairs()[file]].number : 0);

        return made;
    };

    SAME(episodes->season(), 1);
    SAME(numbers(), (std::vector<int>{1, 2, 3}));
    OUGHT(episodes->summary().find("S01E01–S01E03") != std::string::npos);
    OUGHT(episodes->go().enabled());
    OUGHT(scene.where(twa::said::episodes::minutes("61")).has_value());

    episodes->list().current = 1;
    scene.press(Key{tal::Code::right});
    scene.wait(0ms);

    SAME(numbers(), (std::vector<int>{1, 3, 3}));
    OUGHT(episodes->doubled(1) && episodes->doubled(2));
    OUGHT(!episodes->go().enabled());

    scene.press(Key{tal::Code::left});
    episodes->list().current = 0;
    scene.press(Key{tal::Code::right, tal::Mods{.ctrl = true}});
    scene.wait(0ms);

    SAME(numbers(), (std::vector<int>{2, 3, 4}));

    scene.press(Key{tal::Code::left, tal::Mods{.ctrl = true}});
    episodes->list().current = 2;
    scene.press(Key{U' '});
    scene.wait(0ms);

    SAME(numbers(), (std::vector<int>{1, 2, 0}));

    scene.press(Key{U' '});
    scene.press(Key{tal::Code::enter});
    QUIETED(desk.loop);
    scene.wait(0ms);

    OUGHT(dynamic_cast<twa::EpisodesForm*>(shown.layers->top()) == nullptr);
    SAME(shown.item("Lalka - odc.avi").known.target, std::string{"Lalka (1978)/Season 01/Lalka S01E01 - Odcinek 1.avi"});
    SAME(shown.item("Lalka - odc(1).avi").known.target, std::string{"Lalka (1978)/Season 01/Lalka S01E02 - Odcinek 2.avi"});
    SAME(shown.item("Lalka - odc(2).avi").known.target, std::string{"Lalka (1978)/Season 01/Lalka S01E03 - Odcinek 3.avi"});
    SAME(shown.item("Lalka - odc(2).avi").known.standing, Standing::moving);
    OUGHT(!shown.intake->twin(shown.at("Lalka - odc(2).avi")));
    OUGHT(shown.intake->unnumbered(shown.at("Lalka - odc.avi")).empty());
    OUGHT(!shown.item("Lalka - odc(1).avi").undecided);
    SAME(shown.intake->bound(shown.at("Lalka - odc(1).avi")), twa::Bound::coming);
}
