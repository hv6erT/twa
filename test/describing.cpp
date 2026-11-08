#include "twa/carddialog.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "xml.hpp"
#include "talcite/button.hpp"
#include "talcite/editor.hpp"
#include "talcite/encoding.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/loop.hpp"
#include "talcite/root.hpp"
#include "talcite/select.hpp"
#include "talcite/modals.hpp"
#include "talcite/snapshot.hpp"
#include "twa/card.hpp"
#include "twa/codecs.hpp"
#include "twa/settings.hpp"
#include "twa/shelf.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

using talcite::Snapshot;
using twa::shelf::Actor;
using twa::shelf::Item;
using twa::shelf::Cut;
using twa::shelf::Extra;
using twa::shelf::Bonus;
using twa::shelf::Kind;
using twa::shelf::Layout;
using twa::shelf::Library;
using twa::shelf::Trait;
using twa::shelf::Value;

namespace {

namespace stdfs = std::filesystem;

// The XML codec on pugixml, as the program uses it.
twa::codecs::Xml codec() {
    return twa::codecs::Xml{talcite::adapters::pugixml::codec()};
}

// A temporary folder for the item and its NFO, fresh for every trial.
struct Tree {
    stdfs::path root;

    // Creates an empty folder with a name no other tree in this run uses.
    Tree() {
        static std::atomic<int> counted{0};

        root = stdfs::temp_directory_path() / ("twa-karta-" + std::to_string(counted.fetch_add(1)));

        std::error_code why;

        stdfs::remove_all(root, why);
        stdfs::create_directories(root, why);
    }

    // Removes the folder with everything in it.
    ~Tree() {
        std::error_code why;

        stdfs::remove_all(root, why);
    }

    // Writes `text` into a file, byte for byte.
    void planted(const stdfs::path& where, const std::string& text) const {
        std::ofstream{where, std::ios::binary} << text;
    }

    // The whole content of a file as bytes in a string.
    [[nodiscard]] std::string slurped(const stdfs::path& where) const {
        std::ifstream input{where, std::ios::binary};

        return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    }
};

// A film with a full card: one value of every type, so that the fields and their inverse are checked
// on everything the rule table knows.
Item filmed(const Tree& tree) {
    Item made;

    made.card.identity.kind = Kind::movie;
    made.card.identity.title = "Heat";
    made.card.identity.years = {1995, std::nullopt};
    made.path = tree.root / "Heat (1995)";
    made.content = made.path / "Heat (1995).mkv";
    made.nfo = made.path / "movie.nfo";

    made.card.description.set(Trait::plot, Value{std::string{"Miasto.\nDwie strony."}});
    made.card.description.set(Trait::runtime, Value{std::chrono::minutes{170}});
    made.card.description.set(Trait::premiered, Value{std::chrono::year_month_day{
                                                    std::chrono::year{1995}, std::chrono::month{12}, std::chrono::day{15}}});
    made.card.description.set(Trait::genre, Value{std::vector<std::string>{"Crime", "Drama"}});
    made.card.description.set(Trait::cast, Value{std::vector<Actor>{{"Al Pacino", "Vincent Hanna", "pacino.jpg"},
                                                                     {"Robert De Niro", "Neil McCauley", ""}}});
    made.card.description.set(Trait::ids, Value{std::map<std::string, std::string>{{"imdb", "tt0113277"}, {"tmdb", "949"}}});
    made.card.description.set(Trait::rated, Value{std::string{"R"}});

    return made;
}

// An album with a single yes/no trait.
Item albumed(const Tree& tree) {
    Item made;

    made.card.identity.kind = Kind::album;
    made.card.identity.title = "Album";
    made.card.identity.by = "Band";
    made.card.identity.years = {1999, std::nullopt};
    made.path = tree.root / "Band" / "Album (1999)";
    made.nfo = made.path / "album.nfo";

    made.card.description.set(Trait::compilation, Value{true});

    return made;
}

// A Jellyfin film library rooted in the tree.
Library shelved(const Tree& tree) { return Library{tree.root, Layout::jellyfin, twa::shelf::Realm::film}; }

// The window lives in the modal layer above the root, as in the program; otherwise there is no focus
// and no keys.
struct Stage : talcite::ui::Root {
    std::shared_ptr<talcite::ui::Modals> modals = std::make_shared<talcite::ui::Modals>();
    std::shared_ptr<twa::ui::CardDialog> window;

