#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/archive.hpp"
#include "tal/bytes.hpp"
#include "tal/clipboard.hpp"
#include "tal/document.hpp"
#include "tal/elevation.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "archiving.hpp"
#include "desk.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "lockform.hpp"
#include "operations.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "workspace.hpp"

// Archives on the screen: a tar (which tal reads itself) entered from its folder as a folder, its
// members with their sizes and the reason one cannot be unpacked, nothing changed inside it; copied
// out through the queue in one pass, said as unpacking; unpacked whole from the menu of the
// archive, here and into a folder of its name; and a file of it opened from the folder aside.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Path;
using tal::testing::Scene;
using twa::FolderCard;
using twa::Operation;
using twa::Screen;
using twa::trial::Desk;

// One entry of a tar: its name (a folder's ends with "/") and what it holds.
struct Stored {
    std::string name;
    std::string text;
};

// A tar of `entries`, ustar headers written here byte by byte, each changed at the same second.
std::string tarred(const std::vector<Stored>& entries) {
    std::string made;

    const auto octal = [](std::string& header, std::size_t at, std::size_t width, unsigned long long value) {
        std::string digits(width - 1, '0');

        for (std::size_t place = width - 1; place-- > 0 && value > 0; value /= 8) digits[place] = static_cast<char>('0' + value % 8);

        header.replace(at, width - 1, digits);
    };

    for (const Stored& one : entries) {
        const bool folder = !one.name.empty() && one.name.back() == '/';
        std::string header(512, '\0');

        header.replace(0, one.name.size(), one.name);
        octal(header, 100, 8, folder ? 0755 : 0644);
        octal(header, 108, 8, 0);
        octal(header, 116, 8, 0);
        octal(header, 124, 12, one.text.size());
        octal(header, 136, 12, 1700000000);
        header[156] = folder ? '5' : '0';
        header.replace(257, 6, std::string{"ustar\0", 6});
        header.replace(263, 2, "00");
        header.replace(148, 8, "        ");

        unsigned long long sum = 0;

        for (const char byte : header) sum += static_cast<unsigned char>(byte);

        octal(header, 148, 7, sum);
        made += header + one.text + std::string((512 - one.text.size() % 512) % 512, '\0');
    }

    return made + std::string(1024, '\0');
}

// A home with a tar of a folder with a file, a file, and a file named to climb out of it.
void furnish(Desk& desk) {
    desk.write_file("/home/pack.tar", tarred({{"films/", ""}, {"films/kino.txt", "Poirot"}, {"notes.txt", "Hastings"}, {"../evil.txt", "e"}}));
    desk.write_file("/home/b.txt", "bee");
    desk.make_folder("/tmp");
}

// A screen over the memory of `desk` seen through the overlay of archives, home at /home, shown on
// `scene` with the focus in its pane.
struct Shown {
    Shown(Desk& desk, Scene& scene) : document(scene.time()), files(std::make_shared<tal::fs::Archives>(tal::Port<tal::fs::Files>{desk.memory})) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(files, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes}, tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begin();
        QUIETED(desk.loop);
        scene.wait(0ms);
    }

    // The folder card shown in the first pane.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes().front()->card()); }

    tal::Document document;
    tal::Port<tal::fs::Files> files;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;
};

// Settles the loop of `desk` and then the scene.
void settle(Desk& desk, Scene& scene) {
    QUIETED(desk.loop);
    scene.wait(0ms);
    QUIETED(desk.loop);
}

// The row of `card` named `name`, or none.
std::optional<std::size_t> row_named(const FolderCard& card, const std::string& name) {
    const std::vector<std::string> names = card.names();
    const auto found = std::find(names.begin(), names.end(), name);

    return found == names.end() ? std::nullopt : std::optional<std::size_t>{static_cast<std::size_t>(found - names.begin())};
}

// The text of the cell `column` of the row `row` of `card`.
std::string cell(const FolderCard& card, std::size_t row, std::size_t column) { return card.rows()->entry(row, column).text; }

// The text of the file `where` on the disk of `desk`, or none.
std::optional<std::string> text_at(Desk& desk, const char* where) {
    const std::optional<tal::Bytes> read = tal::wait(desk.loop, desk.memory->read(Path{where}));

    return read ? std::optional<std::string>{tal::text::of(*read)} : std::nullopt;
}

}

// Enter on a tar goes in as into a folder: the archive's members with their sizes (a folder's what
// it holds, at once, with no "Folder sizes" to ask for it; a member's path as text goes through the
// archive), the day of the change and, for the one whose name climbs out of it, why it cannot be
// unpacked (its name in the part "cut"); "Unpack…" at the foot. A tar is written by tal, so the
// commands that change it are on, packing off; ".." leads back to its folder, the cursor on the
// archive.
TRIAL("Archives: a tar entered like a folder, its members and what cannot be unpacked") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    OUGHT(twa::archive_named(Path{"/home/pack.tar"}));
    OUGHT(twa::within_archive(Path{"/home/pack.tar/films"}));
    OUGHT(!twa::within_archive(Path{"/home/pack.tar"}));
    SAME(twa::archive_stem(Path{"/home/Pack.Tar.GZ"}), std::string{"Pack"});

    card.point("pack.tar");
    scene.wait(0ms);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(card.in_archive());
    OUGHT(!card.in_folder());
    SAME(card.folder(), Path{"/home/pack.tar"});

    const std::optional<std::size_t> notes = row_named(card, "notes.txt");
    const std::optional<std::size_t> evil = row_named(card, "evil.txt");

    OUGHT(notes.has_value() && evil.has_value() && row_named(card, "films").has_value());
    SAME(cell(card, *notes, 1), tal::text::size(8));
    SAME(cell(card, *notes, 4), std::string{});
    SAME(cell(card, *evil, 4), "⊘ " + twa::said::archive::unsafe());
    SAME(card.rows()->entry(*evil, 0).part, std::string{"cut"});
    SAME(card.refused_count(), std::size_t{1});
    SAME(card.unpacked_size(), std::uint64_t{15});
    SAME(cell(card, *row_named(card, "films"), 1), tal::text::size(6));

    card.point("notes.txt");
    shown.screen->commands().find("copy-path")->run();
    settle(desk, scene);

    SAME(desk.clipboard->held, std::optional<std::string>{Path{"/home/pack.tar/notes.txt"}.system_text()});
    OUGHT(scene.where(twa::said::archive::unpack()).has_value());
    OUGHT(scene.where(twa::said::archive::packed()).has_value());
    OUGHT(card.archive_writable());

    shown.screen->refresh_commands();

    OUGHT(shown.screen->commands().find("unpack-to")->enabled());
    OUGHT(!shown.screen->commands().find("unpack-here")->enabled());
    OUGHT(!shown.screen->commands().find("pack")->enabled());
    OUGHT(!shown.screen->commands().find("folder-sizes")->enabled());
    OUGHT(!shown.screen->commands().find("edit")->enabled());
    OUGHT(!shown.screen->commands().find("file-new")->enabled());
    OUGHT(shown.screen->commands().find("trash")->enabled());
    OUGHT(shown.screen->commands().find("copy-to")->enabled());

    card.up();
    settle(desk, scene);

    SAME(card.folder(), Path{"/home"});
    OUGHT(!card.in_archive());
    SAME(card.names()[card.cursor()], std::string{"pack.tar"});
    OUGHT(!scene.where(twa::said::archive::unpack()).has_value());
}

