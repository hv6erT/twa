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
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/scene.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "about.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "hearing.hpp"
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
    Shown(Desk& desk, Scene& scene) : document(scene.time(), tal::Port<tal::Processes>{desk.processes}) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"}, std::nullopt, twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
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
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
}


}

// Help → About opens the card in the active pane, the focus in its first list: at its head the icon
// of twa, its name and its version; this copy (the version, the system, the settings and the page
// of the project), the licences of what this copy is built of, never a command to type (PDFium only
// in a copy built with the renderer of PDF), and the sources of data with the logo of TMDB and the
// words it asks for, and the words IMDb asks for under its name. ↓ goes from the last row of a list
// to the button and on to the licences. Enter on a licence opens its whole text in a card of its
// own; on the settings their folder in a folder card, the file under the cursor; on the page of the
// project the system opens it. Ctrl+C or the button puts this copy on the clipboard (its version,
// system and settings) and says so, or that it did not go. About again picks the card there is.
TRIAL("About: a card of the program, its licences whole, this copy copied") {
    Desk desk;
    Scene scene{{.screen = {120, 40}}};
    Shown shown{desk, scene};

    shown.screen->commands().find("about")->run();
    settle(desk, scene);

    auto* card = dynamic_cast<AboutCard*>(shown.card());

    OUGHT(card != nullptr);

    if (card == nullptr) return;

    SAME(card->title(), twa::said::about_card::title());
    OUGHT(!card->lasting());
    OUGHT(scene.where(twa::said::about_card::version(TWA_VERSION)).has_value());
    OUGHT(scene.where(twa::said::about_card::author()).has_value());
    OUGHT(scene.where(twa::said::about_card::films_sources()).has_value());
    OUGHT(scene.where("Information courtesy of IMDb").has_value());
    OUGHT(scene.where(twa::said::sources::imdb()).has_value());
    OUGHT(scene.where(twa::said::about_card::music_sources()).has_value());
    OUGHT(scene.where(twa::said::about_card::hint()).has_value());
    OUGHT(scene.where(twa::system_named()).has_value());
    OUGHT(!scene.where("--licenses").has_value());

    const auto view = [&shown]() -> twa::AboutView& { return dynamic_cast<twa::AboutView&>(*shown.screen->workspace().active()->view()); };
    const std::vector<twa::Licence> built = twa::licences_built();

    SAME(view().licences().model().rows(), built.size());
    OUGHT(built.front() == twa::Licence::twa && built.back() == twa::Licence::skins);
    OUGHT(view().icon().held());
    SAME(view().icon().format(), tal::media::Format::png);
    OUGHT(view().logo().held());
    OUGHT(view().logo().size() == (tal::media::Size{240, 103}));
    UNTIL(desk.loop, !view().logo().busy() && !view().icon().busy());

    SAME(shown.document.focused(), static_cast<tal::Node*>(&view().places()));

    view().places().current = 1;
    scene.press(Key{Code::down});
    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(&view().copying()));

    scene.press(Key{Code::down});
    settle(desk, scene);

    SAME(shown.document.focused(), static_cast<tal::Node*>(&view().licences()));
    SAME(*view().licences().current, std::size_t{0});

    scene.press(Key{Code::enter});
    settle(desk, scene);

    auto* licence = dynamic_cast<LicenceCard*>(shown.card());

    OUGHT(licence != nullptr && licence->licence() == twa::Licence::twa);
    SAME(licence->title(), twa::said::about_card::licence_title("twa"));
    OUGHT(scene.where("GNU GENERAL PUBLIC LICENSE").has_value());
    OUGHT(twa::licence_text(twa::Licence::tal).starts_with("MIT License"));

    shown.screen->commands().find("about")->run();
    settle(desk, scene);

    OUGHT(shown.card() == card);

    view().licences().current = 1;
    view().licences().focus();
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(dynamic_cast<LicenceCard*>(shown.card()) != nullptr && dynamic_cast<LicenceCard*>(shown.card())->licence() == twa::Licence::tal);
    SAME(shown.card()->title(), twa::said::about_card::licence_title(twa::said::about_card::tal()));
    OUGHT(scene.where("MIT License").has_value());

    shown.screen->commands().find("about")->run();
    settle(desk, scene);
    view().places().current = 0;
    view().places().focus();
    scene.press(Key{Code::enter});
    settle(desk, scene);

    const auto* folder = dynamic_cast<twa::FolderCard*>(shown.card());

    OUGHT(folder != nullptr && folder->folder() == card->settings().parent());

    shown.screen->commands().find("about")->run();
    settle(desk, scene);
    view().places().current = 1;
    view().places().focus();
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(!desk.processes->started().empty());
    OUGHT(!desk.processes->started().empty() && desk.processes->started().back().arguments == std::vector<std::string>{std::string{twa::project_site}});

    scene.press(*Key::from_string("Ctrl+C"));
    settle(desk, scene);

    OUGHT(desk.clipboard->held.has_value());
    SAME(*desk.clipboard->held, card->copy_text());
    OUGHT(card->copy_text().find(TWA_VERSION) != std::string::npos);
    OUGHT(card->copy_text().find(twa::system_named()) != std::string::npos);
    OUGHT(card->copy_text().find("/settings/twa/settings.json") != std::string::npos);
    SAME(card->copied(), std::optional<bool>{true});
    OUGHT(scene.where(twa::said::about_card::copied()).has_value());

    desk.clipboard->takes = false;
    scene.click(view().copying());
    settle(desk, scene);

    SAME(card->copied(), std::optional<bool>{false});
    OUGHT(scene.where(twa::said::about_card::uncopied()).has_value());
}

