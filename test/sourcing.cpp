#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "forms.hpp"
#include "hearing.hpp"
#include "options.hpp"
#include "said.hpp"
#include "screen.hpp"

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
        screen->begun();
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
bool pressed(tal::Node& from, const std::string& text) {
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

// Settles the loop of `desk` and then the scene.
void settled(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
}

}

// The library's options show the sources in their order, IMDb off, TMDB without a key, and where
// keys are kept. Alt+↓ moves TMDB down, a drag moves it back; Space turns one off, a click on the
// box or the name too, one on the grip or what it gives only makes it current; the order and what
// is off are kept in the settings. Enter on TMDB asks for its key, hidden as it is typed, checked
// with TMDB before it is kept: refused (401), nothing is kept and the window says why; TMDB not
// reached, it can be saved without checking; a store that refuses keeps the window open saying
// why; saved, the system keeps it as "twa: TMDB" and TMDB says so; "Forget the key" takes it out.
TRIAL("Sourcing: the sources in order, on and off, and the key of TMDB in the system's store") {
    Desk desk;
    Scene scene{{.screen = {140, 34}}};
    Shown shown{desk, scene};

    shown.screen->commands().find("options")->run();
    settled(desk, scene);
    dynamic_cast<twa::OptionsCard&>(*shown.screen->workspace().active()->card()).part(twa::OptionsPart::sources);
    settled(desk, scene);

    SAME(shown.sources(), (std::vector<std::string>{"tmdb", "wikidata", "tvmaze", "anilist", "-imdb", "musicbrainz", "-acoustid", "coverart"}));

    OUGHT(scene.where("⠿ ■ " + twa::said::sources::tmdb()).has_value());
    OUGHT(scene.where("⠿ □ " + twa::said::sources::imdb()).has_value());
    OUGHT(scene.where(twa::said::sources::no_key()).has_value());
    OUGHT(scene.where(twa::said::sources::store("memory")).has_value());

    const std::optional<tal::Spot> tmdb = scene.where("⠿ ■ " + twa::said::sources::tmdb());

    scene.click(*tmdb);
    scene.wait(1s);
    scene.press(*Key::from_string("Alt+Down"));
    settled(desk, scene);

    SAME(shown.sources(), (std::vector<std::string>{"wikidata", "tmdb", "tvmaze", "anilist", "-imdb", "musicbrainz", "-acoustid", "coverart"}));

    const std::optional<tal::Spot> moved = scene.where("⠿ ■ " + twa::said::sources::tmdb());

    shown.document.mouse(tal::Press::down, tal::MouseButton::left, *moved);
    shown.document.mouse(tal::Press::move, tal::MouseButton::left, tal::Spot{moved->x, moved->y - 1});
    shown.document.mouse(tal::Press::up, tal::MouseButton::left, tal::Spot{moved->x, moved->y - 1});
    settled(desk, scene);

    SAME(shown.sources(), (std::vector<std::string>{"tmdb", "wikidata", "tvmaze", "anilist", "-imdb", "musicbrainz", "-acoustid", "coverart"}));

    scene.press(Key{tal::Code::down});
    scene.press(*Key::from_string("Space"));
    settled(desk, scene);

    SAME(shown.sources(), (std::vector<std::string>{"tmdb", "-wikidata", "tvmaze", "anilist", "-imdb", "musicbrainz", "-acoustid", "coverart"}));
    OUGHT(twa::trial::kept(desk, shown.screen->options().settings()).find("wikidata") != std::string::npos);

    const std::optional<tal::Spot> imdb = scene.where("⠿ □ " + twa::said::sources::imdb());

    scene.click(tal::Spot{imdb->x + 3, imdb->y});
    settled(desk, scene);

    SAME(shown.sources(), (std::vector<std::string>{"tmdb", "-wikidata", "tvmaze", "anilist", "imdb", "musicbrainz", "-acoustid", "coverart"}));

    scene.wait(1s);
    scene.click(tal::Spot{imdb->x + 6, imdb->y});
    settled(desk, scene);

    SAME(shown.sources(), (std::vector<std::string>{"tmdb", "-wikidata", "tvmaze", "anilist", "-imdb", "musicbrainz", "-acoustid", "coverart"}));

    scene.wait(1s);
    scene.click(*imdb);
    scene.wait(1s);
    scene.click(tal::Spot{imdb->x + 40, imdb->y});
    settled(desk, scene);

    SAME(shown.sources(), (std::vector<std::string>{"tmdb", "-wikidata", "tvmaze", "anilist", "-imdb", "musicbrainz", "-acoustid", "coverart"}));

    scene.wait(1s);
    scene.click(*scene.where("⠿ ■ " + twa::said::sources::tmdb()));
    scene.wait(1s);
    scene.press(Key{tal::Code::up});
    scene.press(Key{tal::Code::enter});
    settled(desk, scene);

    auto* form = dynamic_cast<twa::KeyForm*>(shown.layers->top());

    OUGHT(form != nullptr);
    OUGHT(*form->field().hidden);
    SAME(form->field().area().size.high, 1);

    desk.web->script = {{"/3/authentication", 401, R"({"status_message": "Invalid API key."})", {}, 1}};
    form->field().text = "abc123";
    scene.press(Key{tal::Code::enter});
    settled(desk, scene);

    OUGHT(shown.layers->top() == form);
    OUGHT(scene.where("✘ TMDB").has_value());
    OUGHT(!scene.where(twa::said::sources::save_unchecked()).has_value());
    OUGHT(!desk.secrets->held.contains("twa: TMDB"));
    SAME(desk.web->asked.back().url.text(), std::string{"https://api.themoviedb.org/3/authentication"});
    SAME(desk.web->asked.back().headers.back().value, std::string{"Bearer abc123"});

    scene.press(Key{tal::Code::enter});
    settled(desk, scene);

    OUGHT(shown.layers->top() == form);
    OUGHT(scene.where(twa::said::sources::save_unchecked()).has_value());
    OUGHT(!desk.secrets->held.contains("twa: TMDB"));

    desk.secrets->refusing = true;

    OUGHT(pressed(*form, twa::said::sources::save_unchecked()));
    settled(desk, scene);

    OUGHT(shown.layers->top() == form);
    OUGHT(scene.where(twa::said::sources::unsaved("The store refuses.")).has_value());

    desk.secrets->refusing = false;
    desk.web->script = {{"/3/authentication", 200, R"({"success": true})"}};
    scene.press(Key{tal::Code::enter});
    settled(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(desk.secrets->held.at("twa: TMDB"), std::string{"abc123"});
    OUGHT(scene.where(twa::said::sources::keyed()).has_value());
    OUGHT(twa::trial::kept(desk, shown.screen->options().settings()).find("abc123") == std::string::npos);

    scene.press(Key{tal::Code::enter});
    settled(desk, scene);
    form = dynamic_cast<twa::KeyForm*>(shown.layers->top());

    OUGHT(form != nullptr && pressed(*form, twa::said::sources::forget()));
    settled(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());
    OUGHT(!desk.secrets->held.contains("twa: TMDB"));
    OUGHT(scene.where(twa::said::sources::no_key()).has_value());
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
    settled(desk, scene);
    dynamic_cast<twa::OptionsCard&>(*shown.screen->workspace().active()->card()).part(twa::OptionsPart::sources);
    settled(desk, scene);

    const std::optional<tal::Spot> row = scene.where("⠿ □ " + twa::said::sources::acoustid());

    OUGHT(row.has_value());
    OUGHT(scene.where(twa::said::sources::no_fpcalc()).has_value());

    scene.click(tal::Spot{row->x + 3, row->y});
    settled(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());
    OUGHT(scene.where("⠿ □ " + twa::said::sources::acoustid()).has_value());

    const tal::Path fpcalc = twa::fpcalc_path();

    desk.folder(fpcalc.parent().stored());
    desk.file(fpcalc.stored(), "program");
    shown.screen->options().touched();
    settled(desk, scene);

    OUGHT(!scene.where(twa::said::sources::no_fpcalc()).has_value());
    OUGHT(scene.where(twa::said::sources::no_key()).has_value());

    scene.wait(1s);
    scene.click(tal::Spot{row->x + 3, row->y});
    settled(desk, scene);

    auto* form = dynamic_cast<twa::KeyForm*>(shown.layers->top());

    OUGHT(form != nullptr);

    if (form == nullptr) return;

    SAME(*form->title, twa::said::sources::key_title(twa::said::sources::acoustid()));

    desk.web->script = {{"api.acoustid.org/v2/lookup", 400, R"({"status": "error", "error": {"code": 4, "message": "invalid API key"}})", {}, 1}};
    form->field().text = "zly";
    scene.press(Key{tal::Code::enter});
    settled(desk, scene);

    OUGHT(shown.layers->top() == form);
    OUGHT(scene.where("✘ AcoustID").has_value());
    OUGHT(scene.where("acoustid.org/api-key").has_value());
    OUGHT(!desk.secrets->held.contains("twa: AcoustID"));
    SAME(desk.web->asked.back().method, std::string{"POST"});

    desk.web->script = {{"api.acoustid.org/v2/lookup", 400, R"({"status": "error", "error": {"code": 3, "message": "invalid fingerprint"}})"}};
    form->field().text = "dobry";
    scene.press(Key{tal::Code::enter});
    settled(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(desk.secrets->held.at("twa: AcoustID"), std::string{"dobry"});

    scene.wait(1s);
    scene.click(tal::Spot{row->x + 3, row->y});
    settled(desk, scene);

    OUGHT(scene.where("⠿ ■ " + twa::said::sources::acoustid()).has_value());
    OUGHT(scene.where(twa::said::sources::keyed()).has_value());
}