// Entries of an archive copied out go through the queue as unpacking, in one pass through the
// archive: a folder with what it holds and a file, the member that cannot be unpacked skipped and
// said so; Ctrl+Z takes the copies back.
TRIAL("Archives: copied out through the queue as unpacking, a refused member skipped") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);
    desk.make_folder("/home/out");

    Shown shown{desk, scene};
    const std::vector<tal::fs::Entry> inside = tal::wait(desk.loop, shown.files->list(Path{"/home/pack.tar"}));
    const std::shared_ptr<Operation> unpacking = shown.screen->operations().add(Operation::Kind::copy, shown.files, inside, Path{"/home/out"});

    OUGHT(unpacking->unpacking());
    SAME(twa::described(*unpacking), twa::said::operations::unpack(3, "3", Path{"/home/out"}.text()));

    settle(desk, scene);

    SAME(unpacking->stage(), twa::Stage::done);
    SAME(text_at(desk, "/home/out/films/kino.txt"), std::optional<std::string>{"Poirot"});
    SAME(text_at(desk, "/home/out/notes.txt"), std::optional<std::string>{"Hastings"});
    OUGHT(!text_at(desk, "/home/out/evil.txt").has_value());
    SAME(unpacking->skipped().size(), std::size_t{1});
    SAME(unpacking->traces().size(), std::size_t{2});
    SAME(unpacking->bytes(), unpacking->size());

    scene.press(Key{U'z', tal::Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(!text_at(desk, "/home/out/notes.txt").has_value());
    OUGHT(!text_at(desk, "/home/out/films/kino.txt").has_value());
}

// "Unpack here" puts everything the archive holds into its folder, and "Unpack to its folder"
// into a folder of its name, made there.
TRIAL("Archives: unpacked here and into a folder of its name from the menu of the archive") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    card.point("b.txt");
    settle(desk, scene);
    shown.screen->refresh_commands();

    OUGHT(!shown.screen->commands().find("unpack-named")->enabled());

    card.point("pack.tar");
    settle(desk, scene);
    shown.screen->refresh_commands();

    OUGHT(shown.screen->commands().find("unpack-named")->enabled());
    OUGHT(shown.screen->commands().find("unpack-to")->enabled());

    shown.screen->commands().find("unpack-named")->run();
    settle(desk, scene);

    SAME(text_at(desk, "/home/pack/notes.txt"), std::optional<std::string>{"Hastings"});
    SAME(text_at(desk, "/home/pack/films/kino.txt"), std::optional<std::string>{"Poirot"});

    card.point("pack.tar");
    settle(desk, scene);
    shown.screen->refresh_commands();
    shown.screen->commands().find("unpack-here")->run();
    settle(desk, scene);

    SAME(text_at(desk, "/home/notes.txt"), std::optional<std::string>{"Hastings"});
    SAME(text_at(desk, "/home/films/kino.txt"), std::optional<std::string>{"Poirot"});

}

// "Unpack to…" gives its target in the line of the card: for the archive itself, how much it holds
// and how much of that is there already, into a folder made when it is not there; in the archive,
// what becomes of each entry chosen, one that cannot be unpacked passed over.
TRIAL("Archives: Unpack to in the line of the card, whole and entry by entry") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);
    desk.make_folder("/home/out");
    desk.write_file("/home/out/notes.txt", "mine");

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();
    const auto known = [&] {
        UNTIL(desk.loop, card.sending() && card.sending()->there != twa::Sending::There::reading);
        settle(desk, scene);
    };
    const auto start = [&] {
        shown.screen->refresh_commands();
        shown.screen->commands().find("unpack-to")->run();
        settle(desk, scene);
    };

    card.point("pack.tar");
    settle(desk, scene);
    start();

    OUGHT(card.sending().has_value() && card.sending()->whole);

    card.send_to("/home/out");
    known();

    SAME(cell(card, *row_named(card, "pack.tar"), 1), twa::said::sending::holds(3, "3") + " · " + twa::said::sending::clashes(1, "1"));

    card.send_to("/home/fresh");
    known();

    SAME(cell(card, *row_named(card, "pack.tar"), 1), twa::said::sending::holds(3, "3"));

    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(text_at(desk, "/home/fresh/notes.txt"), std::optional<std::string>{"Hastings"});
    SAME(text_at(desk, "/home/fresh/films/kino.txt"), std::optional<std::string>{"Poirot"});

    card.go(Path{"/home/pack.tar"});
    settle(desk, scene);

    for (const char* name : {"notes.txt", "evil.txt"}) {
        card.point(name);
        card.toggle();
    }

    start();
    card.send_to("/home/out");
    known();

    OUGHT(cell(card, *row_named(card, "notes.txt"), 1).starts_with(twa::said::sending::exists()));
    OUGHT(cell(card, *row_named(card, "evil.txt"), 1).starts_with(twa::said::sending::skips()));

    card.set_clashing(twa::Clashing::replace);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(text_at(desk, "/home/out/notes.txt"), std::optional<std::string>{"Hastings"});
}

// A file of an archive opened is unpacked first into twa's folder aside, and the copy opens.
TRIAL("Archives: a file of an archive opened from the folder aside") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    const Path copy = tal::wait(desk.loop, twa::unpacked_aside(shown.files, Path{"/home/pack.tar/films/kino.txt"}));

    SAME(std::string{copy.name()}, std::string{"kino.txt"});
    SAME(tal::text::of(tal::wait(desk.loop, desk.memory->read(copy)).value()), std::string{"Poirot"});

    tal::wait(desk.loop, twa::clear_aside(shown.files));

    OUGHT(!tal::wait(desk.loop, desk.memory->look(copy)).has_value());
}

namespace {

// A home with a tar of a folder with a file and a file (nothing refused in it), and two files.
void furnish_clean(Desk& desk) {
    desk.write_file("/home/pack.tar", tarred({{"films/", ""}, {"films/kino.txt", "Poirot"}, {"notes.txt", "Hastings"}}));
    desk.write_file("/home/b.txt", "bee");
    desk.write_file("/home/c.txt", "sea!");
}

// The names of everything the archive at `where` holds, through the overlay of `shown`, sorted.
std::vector<std::string> held_in(Desk& desk, const Shown& shown, const char* where) {
    std::vector<std::string> made;
    const std::string head = std::string{where} + "/";

    for (const tal::fs::Entry& one : tal::wait(desk.loop, shown.files->walk(Path{where}))) made.push_back(one.where.text().substr(head.size()));

    std::sort(made.begin(), made.end());

    return made;
}

}

