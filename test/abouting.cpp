#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>

#include "tal/clipboard.hpp"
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

#include "about.hpp"
#include "desk.hpp"
#include "said.hpp"
#include "screen.hpp"

// The card of the program: its lines, the licences opened whole in cards of their own, this copy
// copied for a report of a fault, and the card there is picked again rather than made twice.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Path;
using tal::testing::Scene;
using twa::AboutCard;
using twa::LicenceCard;
using twa::trial::Desk;

// A screen over the disk of `desk`, home at /home, with its settings in the memory of `desk`,
// shown on `scene` with the focus in its pane.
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

    // The card of the active pane.
    [[nodiscard]] twa::Card* card() const { return screen->workspace().active()->card(); }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;
};

// Settles the loop of `desk` and then the scene.
void settled(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
}

// The row of the card `card` whose text is `text`, or the number of its rows.
std::size_t row_of(const AboutCard& card, const std::string& text) {
    std::size_t row = 0;

    while (row < card.lines().size() && card.lines()[row].text != text) ++row;

    return row;
}

}

// Help → About opens the card in the active pane, the focus in its lines: the name and version, the
// licence, what twa is built of, the sources of the data of films with the logo of TMDB and the
// words it asks for, those of the data of music, and this copy. Enter on a licence opens its whole
// text in a card of its own, twa's and tal's; Ctrl+C puts this copy on the clipboard (its version,
// system and settings) and says so, or says that it did not go. About again picks the card there
// is.
TRIAL("About: a card of the program, its licences whole, this copy copied") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};
    Shown shown{desk, scene};

    shown.screen->commands().find("about")->run();
    settled(desk, scene);

    auto* card = dynamic_cast<AboutCard*>(shown.card());

    OUGHT(card != nullptr);
    SAME(card->title(), twa::said::about_card::title());
    OUGHT(!card->lasting());
    OUGHT(scene.where(twa::said::about_card::version(TWA_VERSION)).has_value());
    OUGHT(scene.where(twa::said::about_card::tmdb_notice()).has_value());
    OUGHT(scene.where(twa::said::about_card::hint()).has_value());
    OUGHT(row_of(*card, twa::said::about_card::music()) < card->lines().size());
    OUGHT(row_of(*card, twa::said::about_card::musicbrainz()) == row_of(*card, twa::said::about_card::music()) + 1);
    OUGHT(row_of(*card, twa::said::about_card::coverart()) < card->lines().size());
    OUGHT(row_of(*card, twa::said::about_card::coverart()) == row_of(*card, twa::said::about_card::music()) + 2);

    const auto view = [&shown]() -> twa::AboutView& { return dynamic_cast<twa::AboutView&>(*shown.screen->workspace().active()->view()); };

    OUGHT(view().logo().held());
    SAME(view().logo().format(), tal::media::Format::png);
    OUGHT(view().logo().size() == (tal::media::Size{240, 103}));
    UNTIL(desk.loop, !view().logo().busy());

    SAME(shown.document.focused(), static_cast<tal::Node*>(&view().table()));

    view().table().current = row_of(*card, twa::said::about_card::gpl());
    scene.press(Key{Code::enter});
    settled(desk, scene);

    auto* licence = dynamic_cast<LicenceCard*>(shown.card());

    OUGHT(licence != nullptr && licence->licence() == twa::Licence::twa);
    SAME(licence->title(), twa::said::about_card::licence_title("twa"));
    OUGHT(scene.where("GNU GENERAL PUBLIC LICENSE").has_value());
    OUGHT(twa::licence_text(twa::Licence::tal).starts_with("MIT License"));

    shown.screen->commands().find("about")->run();
    settled(desk, scene);

    OUGHT(shown.card() == card);

    view().table().current = row_of(*card, twa::said::about_card::pdfium());
    scene.press(Key{Code::enter});
    settled(desk, scene);

    OUGHT(shown.card() == card);

    view().table().current = row_of(*card, twa::said::about_card::tal());
    scene.press(Key{Code::enter});
    settled(desk, scene);

    OUGHT(dynamic_cast<LicenceCard*>(shown.card()) != nullptr && dynamic_cast<LicenceCard*>(shown.card())->licence() == twa::Licence::tal);
    OUGHT(scene.where("MIT License").has_value());

    shown.screen->commands().find("about")->run();
    settled(desk, scene);
    scene.press(*Key::from_string("Ctrl+C"));
    settled(desk, scene);

    OUGHT(desk.clipboard->held.has_value());
    SAME(*desk.clipboard->held, card->copy_text());
    OUGHT(card->copy_text().find(TWA_VERSION) != std::string::npos);
    OUGHT(card->copy_text().find(twa::system_named()) != std::string::npos);
    OUGHT(card->copy_text().find("/settings/twa/settings.json") != std::string::npos);
    SAME(card->copied(), std::optional<bool>{true});
    OUGHT(scene.where(twa::said::about_card::copied()).has_value());

    desk.clipboard->takes = false;
    scene.press(*Key::from_string("Ctrl+C"));
    settled(desk, scene);

    SAME(card->copied(), std::optional<bool>{false});
    OUGHT(scene.where(twa::said::about_card::uncopied()).has_value());
}
