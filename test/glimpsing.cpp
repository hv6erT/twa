#include "twa/quickview.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>

#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menubar.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/root.hpp"
#include "talcite/seam.hpp"
#include "talcite/snapshot.hpp"
#include "image.hpp"
#include "tagger.hpp"
#include "twa/infoview.hpp"
#include "twa/panel.hpp"
#include "twa/panels.hpp"
#include "twa/settings.hpp"
#include "twa/skins.hpp"

#include "tal/testing.hpp"
#include "stage.hpp"

// Quick view and Info in place of the other panel: the Ctrl+X prefix as in Midnight Commander, a
// view that follows what the active panel points at, the last pointing wins, a shelf item shows
// as poster and card, Tab into the view and back, and the panel under the view waits with its
// state.
namespace {

namespace stdfs = std::filesystem;

using twa::ui::Look;

constexpr talcite::ui::Mods ctrl{.ctrl = true};

// Waits until the panel stands in this folder and has listed its entries.
bool stood(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& where) {
    return awaited(loop, [&one, &where] { return !one.computer() && one.where() == where && !one.entries().empty() && !one.shelving(); });
}

// A folder with two text files and a subfolder; the names tell which row is which.
stdfs::path laid(std::string_view name) {
    const stdfs::path base = nooked(name);

    // Binary mode: on Windows text mode would add `\r` and the size would not be the same.
    stdfs::create_directories(base / "kat");
    std::ofstream{base / "a.txt", std::ios::binary} << "pierwsza treść\n";
    std::ofstream{base / "b.txt", std::ios::binary} << "druga treść\n";

    return base;
}

// Points the panel's table at the entry with this name, as the arrow keys would.
void pointed_at(twa::ui::Panel& one, std::string_view name) {
    for (std::size_t at = 0; at < one.entries().size(); ++at)
        if (one.entries()[at].where.filename() == stdfs::path{name}) one.table()->which(at);
}

// Waits until the text appears somewhere on an 80x24 screen of the panels.
bool seen(talcite::Loop& loop, twa::ui::Panels& one, std::string_view said) {
    return awaited(loop, [&one, said] { return anywhere(one.render({{0, 0}, {80, 24}}), said); });
}

// The image provider of the stb adapter behind a seam.
talcite::Seam<talcite::ImageProvider> imaging() {
    return talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()};
}

// A red 4x2 PNG, the smallest the decoder accepts (the same as in the preview trials).
constexpr std::array<unsigned char, 73> reddish{
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00,
    0x04, 0x00, 0x00, 0x00, 0x02, 0x08, 0x02, 0x00, 0x00, 0x00, 0xf0, 0xca, 0xea, 0x34, 0x00, 0x00, 0x00, 0x10, 0x49,
    0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xfc, 0xcf, 0x80, 0x00, 0x4c, 0x48, 0x6c, 0x06, 0x00, 0x19, 0x35, 0x01, 0x03,
    0xf3, 0x2e, 0xe4, 0x9d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

}

// --- Prefix ---------------------------------------------------------------------------------------

// Ctrl+X Q puts a quick view on the other side, and a second time takes it away; Ctrl+X I gives
// Info. The letter after the prefix does not go to the panel's search, and a foreign key or Esc
// only drops the prefix.
TRIAL("Ctrl+X: Q and I toggle the view on the other side, a foreign key and Esc drop the prefix") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-przedrostek");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(one.prefixed());
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "…"));

    OUGHT(pressed(one, U'q'));
    OUGHT(!one.prefixed());
    OUGHT(one.look(1) == Look::quick);
    OUGHT(one.look(0) == Look::listing);
    SAME(one.left()->search(), std::string{});

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'Q'));
    OUGHT(one.look(1) == Look::listing);

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'i'));
    OUGHT(one.look(1) == Look::info);

    // A foreign key: the prefix goes away, nothing happens, and the letter goes nowhere.
    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'b'));
    OUGHT(!one.prefixed());
    OUGHT(one.look(1) == Look::info);
    SAME(one.left()->search(), std::string{});
    SAME(one.command()->text(), std::string{});

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, talcite::ui::Code::escape));
    OUGHT(!one.prefixed());
    OUGHT(one.look(1) == Look::info);

    // Quick view in place of Info: one view at a time on this side.
    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'q'));
    OUGHT(one.look(1) == Look::quick);

    // Without the prefix a letter goes back to the command line.
    OUGHT(pressed(one, U'b'));
    SAME(one.command()->text(), std::string{"b"});
}

