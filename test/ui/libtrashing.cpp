#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/desktop.hpp"
#include "tal/document.hpp"
#include "tal/fs.hpp"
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
#include "folder.hpp"
#include "forms.hpp"
#include "item.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "trashledger.hpp"

// The trash of a library (`.twa/trash`) as a card like the system's trash: its ledger, which keeps
// where what was put aside came from; Library › Trash… beside the active card; what it holds by the
// names things had, where from, when, past the library's days in warning; given back where it was
// (what stands there put aside in turn), taken back with Ctrl+Z, given back elsewhere when its
// place is not known, removed for good and emptied.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Operation;
using twa::trial::Desk;

// The library of films /Filmy on the disk of `desk`, a film with its description in it.
void shelve(Desk& desk) {
    desk.make_folder("/Filmy/Heat (1995)");
    desk.write_file("/Filmy/Heat (1995)/Heat (1995).mkv", "h");
    desk.write_file("/Filmy/Heat (1995)/Heat (1995).nfo", "old");
    tal::wait(desk.loop, twa::found_library(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, twa::Library{}));
}

// The text of the file `where` on the disk of `desk`, empty when there is none.
std::string text_at(Desk& desk, const std::string& where) {
    const std::optional<tal::Bytes> bytes = tal::wait(desk.loop, desk.memory->read(Path{where}));

    return bytes ? tal::text::of(*bytes) : std::string{};
}

// Whether something stands at `where` on the disk of `desk`.
bool there(Desk& desk, const std::string& where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).has_value(); }

// The description of the film in /Filmy written anew as `content`, the one there was put aside
// (`replaced`); where it went.
Path describe_anew(Desk& desk, const std::string& content) {
    const std::vector<Operation::Trace> steps =
        tal::wait(desk.loop, twa::replaced(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}, Path{"/Filmy/Heat (1995)/Heat (1995).nfo"}, tal::bytes(content), {}));

    return steps.front().to;
}

// What the trash of /Filmy holds under the name `name` it had, among `held`.
const tal::fs::Binned* held_as(const std::vector<tal::fs::Binned>& held, const std::string& name) {
    for (const tal::fs::Binned& one : held)
        if (one.trashed.from.name() == name) return &one;

    return nullptr;
}

// A screen over the disk of `desk`, home at /Filmy, in two columns, shown on `scene`.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()), desk_(desk), scene_(scene) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<twa::Screen>(tal::Port<tal::fs::Files>{desk.memory}, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes},
                                               tal::Port<tal::Desktop>{desk.desktop}, Path{"/Filmy"}, std::nullopt, twa::trial::settings_of(desk));
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        settle();
        screen->workspace().lay("cols2");
        settle();
    }

    // Settles the loop of the desk and then the scene, twice.
    void settle() const {
        QUIETED(desk_.loop);
        scene_.wait(0ms);
        QUIETED(desk_.loop);
        scene_.wait(0ms);
    }

    // Library › Trash… from the folder card of the first pane; the card it opens, active.
    [[nodiscard]] FolderCard* open_trash() const {
        screen->workspace().activate(*screen->workspace().panes()[0]);
        settle();
        screen->refresh_commands();
        OUGHT(screen->commands().find("library-trash")->enabled());
        screen->commands().find("library-trash")->run();
        settle();

        return dynamic_cast<FolderCard*>(screen->workspace().active()->card());
    }

    // The text of the cell `column` of the row named `name` of `card` (as the card names rows).
    [[nodiscard]] static tal::Entry cell(const FolderCard& card, const std::string& name, std::size_t column) {
        const std::vector<std::string> names = card.names();

        for (std::size_t row = 0; row < names.size(); ++row)
            if (names[row] == name) return card.rows()->entry(row, column);

        OUGHT(false);

        return {};
    }

    tal::Document document;
    tal::Layers* layers = nullptr;
    std::shared_ptr<twa::Screen> screen;

private:
    Desk& desk_;
    Scene& scene_;
};

}