    // Opens the card window for the item on an 80x24 screen.
    Stage(Item item, Library on, twa::codecs::Xml with = codec())
        : window(std::make_shared<twa::ui::CardDialog>(twa::Settings{}, std::move(item), std::move(on), std::move(with))) {
        children().add(modals);
        (void)render({{0, 0}, {80, 24}});
        modals->open(window);
        (void)render({{0, 0}, {80, 24}});
    }
};

// Collects the nodes of type `T` under `under` in tree order, the way the user sees them on the
// page.
template <typename T>
void gathered(talcite::ui::Node& under, std::vector<T*>& into) {
    if (auto* mine = dynamic_cast<T*>(&under); mine != nullptr) into.push_back(mine);

    for (std::size_t at = 0; at < under.children().many(); ++at) gathered<T>(*under.children()[at], into);
}

// All nodes of type `T` under `under`, in tree order.
template <typename T>
std::vector<T*> all(talcite::ui::Node& under) {
    std::vector<T*> made;

    gathered<T>(under, made);

    return made;
}

// The button with the given text, or null when there is none.
talcite::ui::Button* button(talcite::ui::Node& under, const std::string& text) {
    for (talcite::ui::Button* one : all<talcite::ui::Button>(under))
        if (one->text() == text) return one;

    return nullptr;
}

// Writing goes through the pool and the loop: turns the loop until the window stops writing, and
// says whether it did.
bool idled(talcite::Loop& loop, const twa::ui::CardDialog& one) {
    return awaited(loop, [&one] { return !one.busy(); });
}

}

// The window opens with what the item has: one page with the identity and the kind's traits, the
// fields filled from the card, and `value` with the fields untouched gives back the same card. Every
// type of value comes back from text unchanged, the actor's thumbnail too. The page is longer than
// the window: focus in a lower field scrolls the view (the scroller mechanism of talcite), while the
// buttons stay put, because the scroller sits in a box that leaves them two rows.
TRIAL("Card: one page with the card, the view follows the focus, and value without changes gives the same card") {
    const Tree tree;
    const Item film = filmed(tree);

    Stage stage{film, shelved(tree)};

    Snapshot shown = stage.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(shown, "Card"));
    OUGHT(anywhere(shown, "Movie"));
    OUGHT(anywhere(shown, "Heat (1995)"));
    OUGHT(anywhere(shown, "Title"));
    OUGHT(anywhere(shown, "Heat"));
    OUGHT(anywhere(shown, "1995"));
    OUGHT(anywhere(shown, "Miasto."));
    OUGHT(anywhere(shown, "Dwie strony."));
    OUGHT(anywhere(shown, "Write"));
    OUGHT(anywhere(shown, "Cancel"));
    OUGHT(!anywhere(shown, "Crime, Drama"));

    // The editor stands below its label, not beside it: the plot wants the full width.
    OUGHT(!row(shown, "Plot").empty());
    OUGHT(row(shown, "Miasto.").find("Plot") == std::string::npos);

    // The width stays within eighty columns, also on a wide terminal.
    const std::string wide = row(stage.render({{0, 0}, {200, 24}}), "Card");

    OUGHT(!wide.empty());
    const std::size_t left = wide.find("╔");
    const std::size_t right = wide.find("╗");

    OUGHT(left != std::string::npos && right != std::string::npos);
    OUGHT(talcite::measured(wide.substr(left, right - left)).wide + 1 <= 80);

    for (talcite::ui::Field* one : all<talcite::ui::Field>(*stage.window))
        if (one->text() == "Crime, Drama") one->focus();

    shown = stage.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(shown, "Runtime"));
    OUGHT(anywhere(shown, "170"));
    OUGHT(anywhere(shown, "1995-12-15"));
    OUGHT(anywhere(shown, "Crime, Drama"));
    OUGHT(anywhere(shown, "Write"));
    OUGHT(anywhere(shown, "Cancel"));

    const std::vector<talcite::ui::Editor*> editors = all<talcite::ui::Editor>(*stage.window);

    SAME(editors.size(), std::size_t{2});

    editors[1]->focus();

    shown = stage.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(shown, "Al Pacino as Vincent Hanna"));
    OUGHT(anywhere(shown, "Robert De Niro as Neil McCauley"));
    OUGHT(anywhere(shown, "Write"));
    OUGHT(!anywhere(shown, "Title "));

    for (talcite::ui::Field* one : all<talcite::ui::Field>(*stage.window))
        if (one->text() == "imdb=tt0113277, tmdb=949") one->focus();

    OUGHT(anywhere(stage.render({{0, 0}, {80, 24}}), "imdb=tt0113277, tmdb=949"));

    all<talcite::ui::Field>(*stage.window)[0]->focus();

    shown = stage.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(shown, "Title"));
    OUGHT(anywhere(shown, "Heat"));

    OUGHT(stage.window->value() == film.card);

    const Tree other;

    Stage album{albumed(other), shelved(other)};

    shown = album.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(shown, "Band"));
    OUGHT(!anywhere(shown, "Directors"));
    OUGHT(album.window->value() == albumed(other).card);

    all<talcite::ui::Select>(*album.window)[0]->focus();

    OUGHT(anywhere(album.render({{0, 0}, {80, 24}}), "yes"));
}

