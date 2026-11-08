#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/image.hpp"
#include "talcite/loop.hpp"
#include "talcite/pixels.hpp"
#include "talcite/root.hpp"
#include "talcite/viewer.hpp"
#include "twa/infoview.hpp"
#include "twa/plan.hpp"
#include "twa/quickview.hpp"
#include "twa/shelf.hpp"
#include "twa/skins.hpp"

#include "infosheet.hpp"
#include "posterpage.hpp"
#include "sheets.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// Trials of the poster in the corner of a page: where it stands and how it goes with the text, the
// room the page announces, the sheet written with room for it, the sheet of Info that stays
// scrolled when it is written anew, and the card of the quick view: what the item is beside the
// poster, then the plot and the cast.

namespace {

// A picture of 20 by 30 pixels, the proportions of a poster.
[[nodiscard]] talcite::Pixels portrait() {
    return talcite::Pixels{{20, 30}, {talcite::Still{talcite::Bytes(static_cast<std::size_t>(20 * 30 * 4), std::byte{0x80})}}};
}

// A text of numbered lines.
[[nodiscard]] std::string numbered_lines(int many) {
    std::string made;

    for (int at = 0; at < many; ++at) made += "line " + std::to_string(at) + "\n";

    return made;
}

// The lines of a written sheet.
[[nodiscard]] std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> made;
    std::size_t from = 0;

    while (from < text.size()) {
        const std::size_t end = text.find('\n', from);

        made.push_back(text.substr(from, end - from));

        if (end == std::string::npos) break;

        from = end + 1;
    }

    return made;
}

// Heat with what the quick view shows of it, and four actors.
[[nodiscard]] twa::shelf::Item heat() {
    twa::shelf::Item made;

    made.card.identity = twa::shelf::Identity{twa::shelf::Kind::movie, "Heat", {}, twa::shelf::Years{1995, {}}};
    made.card.description.set(twa::shelf::Trait::tagline, std::string{"A Los Angeles Crime Saga"});
    made.card.description.set(twa::shelf::Trait::director, std::vector<std::string>{"Michael Mann"});
    made.card.description.set(twa::shelf::Trait::writer, std::vector<std::string>{"Michael Mann"});
    made.card.description.set(twa::shelf::Trait::studio, std::vector<std::string>{"Warner Bros.", "Regency"});
    made.card.description.set(twa::shelf::Trait::ids, std::map<std::string, std::string>{{"tmdb", "949"}});
    made.card.description.set(twa::shelf::Trait::plot, std::string{"A crew of thieves and a detective."});
    made.card.description.set(twa::shelf::Trait::cast, std::vector<twa::shelf::Actor>{{"Al Pacino", "Vincent Hanna", {}},
                                                                                       {"Robert De Niro", "Neil McCauley", {}},
                                                                                       {"Val Kilmer", "Chris Shiherlis", {}},
                                                                                       {"Jon Voight", "Nate", {}}});
    made.path = "/dom/Heat (1995)";

    return made;
}

}

// The poster stands one cell in from the corner, as large as fits the room of a wide page, and the
// page announces that room once, not at every frame. Scrolled, the poster goes with the text; the
// wheel over it scrolls the page, which lies over it for the mouse. A narrower page has a smaller
// room, and a page narrower still none.
TRIAL("Poster page: the poster stands in the corner and goes with the text") {
    talcite::ui::Root top;

    top.skin(twa::skins::read("mono").get());
    top.unicode(true);

    const auto page = std::make_shared<talcite::ui::Viewer>();
    const auto poster = std::make_shared<talcite::ui::Image>();

    page->wrapped(false);
    page->hold(talcite::bytes(numbered_lines(80)));
    poster->hold(portrait());

    const auto one = std::make_shared<twa::ui::PosterPage>(page, poster);

    int rooms = 0;

    const talcite::ui::Hook hook = one->on<twa::ui::RoomEvent>([&rooms](twa::ui::RoomEvent&) {
        ++rooms;

        return true;
    });

    top.children().add(one);

    (void)top.render({{0, 0}, {80, 30}});
    (void)top.render({{0, 0}, {80, 30}});

    OUGHT(rooms == 1);
    OUGHT(one->room().wide == 80);
    OUGHT(one->room().poster == poster->wants({20, 14}));
    OUGHT(one->room().poster.wide > 0 && one->room().poster.high == 14);
    OUGHT(poster->area().at == talcite::ui::Spot{1, 1});
    OUGHT(twa::ui::text_column(one->room()) == one->room().poster.wide + 3);
    OUGHT(twa::ui::poster_rows(one->room()) == 15);

    page->first(5);

    (void)top.render({{0, 0}, {80, 30}});

    OUGHT(poster->area().at == talcite::ui::Spot{1, -4});

    page->left(3);

    (void)top.render({{0, 0}, {80, 30}});

    OUGHT(poster->area().at == talcite::ui::Spot{-2, -4});

    page->left(0);

    talcite::ui::WheelEvent wheel{{3, 0}, 1};

    OUGHT(top.dispatch(wheel));
    OUGHT(page->first() != std::optional<std::size_t>{5});

    (void)top.render({{0, 0}, {40, 30}});

    OUGHT(rooms == 2);
    OUGHT(one->room().poster == poster->wants({12, 8}));
    OUGHT(one->room().poster.high == 8);

    (void)top.render({{0, 0}, {20, 30}});

    OUGHT(rooms == 3);
    OUGHT(one->room().poster == talcite::ui::Size{});
    OUGHT(twa::ui::text_column(one->room()) == 0);
    OUGHT(twa::ui::poster_rows(one->room()) == 0);

    poster->clear();

    (void)top.render({{0, 0}, {80, 30}});

    OUGHT(rooms == 4);
    OUGHT(one->room().poster == talcite::ui::Size{});
}