// Each change of an archive writes it anew in the queue, said by what it does: a file copied in, a
// file moved in (the original thrown away), a folder moved out (unpacked first, then removed from
// it), a member renamed and a folder made; the old version goes into the trash each time, and
// Ctrl+Z gives it back (the new one into the trash), Ctrl+Y the new one again.
TRIAL("Archives: copied in, moved in and out, renamed and a folder made, each written anew; Ctrl+Z gives the old back") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish_clean(desk);
    desk.make_folder("/home/out");

    Shown shown{desk, scene};
    twa::Operations& queue = shown.screen->operations();
    const auto entry_at = [&desk](const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).value(); };

    const std::shared_ptr<Operation> adding = queue.rewrite(shown.files, twa::Rewrite{Path{"/home/pack.tar"}, {}, {entry_at("/home/b.txt")}, Path{"films"}});

    SAME(twa::described(*adding), twa::said::operations::add(1, "pack.tar", "1"));
    settle(desk, scene);
    SAME(adding->stage(), twa::Stage::done);
    SAME(held_in(desk, shown, "/home/pack.tar"), (std::vector<std::string>{"films", "films/b.txt", "films/kino.txt", "notes.txt"}));
    OUGHT(text_at(desk, "/home/b.txt").has_value());

    twa::Rewrite moving_in{Path{"/home/pack.tar"}, {}, {entry_at("/home/c.txt")}, Path{}};

    moving_in.moving = true;
    (void)queue.rewrite(shown.files, moving_in);
    settle(desk, scene);

    OUGHT(!text_at(desk, "/home/c.txt").has_value());
    SAME(held_in(desk, shown, "/home/pack.tar"), (std::vector<std::string>{"c.txt", "films", "films/b.txt", "films/kino.txt", "notes.txt"}));

    twa::Rewrite taking{Path{"/home/pack.tar"}};

    taking.taken = {tal::wait(desk.loop, shown.files->look(Path{"/home/pack.tar/films"})).value()};
    taking.out = Path{"/home/out"};
    (void)queue.rewrite(shown.files, taking);
    settle(desk, scene);

    SAME(text_at(desk, "/home/out/films/kino.txt"), std::optional<std::string>{"Poirot"});
    SAME(held_in(desk, shown, "/home/pack.tar"), (std::vector<std::string>{"c.txt", "notes.txt"}));

    (void)queue.rewrite(shown.files, twa::Rewrite{Path{"/home/pack.tar"}, {tal::archive::Change{tal::archive::Change::Kind::rename, Path{"notes.txt"}, {}, Path{"hastings.txt"}},
                                                                           tal::archive::Change{tal::archive::Change::Kind::make, Path{"nowy"}, {}, {}}}});
    settle(desk, scene);

    SAME(held_in(desk, shown, "/home/pack.tar"), (std::vector<std::string>{"c.txt", "hastings.txt", "nowy"}));
    SAME(tal::text::of(tal::wait(desk.loop, shown.files->read(Path{"/home/pack.tar/hastings.txt"})).value()), std::string{"Hastings"});

    scene.press(Key{U'z', tal::Mods{.ctrl = true}});
    settle(desk, scene);

    SAME(held_in(desk, shown, "/home/pack.tar"), (std::vector<std::string>{"c.txt", "notes.txt"}));

    scene.press(Key{U'y', tal::Mods{.ctrl = true}});
    settle(desk, scene);

    SAME(held_in(desk, shown, "/home/pack.tar"), (std::vector<std::string>{"c.txt", "hastings.txt", "nowy"}));
}

// Del in the card of an archive removes the member under the cursor by writing the archive anew;
// the card reads the archive again. Shift+Del asks first (in the class "error") and keeps no old
// version. A member that cannot be unpacked makes the rewrite ask whether to leave it out.
TRIAL("Archives: Del and Shift+Del inside an archive, a member left out asked about") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    card.point("pack.tar");
    scene.wait(0ms);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(card.archive_writable());

    card.point("notes.txt");
    scene.wait(0ms);
    scene.press(Key{Code::remove});
    settle(desk, scene);

    const std::shared_ptr<Operation> removing = shown.screen->operations().all().back();

    OUGHT(removing->question().has_value());

    scene.click(scene.where(twa::said::forms::answers::skip::text()).value());
    settle(desk, scene);

    SAME(removing->stage(), twa::Stage::done);
    OUGHT(!row_named(card, "notes.txt").has_value());
    OUGHT(row_named(card, "films").has_value());
    OUGHT(!row_named(card, "evil.txt").has_value());

    card.point("films");
    scene.wait(0ms);
    scene.press(Key{Code::remove, tal::Mods{.shift = true}});
    settle(desk, scene);

    OUGHT(scene.where(twa::said::archive::erase_said()).has_value());

    scene.click(scene.where(twa::said::forms::remove()).value());
    settle(desk, scene);

    OUGHT(!row_named(card, "films").has_value());
    SAME(card.rows()->rows(), std::size_t{1});
}

// Packing through the queue: files and a folder into a new zip and a new tar.gz beside them, read
// back; a name taken asks; Ctrl+Z throws the new archive into the trash.
TRIAL("Archives: packed into zip and tar.gz through the queue") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish_clean(desk);
    desk.make_folder("/home/A");
    desk.write_file("/home/A/d.txt", "dee");

    Shown shown{desk, scene};
    const auto entry_at = [&desk](const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})).value(); };
    const std::vector<tal::fs::Entry> chosen{entry_at("/home/A"), entry_at("/home/b.txt")};

    for (const auto& [format, name] : std::vector<std::pair<tal::archive::Format, const char*>>{{tal::archive::Format::zip, "/home/new.zip"}, {tal::archive::Format::tar_gzip, "/home/new.tar.gz"}}) {
        const std::shared_ptr<Operation> packing = shown.screen->operations().pack(shown.files, chosen, Path{name}, format);

        SAME(twa::described(*packing), twa::said::operations::pack(2, "2", std::string{Path{name}.name()}));
        settle(desk, scene);
        SAME(packing->stage(), twa::Stage::done);
        SAME(held_in(desk, shown, name), (std::vector<std::string>{"A", "A/d.txt", "b.txt"}));
    }

    const std::shared_ptr<Operation> again = shown.screen->operations().pack(shown.files, chosen, Path{"/home/new.zip"}, tal::archive::Format::zip);

    settle(desk, scene);

    OUGHT(again->question().has_value());

    scene.click(scene.where(twa::said::forms::answers::both::text()).value());
    settle(desk, scene);

    OUGHT(tal::wait(desk.loop, desk.memory->look(Path{"/home/new (2).zip"})).has_value());

    scene.press(Key{U'z', tal::Mods{.ctrl = true}});
    settle(desk, scene);

    OUGHT(!tal::wait(desk.loop, desk.memory->look(Path{"/home/new (2).zip"})).has_value());
}