// With a window open, Ctrl+X is not a prefix: the window has its own keys.
TRIAL("Ctrl+X: with a window open there is no prefix") {
    twa::Settings settings;
    twa::ui::Panels one{settings};

    OUGHT(pressed(one, talcite::ui::Code::f1));
    OUGHT(one.modals()->current() != nullptr);

    (void)pressed(one, U'x', ctrl);

    OUGHT(!one.prefixed());
}

// --- Quick view -----------------------------------------------------------------------------------

// The view follows the pointing: a file shows its contents, another file other contents, and a
// folder what it holds, under its name in the frame.
TRIAL("Quick view: follows what the active panel points at") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-szybki");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    pointed_at(*one.left(), "a.txt");

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'q'));

    OUGHT(seen(loop, one, "pierwsza"));
    SAME(one.quick()->where(), base / "a.txt");

    pointed_at(*one.left(), "b.txt");

    OUGHT(seen(loop, one, "druga"));
    OUGHT(!anywhere(one.render({{0, 0}, {80, 24}}), "pierwsza"));

    pointed_at(*one.left(), "kat");

    OUGHT(seen(loop, one, "0 files · 0 folders"));
    SAME(one.quick()->title(), std::string{"kat"});

    // `..` shows nothing, not even a name.
    one.left()->table()->which(0);

    OUGHT(one.quick()->blank());
    SAME(one.quick()->title(), std::string{});
}

// A folder shows how many files and folders it holds, then its size once weighed; one outside any
// library that looks like films also says so, with the key of tidying up.
TRIAL("Quick view: a folder shows what it holds, its size, and whether it looks like films") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-szybki-katalog");

    std::ofstream{base / "kat" / "x.txt", std::ios::binary} << "12345";
    stdfs::create_directories(base / "kat" / "pod");
    std::ofstream{base / "kat" / "pod" / "y.txt", std::ios::binary} << "1234567";

    for (const char* film : {"Heat (1995)", "Alien (1979)", "Solaris (1972)"}) {
        stdfs::create_directories(base / "Filmy" / film);
        std::ofstream{base / "Filmy" / film / (std::string{film} + ".mkv"), std::ios::binary} << "x";
    }

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    pointed_at(*one.left(), "kat");

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'q'));

    OUGHT(seen(loop, one, "1 file · 1 folder"));
    OUGHT(seen(loop, one, "Size: 12"));
    OUGHT(!anywhere(one.render({{0, 0}, {80, 24}}), "Looks like films"));

    pointed_at(*one.left(), "Filmy");

    OUGHT(seen(loop, one, "0 files · 3 folders"));
    OUGHT(seen(loop, one, "Looks like films: 3 items."));
}

// With tidying up offered only from the menu (`shelf.recognize` set to menu), the panels propose
// nothing, and neither does the quick view.
TRIAL("Quick view: no sentence about films when tidying up is only in the menu") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-szybki-bez-propozycji");

    for (const char* film : {"Heat (1995)", "Alien (1979)", "Solaris (1972)"}) {
        stdfs::create_directories(base / "Filmy" / film);
        std::ofstream{base / "Filmy" / film / (std::string{film} + ".mkv"), std::ios::binary} << "x";
    }

    twa::Settings settings;

    settings.set("shelf", "recognize", std::string{"menu"});

    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    pointed_at(*one.left(), "Filmy");

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'q'));

    OUGHT(seen(loop, one, "0 files · 3 folders"));

    settled(loop);

    OUGHT(!anywhere(one.render({{0, 0}, {80, 24}}), "Looks like films"));
}