// The sheet with room for a poster: a line for its margin, the lines beside it begun right of it
// (the marks and the buttons with them), the buttons of a free line two cells apart, and what comes
// after them under the poster. Without a poster nothing moves.
TRIAL("Poster page: the sheet leaves room for the poster") {
    twa::ui::Facts facts;

    twa::ui::line(facts, twa::ui::inked("Heat", "twa.info.strong"));
    twa::ui::fact(facts, "Genres", twa::ui::inked("Crime"));
    twa::ui::buttons(facts, {twa::ui::Change::recognize, twa::ui::Change::card});
    twa::ui::beside_poster(facts, 0);
    twa::ui::line(facts, twa::ui::inked("Below"));

    const twa::ui::Written made = twa::ui::written(facts, twa::ui::Room{80, {10, 6}});
    const std::vector<std::string> lines = lines_of(made.text);
    const std::string in(13, ' ');

    OUGHT(lines.size() == 8);
    OUGHT(lines[0].empty());
    OUGHT(lines[1] == in + "Heat");
    OUGHT(lines[2] == in + "Genres  Crime");
    OUGHT(lines[3] == in + "[Recognize as…]  [Card…]");
    OUGHT(lines[4].empty() && lines[5].empty() && lines[6].empty());
    OUGHT(lines[7] == "Below");

    OUGHT(made.chances.size() == 2);
    OUGHT(made.chances[0].line == 3 && made.chances[0].from == 13);
    OUGHT(made.chances[1].line == 3 && made.chances[1].from == 13 + std::string{"[Recognize as…]"}.size() + 2);

    bool strong = false;

    for (const talcite::ui::Mark& one : made.marks)
        if (one.role == "twa.info.strong") strong = one.line == 1 && one.from == 13;

    OUGHT(strong);

    const std::vector<std::string> bare = lines_of(twa::ui::written(facts, twa::ui::Room{80, {}}).text);

    OUGHT(bare.size() == 4);
    OUGHT(bare[0] == "Heat");
    OUGHT(bare[3] == "Below");
}

// Info written anew for another width (its plot laid out again) stays scrolled where it was.
TRIAL("Poster page: Info written anew stays where it was scrolled") {
    talcite::Loop loop;
    talcite::ui::Root top;

    top.skin(twa::skins::read("mono").get());
    top.unicode(true);

    const auto view = std::make_shared<twa::ui::InfoView>(twa::codecs::Readers{}, talcite::Seam<talcite::ImageProvider>{});

    top.children().add(view);

    twa::shelf::Item film = heat();
    std::string plot;

    for (int at = 0; at < 40; ++at) plot += "word" + std::to_string(at) + " ";

    film.card.description.set(twa::shelf::Trait::plot, plot);

    twa::ui::Pointed what;

    what.item = film;

    view->look(what);

    (void)top.render({{0, 0}, {80, 12}});

    const std::string wide = view->text();

    view->viewer()->first(3);

    (void)top.render({{0, 0}, {50, 12}});

    OUGHT(view->text() != wide);
    OUGHT(view->viewer()->first() == std::optional<std::size_t>{3});

    settled(loop);
}