// An archive all of whose files are read, still written to its end, says that it is being closed,
// in place of the whole that seems done; before that how far it is.
TRIAL("Archives: a packing that read all its files says that it closes the archive") {
    Desk desk;
    twa::Operations queue;
    const tal::Port<tal::fs::Files> slow{desk.slow};

    desk.make_folder("/home");
    desk.write_file("/home/a.txt", std::string(100, 'a'));

    const std::vector<tal::fs::Entry> chosen{tal::wait(desk.loop, desk.memory->look(Path{"/home/a.txt"})).value()};
    std::string said;

    desk.slow->freeze();

    const std::shared_ptr<Operation> packing = queue.pack(slow, chosen, Path{"/home/a.zip"}, tal::archive::Format::zip);

    OUGHT(!packing->closing());

    for (int turns = 0; turns < 200 && !packing->finished(); ++turns) {
        if (packing->closing()) said = queue.entry(0, 2).text;

        desk.slow->thaw();
        desk.slow->freeze();
        QUIETED(desk.loop);
    }

    desk.slow->thaw();
    QUIETED(desk.loop);
    SAME(said, twa::said::operations::closing());
    SAME(packing->stage(), twa::Stage::done);
    OUGHT(!packing->closing());
}

namespace {

// The packing under way by the line of the first card of `shown`, once the folder of its archive
// is read, the scene settled.
const twa::Sending& packing_known(Desk& desk, Scene& scene, const Shown& shown) {
    UNTIL(desk.loop, shown.folder().sending() && shown.folder().sending()->there != twa::Sending::There::reading);
    settle(desk, scene);

    return *shown.folder().sending();
}

// The first card of `shown` as it is seen.
twa::FolderView& view_of(const Shown& shown) { return dynamic_cast<twa::FolderView&>(*shown.screen->workspace().panes().front()->view()); }

// What the row named `name` of the first card of `shown` says becomes of it.
std::string outcome_of(const Shown& shown, const std::string& name) {
    const std::vector<std::string> names = shown.folder().names();
    const auto found = std::find(names.begin(), names.end(), name);

    return found == names.end() ? std::string{} : shown.folder().rows()->entry(static_cast<std::size_t>(found - names.begin()), 1).text;
}

}

// "Pack…" is the line of the card: the name of the folder for several entries, the format packed
// last; the rows say where each lies in the archive, the foot what it will be called, and that a
// name is taken. Tab goes to the format and back, the arrows choose it, Enter packs from either;
// the format is kept for the next time. A path in the name leads to another folder, made when it
// is not there, and an ending typed chooses the format and is not added twice.
TRIAL("Archives: Pack in the line of the card") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish_clean(desk);
    desk.make_folder("/home/A");
    desk.write_file("/home/A/d.txt", "dee");
    desk.write_file("/home/home.zip", "taken");

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    for (const char* name : {"A", "b.txt"}) {
        card.point(name);
        card.toggle();
    }

    shown.screen->commands().find("pack")->run();
    (void)packing_known(desk, scene, shown);

    twa::FolderView& view = view_of(shown);

    OUGHT(shown.layers->top() == shown.screen.get());
    OUGHT(view.target_field() != nullptr && view.target_field()->focused());
    SAME(*view.target_field()->text, std::string{"home"});
    SAME(view.format_choice()->options().at(*view.format_choice()->chosen), std::string{".zip"});
    SAME(outcome_of(shown, "A"), std::string{"A/"});
    SAME(outcome_of(shown, "b.txt"), std::string{"b.txt"});
    SAME(outcome_of(shown, "c.txt"), std::string{});
    OUGHT(scene.where(twa::said::sending::column_packed()).has_value());
    OUGHT(view.status().find("home.zip · " + twa::said::sending::taken()) != std::string::npos);

    scene.press(Key{Code::tab});
    settle(desk, scene);

    OUGHT(view.format_choice()->focused());

    scene.press(Key{Code::right});
    settle(desk, scene);

    OUGHT(card.sending()->packing->format == twa::packable_formats().at(1));
    OUGHT(view.status().find(twa::said::sending::taken()) == std::string::npos);

    scene.press(Key{Code::left});
    scene.press(Key{Code::tab});
    settle(desk, scene);

    OUGHT(view.target_field()->focused());

    view.target_field()->text = std::string{"kept/in/Trip.TAR.GZ"};

    const twa::Sending& typed = packing_known(desk, scene, shown);

    OUGHT(typed.packing->format == tal::archive::Format::tar_gzip);
    SAME(typed.target, std::string{"/home/kept/in"});
    OUGHT(view.status().find("Trip.tar.gz · " + twa::said::sending::creates()) != std::string::npos);

    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(view.target_field() == nullptr);
    SAME(held_in(desk, shown, "/home/kept/in/Trip.tar.gz"), (std::vector<std::string>{"A", "A/d.txt", "b.txt"}));
    SAME(shown.screen->options().pack_format(), std::string{"tar.gz"});

    card.select_all(false);
    card.point("b.txt");
    shown.screen->commands().find("pack")->run();
    (void)packing_known(desk, scene, shown);

    SAME(*view.target_field()->text, std::string{"b"});
    OUGHT(view.status().find("b.tar.gz") != std::string::npos);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(view.target_field() == nullptr && !card.sending().has_value());
}

// The line of packing gives nothing when the archive would lie in a folder it packs, in the place
// of an entry it packs or under a file, or has no name: Enter leaves it open, and the foot says
// why. A folder pointed at for it changes where it goes and keeps its name.
TRIAL("Archives: an archive that cannot be packed, and one sent to a folder pointed at") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish_clean(desk);
    desk.make_folder("/home/A/inner");
    desk.make_folder("/home/B");

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    card.point("A");
    shown.screen->commands().find("pack")->run();
    (void)packing_known(desk, scene, shown);

    twa::FolderView& view = view_of(shown);
    const auto refused = [&](const std::string& typed, const std::string& why) {
        view.target_field()->text = typed;
        (void)packing_known(desk, scene, shown);

        OUGHT(!card.givable());
        OUGHT(view.status().find(why) != std::string::npos);

        scene.press(Key{Code::enter});
        settle(desk, scene);

        OUGHT(card.sending().has_value());
    };

    refused("A/inner/all", "A: " + twa::said::sending::inside());
    refused("b.txt/all", twa::said::sending::file_target());
    refused("B/", twa::said::forms::flaw::empty());
    refused("", twa::said::forms::flaw::empty());

    view.target_field()->text = std::string{"all"};
    card.send_to("/home/B");

    SAME(packing_known(desk, scene, shown).packing->typed, std::string{"/home/B/all"});
    SAME(*view.target_field()->text, std::string{"/home/B/all"});

    card.send_to("/home");

    SAME(packing_known(desk, scene, shown).packing->typed, std::string{"all"});

    scene.press(Key{Code::escape});
    settle(desk, scene);
    card.point("pack.tar");
    shown.screen->commands().find("pack")->run();
    view.target_field()->text = std::string{"pack.tar"};
    (void)packing_known(desk, scene, shown);

    OUGHT(!card.givable());
    OUGHT(view.status().find("pack.tar: " + twa::said::sending::itself()) != std::string::npos);
}