// A piece of music outside the shelf shows its tags rather than its bytes.
TRIAL("Quick view: a piece of music shows its tags") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto view = std::make_shared<twa::ui::QuickView>(talcite::Seam<talcite::ImageProvider>{}, faked());

    top.children().add(view);

    const stdfs::path file = nooked("twa-szybki-utwor") / "01 - Jeden.mp3";

    std::ofstream{file, std::ios::binary} << id3("Nagrania", "Czesław Niemen", "3/12", "Jednego serca");

    twa::ui::Pointed what;

    talcite::fs::Entry one;

    one.where = file;
    one.kind = talcite::fs::Kind::file;
    one.reach = talcite::fs::Kind::file;

    what.entry = one;

    view->look(what);

    OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {80, 24}}), "Track: 3/12"); }));

    const talcite::Snapshot shown = top.render({{0, 0}, {80, 24}});

    OUGHT(anywhere(shown, "Jednego serca"));
    OUGHT(anywhere(shown, "Czesław Niemen"));
    OUGHT(anywhere(shown, "Album: Nagrania"));
    OUGHT(!view->blank());
}

// Switched off, the view lets go of what it showed: the file and its contents do not stay in memory
// behind a panel that no longer shows them.
TRIAL("Quick view: switched off, it lets go of the file") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-szybki-puszcza");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    pointed_at(*one.left(), "a.txt");

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'q'));

    OUGHT(seen(loop, one, "pierwsza"));
    SAME(one.quick()->where(), base / "a.txt");

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'q'));

    OUGHT(one.quick()->where().empty());
    OUGHT(one.quick()->blank());
    OUGHT(!anywhere(one.render({{0, 0}, {80, 24}}), "pierwsza"));

    // Switched on again, it reads the file anew.
    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'q'));

    OUGHT(seen(loop, one, "pierwsza"));
}

// Fast scrolling: each pointing cancels reading the previous one, and the last one stays.
TRIAL("Quick view: the last pointing wins") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-szybki-ostatnie");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'q'));

    for (int round = 0; round < 5; ++round) {
        pointed_at(*one.left(), "a.txt");
        pointed_at(*one.left(), "b.txt");
    }

    OUGHT(seen(loop, one, "druga"));

    settled(loop);

    SAME(one.quick()->where(), base / "b.txt");
    OUGHT(!anywhere(one.render({{0, 0}, {80, 24}}), "pierwsza"));
}

// A file that cannot be opened: a message inside, no window, since the view follows the pointing
// and a window would pop up just from scrolling.
TRIAL("Quick view: a file that cannot be opened gives a message instead of a window") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto view = std::make_shared<twa::ui::QuickView>();

    top.children().add(view);

    twa::ui::Pointed what;

    talcite::fs::Entry gone;

    gone.where = nooked("twa-szybki-brak") / "nie-ma.txt";
    gone.kind = talcite::fs::Kind::file;
    gone.reach = talcite::fs::Kind::file;

    what.entry = gone;

    view->look(what);

    OUGHT(awaited(loop, [&view] { return view->blank(); }));
    OUGHT(anywhere(top.render({{0, 0}, {60, 10}}), "Cannot open"));
}

// A shelf item: the card as text (title with year, kind, traits, plot as a paragraph) with the
// poster above it.
TRIAL("Quick view: a shelf item is a poster and a card") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const stdfs::path base = nooked("twa-szybki-polka");
    const stdfs::path folder = base / "Heat (1995)";

    stdfs::create_directories(folder);

    {
        std::ofstream poster{folder / "poster.png", std::ios::binary};

        for (const unsigned char one : reddish) poster.put(static_cast<char>(one));
    }

    const auto view = std::make_shared<twa::ui::QuickView>(imaging());

    top.children().add(view);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Heat";
    film.card.identity.years.from = 1995;
    film.card.description.set(twa::shelf::Trait::director, std::vector<std::string>{"Michael Mann"});
    film.card.description.set(twa::shelf::Trait::plot, std::string{"Złodziej i policjant."});
    film.path = folder;
    film.poster = folder / "poster.png";

    twa::ui::Pointed what;

    what.item = film;

    view->look(what);

    OUGHT(view->carded());

    const talcite::Snapshot shown = top.render({{0, 0}, {60, 30}});

    OUGHT(anywhere(shown, "Heat (1995)"));
    OUGHT(anywhere(shown, "Michael Mann"));
    OUGHT(anywhere(shown, "Złodziej i policjant."));

    OUGHT(awaited(loop, [&view, &top] {
        (void)top.render({{0, 0}, {60, 30}});

        return view->poster()->held() && !view->poster()->busy();
    }));

    // The same item with a different card: the text is rewritten, and the poster stays.
    film.card.description.set(twa::shelf::Trait::plot, std::string{"Inna fabuła."});
    what.item = film;

    view->look(what);

    OUGHT(anywhere(top.render({{0, 0}, {60, 30}}), "Inna fabuła."));
    OUGHT(view->poster()->held());
}

