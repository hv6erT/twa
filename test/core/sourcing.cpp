#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/archive.hpp"
#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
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
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "forms.hpp"
#include "hearing.hpp"
#include "imdbsource.hpp"
#include "options.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "sources.hpp"

// The sources of the data of films in the options of the library: their order of precedence,
// changed with the keyboard or the mouse, turned on and off, and the key of TMDB, kept by the
// system's store and never in the files of twa.

namespace {

using namespace std::chrono_literals;
using tal::Key;
using tal::Path;
using tal::testing::Scene;
using twa::trial::Desk;

// A screen over the disk of `desk`, home at /home, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::nullopt, twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The ids of the sources in order, those off with "-".
    [[nodiscard]] std::vector<std::string> sources() const {
        std::vector<std::string> made;

        for (const twa::SourceOption& one : screen->options().sources()) made.push_back((one.on ? "" : "-") + one.id);

        return made;
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
};

// Runs the button `text` under `from`; whether there is one.
bool press(tal::Node& from, const std::string& text) {
    std::vector<tal::Node*> waiting{&from};

    while (!waiting.empty()) {
        tal::Node* one = waiting.back();

        waiting.pop_back();

        if (auto* button = dynamic_cast<tal::Button*>(one); button != nullptr && button->action().text() == text) {
            button->action().run();

            return true;
        }

        for (tal::Node& child : one->children()) waiting.push_back(&child);
    }

    return false;
}

// IMDb's four files, small, packed as IMDb packs them.
const std::vector<std::string> imdb_texts{
    "tconst\taverageRating\tnumVotes\ntt1160419\t8.0\t950000\n",
    "tconst\tparentTconst\tseasonNumber\tepisodeNumber\n",
    "tconst\ttitleType\tprimaryTitle\toriginalTitle\tisAdult\tstartYear\tendYear\truntimeMinutes\tgenres\n"
    "tt1160419\tmovie\tDune: Part One\tDune\t0\t2021\t\\N\t155\tAction\n",
    "titleId\tordering\ttitle\tregion\tlanguage\ttypes\tattributes\tisOriginalTitle\n"
    "tt1160419\t1\tDiuna\tPL\t\\N\t\\N\t\\N\t0\n"};

// The web of `desk` serving IMDb's files with their sizes, to HEAD and to GET; their size in all.
std::uint64_t serve_imdb(Desk& desk) {
    std::uint64_t made = 0;

    for (std::size_t at = 0; at < twa::imdb_files.size(); ++at) {
        const tal::Bytes packed = tal::archive::gzipped(tal::bytes(imdb_texts[at]));

        made += packed.size();
        desk.web->script.push_back(twa::trial::ScriptedWeb::Line{std::string{twa::imdb_files[at]}, 200, tal::text::of(packed), {tal::net::Header{"Content-Length", std::to_string(packed.size())}}});
    }

    return made;
}

// Settles the loop of `desk` and then the scene.
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
}

}

