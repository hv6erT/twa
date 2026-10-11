#include "twa/about.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>
#include <string>
#include <vector>

#include "talcite/capabilities.hpp"
#include "talcite/event.hpp"
#include "talcite/bytes.hpp"
#include "talcite/image.hpp"
#include "talcite/loop.hpp"
#include "talcite/modals.hpp"
#include "talcite/picture.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/view.hpp"
#include "twa/help.hpp"
#include "twa/lang.hpp"
#include "twa/panels.hpp"
#include "twa/paths.hpp"
#include "twa/settings.hpp"

#include "image.hpp"

#include "proving.hpp"
#include "stage.hpp"

// The About window with the metadata sources, and the chapter on them in the F1 help: what the TMDB
// terms require, namely the logo, the sentence saying TMDB does not endorse the program, and the
// site address.

namespace {

// A real image provider, so the logo can be decoded.
talcite::Seam<talcite::ImageProvider> images() {
    return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()};
}

// Collects every node of type `T` in the tree under `under`, the node itself included.
template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* one = dynamic_cast<T*>(&under)) into.push_back(one);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered<T>(*under.children()[at], into);
}

// Every node of type `T` in the tree under `under`.
template <typename T>
std::vector<T*> all(talcite::ui::Node& under) {
    std::vector<T*> made;

    gathered<T>(under, made);

    return made;
}

struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::About> window;

    // A 100×30 screen with the About window open on it.
    explicit Stage(talcite::Seam<talcite::ImageProvider> given) : window(std::make_shared<twa::ui::About>(given)) {
        children().add(modals);
        (void)render({{0, 0}, {100, 30}});
        modals->open(window);
        (void)render({{0, 0}, {100, 30}});
    }

    // The screen as it is drawn now.
    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {100, 30}}); }
};

// A test logo: a 20×8 PNG, the top half in the TMDB color, the bottom half transparent.
talcite::Bytes logo() {
    constexpr unsigned char png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x14,
        0x00, 0x00, 0x00, 0x08, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf9, 0x9d, 0xdf, 0xed, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41,
        0x54, 0x78, 0xda, 0x63, 0xb0, 0xd9, 0x77, 0xf2, 0x3f, 0x35, 0x31, 0xc3, 0x08, 0x34, 0x70, 0x14, 0x50, 0x0c, 0x00, 0x95,
        0xa6, 0xdc, 0xa1, 0x9f, 0x6d, 0x4f, 0xb7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

    talcite::Bytes made;

    for (const unsigned char one : png) made.push_back(std::byte{one});

    return made;
}

// A logo file in the user directory for the duration of a test; the program looks there before
// the program directory.
struct Placed {
    // Writes the given bytes as the logo file.
    explicit Placed(const talcite::Bytes& given) {
        std::error_code why;

        std::filesystem::create_directories(where().parent_path(), why);

        std::ofstream{where(), std::ios::binary}.write(reinterpret_cast<const char*>(given.data()),
                                                       static_cast<std::streamsize>(given.size()));
    }

    // Removes the logo file again.
    ~Placed() {
        std::error_code why;

        std::filesystem::remove(where(), why);
    }

    Placed(const Placed&) = delete;
    Placed& operator=(const Placed&) = delete;

    // Where the user's own logo file goes.
    static std::filesystem::path where() { return twa::paths::user() / "images" / "tmdb.png"; }
};

// Whether the caption "TMDB" stands on a row without the TMDB sentence, which is the logo's stand-in.
bool alone(const talcite::View& seen) {
    for (int y = 0; y < seen.size().high; ++y)
        if (read(seen, y).find("TMDB") != std::string::npos && read(seen, y).find("product") == std::string::npos) return true;

    return false;
}

// Waits until the pool has read the file and the window has put up the image.
bool pictured(talcite::Loop& loop, Stage& stage) {
    return awaited(loop, [&stage] {
        (void)stage.seen();

        return !all<talcite::ui::Image>(*stage.window).empty();
    });
}

// Opens About from the menu bar: F9, Options, About.
twa::ui::About* about(twa::ui::Panels& one) {
    (void)one.render({{0, 0}, {100, 30}});

    (void)pressed(one, talcite::ui::Code::f9);
    (void)pressed(one, U'O');
    (void)pressed(one, U'A');

    return dynamic_cast<twa::ui::About*>(one.modals()->current());
}

}