// The names of a library's trash: its folder (and the library it is of), the moment a name says
// and the name a thing had. What is put aside is noted in the ledger first, where it came from
// relative to the library; the trash then tells each thing by the name it had, where it was and
// when it went, a folder by all it holds; one the ledger does not know only by that name, which
// cannot go back. A later note forgets the names the trash no longer holds; nothing is noted for
// a place outside a library's trash, nor for one within it.
TRIAL("Library trash: the ledger keeps where what was put aside came from") {
    Desk desk;
    const tal::Port<tal::fs::Files> files{desk.memory};

    shelve(desk);

    SAME(twa::library_of_trash(Path{"/Filmy/.twa/trash"}), std::optional<Path>{Path{"/Filmy"}});
    OUGHT(!twa::library_of_trash(Path{"/Filmy/.twa"}));
    OUGHT(!twa::library_of_trash(Path{"/Filmy/trash"}));
    SAME(twa::library_of_aside(Path{"/Filmy/.twa/trash/x"}), std::optional<Path>{Path{"/Filmy"}});
    SAME(twa::named_before("20261129-153012-417-was-Heat (1995).nfo"), std::string{"Heat (1995).nfo"});
    SAME(twa::named_before("20261129-153012-417-now-x"), std::string{"20261129-153012-417-now-x"});
    SAME(twa::named_before("poster.jpg"), std::string{"poster.jpg"});
    SAME(twa::stamped_at("20200101-120000-250-was-x"), std::optional{std::chrono::system_clock::time_point{std::chrono::sys_days{std::chrono::year{2020} / 1 / 1} + 12h + 250ms}});
    OUGHT(!twa::stamped_at("20200101-126000-000-was-x"));
    OUGHT(!twa::stamped_at("poster.jpg"));

    const Path kept = describe_anew(desk, "new");

    desk.write_file("/Filmy/.twa/trash/20200101-120000-000-was-poster.jpg", "pp");
    desk.make_folder("/Filmy/.twa/trash/20200102-120000-000-was-Sezon 01");
    desk.write_file("/Filmy/.twa/trash/20200102-120000-000-was-Sezon 01/E01.mkv", "abc");
    desk.write_file("/Filmy/.twa/trash/20200102-120000-000-was-Sezon 01/E02.mkv", "de");

    const std::vector<tal::fs::Binned> held = tal::wait(desk.loop, twa::held_aside(files, Path{"/Filmy"}));

    SAME(held.size(), std::size_t{3});

    const tal::fs::Binned* nfo = held_as(held, "Heat (1995).nfo");
    const tal::fs::Binned* poster = held_as(held, "poster.jpg");
    const tal::fs::Binned* season = held_as(held, "Sezon 01");

    OUGHT(nfo != nullptr && poster != nullptr && season != nullptr);
    SAME(nfo->trashed.from.text(), Path{"/Filmy/Heat (1995)/Heat (1995).nfo"}.text());
    SAME(nfo->trashed.kept.text(), kept.text());
    OUGHT(twa::restorable(*nfo));
    SAME(text_at(desk, kept.text()), std::string{"old"});
    OUGHT(text_at(desk, twa::trash_ledger(Path{"/Filmy"}).text()).find("\"Heat (1995)/Heat (1995).nfo\"") != std::string::npos);
    OUGHT(!twa::restorable(*poster));
    SAME(poster->thrown, std::chrono::system_clock::time_point{std::chrono::sys_days{std::chrono::year{2020} / 1 / 1} + 12h});
    SAME(season->entry.size, std::uint64_t{5});

    desk.remove(kept.text());
    tal::wait(desk.loop, twa::note_aside(files, Path{"/Filmy/Inne.mkv"}, Path{"/Filmy/.twa/trash/20200103-120000-000-was-Inne.mkv"}));
    tal::wait(desk.loop, twa::note_aside(files, Path{"/Filmy/Obce.mkv"}, Path{"/Filmy/Obce (2).mkv"}));
    tal::wait(desk.loop, twa::note_aside(files, Path{"/Filmy/.twa/trash/y"}, Path{"/Filmy/.twa/trash/20200104-120000-000-was-y"}));

    const std::string ledger = text_at(desk, twa::trash_ledger(Path{"/Filmy"}).text());

    OUGHT(ledger.find("Heat (1995).nfo") == std::string::npos);
    OUGHT(ledger.find("\"Inne.mkv\"") != std::string::npos);
    OUGHT(ledger.find("Obce") == std::string::npos);
    OUGHT(ledger.find("was-y") == std::string::npos);
}