// What a search in depth found is packed by its path from the folder searched: two files of one
// name lie apart, and a file inside a folder that is packed too goes with it once.
TRIAL("Archives: entries found in depth packed with their folders") {
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.make_folder("/home/A/a kept");
    desk.make_folder("/home/B");
    desk.write_file("/home/A/a.txt", "one");
    desk.write_file("/home/B/a.txt", "two");
    desk.write_file("/home/A/a kept/a.txt", "three");

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();
    twa::Filtering deep;

    deep.deep = true;
    card.filter(twa::Filter{"a", deep});
    UNTIL(desk.loop, !card.working());
    settle(desk, scene);

    for (const char* name : {"A/a.txt", "B/a.txt", "A/a kept", "A/a kept/a.txt"}) {
        card.point(name);
        card.toggle();
    }

    shown.screen->commands().find("pack")->run();
    (void)packing_known(desk, scene, shown);

    SAME(outcome_of(shown, "A/a.txt"), std::string{"A/a.txt"});
    SAME(outcome_of(shown, "A/a kept"), std::string{"A/a kept/"});

    view_of(shown).target_field()->text = std::string{"found"};
    (void)packing_known(desk, scene, shown);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(shown.screen->operations().all().back()->sources().size(), std::size_t{3});

    const std::vector<std::string> held = held_in(desk, shown, "/home/found.zip");

    for (const char* name : {"A/a.txt", "B/a.txt", "A/a kept/a.txt"}) SAME(std::count(held.begin(), held.end(), name), std::ptrdiff_t{1});
}

namespace {

// A reader of 7z and rar for the trials of passwords, standing before tal's own: an archive whose
// file says "hidden" has its names locked, and lists not at all without the password "Poirot"; any
// other holds "locked.txt" (in one that says "nest", an archive "in.7z"), refused as encrypted
// while no password is given, and "open.txt", each unpacked as "seven" — the locked one only with
// the right password, else as damage. It takes passwords for 7z alone, so a locked rar is one twa
// cannot open. It writes zip and 7z, encrypted too, as a word for their kind only, and notes each
// lock it was given and what it packed.
struct Locking final : tal::archive::Archiving {
    struct Told final : tal::archive::Listed {
        std::optional<std::string> password;
    };

    [[nodiscard]] std::string_view name() const override { return "locking"; }

    [[nodiscard]] bool reads(tal::archive::Format format) const override { return format == tal::archive::Format::sevenzip || format == tal::archive::Format::rar; }

    [[nodiscard]] bool decrypts(tal::archive::Format format) const override { return format == tal::archive::Format::sevenzip; }

    [[nodiscard]] bool writes(tal::archive::Format format) const override { return format == tal::archive::Format::sevenzip || format == tal::archive::Format::zip; }

    [[nodiscard]] std::vector<tal::archive::Encryption> encrypts(tal::archive::Format format) const override {
        if (format == tal::archive::Format::zip) return {tal::archive::Encryption::aes256, tal::archive::Encryption::zipcrypto};

        return format == tal::archive::Format::sevenzip ? std::vector<tal::archive::Encryption>{tal::archive::Encryption::aes256} : std::vector<tal::archive::Encryption>{};
    }

    [[nodiscard]] bool hides_names(tal::archive::Format format) const override { return format == tal::archive::Format::sevenzip; }

    tal::Task<void> packed(tal::fs::File into, tal::archive::Format format, tal::archive::Packing& from, std::optional<tal::archive::Lock> lock) override {
        Made made{{}, std::move(lock)};

        for (;;) {
            const std::optional<tal::archive::Member> one = co_await from.next();

            if (!one) break;

            made.names.push_back(one->stored);

            while (co_await from.more()) {
            }
        }

        const bool hidden = made.lock && made.lock->names;

        done.push_back(std::move(made));

        co_await into.write(0, tal::bytes(format == tal::archive::Format::zip ? "zip" : hidden ? "hidden" : "7z"));
    }

    struct Made {
        std::vector<std::string> names;
        std::optional<tal::archive::Lock> lock;
    };

    std::vector<Made> done;

    tal::Task<std::shared_ptr<const tal::archive::Listed>> listed(tal::fs::File file, Path where, tal::archive::Format format, std::optional<std::string> password) override {
        const std::string held = tal::text::of(co_await file.read(0, 16));
        const bool hidden = held == "hidden";

        if (hidden && password != std::optional<std::string>{"Poirot"}) throw tal::Trouble{tal::Kind::denied, "The archive is locked with a password.", where.text()};

        auto made = std::make_shared<Told>();
        tal::archive::Member locked;
        tal::archive::Member open;

        locked.stored = held == "nest" ? "in.7z" : "locked.txt";
        locked.size = 5;
        locked.refusal = password ? tal::archive::Refusal::none : tal::archive::Refusal::encrypted;
        open.stored = "open.txt";
        open.size = 5;
        made->format = format;
        made->members = {locked, open};
        made->encryption = tal::archive::Encryption::aes256;
        made->names_hidden = hidden;
        made->password = std::move(password);

        co_return made;
    }

    tal::Task<std::unique_ptr<tal::archive::Unpacking>> unpacked(std::shared_ptr<const tal::archive::Listed> listed, tal::fs::File file, std::vector<std::size_t> wanted) override {
        (void)file;

        struct Giving final : tal::archive::Unpacking {
            std::vector<std::size_t> left;
            bool fits = false;
            std::size_t now = 0;
            bool given = false;

            tal::Task<std::optional<std::size_t>> next() override {
                if (left.empty()) co_return std::nullopt;

                now = left.front();
                left.erase(left.begin());
                given = false;

                co_return now;
            }

            tal::Task<std::optional<tal::Bytes>> more() override {
                if (now == 0 && !fits) throw tal::Trouble{tal::Kind::malformed, "The member's CRC-32 is wrong."};

                if (std::exchange(given, true)) co_return std::nullopt;

                co_return tal::bytes("seven");
            }
        };

        auto made = std::make_unique<Giving>();

        made->left = std::move(wanted);
        made->fits = static_cast<const Told&>(*listed).password == std::optional<std::string>{"Poirot"};

        co_return made;
    }
};

// The readers of the trials of passwords bound for the whole program while it lives (`Locking`
// before tal's own), tal's own alone again after.
struct Locks {
    Locks() { tal::defaults().set<tal::archive::Archiving>(std::make_shared<tal::archive::Chain>(std::vector<std::shared_ptr<tal::archive::Archiving>>{locking, tal::archive::Archiving::builtin()})); }

    ~Locks() { tal::defaults().clear<tal::archive::Archiving>(); }

    Locks(const Locks&) = delete;
    Locks& operator=(const Locks&) = delete;

    std::shared_ptr<Locking> locking = std::make_shared<Locking>();
};

// The window of a password open on `shown`, or none.
twa::PasswordForm* password_of(const Shown& shown) { return dynamic_cast<twa::PasswordForm*>(shown.layers->top()); }

// The window of packing with a password open on `shown`, or none.
twa::LockForm* lock_of(const Shown& shown) { return dynamic_cast<twa::LockForm*>(shown.layers->top()); }

}