// On a small screen the window takes the room and no more: the buttons stay, the content scrolls, and
// the last row of the room is the window's edge or empty. Tab goes through the fields in order, and the
// view follows it.
TRIAL("Card: on a small screen the window fits the room and Tab scrolls the page") {
    const Tree tree;

    Stage stage{filmed(tree), shelved(tree)};

    Snapshot shown = stage.render({{0, 0}, {80, 14}});

    OUGHT(anywhere(shown, "Title"));
    OUGHT(anywhere(shown, "Write"));
    OUGHT(anywhere(shown, "Cancel"));

    // The status line fits above the buttons on a small screen too.
    Item nowhere = filmed(tree);

    nowhere.nfo.clear();

    Stage without{nowhere, shelved(tree)};

    const Snapshot told = without.render({{0, 0}, {80, 14}});

    OUGHT(anywhere(told, "This kind has no NFO file"));
    OUGHT(anywhere(told, "Write"));

    std::string last;

    for (int x = 0; x < 80; ++x)
        if (const char32_t letter = shown.at({x, 13}).letter; letter != 0) last += talcite::spelled(letter);

    OUGHT(last.find_first_not_of(' ') == std::string::npos);

    for (int tries = 0; tries < 12 && !anywhere(shown, "Runtime"); ++tries) {
        pressed(stage, talcite::ui::Code::tab);

        shown = stage.render({{0, 0}, {80, 14}});
    }

    OUGHT(anywhere(shown, "Runtime"));
    OUGHT(!anywhere(shown, "Title "));
    OUGHT(anywhere(shown, "Write"));
    OUGHT(anywhere(shown, "Cancel"));
}