// Without a poster the card takes the whole room; without an image seam nobody reads the poster.
TRIAL("Quick view: an item without a poster shows the card alone") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto view = std::make_shared<twa::ui::QuickView>();

    top.children().add(view);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Ronin";
    film.card.identity.years.from = 1998;
    film.path = "/dom/Ronin (1998)";
    film.poster = "/dom/Ronin (1998)/poster.jpg";

    twa::ui::Pointed what;

    what.item = film;

    view->look(what);

    OUGHT(view->carded());
    OUGHT(!view->poster()->held());
    OUGHT(anywhere(top.render({{0, 0}, {60, 10}}), "Ronin (1998)"));
}

// The quick view asks the disk only once the cursor has rested on a thing, as Info does: a folder
// says it is being read, and the arrows passing over it in that time send nothing to the disk; a
// shelf item shows its card at once and reads its poster after the pause.
TRIAL("Quick view: the disk is asked only after the cursor rests") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const stdfs::path base = laid("twa-szybki-postoj");

    {
        std::ofstream poster{base / "kat" / "poster.png", std::ios::binary};

        for (const unsigned char one : reddish) poster.put(static_cast<char>(one));
    }

    const auto view = std::make_shared<twa::ui::QuickView>(imaging());

    top.children().add(view);

    std::optional<talcite::fs::Entry> got;

    (void)outcome(loop, talcite::fs::entry(base / "kat").then([&got](talcite::fs::Entry one) { got = one; }));

    twa::ui::Pointed what;

    what.entry = got;
    what.folder = base;

    // Runs the loop for the time the cursor would pass by, well under the pause.
    const auto passing = [&loop] {
        const auto from = std::chrono::steady_clock::now();

        (void)awaited(loop, [from] { return std::chrono::steady_clock::now() - from >= std::chrono::milliseconds{100}; });
    };

    view->look(what);
    passing();

    OUGHT(anywhere(top.render({{0, 0}, {60, 20}}), "Reading"));
    OUGHT(awaited(loop, [&top] { return anywhere(top.render({{0, 0}, {60, 20}}), "1 file · 0 folders"); }));

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Heat";
    film.path = base / "kat";
    film.poster = base / "kat" / "poster.png";

    what.item = film;

    view->look(what);
    passing();

    OUGHT(anywhere(top.render({{0, 0}, {60, 20}}), "Heat"));
    OUGHT(!view->poster()->held());
    OUGHT(awaited(loop, [&view, &top] {
        (void)top.render({{0, 0}, {60, 20}});

        return view->poster()->held();
    }));
}

// --- Info -----------------------------------------------------------------------------------------

// Info about a file: the name, the size exactly and in the short notation, the modification time;
// the volume and how the text is written come later from the pool.
TRIAL("Info: the file and its volume") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-info");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    pointed_at(*one.left(), "a.txt");

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'i'));

    const std::string& text = one.info()->text();

    OUGHT(text.find("a.txt") != std::string::npos);
    OUGHT(text.find("17 B") != std::string::npos);
    OUGHT(text.find("Modified") != std::string::npos);

    OUGHT(awaited(loop, [&one] { return one.info()->text().find("File system") != std::string::npos; }));
    OUGHT(one.info()->text().find("Free space") != std::string::npos);
    OUGHT(seen(loop, one, "Info"));

    // The file is text, so Info says how it is written: UTF-8, one line ending with LF, two words,
    // two characters outside ASCII.
    OUGHT(awaited(loop, [&one] { return one.info()->text().find("UTF-8") != std::string::npos; }));
    OUGHT(one.info()->text().find("LF (Unix)") != std::string::npos);
    OUGHT(one.info()->text().find("ć ś") != std::string::npos);

    // The volume is the root the file lies on, not the file itself.
    {
        const std::string& all = one.info()->text();
        const std::size_t from = all.find("Volume");
        const std::string volume = from == std::string::npos ? std::string{} : all.substr(from, all.find('\n', from) - from);

        OUGHT(!volume.empty());
        OUGHT(volume.find("a.txt") == std::string::npos);
    }

