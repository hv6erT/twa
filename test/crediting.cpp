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

// Okno „O programie" ze źródłami metadanych i rozdział o nich w pomocy F1 (L6c1): to, czego wymagają
// warunki TMDB — logo, zdanie o braku poparcia i adres strony.

namespace {

talcite::Seam<talcite::ImageProvider> images() {
    return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()};
}

template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* one = dynamic_cast<T*>(&under)) into.push_back(one);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered<T>(*under.children()[at], into);
}

template <typename T>
std::vector<T*> all(talcite::ui::Node& under) {
    std::vector<T*> made;

    gathered<T>(under, made);

    return made;
}

struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::About> window;

    explicit Stage(talcite::Seam<talcite::ImageProvider> given) : window(std::make_shared<twa::ui::About>(given)) {
        children().add(modals);
        (void)render({{0, 0}, {100, 30}});
        modals->open(window);
        (void)render({{0, 0}, {100, 30}});
    }

    [[nodiscard]] talcite::View seen() { return render({{0, 0}, {100, 30}}); }
};

// Logo próbne: PNG 20×8, górna połowa w barwie TMDB, dolna przezroczysta.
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

// Plik logo w katalogu użytkownika na czas próby — program szuka go tam przed katalogiem programu.
struct Placed {
    explicit Placed(const talcite::Bytes& given) {
        std::error_code why;

        std::filesystem::create_directories(where().parent_path(), why);

        std::ofstream{where(), std::ios::binary}.write(reinterpret_cast<const char*>(given.data()),
                                                       static_cast<std::streamsize>(given.size()));
    }

    ~Placed() {
        std::error_code why;

        std::filesystem::remove(where(), why);
    }

    Placed(const Placed&) = delete;
    Placed& operator=(const Placed&) = delete;

    static std::filesystem::path where() { return twa::paths::user() / "images" / "tmdb.png"; }
};

// Napis „TMDB" w wierszu bez zdania TMDB — zastępca logo.
bool alone(const talcite::View& seen) {
    for (int y = 0; y < seen.size().high; ++y)
        if (read(seen, y).find("TMDB") != std::string::npos && read(seen, y).find("product") == std::string::npos) return true;

    return false;
}

// Czekamy, aż pula przeczyta plik, a okno postawi obraz.
bool pictured(talcite::Loop& loop, Stage& stage) {
    return awaited(loop, [&stage] {
        (void)stage.seen();

        return !all<talcite::ui::Image>(*stage.window).empty();
    });
}

// „O programie" z paska: F9, Opcje, O programie.
twa::ui::About* about(twa::ui::Panels& one) {
    (void)one.render({{0, 0}, {100, 30}});

    (void)pressed(one, talcite::ui::Code::f9);
    (void)pressed(one, U'O');
    (void)pressed(one, U'A');

    return dynamic_cast<twa::ui::About*>(one.modals()->current());
}

}

// Okno mówi nazwę programu, a pod nią źródła metadanych: logo, zdanie wymagane przez TMDB i adres,
// a pod nimi zdanie, którego wymaga licencja TVmaze, i zdania o źródłach bez klucza — Wikidata, MusicBrainz,
// Cover Art Archive, ListenBrainz i Wikipedii.
// Logo czyta się z pliku dopiero przy otwarciu; do tego czasu stoi napis „TMDB". Obraz zajmuje trzy
// wiersze, pod nazwą programu i nagłówkiem źródeł — z pustym wierszem między nimi — nad zdaniem TMDB.
TRIAL("O programie: nazwa, źródła metadanych, logo z pliku i zdanie TMDB") {
    talcite::Loop loop;

    const Placed file{logo()};

    Stage stage{images()};

    const talcite::View first = stage.seen();

    ought(anywhere(first, "About"));
    ought(anywhere(first, "Twilight Archivist"));
    ought(anywhere(first, "A file manager for a film library"));
    ought(anywhere(first, "Copyright © 2026 hv6erT"));
    ought(anywhere(first, "Free software under the GNU GPL 3.0 or later, with no warranty"));
    ought(anywhere(first, "Metadata sources"));
    ought(anywhere(first, "This product uses the TMDB API but is not endorsed or certified by TMDB."));
    ought(anywhere(first, "https://www.themoviedb.org"));
    ought(anywhere(first, "Series data from TVmaze (CC BY-SA) — https://www.tvmaze.com"));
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

    // Pudełko daje logo trzy wiersze, a obraz zajmuje w nich piętnaście kolumn — tyle wynosi
    // proporcja 20×8 przy kratce 1:2.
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

// Atrybucja jest zawsze, logo wtedy, gdy się da: bez pliku, z plikiem, który nie jest obrazem, z plikiem
// uciętym (nagłówek dobry, obraz nie) i bez dekodera obrazów stoi napis „TMDB".
TRIAL("O programie: bez pliku, z plikiem zepsutym i bez dekodera stoi napis TMDB") {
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

// OK i Esc zamykają okno — nic w nim nie ma do zatwierdzania.
TRIAL("O programie: OK i Esc zamykają") {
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

// Okno z paska, spod Opcji, z szwem obrazów ekranu — w każdej barwności i bez Unicode logo też stoi,
// bo jak je narysować, rozstrzyga talcite.
TRIAL("O programie: z menu Opcje, logo w każdej barwności i bez Unicode") {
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

// Prawa autorskie i licencja nie mogą wypaść za krawędź: okno mieści się całe na zwykłym terminalu
// 80×24, od nazwy po ostatnie źródło i OK.
TRIAL("O programie: całe okno z licencją mieści się w 80×24") {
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

// Pomoc F1 kończy się rozdziałem „Źródła metadanych": skąd tytuły, jak zdobyć klucz, gdzie go wpisać,
// i zdanie wymagane przez TMDB. Rozdział stoi za wykazem klawiszy.
TRIAL("Pomoc: rozdział o źródłach metadanych mówi, jak zdobyć klucz") {
    twa::Settings settings;

    twa::ui::Panels one{settings};

    (void)one.render({{0, 0}, {80, 24}});

    ought(pressed(one, talcite::ui::Code::f1));

    std::vector<std::string> said;

    for (int page = 0; page < 14; ++page) {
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
    // Zdanie TMDB w dwóch wierszach, jeden pod drugim — na którejś stronie oba stoją razem. Strony
    // zachodzą na siebie, więc pierwsze wystąpienia mogą leżeć na różnych stronach.
    bool joined = false;

    for (std::size_t line = 0; line + 1 < said.size(); ++line)
        if (said[line].find("This product uses the TMDB API") != std::string::npos &&
            said[line + 1].find("by TMDB. https://www.themoviedb.org") != std::string::npos)
            joined = true;

    ought(joined);
    ought(at(twa::Lang::instance().get("help", "menus")) < at("Metadata sources"));
}