// The text in the fields turns into values: a comma-separated list, minutes as a number, a date,
// yes/no, identifiers, the cast one line per actor; an empty field is an absent trait. Bad text throws
// with the field's name, so the user knows where to correct it.
TRIAL("Card: fields turn into values, an empty field is a missing trait, bad text throws with the field name") {
    const Tree tree;

    Stage stage{filmed(tree), shelved(tree)};

    std::vector<talcite::ui::Field*> fields = all<talcite::ui::Field>(*stage.window);

    OUGHT(fields.size() >= 2);

    fields[0]->text("Gorączka");
    fields[1]->text("1996");

    for (talcite::ui::Field* one : fields) {
        if (one->text() == "170") one->text("171");
        if (one->text() == "Crime, Drama") one->text(" Crime , Thriller,, ");
        if (one->text() == "R") one->text("");
        if (one->text() == "imdb=tt0113277, tmdb=949") one->text("tmdb = 949");
    }

    std::vector<talcite::ui::Editor*> editors = all<talcite::ui::Editor>(*stage.window);

    SAME(editors.size(), std::size_t{2});

    editors[1]->hold(talcite::Bytes{});
    editors[1]->insert("Al Pacino as Hanna\nVal Kilmer\n");

    twa::shelf::Card made = stage.window->value();

    SAME(made.identity.title, std::string{"Gorączka"});
    SAME(made.identity.years.from, 1996);
    SAME(made.identity.kind, Kind::movie);
    SAME(made.description.get<std::chrono::minutes>(Trait::runtime)->count(), 171L);
    OUGHT(*made.description.get<std::vector<std::string>>(Trait::genre) == std::vector<std::string>{"Crime", "Thriller"});
    OUGHT(!made.description.has(Trait::rated));
    OUGHT(*made.description.get<std::map<std::string, std::string>>(Trait::ids) ==
          std::map<std::string, std::string>{{"tmdb", "949"}});

    const std::vector<Actor>& cast = *made.description.get<std::vector<Actor>>(Trait::cast);

    SAME(cast.size(), std::size_t{2});
    SAME(cast[0].name, std::string{"Al Pacino"});
    SAME(cast[0].role, std::string{"Hanna"});
    SAME(cast[0].thumb, std::string{"pacino.jpg"});
    SAME(cast[1].name, std::string{"Val Kilmer"});
    SAME(cast[1].role, std::string{});

    for (talcite::ui::Field* one : all<talcite::ui::Field>(*stage.window))
        if (one->text() == "1995-12-15") one->text("1995-02-30");

    bool amiss = false;

    try {
        (void)stage.window->value();
    } catch (const std::invalid_argument& why) {
        amiss = true;
        SAME(std::string{why.what()}, std::string{"Invalid value in Premiered."});
    }

    OUGHT(amiss);

    stage.window->write();

    OUGHT(!stage.window->busy());
    SAME(stage.window->status(), std::string{"Invalid value in Premiered."});

    for (talcite::ui::Field* one : all<talcite::ui::Field>(*stage.window))
        if (one->text() == "1995-02-30") one->text("");

    all<talcite::ui::Field>(*stage.window)[1]->text("abc");

    amiss = false;

    try {
        (void)stage.window->value();
    } catch (const std::invalid_argument& why) {
        amiss = true;
        SAME(std::string{why.what()}, std::string{"Invalid value in Year."});
    }

    OUGHT(amiss);

    all<talcite::ui::Field>(*stage.window)[1]->text("1995");

    for (talcite::ui::Field* one : all<talcite::ui::Field>(*stage.window))
        if (one->text() == "tmdb = 949") one->text("tmdb");

    amiss = false;

    try {
        (void)stage.window->value();
    } catch (const std::invalid_argument& why) {
        amiss = true;
        SAME(std::string{why.what()}, std::string{"Invalid value in IDs (type=value)."});
    }

    OUGHT(amiss);

    // A series has its years as a range: the end comes back from the field together with the start.
    Item show;

    show.card.identity.kind = Kind::series;
    show.card.identity.title = "Show";
    show.card.identity.years = {2001, 2004};
    show.path = tree.root / "Show (2001-2004)";
    show.nfo = show.path / "tvshow.nfo";

    Stage ranged{show, shelved(tree)};

    OUGHT(anywhere(ranged.render({{0, 0}, {80, 24}}), "2001-2004"));
    OUGHT(ranged.window->value() == show.card);

    all<talcite::ui::Field>(*ranged.window)[1]->text("2001-2005");

    SAME(ranged.window->value().identity.years.to, std::optional{2005});

    // An open range is written as in a folder name, 2001-, and comes back that way.
    Item running = show;

    running.card.identity.years = {2001, std::nullopt};

    Stage open{running, shelved(tree)};

    OUGHT(anywhere(open.render({{0, 0}, {80, 24}}), "2001-"));
    OUGHT(open.window->value() == running.card);

    all<talcite::ui::Field>(*open.window)[1]->text("2003-");

    SAME(open.window->value().identity.years.from, 2003);
    OUGHT(!open.window->value().identity.years.to.has_value());

    // The yes/no choice has a third answer, empty, which means the trait is absent, not "no".
    const Tree other;

    Stage album{albumed(other), shelved(other)};

    const std::vector<talcite::ui::Select*> picks = all<talcite::ui::Select>(*album.window);

    SAME(picks.size(), std::size_t{1});
    SAME(picks[0]->value(), std::optional<std::string>{"yes"});

    picks[0]->value("-");

    OUGHT(!album.window->value().description.has(Trait::compilation));

    picks[0]->value("no");

    SAME(*album.window->value().description.get<bool>(Trait::compilation), false);
}