// An archive whose names are locked asks for its password on entering, in twa's window, the focus
// in its field: a wrong password is said there and the field emptied, the window staying; the
// right one enters. The card holds the key while it stays in the archive, a second card going in
// asks nothing; once both leave, the key goes, and entering asks again, where Esc leaves the card
// where it was. A locked archive of a format whose reader takes no password says so in the card.
TRIAL("Archives: names locked by a password asked for on entering; the key held while a card stays") {
    const Locks locks;
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.write_file("/home/hidden.7z", "hidden");
    desk.write_file("/home/hidden.rar", "hidden");

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    card.point("hidden.7z");
    scene.wait(0ms);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    twa::PasswordForm* form = password_of(shown);

    OUGHT(form != nullptr);
    OUGHT(scene.where(twa::said::archive::password_title("hidden.7z")).has_value());
    SAME(shown.document.focused(), static_cast<tal::Node*>(&form->password()));
    SAME(card.folder(), Path{"/home"});

    form->password().text = "Japp";
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(password_of(shown), form);
    OUGHT(scene.where(twa::said::archive::wrong_password()).has_value());
    OUGHT(form->password().text->empty());
    SAME(card.folder(), Path{"/home"});

    form->password().text = "Poirot";
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(password_of(shown) == nullptr);
    SAME(card.folder(), Path{"/home/hidden.7z"});
    OUGHT(row_named(card, "locked.txt").has_value());
    SAME(cell(card, *row_named(card, "locked.txt"), 4), std::string{});
    OUGHT(twa::archive_key(shown.files, Path{"/home/hidden.7z"}).held());

    auto other = std::make_shared<FolderCard>(shown.files, Path{"/home/hidden.7z"});

    (void)shown.screen->workspace().add(other, *shown.screen->workspace().panes().front());
    settle(desk, scene);

    OUGHT(password_of(shown) == nullptr);
    SAME(other->folder(), Path{"/home/hidden.7z"});

    card.up();
    settle(desk, scene);

    OUGHT(twa::archive_key(shown.files, Path{"/home/hidden.7z"}).held());

    other->up();
    settle(desk, scene);

    OUGHT(!twa::archive_key(shown.files, Path{"/home/hidden.7z"}).held());

    card.go(Path{"/home/hidden.7z"});
    settle(desk, scene);

    OUGHT(password_of(shown) != nullptr);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(password_of(shown) == nullptr);
    SAME(card.folder(), Path{"/home"});

    card.go(Path{"/home/hidden.rar"});
    settle(desk, scene);

    OUGHT(password_of(shown) == nullptr);
    SAME(card.folder(), Path{"/home"});
    OUGHT(card.trouble().find(twa::said::archive::undecryptable()) != std::string::npos);
}

// A member locked by a password asks for it before it is unpacked from outside the archive: Esc
// unpacks nothing; the right password unpacks both members, and the key goes once the unpacking
// ends. Inside the archive the locked member is said so; Enter on it asks, and once the password
// fits the member opens, the card shows it unlocked and holds the key until it leaves. Back in,
// the preview of the locked member asks too, and Esc shows none.
TRIAL("Archives: a locked member asks for the password before it is unpacked or opened") {
    const Locks locks;
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.write_file("/home/locked.7z", "7z");
    desk.make_folder("/tmp");

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    card.point("locked.7z");
    settle(desk, scene);
    shown.screen->refresh_commands();
    shown.screen->commands().find("unpack-here")->run();
    settle(desk, scene);

    OUGHT(password_of(shown) != nullptr);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(password_of(shown) == nullptr);
    OUGHT(!text_at(desk, "/home/open.txt").has_value());

    shown.screen->commands().find("unpack-here")->run();
    settle(desk, scene);
    password_of(shown)->password().text = "Poirot";
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(password_of(shown) == nullptr);
    SAME(text_at(desk, "/home/locked.txt"), std::optional<std::string>{"seven"});
    SAME(text_at(desk, "/home/open.txt"), std::optional<std::string>{"seven"});
    OUGHT(!twa::archive_key(shown.files, Path{"/home/locked.7z"}).held());

    card.go(Path{"/home/locked.7z"});
    settle(desk, scene);

    OUGHT(password_of(shown) == nullptr);
    SAME(cell(card, *row_named(card, "locked.txt"), 4), "⊘ " + twa::said::archive::encrypted());

    const std::size_t opened = desk.desktop->requests.size();

    card.point("locked.txt");
    scene.wait(0ms);
    scene.press(Key{Code::enter});
    settle(desk, scene);
    password_of(shown)->password().text = "Poirot";
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(password_of(shown) == nullptr);
    SAME(desk.desktop->requests.size(), opened + 1);
    SAME(cell(card, *row_named(card, "locked.txt"), 4), std::string{});
    OUGHT(twa::archive_key(shown.files, Path{"/home/locked.7z"}).held());

    card.up();
    settle(desk, scene);

    OUGHT(!twa::archive_key(shown.files, Path{"/home/locked.7z"}).held());

    card.go(Path{"/home/locked.7z"});
    settle(desk, scene);
    card.point("locked.txt");
    settle(desk, scene);
    shown.screen->refresh_commands();
    shown.screen->commands().find("preview")->run();
    settle(desk, scene);

    OUGHT(password_of(shown) != nullptr);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(password_of(shown) == nullptr);
    SAME(shown.screen->workspace().panes().size(), std::size_t{1});
}

// An archive locked in an archive asks for the password of the one it lies in: Esc leaves the card
// where it was; the right password unpacks it aside and the card goes into it.
TRIAL("Archives: a locked archive in an archive entered once its password fits") {
    const Locks locks;
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    desk.write_file("/home/nest.7z", "nest");
    desk.make_folder("/tmp");

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();

    card.go(Path{"/home/nest.7z"});
    settle(desk, scene);
    card.point("in.7z");
    scene.wait(0ms);
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(password_of(shown) != nullptr);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(password_of(shown) == nullptr);
    SAME(card.folder(), Path{"/home/nest.7z"});

    scene.press(Key{Code::enter});
    settle(desk, scene);
    OUGHT(password_of(shown) != nullptr);

    if (password_of(shown) == nullptr) return;

    password_of(shown)->password().text = "Poirot";
    scene.press(Key{Code::enter});
    settle(desk, scene);

    OUGHT(password_of(shown) == nullptr);
    SAME(std::string{card.folder().name()}, std::string{"in.7z"});
    OUGHT(!card.folder().within(Path{"/home/nest.7z"}) && row_named(card, "open.txt").has_value());
}