#ifndef _WIN32
    OUGHT(one.info()->text().find("rw") != std::string::npos);
#endif

    pointed_at(*one.left(), "b.txt");

    OUGHT(one.info()->text().find("b.txt") != std::string::npos);
    OUGHT(one.info()->text().find("a.txt") == std::string::npos);
}

#ifndef _WIN32
// A file in Info names its owner and group as the system knows them, not by their numbers, once the
// names came from the pool.
TRIAL("Info: a file names its owner and group") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto view = std::make_shared<twa::ui::InfoView>(twa::codecs::Readers{}, talcite::Seam<talcite::ImageProvider>{});

    top.children().add(view);

    talcite::fs::Entry entry;

    entry.where = "/etc/hostname";
    entry.kind = talcite::fs::Kind::file;
    entry.reach = talcite::fs::Kind::file;
    entry.owner = 0;
    entry.group = 0;

    twa::ui::Pointed what;

    what.entry = entry;

    view->look(what);

    OUGHT(awaited(loop, [&view] { return view->text().find("root / root") != std::string::npos; }));
}
#endif

// A shelf item in Info: the folder, then the item with its title and what it is made of.
TRIAL("Info: a shelf item shows its folder, its title and its contents") {
    talcite::Loop loop;
    talcite::ui::Root top;

    const auto view = std::make_shared<twa::ui::InfoView>(twa::codecs::Readers{}, talcite::Seam<talcite::ImageProvider>{});

    top.children().add(view);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Heat";
    film.path = "/dom/Heat";
    film.cuts.push_back(twa::shelf::Cut{});
    film.cuts.push_back(twa::shelf::Cut{"Director's Cut", {}});
    film.extras.push_back(twa::shelf::Extra{});

    talcite::fs::Entry entry;

    entry.where = film.path;
    entry.kind = talcite::fs::Kind::folder;

    twa::ui::Pointed what;

    what.entry = entry;
    what.item = film;
    what.state = "Film 1995";

    view->look(what);

    OUGHT(view->text().find("Folder") != std::string::npos);
    OUGHT(view->text().find("Heat") < view->text().find("Folder"));
    OUGHT(view->text().find("Director's Cut") != std::string::npos);
    OUGHT(view->text().find("Extras: 1") != std::string::npos);

    settled(loop);
}

// A shelf item's head in Info stands beside its poster, in the upper left corner, once the poster
// came; what follows the head begins under the poster.
TRIAL("Info: a shelf item's head stands beside its poster") {
    talcite::Loop loop;
    talcite::ui::Root top;

    top.skin(twa::skins::read("mono").get());
    top.unicode(true);

    const stdfs::path folder = nooked("twa-info-plakat") / "Heat (1995)";

    stdfs::create_directories(folder);

    {
        std::ofstream poster{folder / "poster.png", std::ios::binary};

        for (const unsigned char one : reddish) poster.put(static_cast<char>(one));
    }

    const auto view = std::make_shared<twa::ui::InfoView>(twa::codecs::Readers{}, imaging());

    top.children().add(view);

    twa::shelf::Item film;

    film.card.identity.kind = twa::shelf::Kind::movie;
    film.card.identity.title = "Heat";
    film.card.description.set(twa::shelf::Trait::director, std::vector<std::string>{"Michael Mann"});
    film.card.description.set(twa::shelf::Trait::plot, std::string{"Złodziej i policjant."});
    film.path = folder;
    film.poster = folder / "poster.png";

    twa::ui::Pointed what;

    what.item = film;

    view->look(what);

    OUGHT(awaited(loop, [&] {
        const talcite::Snapshot shown = top.render({{0, 0}, {100, 40}});

        const std::size_t at = row(shown, "Michael Mann").find("Directors");

        return at != std::string::npos && at > 20;
    }));

    const talcite::Snapshot shown = top.render({{0, 0}, {100, 40}});
    const std::string head = row(shown, "Heat");

    OUGHT(head.find("Heat") != std::string::npos && head.find("Heat") > 20);
    OUGHT(read(shown, 1).find("Heat") == std::string::npos);
    OUGHT(row(shown, "Złodziej").find("Złodziej") < 8);

    settled(loop);
}