// The window gives the program's name, and below it the metadata sources: the logo, the sentence TMDB
// requires and the address, then the sentence the TVmaze license requires, the sentence IMDb requires
// and the sentences on the sources that need no key: AniList, Wikidata, MusicBrainz, the Cover Art
// Archive, ListenBrainz and Wikipedia.
// The logo is read from its file only when the window opens; until then the caption "TMDB" stands in.
// The image takes three rows, below the program's name and the sources heading (with an empty row
// between them) and above the TMDB sentence.
TRIAL("About: name, metadata sources, logo from the file and the TMDB sentence") {
    talcite::Loop loop;

    const Placed file{logo()};

    Stage stage{images()};

    const talcite::View first = stage.seen();

    ought(anywhere(first, "About"));
    ought(anywhere(first, "Twilight Archivist"));
    ought(anywhere(first, "A file manager for film and music libraries"));
    ought(anywhere(first, "Copyright © 2026 hv6erT"));
    ought(anywhere(first, "Free software under the GNU GPL 3.0 or later, with no warranty"));
    ought(anywhere(first, "Metadata sources"));
    ought(anywhere(first, "This product uses the TMDB API but is not endorsed or certified by TMDB."));
    ought(anywhere(first, "https://www.themoviedb.org"));
    ought(anywhere(first, "Series data from TVmaze (CC BY-SA) — https://www.tvmaze.com"));
    ought(anywhere(first, "Anime data from AniList — https://anilist.co"));
    ought(anywhere(first, "Information courtesy of IMDb (https://www.imdb.com). Used with permission."));
    ought(anywhere(first, "Film, series and album data from Wikidata (CC0) — https://www.wikidata.org"));
    ought(anywhere(first, "Music data from MusicBrainz (CC0, genres CC BY-NC-SA) — https://musicbrainz.org"));
    ought(anywhere(first, "Covers from the Cover Art Archive — https://coverartarchive.org"));
    ought(anywhere(first, "Listeners' genres from ListenBrainz — https://listenbrainz.org"));
    ought(anywhere(first, "Outlines from Wikipedia (CC BY-SA) — https://www.wikipedia.org"));
    ought(anywhere(first, std::string{"Version "} + TWA_VERSION));

    ought(pictured(loop, stage));

    const talcite::View seen = stage.seen();

    ought(!alone(seen));

    const std::vector<talcite::ui::Image*> pictures = all<talcite::ui::Image>(*stage.window);

    same(pictures.size(), std::size_t{1});

    const talcite::ui::Image& shown = *pictures.front();

    ought(shown.format() == talcite::Format::png);
    same(shown.size().wide, 20);
    same(shown.size().high, 8);

    // The box gives the logo three rows, and the image takes fifteen columns in them: that is the
    // 20×8 proportion with 1:2 cells.
    same(shown.area().size.high, 3);
    same(shown.wants(shown.area().size).wide, 15);

    int heading = -1;
    int notice = -1;

    for (int y = 0; y < seen.size().high; ++y) {
        if (heading < 0 && read(seen, y).find("Metadata sources") != std::string::npos) heading = y;
        if (notice < 0 && read(seen, y).find("This product uses") != std::string::npos) notice = y;
    }

    ought(heading >= 0 && notice > heading);

    const std::optional<talcite::ui::Area> placed = shown.screen_area();

    ought(placed.has_value());
    ought(placed->at.y > heading + 1 && placed->at.y + placed->size.high <= notice);
    ought(read(seen, heading + 1).find_first_not_of(" ║│") == std::string::npos);
}

// The attribution is always there, the logo whenever possible: without a file, with a file that is
// not an image, with a truncated file (a good header, a bad image) and without an image decoder, the
// caption "TMDB" stands in.
TRIAL("About: without a file, with a broken file and without a decoder the caption TMDB stands") {
    talcite::Loop loop;

    const auto placeholder = [&loop](talcite::Seam<talcite::ImageProvider> given) {
        Stage stage{std::move(given)};

        settled(loop, 40);

        const talcite::View seen = stage.seen();

        return all<talcite::ui::Image>(*stage.window).empty() && alone(seen) &&
               anywhere(seen, "This product uses the TMDB API but is not endorsed or certified by TMDB.");
    };

    ought(placeholder(images()));

    {
        const Placed file{talcite::bytes("to nie jest obraz")};

        ought(placeholder(images()));
    }

    {
        talcite::Bytes cut = logo();

        cut.resize(45);

        const Placed file{cut};

        ought(placeholder(images()));
    }

    const Placed file{logo()};

    ought(placeholder({}));
}