// Packing with a password: the second button of the line of a packing, off for tar, opens the
// window of the password (Alt+P too), which says what goes in and takes a way to encrypt (← and →)
// with a note on it. "Pack" stays off with the reason said until both fields hold the same
// password; Enter in the first goes to the second; "Show" shows both. Esc goes back to the line as
// it was. Given, the archive is packed by the lock of the window and the line closes.
TRIAL("Archives: packed with a password from the line, zip by a way chosen") {
    const Locks locks;
    Desk desk;
    Scene scene{{.screen = {130, 34}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();
    const auto press = [&](Key key) {
        scene.press(key);
        settle(desk, scene);
    };
    constexpr Key locking{U'p', tal::Mods{.alt = true}};
    namespace said = twa::said::archive;

    card.point("b.txt");
    settle(desk, scene);
    shown.screen->refresh_commands();
    shown.screen->commands().find("pack")->run();
    UNTIL(desk.loop, card.sending() && card.sending()->there != twa::Sending::There::reading);
    settle(desk, scene);

    OUGHT(scene.where(said::lock()).has_value());

    card.choose_format(tal::archive::Format::tar);
    settle(desk, scene);
    press(locking);

    OUGHT(lock_of(shown) == nullptr && card.sending().has_value());

    card.choose_format(tal::archive::Format::zip);
    settle(desk, scene);
    scene.click(*scene.where(said::lock()));
    settle(desk, scene);

    twa::LockForm* form = lock_of(shown);

    OUGHT(form != nullptr && form->hiding() == nullptr);
    SAME(shown.document.focused(), static_cast<tal::Node*>(&form->password()));
    SAME(form->way().options(), (std::vector<std::string>{"AES-256", "ZipCrypto"}));
    OUGHT(scene.where("b.zip").has_value() && scene.where(said::names_visible()).has_value() && scene.where(said::give_password()).has_value());

    scene.type("Poirot");
    settle(desk, scene);

    OUGHT(scene.where(said::repeat_password()).has_value() && !scene.where("Poirot").has_value());

    press(Key{Code::enter});

    SAME(shown.document.focused(), static_cast<tal::Node*>(&form->again()));

    scene.type("Pox");
    settle(desk, scene);

    OUGHT(scene.where(said::unlike()).has_value() && form->again().has_class("wrong"));

    press(Key{Code::enter});

    SAME(lock_of(shown), form);
    OUGHT(locks.locking->done.empty());

    press(Key{Code::escape});

    OUGHT(lock_of(shown) == nullptr && card.sending().has_value());
    SAME(card.sending()->packing->typed, std::string{"b"});

    press(locking);
    form = lock_of(shown);

    OUGHT(form != nullptr && form->password().text->empty());

    scene.type("Hastings");
    press(Key{Code::enter});
    scene.type("Hastings");
    settle(desk, scene);

    OUGHT(!scene.where(said::unlike()).has_value() && !scene.where(said::repeat_password()).has_value());

    form->way().focus();
    press(Key{Code::right});

    SAME(*form->way().chosen, std::size_t{1});
    OUGHT(scene.where(said::weaker()).has_value());

    scene.click(*scene.where(twa::said::sources::show()));
    settle(desk, scene);

    OUGHT(scene.where("Hastings").has_value());

    form->again().focus();
    press(Key{Code::enter});

    OUGHT(lock_of(shown) == nullptr && !card.sending().has_value());
    SAME(text_at(desk, "/home/b.zip"), std::optional<std::string>{"zip"});
    SAME(locks.locking->done.size(), std::size_t{1});
    SAME(locks.locking->done[0].names, (std::vector<std::string>{"b.txt"}));
    OUGHT(locks.locking->done[0].lock.has_value());
    SAME(locks.locking->done[0].lock->password, std::string{"Hastings"});
    OUGHT(locks.locking->done[0].lock->encryption == tal::archive::Encryption::zipcrypto && !locks.locking->done[0].lock->names);

    OUGHT(twa::described(*shown.screen->operations().all().front()).find("Hastings") == std::string::npos);
}

// A 7z packed with a password hides its names too, unless the box is cleared; "Pack" alone packs as
// before, without a lock.
TRIAL("Archives: a 7z packed with a password hides the names unless the box is cleared") {
    const Locks locks;
    Desk desk;
    Scene scene{{.screen = {60, 30}}};

    furnish(desk);

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();
    const auto start = [&](const char* name) {
        card.point("b.txt");
        settle(desk, scene);
        shown.screen->refresh_commands();
        shown.screen->commands().find("pack")->run();
        UNTIL(desk.loop, card.sending() && card.sending()->there != twa::Sending::There::reading);
        card.name_archive(name);
        settle(desk, scene);
    };
    const auto give = [&](bool cleared) {
        card.ask_lock();
        settle(desk, scene);

        twa::LockForm* form = lock_of(shown);

        OUGHT(form != nullptr && form->hiding() != nullptr && *form->hiding()->ticked);
        SAME(form->way().options(), (std::vector<std::string>{"AES-256"}));
        OUGHT(!form->way().focusable());

        if (cleared) {
            form->hiding()->focus();
            scene.press(Key{U' '});
            settle(desk, scene);
            OUGHT(!*form->hiding()->ticked);
        }

        form->password().text = "Poirot";
        form->again().text = "Poirot";
        form->again().focus();
        scene.press(Key{Code::enter});
        settle(desk, scene);
        OUGHT(lock_of(shown) == nullptr);
    };

    start("hidden.7z");
    give(false);
    start("open.7z");
    give(true);
    start("plain.7z");
    scene.press(Key{Code::enter});
    settle(desk, scene);

    SAME(locks.locking->done.size(), std::size_t{3});
    OUGHT(locks.locking->done[0].lock && locks.locking->done[0].lock->names);
    OUGHT(locks.locking->done[1].lock && !locks.locking->done[1].lock->names);
    OUGHT(!locks.locking->done[2].lock.has_value());
    SAME(text_at(desk, "/home/hidden.7z"), std::optional<std::string>{"hidden"});
}

// A change in an encrypted archive asks for its password first, as it is encrypted by it again: Esc
// changes nothing; once it fits, the archive is written anew by the same lock. A file copied into a
// folder of an archive whose very names are hidden asks as well.
TRIAL("Archives: a change in an encrypted archive asks for the password and keeps it") {
    const Locks locks;
    Desk desk;
    Scene scene{{.screen = {120, 30}}};

    furnish(desk);
    desk.write_file("/home/locked.7z", "7z");
    desk.write_file("/home/hidden.7z", "hidden");

    Shown shown{desk, scene};
    FolderCard& card = shown.folder();
    const auto answer = [&](const char* password) {
        twa::PasswordForm* form = password_of(shown);

        OUGHT(form != nullptr);
        form->password().text = password;
        scene.press(Key{Code::enter});
        settle(desk, scene);
    };

    card.go(Path{"/home/locked.7z"});
    settle(desk, scene);
    card.point("open.txt");
    settle(desk, scene);
    scene.press(Key{Code::remove});
    settle(desk, scene);

    OUGHT(password_of(shown) != nullptr);

    scene.press(Key{Code::escape});
    settle(desk, scene);

    OUGHT(password_of(shown) == nullptr && locks.locking->done.empty());

    scene.press(Key{Code::remove});
    settle(desk, scene);
    answer("Poirot");

    SAME(locks.locking->done.size(), std::size_t{1});
    SAME(locks.locking->done[0].names, (std::vector<std::string>{"locked.txt"}));
    OUGHT(locks.locking->done[0].lock.has_value());
    SAME(locks.locking->done[0].lock->password, std::string{"Poirot"});
    OUGHT(!locks.locking->done[0].lock->names);

    card.go(Path{"/home"});
    settle(desk, scene);
    card.point("b.txt");
    settle(desk, scene);
    shown.screen->refresh_commands();
    shown.screen->commands().find("copy-to")->run();
    settle(desk, scene);
    card.send_to("/home/hidden.7z/new");
    UNTIL(desk.loop, card.sending() && card.sending()->there != twa::Sending::There::reading);
    settle(desk, scene);
    scene.press(Key{Code::enter});
    settle(desk, scene);
    answer("Poirot");

    SAME(locks.locking->done.size(), std::size_t{2});
    SAME(locks.locking->done[1].names, (std::vector<std::string>{"locked.txt", "open.txt", "new/b.txt"}));
    OUGHT(locks.locking->done[1].lock.has_value() && locks.locking->done[1].lock->names);
}

namespace {

// An archive in a folder the person may not change, seen through the overlay of archives over the
// slow disk of `desk`, in a queue lifted through a helper over the same disk.
struct Protected {
    explicit Protected(Desk& desk) : desk_(desk) {
        desk.make_folder("/opt");
        desk.write_file("/home/b.txt", "bee");
        desk.slow->guarded = {"/opt"};
        queue.set_elevation(tal::Port<tal::fs::Elevation>{elevation});
    }

    // The entry at `where`, in an archive too.
    [[nodiscard]] tal::fs::Entry entry(const char* where) const { return tal::wait(desk_.loop, files->look(Path{where})).value(); }

    // What the file at `where` holds, in an archive too; nothing for one not there.
    [[nodiscard]] std::string text(const char* where) const {
        const std::optional<tal::Bytes> got = tal::wait(desk_.loop, files->read(Path{where}));

        return got ? tal::text::of(*got) : std::string{};
    }

    // Whether `one` ends well once its question is answered "As administrator", the first offered.
    [[nodiscard]] bool lifted(const std::shared_ptr<Operation>& one) const {
        QUIETED(desk_.loop);

        if (!one->question() || one->question()->offered.front() != twa::Answer::elevate) return false;

        one->answer(twa::Answer::elevate);
        QUIETED(desk_.loop);

        return one->stage() == twa::Stage::done;
    }

    Desk& desk_;
    std::shared_ptr<tal::fs::ScriptedElevation> elevation = std::make_shared<tal::fs::ScriptedElevation>(desk_.memory);
    std::shared_ptr<tal::fs::Archives> files = std::make_shared<tal::fs::Archives>(tal::Port<tal::fs::Files>{desk_.slow});
    twa::Operations queue;
};

}

// In a folder the person may not change, an archive is packed, changed and unpacked once the rights
// of an administrator are given, each with one question: replaced, the old version goes into the
// trash. Refused, the operation fails and leaves nothing of itself there.
TRIAL("Archives: packed, changed and unpacked as administrator") {
    Desk desk;

    furnish_clean(desk);

    Protected one{desk};
    const tal::Port<tal::fs::Files> files{one.files};
    twa::Operations& queue = one.queue;
    const std::shared_ptr<Operation> refused = queue.pack(files, {one.entry("/home/b.txt")}, Path{"/opt/new.tar"}, tal::archive::Format::tar);

    QUIETED(desk.loop);

    OUGHT(refused->question()->offered == (std::vector<twa::Answer>{twa::Answer::elevate, twa::Answer::abort}));

    refused->answer(twa::Answer::abort);
    QUIETED(desk.loop);

    OUGHT(refused->stage() == twa::Stage::failed);
    SAME(refused->troubles(), std::vector<std::string>{twa::said::operations::no_rights_lift("/opt")});
    OUGHT(tal::wait(desk.loop, desk.memory->list(Path{"/opt"})).empty());

    OUGHT(one.lifted(queue.pack(files, {one.entry("/home/b.txt")}, Path{"/opt/new.tar"}, tal::archive::Format::tar)));
    SAME(one.text("/opt/new.tar/b.txt"), std::string{"bee"});

    const std::shared_ptr<Operation> again = queue.pack(files, {one.entry("/home/c.txt")}, Path{"/opt/new.tar"}, tal::archive::Format::tar);

    QUIETED(desk.loop);
    again->answer(twa::Answer::replace);

    OUGHT(one.lifted(again));
    OUGHT(one.text("/opt/new.tar/b.txt").empty() && !one.text("/opt/new.tar/c.txt").empty());
    SAME(desk.memory->trashed(), std::vector<Path>{Path{"/opt/new.tar"}});

    OUGHT(one.lifted(queue.rewrite(files, twa::Rewrite{Path{"/opt/new.tar"}, {}, {one.entry("/home/b.txt")}, Path{}})));
    SAME(one.text("/opt/new.tar/b.txt"), std::string{"bee"});
    SAME(desk.memory->trashed().size(), std::size_t{2});
    SAME(tal::wait(desk.loop, desk.memory->list(Path{"/opt"})).size(), std::size_t{1});

    OUGHT(one.lifted(queue.add(Operation::Kind::copy, files, {one.entry("/home/pack.tar/films"), one.entry("/home/pack.tar/notes.txt")}, Path{"/opt"})));
    SAME(one.text("/opt/films/kino.txt"), std::string{"Poirot"});
    SAME(one.text("/opt/notes.txt"), std::string{"Hastings"});
}

// An archive locked by a password in such a folder is changed and unpacked by the helper with the
// key held here: the password is not asked for again, and the new version keeps it.
TRIAL("Archives: an encrypted archive changed as administrator") {
    const Locks locks;
    Desk desk;
    Protected one{desk};
    const tal::Port<tal::fs::Files> files{one.files};
    twa::Operations& queue = one.queue;

    desk.write_file("/opt/hidden.7z", "hidden");

    const tal::fs::Archives::Key key = tal::wait(desk.loop, one.files->unlock(Path{"/opt/hidden.7z"}, "Poirot"));

    OUGHT(one.lifted(queue.rewrite(files, twa::Rewrite{Path{"/opt/hidden.7z"}, {tal::archive::Change{tal::archive::Change::Kind::remove, Path{"open.txt"}, {}, {}}}})));
    SAME(locks.locking->done.size(), std::size_t{1});
    SAME(locks.locking->done[0].names, (std::vector<std::string>{"locked.txt"}));
    SAME(locks.locking->done[0].lock.value().password, std::string{"Poirot"});

    OUGHT(one.lifted(queue.add(Operation::Kind::copy, files, {one.entry("/opt/hidden.7z/locked.txt")}, Path{"/opt"})));
    SAME(one.text("/opt/locked.txt"), std::string{"seven"});
}