// A field the user has not touched gives back the value it opened with. The round trip through text
// is not always exact: a list goes into the field split by commas and comes out split by commas, so
// a studio with a comma in its name would otherwise fall apart in two on a mere Write.
TRIAL("Card: an untouched field gives the opening value, also a list with a comma inside") {
    const Tree tree;

    Item film = filmed(tree);

    const std::vector<std::string> studios{"Universal Pictures, Inc.", "Forward Pass"};

    film.card.description.set(Trait::studio, Value{studios});

    Stage stage{film, shelved(tree)};

    OUGHT(stage.window->value() == film.card);
    OUGHT(*stage.window->value().description.get<std::vector<std::string>>(Trait::studio) == studios);

    // A touched field goes through the text.
    for (talcite::ui::Field* one : all<talcite::ui::Field>(*stage.window))
        if (one->text() == "Universal Pictures, Inc., Forward Pass") one->text("Universal, Forward Pass");

    OUGHT(*stage.window->value().description.get<std::vector<std::string>>(Trait::studio) ==
          (std::vector<std::string>{"Universal", "Forward Pass"}));
}

// The identity from the form passes the same check as one from a file name (`valid`): a film with a
// range of years, a series whose years run backward and a film without a title never reach the NFO.
TRIAL("Card: the identity from the fields is checked before anything goes to the NFO") {
    const Tree tree;

    const auto refused = [](const Stage& stage) {
        try {
            (void)stage.window->value();
        } catch (const std::invalid_argument& why) {
            return std::string{why.what()};
        }

        return std::string{};
    };

    Stage stage{filmed(tree), shelved(tree)};

    all<talcite::ui::Field>(*stage.window)[1]->text("1995-2000");

    SAME(refused(stage), std::string{"The title or the years do not fit this kind."});

    stage.window->write();

    OUGHT(!stage.window->busy());
    SAME(stage.window->status(), std::string{"The title or the years do not fit this kind."});

    all<talcite::ui::Field>(*stage.window)[1]->text("1995");
    all<talcite::ui::Field>(*stage.window)[0]->text("  ");

    SAME(refused(stage), std::string{"The title or the years do not fit this kind."});

    all<talcite::ui::Field>(*stage.window)[0]->text("Heat");

    SAME(refused(stage), std::string{});

    Item show;

    show.card.identity.kind = Kind::series;
    show.card.identity.title = "Show";
    show.card.identity.years = {2001, 2004};
    show.path = tree.root / "Show (2001-2004)";
    show.nfo = show.path / "tvshow.nfo";

    Stage ranged{show, shelved(tree)};

    all<talcite::ui::Field>(*ranged.window)[1]->text("2004-2001");

    SAME(refused(ranged), std::string{"The title or the years do not fit this kind."});
}