// --- Sides, focus and menu ------------------------------------------------------------------------

// Tab next to a view moves the focus into the view, and a second Tab goes back to the panel.
TRIAL("View: Tab into the view and back") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-tab");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);

    OUGHT(stood(loop, *one.left(), base));

    pointed_at(*one.left(), "a.txt");

    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'q'));
    OUGHT(seen(loop, one, "pierwsza"));

    OUGHT(pressed(one, talcite::ui::Code::tab));
    OUGHT(!one.left()->table()->focused());
    OUGHT(one.active() == one.left());

    OUGHT(pressed(one, talcite::ui::Code::tab));
    OUGHT(one.left()->table()->focused());

    // Ctrl+X Q with the focus in the view also takes it away, and the focus returns to the panel.
    OUGHT(pressed(one, talcite::ui::Code::tab));
    OUGHT(pressed(one, U'x', ctrl));
    OUGHT(pressed(one, U'q'));
    OUGHT(one.look(1) == Look::listing);
    OUGHT(one.left()->table()->focused());
}

// The "Left" → "Quick view" menu with the left panel active: the left side becomes a view of the
// right panel, and the focus moves to the right one. "File listing" brings the panel back with its
// folder.
TRIAL("View: from the side menu, and the panel under the view waits with its folder") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-menu-widok");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.left(), base);
    one.visit(one.right(), base / "kat");

    OUGHT(stood(loop, *one.left(), base));
    OUGHT(awaited(loop, [&one, &base] { return one.right()->where() == base / "kat"; }));

    auto* quick = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[0]->children()[3].get());
    auto* listing = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus()[0]->children()[2].get());

    OUGHT(quick != nullptr && listing != nullptr);

    if (quick == nullptr || listing == nullptr) return;

    quick->pick();

    OUGHT(one.look(0) == Look::quick);
    OUGHT(one.active() == one.right());
    OUGHT(one.right()->table()->focused());

    listing->pick();

    OUGHT(one.look(0) == Look::listing);
    SAME(one.left()->where(), base);
    OUGHT(anywhere(one.render({{0, 0}, {80, 24}}), "a.txt"));

    // There is one view at a time: Info on the right, then a quick view from the left menu; the
    // right side goes back to the listing, and the focus is on it.
    one.left()->table()->focus();
    one.look(1, Look::info);

    OUGHT(one.look(1) == Look::info);

    quick->pick();

    OUGHT(one.look(0) == Look::quick);
    OUGHT(one.look(1) == Look::listing);
    OUGHT(one.right()->table()->focused());
}

// Alt+F1 on a side with a view brings the panel back and gives it the focus, since "This computer"
// has to be visible.
TRIAL("View: Alt+F1 brings back the left panel") {
    talcite::Loop loop;

    const stdfs::path base = laid("twa-altf1-widok");

    twa::Settings settings;
    twa::ui::Panels one{settings};

    one.visit(one.right(), base);

    OUGHT(awaited(loop, [&one, &base] { return one.right()->where() == base; }));

    one.right()->table()->focus();
    one.look(0, Look::info);

    OUGHT(one.look(0) == Look::info);

    OUGHT(pressed(one, talcite::ui::Code::f1, talcite::ui::Mods{.alt = true}));

    OUGHT(one.look(0) == Look::listing);
    OUGHT(one.left()->table()->focused());
}