// The library's options show the sources in their order, IMDb on without its files, TMDB without a
// key, and where keys are kept. Alt+↓ moves TMDB down, a drag moves it back; Space turns one off, a
// click on the box or the name too, one on the grip or what it gives only makes it current; the
// order and what is off are kept in the settings. Enter on TMDB asks for its key, hidden as it is
// typed, checked with TMDB before it is kept: refused (401), nothing is kept and the window says
// why; TMDB not reached, it can be saved without checking; a store that refuses keeps the window
// open saying why; saved, the system keeps it as "twa: TMDB" and TMDB says so; "Forget the key"
// takes it out.
TRIAL("Sourcing: the sources in order, on and off, and the key of TMDB in the system's store") {
    Desk desk;
    Scene scene{{.screen = {140, 34}}};
    Shown shown{desk, scene};

    shown.screen->commands().find("options")->run();
    settle(desk, scene);
    dynamic_cast<twa::OptionsCard&>(*shown.screen->workspace().active()->card()).set_part(twa::OptionsPart::sources);
    settle(desk, scene);

    SAME(shown.sources(), (std::vector<std::string>{"tmdb", "wikidata", "tvmaze", "anilist", "imdb", "musicbrainz", "-acoustid", "coverart", "bn", "openlibrary", "bn-comics", "anilist-manga", "-comicvine"}));

    OUGHT(scene.where("⠿ ■ " + twa::said::sources::tmdb()).has_value());
    OUGHT(scene.where("⠿ ■ " + twa::said::sources::imdb()).has_value());
    OUGHT(scene.where(twa::said::sources::imdb_none()).has_value());
    OUGHT(scene.where(twa::said::sources::no_key()).has_value());
    OUGHT(scene.where(twa::said::sources::store("memory")).has_value());

    const std::optional<tal::Spot> tmdb = scene.where("⠿ ■ " + twa::said::sources::tmdb());

    scene.click(*tmdb);
    scene.wait(1s);
    scene.press(*Key::from_string("Alt+Down"));
    settle(desk, scene);

    SAME(shown.sources(), (std::vector<std::string>{"wikidata", "tmdb", "tvmaze", "anilist", "imdb", "musicbrainz", "-acoustid", "coverart", "bn", "openlibrary", "bn-comics", "anilist-manga", "-comicvine"}));

    const std::optional<tal::Spot> moved = scene.where("⠿ ■ " + twa::said::sources::tmdb());

    shown.document.mouse(tal::Press::down, tal::MouseButton::left, *moved);
    shown.document.mouse(tal::Press::move, tal::MouseButton::left, tal::Spot{moved->x, moved->y - 1});
    shown.document.mouse(tal::Press::up, tal::MouseButton::left, tal::Spot{moved->x, moved->y - 1});
    settle(desk, scene);

    SAME(shown.sources(), (std::vector<std::string>{"tmdb", "wikidata", "tvmaze", "anilist", "imdb", "musicbrainz", "-acoustid", "coverart", "bn", "openlibrary", "bn-comics", "anilist-manga", "-comicvine"}));

    scene.press(Key{tal::Code::down});
    scene.press(*Key::from_string("Space"));
    settle(desk, scene);

    SAME(shown.sources(), (std::vector<std::string>{"tmdb", "-wikidata", "tvmaze", "anilist", "imdb", "musicbrainz", "-acoustid", "coverart", "bn", "openlibrary", "bn-comics", "anilist-manga", "-comicvine"}));
    OUGHT(twa::trial::keep_settings(desk, shown.screen->options().settings()).find("wikidata") != std::string::npos);

    const std::optional<tal::Spot> imdb = scene.where("⠿ ■ " + twa::said::sources::imdb());

    scene.click(tal::Spot{imdb->x + 3, imdb->y});
    settle(desk, scene);

    SAME(shown.sources(), (std::vector<std::string>{"tmdb", "-wikidata", "tvmaze", "anilist", "-imdb", "musicbrainz", "-acoustid", "coverart", "bn", "openlibrary", "bn-comics", "anilist-manga", "-comicvine"}));

    scene.wait(1s);
    scene.click(tal::Spot{imdb->x + 6, imdb->y});
    settle(desk, scene);

    SAME(shown.sources(), (std::vector<std::string>{"tmdb", "-wikidata", "tvmaze", "anilist", "imdb", "musicbrainz", "-acoustid", "coverart", "bn", "openlibrary", "bn-comics", "anilist-manga", "-comicvine"}));

    scene.wait(1s);
    scene.click(*imdb);
    scene.wait(1s);
    scene.click(tal::Spot{imdb->x + 40, imdb->y});
    settle(desk, scene);

    SAME(shown.sources(), (std::vector<std::string>{"tmdb", "-wikidata", "tvmaze", "anilist", "imdb", "musicbrainz", "-acoustid", "coverart", "bn", "openlibrary", "bn-comics", "anilist-manga", "-comicvine"}));

    scene.wait(1s);
    scene.click(*scene.where("⠿ ■ " + twa::said::sources::tmdb()));
    scene.wait(1s);
    scene.press(Key{tal::Code::up});
    scene.press(Key{tal::Code::enter});
    settle(desk, scene);

    auto* form = dynamic_cast<twa::KeyForm*>(shown.layers->top());

    OUGHT(form != nullptr);
    OUGHT(*form->field().hidden);
    SAME(form->field().area().size.high, 1);

    desk.web->script = {{"/3/authentication", 401, R"({"status_message": "Invalid API key."})", {}, 1}};
    form->field().text = "abc123";
    scene.press(Key{tal::Code::enter});
    settle(desk, scene);

    OUGHT(shown.layers->top() == form);
    OUGHT(scene.where("✘ TMDB").has_value());
    OUGHT(!scene.where(twa::said::sources::save_unchecked()).has_value());
    OUGHT(!desk.secrets->held.contains("twa: TMDB"));
    SAME(desk.web->asked.back().url.text(), std::string{"https://api.themoviedb.org/3/authentication"});
    SAME(desk.web->asked.back().headers.back().value, std::string{"Bearer abc123"});

    scene.press(Key{tal::Code::enter});
    settle(desk, scene);

    OUGHT(shown.layers->top() == form);
    OUGHT(scene.where(twa::said::sources::save_unchecked()).has_value());
    OUGHT(!desk.secrets->held.contains("twa: TMDB"));

    desk.secrets->refusing = true;

    OUGHT(press(*form, twa::said::sources::save_unchecked()));
    settle(desk, scene);

    OUGHT(shown.layers->top() == form);
    OUGHT(scene.where(twa::said::sources::unsaved("The store refuses.")).has_value());

    desk.secrets->refusing = false;
    desk.web->script = {{"/3/authentication", 200, R"({"success": true})"}};
    scene.press(Key{tal::Code::enter});
    settle(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(desk.secrets->held.at("twa: TMDB"), std::string{"abc123"});
    OUGHT(scene.where(twa::said::sources::keyed()).has_value());
    OUGHT(twa::trial::keep_settings(desk, shown.screen->options().settings()).find("abc123") == std::string::npos);

    scene.press(Key{tal::Code::enter});
    settle(desk, scene);
    form = dynamic_cast<twa::KeyForm*>(shown.layers->top());

    OUGHT(form != nullptr && press(*form, twa::said::sources::forget()));
    settle(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());
    OUGHT(!desk.secrets->held.contains("twa: TMDB"));
    OUGHT(scene.where(twa::said::sources::no_key()).has_value());
}

// Comic Vine among the sources, off without its key: turned on, it asks for the key first; one it
// does not know is not kept, one it takes is kept as "twa: Comic Vine" and turns the row on.
TRIAL("Sourcing: Comic Vine and its key") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};
    Shown shown{desk, scene};

    shown.screen->commands().find("options")->run();
    settle(desk, scene);
    dynamic_cast<twa::OptionsCard&>(*shown.screen->workspace().active()->card()).set_part(twa::OptionsPart::sources);
    settle(desk, scene);

    const std::optional<tal::Spot> row = scene.where("⠿ □ " + twa::said::sources::comicvine());

    OUGHT(row.has_value());

    if (!row) return;

    scene.click(tal::Spot{row->x + 3, row->y});
    settle(desk, scene);

    auto* form = dynamic_cast<twa::KeyForm*>(shown.layers->top());

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    desk.web->script = {{"comicvine.gamespot.com/api/search", 200, R"({"status_code":100,"results":[]})", {}, 1}, {"comicvine.gamespot.com/api/search", 200, R"({"status_code":1,"results":[]})"}};
    form->field().text = "abc123";
    scene.press(Key{tal::Code::enter});
    settle(desk, scene);

    OUGHT(shown.layers->top() == form);
    OUGHT(!desk.secrets->held.contains("twa: Comic Vine"));

    scene.press(Key{tal::Code::enter});
    settle(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(desk.secrets->held.at("twa: Comic Vine"), std::string{"abc123"});
    OUGHT(scene.where("⠿ ■ " + twa::said::sources::comicvine()).has_value());
    OUGHT(twa::trial::keep_settings(desk, shown.screen->options().settings()).find("abc123") == std::string::npos);
}