// OK and Esc close the window; there is nothing in it to confirm.
TRIAL("About: OK and Esc close") {
    {
        Stage stage{{}};

        ought(pressed(stage, talcite::ui::Code::escape));
        ought(stage.modals->current() == nullptr);
    }

    Stage stage{{}};

    ought(pressed(stage, talcite::ui::Code::enter));
    ought(stage.modals->current() == nullptr);

    Stage letter{{}};

    ought(pressed(letter, U'O'));
    ought(letter.modals->current() == nullptr);
}

// The window from the menu bar, under Options, with the screen's image seam: the logo stands in every
// color depth and without Unicode too, because talcite decides how to draw it.
TRIAL("About: from the Options menu, the logo in every color depth and without Unicode") {
    twa::Settings settings;

    talcite::Loop loop;

    const Placed file{logo()};

    for (const talcite::Colors colors :
         {talcite::Colors::rgb, talcite::Colors::palette, talcite::Colors::ansi, talcite::Colors::mono})
        for (const bool unicode : {true, false}) {
            twa::ui::Panels one{settings, {}, {}, images()};

            one.colors(colors);
            one.unicode(unicode);

            twa::ui::About* shown = about(one);

            ought(shown != nullptr);
            ought(awaited(loop, [shown] { return all<talcite::ui::Image>(*shown).size() == 1; }));
        }
}

// The copyright and the license must not fall off the edge: the whole window fits on an ordinary
// 80×24 terminal, from the name to the last source and OK.
TRIAL("About: the whole window with the license fits in 80×24") {
    twa::Settings settings;

    talcite::Loop loop;

    twa::ui::Panels one{settings};

    ought(about(one) != nullptr);

    const talcite::View seen = one.render({{0, 0}, {80, 24}});

    ought(anywhere(seen, "Twilight Archivist"));
    ought(anywhere(seen, "Copyright © 2026 hv6erT"));
    ought(anywhere(seen, "Free software under the GNU GPL 3.0 or later, with no warranty"));
    ought(anywhere(seen, "Outlines from Wikipedia (CC BY-SA) — https://www.wikipedia.org"));
    ought(anywhere(seen, "OK"));
}

// The F1 help ends with the chapter "Metadata sources": where the titles come from, how to get a key,
// where to enter it, and the sentence TMDB requires. The chapter comes after the list of keys.
TRIAL("Help: the chapter on metadata sources says how to get a key") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    ought(pressed(one, talcite::ui::Code::f1));

    std::vector<std::string> said;

    for (int page = 0; page < 20; ++page) {
        const talcite::View seen = one.render({{0, 0}, {80, 24}});

        for (int y = 0; y < seen.size().high; ++y) said.push_back(read(seen, y));

        ought(pressed(one, talcite::ui::Code::pagedown));
    }

    const auto at = [&said](const std::string& text) {
        for (std::size_t line = 0; line < said.size(); ++line)
            if (said[line].find(text) != std::string::npos) return static_cast<int>(line);

        return -1;
    };

    ought(at("Metadata sources") >= 0);
    ought(at("themoviedb.org/settings/api") >= 0);
    ought(at("Options → Keys") >= 0);
    ought(at("This product uses the TMDB API but is not endorsed or certified") >= 0);
    ought(at("An album card asks MusicBrainz") >= 0);
    ought(at("Tidying a music library asks the same sources as an album card.") >= 0);
    ought(at("folder.jpg, the description into album.nfo.") >= 0);
    ought(at("https://musicbrainz.org") >= 0);
    ought(at("Covers from the Cover Art Archive. https://coverartarchive.org") >= 0);
    ought(at("Listeners' genres from ListenBrainz. https://listenbrainz.org") >= 0);
    ought(at("Outlines from Wikipedia (CC BY-SA). https://www.wikipedia.org") >= 0);
    // The TMDB sentence on two rows, one below the other, both together on some page. Pages overlap,
    // so the first occurrences may lie on different pages.
    bool joined = false;

    for (std::size_t line = 0; line + 1 < said.size(); ++line)
        if (said[line].find("This product uses the TMDB API") != std::string::npos &&
            said[line + 1].find("by TMDB. https://www.themoviedb.org") != std::string::npos)
            joined = true;

    ought(joined);
    ought(at(twa::Lang::instance().get("help", "menus")) < at("Metadata sources"));
}