// Narrower than `AboutView::sided`, "This copy" stands over "Licences"; wider, beside it.
TRIAL("About: this copy and the licences side by side, one over the other when narrow") {
    for (const int wide : {120, 80}) {
        Desk desk;
        Scene scene{{.screen = {wide, 44}}};
        Shown shown{desk, scene};

        shown.screen->commands().find("about")->run();
        settle(desk, scene);

        const std::optional<tal::Spot> copy = scene.where(twa::said::about_card::copy());
        const std::optional<tal::Spot> licences = scene.where(twa::said::about_card::licences());

        OUGHT(copy.has_value() && licences.has_value());

        if (!copy || !licences) continue;

        if (wide >= twa::AboutView::sided) OUGHT(copy->y == licences->y && copy->x < licences->x);
        else OUGHT(licences->y > copy->y && licences->x == copy->x);
    }
}

// A terminal that shows no pictures gets the icon of twa and the logo of TMDB as their letters in
// boxes, not as a mosaic of blocks; each heading of a part has a line under it, and the keys of the
// line of keys stand out of its words.
TRIAL("About: letters for the pictures, lines under the headings, the keys marked") {
    Desk desk;
    Scene scene{{.screen = {120, 34}}};
    Shown shown{desk, scene};

    shown.screen->commands().find("about")->run();
    settle(desk, scene);

    auto& view = dynamic_cast<twa::AboutView&>(*shown.screen->workspace().active()->view());
    const auto box_of = [](const tal::Node& one) {
        const tal::Spot inside = one.local({0, 0}).value_or(tal::Spot{});

        return tal::Area{{-inside.x, -inside.y}, one.area().size};
    };
    const auto row_in = [&scene](const tal::Area& box, int y) {
        std::string made;

        for (int x = box.at.x; x < box.at.x + box.size.wide; ++x) made += scene.at({x, box.at.y + y}).cluster;

        return made;
    };
    const tal::Area icon = box_of(view.icon());
    const tal::Area logo = box_of(view.logo());

    SAME(icon.size, (tal::Size{9, 4}));
    OUGHT(row_in(icon, 0).starts_with("┌") && row_in(icon, 1).find("twa") != std::string::npos);
    SAME(logo.size, (tal::Size{18, 3}));
    OUGHT(row_in(logo, 1).find("TMDB") != std::string::npos);

    const std::optional<tal::Spot> heading = scene.where(twa::said::about_card::licences());

    OUGHT(heading.has_value() && scene.at({heading->x, heading->y + 1}).cluster == "─");

    const std::optional<tal::Spot> enter = scene.where("Enter");

    OUGHT(enter.has_value() && scene.at(*enter).look.ink != scene.at({enter->x + 6, enter->y}).look.ink);
}

// The licences of libarchive and of the libraries it is built with are listed after PDFium's in a
// copy that reads archives through it, their text built in, and in no other.
TRIAL("About: the licences of libarchive with the archives through it") {
    const std::vector<twa::Licence> built = twa::licences_built();
    const bool listed = std::find(built.begin(), built.end(), twa::Licence::archives) != built.end();

#ifdef TWA_LIBARCHIVE
    OUGHT(listed);
    OUGHT(twa::licence_text(twa::Licence::archives).starts_with("The licences of libarchive"));
    OUGHT(twa::licence_text(twa::Licence::archives).find("Zstandard") != std::string_view::npos || twa::licence_text(twa::Licence::archives).find("zstd") != std::string_view::npos);
#else
    OUGHT(!listed);
    OUGHT(twa::licence_text(twa::Licence::archives).empty());
#endif

    SAME(twa::licence_named(twa::Licence::archives), twa::said::about_card::archives());
}

// Chromaprint and FFmpeg (in fpcalc) are listed among the licences only when fpcalc lies beside
// the program and their texts are built into this copy, before the skins'; never without fpcalc.
TRIAL("About: the licences of fpcalc only with fpcalc beside the program") {
    const std::vector<twa::Licence> plain = twa::licences_built();
    const std::vector<twa::Licence> heard = twa::licences_built(true);
    const auto has = [](const std::vector<twa::Licence>& all, twa::Licence one) { return std::find(all.begin(), all.end(), one) != all.end(); };

    OUGHT(!has(plain, twa::Licence::chromaprint) && !has(plain, twa::Licence::ffmpeg));
    SAME(has(heard, twa::Licence::chromaprint), twa::hearing_built());
    SAME(has(heard, twa::Licence::ffmpeg), twa::hearing_built());
    SAME(heard.back(), twa::Licence::skins);

    Desk desk;
    Scene scene{{.screen = {120, 40}}};
    const tal::Path fpcalc = twa::fpcalc_path();

    desk.make_folder(fpcalc.parent().stored());
    desk.write_file(fpcalc.stored(), "program");

    Shown shown{desk, scene};

    shown.screen->commands().find("about")->run();
    settle(desk, scene);

    auto* view = dynamic_cast<twa::AboutView*>(shown.screen->workspace().active()->view());

    OUGHT(view != nullptr);

    if (view == nullptr) return;

    SAME(view->licences().model().rows(), heard.size());
    SAME(scene.where(twa::said::about_card::chromaprint()).has_value(), twa::hearing_built());
}