// Library › Trash… opens the trash of the library of the active card beside it, the newest first,
// titled by the library: each thing by the name it had, where from under the library's name ("—"
// when its ledger does not know), when, what lies there past the library's days in warning and
// counted at the foot; ".." leads to the library. Enter gives a thing back where it was, what
// stands there put aside in turn; Ctrl+Z takes it back. One whose place is not known cannot be
// restored: Enter asks where to instead.
TRIAL("Library trash: shown beside as a trash, given back, taken back") {
    Desk desk;
    Scene scene{{.screen = {200, 40}}};

    shelve(desk);

    const Path kept = describe_anew(desk, "new");

    desk.write_file("/Filmy/.twa/trash/20200101-120000-000-was-poster.jpg", "pp");

    Shown shown{desk, scene};

    FolderCard* card = shown.open_trash();

    OUGHT(card != nullptr && card->in_library_trash());
    OUGHT(shown.screen->workspace().active() == shown.screen->workspace().panes()[1]);
    SAME(card->title(), twa::said::folder::library_trash("Filmy"));
    SAME(card->names().size(), std::size_t{3});
    SAME(card->names()[1], std::string{kept.name()});
    SAME(Shown::cell(*card, std::string{kept.name()}, 0).text, std::string{"Heat (1995).nfo"});
    SAME(Shown::cell(*card, std::string{kept.name()}, 1).text, std::string{"Filmy/Heat (1995)"});
    SAME(Shown::cell(*card, std::string{kept.name()}, 0).part, std::string{});
    SAME(Shown::cell(*card, "20200101-120000-000-was-poster.jpg", 0).text, std::string{"poster.jpg"});
    SAME(Shown::cell(*card, "20200101-120000-000-was-poster.jpg", 1).text, std::string{"—"});
    SAME(Shown::cell(*card, "20200101-120000-000-was-poster.jpg", 0).part, std::string{"warn"});
    SAME(Shown::cell(*card, "20200101-120000-000-was-poster.jpg", 2).part, std::string{"warn"});
    SAME(card->aged_count(), std::size_t{1});
    OUGHT(scene.where(twa::said::folder::aged(1, "1", "30")).has_value());
    OUGHT(scene.where(twa::said::folder::restore()).has_value());

    card->point("20200101-120000-000-was-poster.jpg");
    shown.settle();

    shown.screen->refresh_commands();

    OUGHT(!shown.screen->commands().find("restore")->enabled());
    OUGHT(shown.screen->commands().find("restore-to")->enabled());

    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(card->sending().has_value() && card->sending()->what == twa::Sent::restore);
    SAME(card->outcomes().size(), std::size_t{1});
    OUGHT(there(desk, "/Filmy/.twa/trash/20200101-120000-000-was-poster.jpg"));

    scene.press(Key{Code::escape});
    shown.settle();
    card->point(kept.name());
    shown.settle();
    shown.screen->refresh_commands();

    OUGHT(shown.screen->commands().find("restore")->enabled());

    scene.press(Key{Code::enter});
    shown.settle();

    const std::shared_ptr<Operation> restoring = shown.screen->operations().all().back();

    OUGHT(restoring->kind() == Operation::Kind::restore);
    OUGHT(restoring->question().has_value());

    scene.press(Key{static_cast<char32_t>(twa::said::forms::answers::replace::key())});
    shown.settle();

    SAME(text_at(desk, "/Filmy/Heat (1995)/Heat (1995).nfo"), std::string{"old"});
    OUGHT(!there(desk, kept.text()));

    const std::vector<tal::fs::Binned> held = tal::wait(desk.loop, twa::held_aside(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"}));
    const tal::fs::Binned* again = held_as(held, "Heat (1995).nfo");

    OUGHT(again != nullptr && twa::restorable(*again));
    SAME(text_at(desk, again->trashed.kept.text()), std::string{"new"});
    SAME(card->names().size(), std::size_t{3});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    shown.settle();
    SAME(text_at(desk, "/Filmy/Heat (1995)/Heat (1995).nfo"), std::string{"new"});
    SAME(text_at(desk, kept.text()), std::string{"old"});
    OUGHT(twa::restorable(*held_as(tal::wait(desk.loop, twa::held_aside(tal::Port<tal::fs::Files>{desk.memory}, Path{"/Filmy"})), "Heat (1995).nfo")));

    card->up();
    shown.settle();

    OUGHT(card->folder().same(Path{"/Filmy"}));
}

// Del removes a thing of a library's trash for good after asking; "Empty the trash" asks as the
// library's trash and removes all it holds.
TRIAL("Library trash: removed for good and emptied, each after asking") {
    Desk desk;
    Scene scene{{.screen = {200, 40}}};

    shelve(desk);

    const Path kept = describe_anew(desk, "new");

    desk.write_file("/Filmy/.twa/trash/20200101-120000-000-was-poster.jpg", "pp");
    desk.write_file("/Filmy/.twa/trash/20200101-130000-000-was-fanart.jpg", "fff");

    Shown shown{desk, scene};
    FolderCard* card = shown.open_trash();

    OUGHT(card != nullptr);

    card->point("20200101-120000-000-was-poster.jpg");
    shown.settle();
    scene.press(Key{Code::remove});
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::forms::erase_title()).has_value());

    scene.press(Key{Code::tab, Mods{.shift = true}});
    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(!there(desk, "/Filmy/.twa/trash/20200101-120000-000-was-poster.jpg"));
    SAME(card->names().size(), std::size_t{3});

    shown.screen->commands().find("empty-trash")->run();
    scene.wait(0ms);

    OUGHT(scene.where(twa::said::forms::empty_library_title()).has_value());
    OUGHT(scene.where(twa::said::forms::empty_said(2, "2", tal::text::size(6))).has_value());

    scene.press(Key{Code::tab, Mods{.shift = true}});
    scene.press(Key{Code::enter});
    shown.settle();

    OUGHT(!there(desk, kept.text()));
    OUGHT(!there(desk, "/Filmy/.twa/trash/20200101-130000-000-was-fanart.jpg"));
    SAME(card->names().size(), std::size_t{1});
}