// Write through the loop: without a file a new one is made with the declaration, the root element
// and what is in the fields; the window closes and reports `changed`. With an existing file it
// merges: a foreign element stays, and a field the user cleared is removed from the file, because it
// had a value when the window opened.
TRIAL("Card: Write writes a new file, merges with an existing one and closes the window") {
    talcite::Loop loop;

    const Tree tree;
    const Item film = filmed(tree);

    std::error_code why;

    stdfs::create_directories(film.path, why);

    {
        Stage stage{film, shelved(tree)};

        talcite::ui::Button* write = button(*stage.window, "Write");

        OUGHT(write != nullptr);
        OUGHT(write->enabled());

        write->pick();

        OUGHT(stage.window->busy());
        SAME(stage.window->status(), std::string{"writing…"});

        // While writing, Esc and Cancel do not close the window.
        pressed(stage, talcite::ui::Code::escape);

        OUGHT(stage.modals->current() != nullptr);

        OUGHT(idled(loop, *stage.window));
        OUGHT(stage.window->changed());
        OUGHT(stage.modals->current() == nullptr);
    }

    const std::string made = tree.slurped(film.nfo);

    OUGHT(made.find("<?xml") != std::string::npos);
    OUGHT(made.find("<movie>") != std::string::npos);
    OUGHT(made.find("<title>Heat</title>") != std::string::npos);
    OUGHT(made.find("<year>1995</year>") != std::string::npos);
    OUGHT(made.find("<runtime>170</runtime>") != std::string::npos);
    OUGHT(made.find("<genre>Crime</genre>") != std::string::npos);
    OUGHT(made.find("<role>Vincent Hanna</role>") != std::string::npos);
    OUGHT(made.find("Twilight Archivist for jellyfin") != std::string::npos);
    OUGHT(!stdfs::exists(film.path / "movie.nfo.new"));

    // The tagline is in the file but not on the card from the panel: the file changed since the scan
    // saw it. An empty field that never had a value does not mean "cleared", so the element stays.
    tree.planted(film.nfo, "<movie><foo>keep me</foo><title>Heat</title><tagline>Stays</tagline>"
                           "<genre>Crime</genre><mpaa>R</mpaa></movie>");

    {
        Stage stage{film, shelved(tree)};

        for (talcite::ui::Field* one : all<talcite::ui::Field>(*stage.window))
            if (one->text() == "R") one->text("");

        std::vector<talcite::ui::Editor*> editors = all<talcite::ui::Editor>(*stage.window);

        editors[0]->hold(talcite::Bytes{});
        editors[0]->insert("Nowa fabuła.");

        stage.window->write();

        OUGHT(idled(loop, *stage.window));
        OUGHT(stage.window->changed());
    }

    const std::string merged = tree.slurped(film.nfo);

    OUGHT(merged.find("<foo>keep me</foo>") != std::string::npos);
    OUGHT(merged.find("<tagline>Stays</tagline>") != std::string::npos);
    OUGHT(merged.find("<plot>Nowa fabuła.</plot>") != std::string::npos);
    OUGHT(merged.find("<genre>Crime</genre>") != std::string::npos);
    OUGHT(merged.find("<mpaa>") == std::string::npos);
}

// A write error leaves the window open with its fields and says why; no file is left beside the NFO.
// Without an XML provider, and for a kind without an NFO, the button is disabled and the status line
// says why.
TRIAL("Card: a write error stays in the window, and without the seam or a place for the NFO there is no writing") {
    talcite::Loop loop;

    const Tree tree;
    Item film = filmed(tree);

    film.nfo = tree.root / "nie ma" / "takiego" / "movie.nfo";

    Stage stage{film, shelved(tree)};

    stage.window->write();

    // While writing, Cancel does not close the window, just like Esc.
    button(*stage.window, "Cancel")->pick();

    OUGHT(stage.modals->current() != nullptr);

    OUGHT(idled(loop, *stage.window));
    OUGHT(!stage.window->changed());
    OUGHT(stage.modals->current() != nullptr);
    OUGHT(!stage.window->status().empty());
    OUGHT(stage.window->status() != "writing…");
    OUGHT(!stdfs::exists(tree.root / "nie ma"));

    // The target is a folder: it exists, the read fails, and the window stays. This trial does not
    // check the cleanup of the file beside it after a failed rename: on POSIX the read fails first,
    // and renaming a file onto a file does not fail; that is the Windows case of a file in use.
    Item blocked = filmed(tree);

    std::error_code why;

    stdfs::create_directories(blocked.nfo, why);

    Stage walled{blocked, shelved(tree)};

    walled.window->write();

    OUGHT(idled(loop, *walled.window));
    OUGHT(!walled.window->changed());
    OUGHT(walled.modals->current() != nullptr);
    OUGHT(walled.window->status() != "writing…");
    OUGHT(stdfs::is_directory(blocked.nfo));

    stdfs::path beside = blocked.nfo;

    beside += ".new";

    OUGHT(!stdfs::exists(beside));

    Stage blind{filmed(tree), shelved(tree), twa::codecs::Xml{}};

    OUGHT(!button(*blind.window, "Write")->enabled());
    SAME(blind.window->status(), std::string{"XML support is not available"});

    blind.window->write();

    OUGHT(!blind.window->busy());

    Item song;

    song.card.identity.kind = Kind::track;
    song.card.identity.title = "Song";
    song.path = tree.root / "01 - Song.mp3";

    Stage track{song, shelved(tree)};

    OUGHT(!button(*track.window, "Write")->enabled());
    SAME(track.window->status(), std::string{"This kind has no NFO file"});

    // Outside writing, Esc and Cancel close without a trace.
    pressed(track, talcite::ui::Code::escape);

    OUGHT(track.modals->current() == nullptr);
    OUGHT(!track.window->changed());

    button(*stage.window, "Cancel")->pick();

    OUGHT(stage.modals->current() == nullptr);
}