// AcoustID among the sources: without fpcalc beside the program its row says so and Space does
// not turn it on. With fpcalc and without the key, its row asks for it and Space opens the window
// of its key, named after it; AcoustID refusing the key (its error 4) keeps nothing and says why,
// its answer that only the fingerprint of nothing is no fingerprint keeps the key as
// "twa: AcoustID", the row on and the key kept.
TRIAL("Sourcing: AcoustID, fpcalc beside the program and its key") {
    Desk desk;
    Scene scene{{.screen = {150, 46}}};
    Shown shown{desk, scene};

    shown.screen->commands().find("options")->run();
    settle(desk, scene);
    dynamic_cast<twa::OptionsCard&>(*shown.screen->workspace().active()->card()).set_part(twa::OptionsPart::sources);
    settle(desk, scene);

    const std::optional<tal::Spot> row = scene.where("⠿ □ " + twa::said::sources::acoustid());

    OUGHT(row.has_value());
    OUGHT(scene.where(twa::said::sources::no_fpcalc()).has_value());

    scene.click(tal::Spot{row->x + 3, row->y});
    settle(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());
    OUGHT(scene.where("⠿ □ " + twa::said::sources::acoustid()).has_value());

    const tal::Path fpcalc = twa::fpcalc_path();

    desk.make_folder(fpcalc.parent().stored());
    desk.write_file(fpcalc.stored(), "program");
    shown.screen->options().tell_touched();
    settle(desk, scene);

    OUGHT(!scene.where(twa::said::sources::no_fpcalc()).has_value());
    OUGHT(scene.where(twa::said::sources::no_key()).has_value());

    scene.wait(1s);
    scene.click(tal::Spot{row->x + 3, row->y});
    settle(desk, scene);

    auto* form = dynamic_cast<twa::KeyForm*>(shown.layers->top());

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    SAME(*form->title, twa::said::sources::key_title(twa::said::sources::acoustid()));

    desk.web->script = {{"api.acoustid.org/v2/lookup", 400, R"({"status": "error", "error": {"code": 4, "message": "invalid API key"}})", {}, 1}};
    form->field().text = "zly";
    scene.press(Key{tal::Code::enter});
    settle(desk, scene);

    OUGHT(shown.layers->top() == form);
    OUGHT(scene.where("✘ AcoustID").has_value());
    OUGHT(scene.where("acoustid.org/api-key").has_value());
    OUGHT(!desk.secrets->held.contains("twa: AcoustID"));
    SAME(desk.web->asked.back().method, std::string{"POST"});

    desk.web->script = {{"api.acoustid.org/v2/lookup", 400, R"({"status": "error", "error": {"code": 3, "message": "invalid fingerprint"}})"}};
    form->field().text = "dobry";
    scene.press(Key{tal::Code::enter});
    settle(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(desk.secrets->held.at("twa: AcoustID"), std::string{"dobry"});

    OUGHT(scene.where("⠿ ■ " + twa::said::sources::acoustid()).has_value());
    OUGHT(scene.where(twa::said::sources::keyed()).has_value());
}

// W8u. IMDb on, without its files, says so; Enter on it opens the window of its files, which asks
// IMDb's server their size and offers the download. The queue fetches the four files and makes the
// index, the files going after; IMDb then says the date of its files and answers. Paused while a
// file comes, the download stops, and resumed it comes again. The window over files there offers
// a refresh and their removal; removed, IMDb answers nothing. A server that does not answer is
// said, and nothing is offered.
TRIAL("Sourcing: IMDb's files fetched through the queue into its index, then removed") {
    Desk desk;
    Scene scene{{.screen = {140, 34}}};
    const std::uint64_t packed = serve_imdb(desk);
    Shown shown{desk, scene};
    const Path folder{"/settings/twa/imdb"};

    shown.screen->commands().find("options")->run();
    settle(desk, scene);
    dynamic_cast<twa::OptionsCard&>(*shown.screen->workspace().active()->card()).set_part(twa::OptionsPart::sources);
    settle(desk, scene);

    SAME(shown.screen->imdb().folder(), folder);
    OUGHT(scene.where(twa::said::sources::imdb_none()).has_value());

    // Enter on IMDb's row opens the window of its files.
    const auto opened = [&]() -> twa::ImdbForm* {
        scene.wait(1s);
        scene.click(*scene.where("⠿ ■ " + twa::said::sources::imdb()));
        scene.wait(1s);
        scene.press(Key{tal::Code::enter});
        settle(desk, scene);

        return dynamic_cast<twa::ImdbForm*>(shown.layers->top());
    };

    twa::ImdbForm* form = opened();

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    SAME(form->said(), twa::said::sources::imdb_size(tal::text::size(packed)));
    OUGHT(form->ready());

    // The first file held at the server: paused, its download stops; resumed, it comes again.
    desk.web->hold();
    scene.press(Key{tal::Code::enter});
    settle(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(shown.screen->operations().all().size(), std::size_t{1});

    const std::shared_ptr<twa::Operation> going = shown.screen->operations().all().front();
    const auto gets = [&desk](std::string_view name) {
        std::size_t made = 0;

        for (const tal::net::Request& one : desk.web->asked)
            if (one.method == "GET" && one.url.target.ends_with(name)) ++made;

        return made;
    };

    UNTIL(desk.loop, gets(twa::imdb_files[0]) == 1);
    OUGHT(shown.screen->options().imdb().loading.has_value());

    going->pause();
    settle(desk, scene);

    SAME(going->stage(), twa::Stage::paused);

    desk.web->release();
    going->resume();
    UNTIL(desk.loop, going->finished());
    settle(desk, scene);

    SAME(going->stage(), twa::Stage::done);
    SAME(gets(twa::imdb_files[0]), std::size_t{2});
    OUGHT(shown.screen->options().imdb().date.has_value());
    OUGHT(!shown.screen->options().imdb().loading.has_value());
    OUGHT(!scene.where(twa::said::sources::imdb_none()).has_value());

    std::vector<std::string> names;

    for (const tal::fs::Entry& one : tal::wait(desk.loop, desk.memory->list(folder))) names.emplace_back(one.where.name());

    OUGHT(names == (std::vector<std::string>{std::string{twa::imdb_index_name}}));

    const std::vector<twa::Candidate> found = tal::wait(desk.loop, shown.screen->imdb().sought(twa::Query{twa::Form::film, "Diuna", 2021}));

    SAME(found.size(), std::size_t{1});

    if (!found.empty()) {
        SAME(found.front().source, std::string{"imdb"});
        SAME(found.front().id, std::string{"tt1160419"});
        SAME(found.front().original, std::string{"Dune"});
    }

    // Over files there, the window offers a refresh and their removal.
    form = opened();

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    OUGHT(press(*form, twa::said::sources::imdb_remove()));
    settle(desk, scene);

    OUGHT(!shown.screen->options().imdb().date.has_value());
    OUGHT(scene.where(twa::said::sources::imdb_none()).has_value());
    OUGHT(tal::wait(desk.loop, shown.screen->imdb().sought(twa::Query{twa::Form::film, "Diuna", 2021})).empty());

    // The server does not answer: the window says so and offers nothing.
    desk.web->script.clear();
    form = opened();

    OUGHT(form != nullptr && form->said() == twa::said::sources::imdb_unreached() && !form->ready());
}

namespace {

// Takes a turn at `pace` for the request `one`, noted in `going` once it has it.
tal::Task<void> take_turn(twa::Pacer& pace, int one, std::vector<int>& going) {
    do {
        tal::Task<void> waiting = pace.turn();

        co_await std::move(waiting);
    } while (!pace.take());

    going.push_back(one);
}

}

// While as many requests go as may at once, those waiting sleep: the loop has no timer of theirs,
// so a server that never answers costs nothing. One that ends lets one of them go, also when
// another waiting was given up meanwhile; the window of the pace holds them back only by a timer.
TRIAL("Sources: requests waiting for others to end wake nobody") {
    Desk desk;
    twa::Pacer pace{1, 2, 200ms};
    std::vector<int> going;
    tal::Scope given_up;
    tal::Scope waiting;

    waiting.run(take_turn(pace, 1, going));
    QUIETED(desk.loop);
    given_up.run(take_turn(pace, 2, going));
    waiting.run(take_turn(pace, 3, going));
    waiting.run(take_turn(pace, 4, going));
    QUIETED(desk.loop);

    SAME(going, std::vector<int>{1});
    OUGHT(desk.loop.idle());

    given_up.cancel();
    pace.finish();
    QUIETED(desk.loop);

    SAME(going, (std::vector<int>{1, 3}));
    OUGHT(desk.loop.idle());

    pace.finish();
    QUIETED(desk.loop);

    SAME(going.size(), std::size_t{2});
    OUGHT(!desk.loop.idle());
    UNTIL(desk.loop, going.size() == 3);
}