// The card in the quick view: the head and what the item is beside the poster, once the poster
// came; then the plot and the cast, in two columns where they fit. On a narrow page what the item
// is goes into a section under the poster, and the cast into one column.
TRIAL("Quick view: the card stands beside the poster, then the plot and the cast") {
    talcite::Loop loop;
    talcite::ui::Root top;

    top.skin(twa::skins::read("mono").get());
    top.unicode(true);

    const auto view = std::make_shared<twa::ui::QuickView>();

    top.children().add(view);

    twa::ui::Pointed what;

    what.item = heat();

    view->look(what);

    const talcite::Snapshot shown = top.render({{0, 0}, {100, 40}});

    OUGHT(anywhere(shown, "A Los Angeles Crime Saga"));
    OUGHT(row(shown, "Al Pacino").find("Val Kilmer") != std::string::npos);
    OUGHT(row(shown, "Al Pacino").find("Vincent Hanna") != std::string::npos);
    OUGHT(anywhere(shown, "A crew of thieves and a detective."));

    view->poster()->hold(portrait());

    const talcite::Snapshot postered = top.render({{0, 0}, {100, 40}});
    const std::string director = row(postered, "Michael Mann");

    OUGHT(director.find("Director") != std::string::npos);
    OUGHT(director.find("Director") >= static_cast<std::size_t>(view->poster()->area().size.wide + 3));
    OUGHT(!anywhere(postered, "Library item"));

    // Written anew for a narrow page, the card stays where it was scrolled.
    (void)top.render({{0, 0}, {100, 12}});

    view->card()->first(2);

    (void)top.render({{0, 0}, {44, 12}});

    OUGHT(view->card()->first() == std::optional<std::size_t>{2});

    view->card()->first(0);

    const talcite::Snapshot top_of = top.render({{0, 0}, {44, 40}});

    OUGHT(anywhere(top_of, "Library item"));
    OUGHT(row(top_of, "Al Pacino").find("Val Kilmer") == std::string::npos);
    OUGHT(row(top_of, "Writer").find("Writer") < 4);

    // Another item starts at its top.
    (void)top.render({{0, 0}, {44, 12}});

    view->card()->first(3);

    twa::shelf::Item other = heat();

    other.path = "/dom/Ronin (1998)";
    other.card.identity.title = "Ronin";
    what.item = other;

    view->look(what);

    (void)top.render({{0, 0}, {44, 12}});

    OUGHT(view->card()->first() == std::optional<std::size_t>{0});

    settled(loop);
}

// A card without a plot gives its outline in the section of the plot, and one without either no
// such section.
TRIAL("Poster page: the plot, or else the outline") {
    const talcite::ui::Skin skin = twa::skins::read("mono").get();

    twa::shelf::Item film = heat();

    film.card.description.set(twa::shelf::Trait::plot, std::string{});
    film.card.description.set(twa::shelf::Trait::outline, std::string{"Thieves and a detective."});

    twa::ui::Facts facts;

    twa::ui::plot_facts(facts, film, skin, twa::ui::Room{80, {}});

    const std::string text = twa::ui::written(facts).text;

    OUGHT(text.find("Plot") != std::string::npos);
    OUGHT(text.find(" Thieves and a detective.\n") != std::string::npos);

    film.card.description.set(twa::shelf::Trait::outline, std::string{});

    twa::ui::Facts none;

    twa::ui::plot_facts(none, film, skin, twa::ui::Room{80, {}});

    OUGHT(none.empty());
}

// The lens's verdict follows the title where the head has room beside the poster, and stands on a
// line of its own under the head where it has not.
TRIAL("Poster page: the verdict follows the title, or stands under the head") {
    const talcite::ui::Skin skin = twa::skins::read("mono").get();

    twa::shelf::Judgment judged;

    judged.verdict = twa::shelf::Verdict::tidy;

    twa::ui::Facts wide;

    twa::ui::headline(wide, heat(), judged, skin, twa::ui::Room{100, {20, 14}});

    OUGHT(wide.size() == 2);
    OUGHT(wide[0].text.text.starts_with("Heat  "));
    OUGHT(wide[0].beside && wide[1].beside);

    twa::ui::Facts narrow;

    twa::ui::headline(narrow, heat(), judged, skin, twa::ui::Room{44, {12, 8}});

    OUGHT(narrow[0].text.text == "Heat");
    OUGHT(narrow.back().text.text == wide[0].text.text.substr(std::string{"Heat  "}.size()));
}