// What the film is made of: a line below the header with the versions (the main one named by a word
// from the language file, with the number of parts where there are parts) and the number of extras.
// On a small screen the status line still fits above the buttons. A film with a single file and no
// extras has no such line.
TRIAL("Card: the line of versions, parts and extras") {
    const Tree tree;

    Item item = filmed(tree);

    item.cuts = {Cut{"", {item.path / "Heat (1995).mkv"}},
                 Cut{"Director's Cut", {item.path / "Heat (1995) - Director's Cut - part1.mkv",
                                        item.path / "Heat (1995) - Director's Cut - part2.mkv"}}};
    item.extras = {Extra{item.path / "Trailers" / "Teaser.mkv", Bonus::trailer},
                   Extra{item.path / "Heat (1995)-trailer.mkv", Bonus::trailer},
                   Extra{item.path / "Featurettes" / "Making of.mkv", Bonus::featurette}};

    Stage stage{item, shelved(tree)};

    OUGHT(anywhere(stage.render({{0, 0}, {80, 24}}), "Versions: main, Director's Cut (parts: 2) · Extras: 3"));

    item.nfo.clear();

    Stage small{item, shelved(tree)};

    const Snapshot told = small.render({{0, 0}, {80, 14}});

    OUGHT(anywhere(told, "Extras: 3"));
    OUGHT(anywhere(told, "This kind has no NFO file"));
    OUGHT(anywhere(told, "Write"));

    Stage plain{filmed(tree), shelved(tree)};

    const Snapshot bare = plain.render({{0, 0}, {80, 24}});

    OUGHT(!anywhere(bare, "Versions:"));
    OUGHT(!anywhere(bare, "Extras:"));

    // Two versions without parts and one version in parts both count as "what it is made of"; extras
    // alone come without versions.
    Item two = filmed(tree);

    two.cuts = {Cut{"", {two.path / "Heat (1995).mkv"}}, Cut{"Director's Cut", {two.path / "Heat (1995) - Director's Cut.mkv"}}};

    Stage both{two, shelved(tree)};

    OUGHT(anywhere(both.render({{0, 0}, {80, 24}}), "Versions: main, Director's Cut"));

    Item parted = filmed(tree);

    parted.cuts = {Cut{"", {parted.path / "Heat (1995) - part1.mkv", parted.path / "Heat (1995) - part2.mkv"}}};

    Stage halves{parted, shelved(tree)};

    OUGHT(anywhere(halves.render({{0, 0}, {80, 24}}), "Versions: main (parts: 2)"));

    Item extra = filmed(tree);

    extra.cuts = {Cut{"", {extra.path / "Heat (1995).mkv"}}};
    extra.extras = {Extra{extra.path / "Heat (1995)-trailer.mkv", Bonus::trailer}};

    Stage single{extra, shelved(tree)};

    const Snapshot one = single.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(one, "Extras: 1"));
    OUGHT(!anywhere(one, "Versions:"));

    // On a very small screen the status line and the buttons stay inside the frame with the makeup
    // line too: the form sets them aside itself, so the page needs no extra room for that line.
    item.nfo.clear();

    Stage tiny{item, shelved(tree)};

    const Snapshot cramped = tiny.render({{0, 0}, {80, 11}});


    OUGHT(anywhere(cramped, "This kind has no NFO file"));
    OUGHT(anywhere(cramped, "Write"));
}
