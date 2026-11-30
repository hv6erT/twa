#include <chrono>
#include <ctime>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/document.hpp"
#include "tal/fs.hpp"
#include "tal/key.hpp"
#include "tal/meta.hpp"
#include "tal/pixels.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/scene.hpp"
#include "tal/text.hpp"
#include "tal/window.hpp"

#include "tal/testing.hpp"

#include "desk.hpp"
#include "folder.hpp"
#include "forms.hpp"
#include "info.hpp"
#include "journal.hpp"
#include "photos.hpp"
#include "said.hpp"
#include "screen.hpp"
#include "workspace.hpp"

// T5-6: the properties of entries in the Info card, alone or several marked together; the name,
// the last change, the attributes and the rights changed from it into the journal, so that Ctrl+Z
// undoes them; values copied to the clipboard; and properties carried onto the entries marked.

namespace {

using namespace std::chrono_literals;
using tal::Code;
using tal::Key;
using tal::Mods;
using tal::Path;
using tal::testing::Scene;
using twa::Field;
using twa::FolderCard;
using twa::InfoCard;
using twa::Journal;
using twa::Property;
using twa::PropertyAsked;
using twa::Screen;
using twa::trial::Desk;

// A home of a folder, two files and a link to the first of them.
void furnished(Desk& desk) {
    desk.folder("/home/A");
    desk.file("/home/b.txt", "bee");
    desk.file("/home/c.txt", "sea!");
    (void)tal::wait(desk.loop, desk.memory->link(Path{"/home/l"}, Path{"/home/b.txt"}));
}

// The entry at `where` on the disk of `desk`.
tal::fs::Entry entry_of(Desk& desk, const char* where) { return tal::wait(desk.loop, desk.memory->look(Path{where})); }

// The fields of `properties`, in order.
std::vector<Field> fields_of(const std::vector<Property>& properties) {
    std::vector<Field> made;

    for (const Property& one : properties) made.push_back(one.field);

    return made;
}

// The fields of `properties` that change, in order.
std::vector<Field> editable_of(const std::vector<Property>& properties) {
    std::vector<Field> made;

    for (const Property& one : properties)
        if (one.editable) made.push_back(one.field);

    return made;
}

// The value of the property `field` of `properties`, or nothing.
std::string value_of(const std::vector<Property>& properties, Field field) {
    for (const Property& one : properties)
        if (one.field == field) return one.value;

    return {};
}

// The moment written in local time at year `year`, month `month`, day `day`, `hour`:`minute`.
std::chrono::system_clock::time_point local(int year, int month, int day, int hour, int minute) {
    std::tm made{};

    made.tm_year = year - 1900;
    made.tm_mon = month - 1;
    made.tm_mday = day;
    made.tm_hour = hour;
    made.tm_min = minute;
    made.tm_isdst = -1;

    return std::chrono::system_clock::from_time_t(std::mktime(&made));
}

// A screen over `files`, home at /home, shown on `scene`, with an Info following the folder card
// of the first pane in a second pane.
struct Shown {
    Shown(Desk& desk, Scene& scene, tal::Port<tal::fs::Files> given) : document(scene.time()), files(std::move(given)) {
        layers = &document.children().add<tal::Layers>();
        screen = std::make_shared<Screen>(files, tal::Port<tal::Clipboard>{desk.clipboard}, tal::Port<tal::Processes>{desk.processes}, tal::Port<tal::Desktop>{desk.desktop}, Path{"/home"});
        (void)layers->open(screen);
        scene.show(document);
        screen->begun();
        settled(desk, scene);
        folder().point("b.txt");
        scene.press(Key{U'i', Mods{.alt = true}});
        settled(desk, scene);
    }

    // Settles the loop of `desk` and then `scene`.
    static void settled(Desk& desk, Scene& scene) {
        QUIETED(desk.loop);
        scene.wait(0ms);
        QUIETED(desk.loop);
    }

    // The folder card of the first pane.
    [[nodiscard]] FolderCard& folder() const { return dynamic_cast<FolderCard&>(*screen->workspace().panes()[0]->card()); }

    // The Info of the second pane.
    [[nodiscard]] InfoCard& info() const { return dynamic_cast<InfoCard&>(*screen->workspace().panes()[1]->card()); }

    // The view of the card of the second pane, an Info.
    [[nodiscard]] twa::InfoView& view() const { return dynamic_cast<twa::InfoView&>(*screen->workspace().panes()[1]->view()); }

    // The field changing a property in the Info of the second pane; the trial fails without one.
    [[nodiscard]] tal::Field& field() const {
        tal::Field* one = view().editor();

        OUGHT(one != nullptr);

        return *one;
    }

    // Makes the pane numbered `number` (from 1) active.
    void active(std::size_t number) const { screen->workspace().activate(*screen->workspace().panes()[number - 1]); }

    // The window on top of the screen, of the type `W`, or none.
    template <typename W>
    [[nodiscard]] W* top() const {
        return dynamic_cast<W*>(layers->top());
    }

    tal::Document document;
    tal::Port<tal::fs::Files> files;
    tal::Layers* layers = nullptr;
    std::shared_ptr<Screen> screen;
};

}

// A file shows its name, folder, kind, size, last change, birth and rights, a folder no size, a
// link its target; without rights from the system, read-only, hidden and system come instead. The
// name, the last change, the rights and the attributes change; days are read in the ways people
// write them, and the rights are written as rwx.
TRIAL("Info: the rows of a file, a folder and a link, with rights or attributes") {
    Desk desk;

    furnished(desk);

    const tal::Port<tal::fs::Files> files{desk.memory};
    const std::vector<Property> file = InfoCard{files, entry_of(desk, "/home/b.txt")}.properties();

    OUGHT(fields_of(file) == (std::vector<Field>{Field::name, Field::where, Field::kind, Field::size, Field::modified, Field::created, Field::rights}));
    OUGHT(editable_of(file) == (std::vector<Field>{Field::name, Field::modified, Field::rights}));
    SAME(value_of(file, Field::rights), twa::said::info::rights_value("rw-r--r--", "644"));
    SAME(value_of(file, Field::kind), twa::said::info::file());

    const std::vector<Property> folder = InfoCard{files, entry_of(desk, "/home/A")}.properties();

    OUGHT(fields_of(folder) == (std::vector<Field>{Field::name, Field::where, Field::kind, Field::modified, Field::created, Field::rights}));

    const std::vector<Property> link = InfoCard{files, entry_of(desk, "/home/l")}.properties();

    SAME(link.back().label + ": " + link.back().value, twa::said::info::names::target() + ": /home/b.txt");

    desk.slow->rightless = true;

    const std::vector<Property> bare = InfoCard{tal::Port<tal::fs::Files>{desk.slow}, tal::wait(desk.loop, desk.slow->look(Path{"/home/b.txt"}))}.properties();

    OUGHT(editable_of(bare) == (std::vector<Field>{Field::name, Field::modified, Field::readonly, Field::hidden, Field::system}));
    SAME(value_of(bare, Field::hidden), std::string{"[ ]"});

    OUGHT(twa::stamped("2024-03-05 14:07") == local(2024, 3, 5, 14, 7));
    OUGHT(twa::stamped("5.3.2024 14:07") == local(2024, 3, 5, 14, 7));
    OUGHT(twa::stamped("3/5/2024 2:07 PM") == local(2024, 3, 5, 14, 7));
    OUGHT(twa::stamped("3/5/2024 12:07 am") == local(2024, 3, 5, 0, 7));
    OUGHT(twa::stamped(" 2024-03-05 ") == local(2024, 3, 5, 0, 0));
    OUGHT(!twa::stamped("31.2.2024"));
    OUGHT(!twa::stamped("2024-03-05 25:00"));
    OUGHT(!twa::stamped("5.3.2024 2:07 PM"));
    OUGHT(!twa::stamped("3/5/2024 13:07 PM"));
    OUGHT(!twa::stamped("3/5/2024 0:07 am"));
    OUGHT(!twa::stamped("tomorrow"));
    SAME(twa::rights_text(0755), std::string{"rwxr-xr-x"});
    SAME(twa::rights_text(0), std::string{"---------"});
}

// In the Info, a property changes in its row: Enter on a row that does not change does nothing; on
// the last change, a field over the value with how it goes under the row; Enter with the text as it
// came changes nothing, text that is no day turns the field red with the reason under it, and it
// stays; a day changes it. The rights change by their letters (three octal digits, Space turning a
// letter, ← → along them) and ↑ takes them and goes up. A name the disk cannot take is refused at
// once, a name taken comes back refused from the program; Esc leaves it; Space is typed; a click on
// another row takes it (a text refused keeps the row, the note is no row to go to); the entry shown
// changing drops it. Each change goes into the journal, which says it, Ctrl+Z undoes it and Ctrl+Y
// does it again; the journal file keeps what they were and became. An Info that follows nothing
// shows what it changed.
TRIAL("Info: the last change, the rights and the name changed in their rows, undone and redone") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnished(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const auto before = entry_of(desk, "/home/b.txt");

    shown.active(2);
    scene.wait(0ms);
    scene.press(Key{Code::down});
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    SAME(*shown.view().table().current, std::size_t{1});
    SAME(shown.view().table().children().size(), std::size_t{0});
    SAME(shown.view().editing().has_value() ? static_cast<int>(*shown.view().editing()) : -1, -1);
    OUGHT(shown.view().editor() == nullptr);

    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    OUGHT(shown.view().editing() == std::optional<Field>{Field::modified});
    OUGHT(shown.field().focused());
    SAME(shown.view().table().model().entry(6, 1).text, twa::said::info::names::created());
    SAME(shown.view().table().model().entry(7, 1).text, twa::said::info::names::rights());

    const int named_row = scene.where(twa::said::info::names::name()).value_or(tal::Spot{}).y;

    OUGHT(scene.row(named_row).find("✎ ║") != std::string::npos);
    SAME(shown.view().note(), twa::said::info::day_note());
    OUGHT(scene.where(twa::said::info::day_note().substr(0, 10)).has_value());

    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);

    OUGHT(shown.view().editor() == nullptr);
    OUGHT(shown.screen->journal().records().empty());

    scene.press(Key{Code::enter});
    scene.wait(0ms);
    shown.field().text = std::string{"someday"};
    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);

    OUGHT(shown.view().editor() != nullptr && shown.field().has_class("wrong"));
    SAME(shown.view().note(), twa::said::forms::date_wrong());

    shown.field().text = std::string{"2020-01-02 03:04"};

    OUGHT(!shown.field().has_class("wrong"));

    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);

    OUGHT(shown.view().editor() == nullptr);
    OUGHT(entry_of(desk, "/home/b.txt").modified == local(2020, 1, 2, 3, 4));
    SAME(value_of(shown.info().properties(), Field::modified), tal::text::date(local(2020, 1, 2, 3, 4), tal::text::Style::stamp));

    tal::wait(desk.loop, desk.memory->change(Path{"/home/b.txt"}, tal::fs::Changing{std::nullopt, std::nullopt, std::uint16_t{02644}}));
    shown.info().relook();
    Shown::settled(desk, scene);
    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    OUGHT(shown.view().editing() == std::optional<Field>{Field::rights});
    SAME(*shown.field().text, std::string{"rw-r--r--"});
    SAME(shown.view().note(), twa::said::info::rights_note("644"));

    scene.press(Key{U'6'});
    scene.press(Key{U'0'});
    scene.press(Key{U'0'});

    SAME(*shown.field().text, std::string{"rw-------"});
    SAME(shown.view().note(), twa::said::info::rights_note("600"));

    scene.press(*Key::from_string("Space"));

    SAME(*shown.field().text, std::string{"-w-------"});

    scene.press(Key{Code::right});
    scene.press(Key{Code::right});
    scene.press(*Key::from_string("Space"));
    scene.press(Key{Code::left});
    scene.press(Key{Code::left});
    scene.press(*Key::from_string("Space"));
    scene.press(Key{U'q'});

    SAME(*shown.field().text, std::string{"rwx------"});

    scene.press(Key{U'6'});
    scene.press(Key{U'0'});
    scene.press(Key{U'0'});
    scene.press(Key{Code::up});
    Shown::settled(desk, scene);

    OUGHT(shown.view().editor() == nullptr);
    SAME(*shown.view().table().current, std::size_t{5});
    SAME(entry_of(desk, "/home/b.txt").rights, std::optional<std::uint16_t>{02600});
    SAME(shown.screen->journal().records().size(), std::size_t{2});
    OUGHT(shown.screen->journal().records()[0].act == Journal::Act::alter);
    SAME(shown.screen->journal().entry(0, 1).text, twa::said::journal::alter_named("b.txt"));

    Journal read;

    OUGHT(read.read(shown.screen->journal().written()));
    OUGHT(read.records()[0].steps == shown.screen->journal().records()[0].steps);
    OUGHT(read.records()[0].steps[0].trace.before.modified == before.modified);
    OUGHT(!read.records()[0].steps[0].trace.before.rights);
    OUGHT(read.records()[1].steps[0].trace.before.rights == std::optional<std::uint16_t>{02644});
    OUGHT(read.records()[1].steps[0].trace.after.rights == std::optional<std::uint16_t>{02600});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    Shown::settled(desk, scene);

    SAME(entry_of(desk, "/home/b.txt").rights, std::optional<std::uint16_t>{02644});
    OUGHT(entry_of(desk, "/home/b.txt").modified == local(2020, 1, 2, 3, 4));

    scene.press(Key{U'z', Mods{.ctrl = true}});
    Shown::settled(desk, scene);

    OUGHT(entry_of(desk, "/home/b.txt").modified == before.modified);

    scene.press(Key{U'y', Mods{.ctrl = true}});
    Shown::settled(desk, scene);

    OUGHT(entry_of(desk, "/home/b.txt").modified == local(2020, 1, 2, 3, 4));

    shown.info().ask(PropertyAsked::What::toggle, Field::modified, "2001-01-01 01:01");
    shown.info().ask(PropertyAsked::What::toggle, Field::rights, "700");
    Shown::settled(desk, scene);

    OUGHT(entry_of(desk, "/home/b.txt").modified == local(2020, 1, 2, 3, 4));
    SAME(entry_of(desk, "/home/b.txt").rights, std::optional<std::uint16_t>{02644});

    shown.active(2);
    shown.view().table().current = 0;
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    OUGHT(shown.view().editing() == std::optional<Field>{Field::name});
    SAME(*shown.field().cursor, std::size_t{1});

    shown.field().text = std::string{"a/b"};
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    OUGHT(shown.field().has_class("wrong"));
    SAME(shown.view().note(), *twa::flaw("a/b"));

    shown.field().text = std::string{"c.txt"};
    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);

    OUGHT(shown.view().editor() != nullptr && shown.field().has_class("wrong"));
    SAME(*shown.field().text, std::string{"c.txt"});
    SAME(shown.view().note(), twa::said::forms::flaw::taken("c.txt"));

    scene.press(Key{Code::escape});
    scene.wait(0ms);

    OUGHT(shown.view().editor() == nullptr);

    scene.press(Key{Code::enter});
    scene.wait(0ms);
    shown.field().text = std::string{"d"};
    shown.field().cursor = 1;
    scene.press(*Key::from_string("Space"));

    SAME(*shown.field().text, std::string{"d "});
    OUGHT(shown.info().picked().empty());

    shown.field().text = std::string{"a/b"};
    shown.view().table().current = 3;
    scene.wait(0ms);

    OUGHT(shown.view().editor() != nullptr);
    SAME(*shown.view().table().current, std::size_t{0});

    shown.field().text = std::string{"d.txt"};
    shown.view().table().current = 1;
    scene.wait(0ms);

    OUGHT(shown.view().editor() != nullptr);
    SAME(*shown.view().table().current, std::size_t{0});

    shown.view().table().current = 3;
    Shown::settled(desk, scene);

    OUGHT(shown.view().editor() == nullptr);
    SAME(*shown.view().table().current, std::size_t{2});
    SAME(std::string{entry_of(desk, "/home/d.txt").where.name()}, std::string{"d.txt"});
    SAME(value_of(shown.info().properties(), Field::name), std::string{"d.txt"});
    SAME(shown.screen->journal().entry(0, 1).text, twa::said::journal::rename("b.txt", "d.txt"));

    shown.view().table().current = 0;
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    OUGHT(shown.view().editor() != nullptr);

    shown.folder().point("c.txt");
    Shown::settled(desk, scene);

    OUGHT(shown.view().editor() == nullptr);
    SAME(value_of(shown.info().properties(), Field::name), std::string{"c.txt"});

    const auto alone = std::make_shared<InfoCard>(tal::Port<tal::fs::Files>{desk.memory}, entry_of(desk, "/home/c.txt"));

    (void)shown.screen->workspace().add(alone, *shown.screen->workspace().panes()[1]);
    shown.active(2);
    scene.wait(0ms);
    scene.press(Key{Code::enter});
    scene.wait(0ms);
    shown.field().text = std::string{"e.txt"};
    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);

    SAME(value_of(alone->properties(), Field::name), std::string{"e.txt"});

    shown.view().table().current = 4;
    scene.press(Key{Code::enter});
    scene.wait(0ms);
    shown.field().text = std::string{"2019-05-06 07:08"};
    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);

    SAME(value_of(alone->properties(), Field::modified), tal::text::date(local(2019, 5, 6, 7, 8), tal::text::Style::stamp));
}

// Without rights, an attribute turns on for every entry marked (Enter on its row), as several are
// shown together, and off once every one has it; one that only some have turns on for all. With the
// marks gone, the entry under the cursor is shown alone.
TRIAL("Info: attributes of several entries marked, turned on and off") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnished(desk);
    desk.slow->rightless = true;

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.slow}};

    shown.folder().point("b.txt");
    shown.folder().toggle();
    shown.folder().point("c.txt");
    shown.folder().toggle();
    Shown::settled(desk, scene);

    SAME(shown.info().entries().size(), std::size_t{2});
    OUGHT(fields_of(shown.info().properties()).front() == Field::marked);

    shown.active(2);
    shown.info().ask(PropertyAsked::What::set, Field::readonly, "x");
    Shown::settled(desk, scene);

    OUGHT(!entry_of(desk, "/home/b.txt").attributes.readonly);

    shown.view().table().current = 5;
    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);

    OUGHT(shown.view().editor() == nullptr);
    OUGHT(entry_of(desk, "/home/b.txt").attributes.readonly && entry_of(desk, "/home/c.txt").attributes.readonly);
    SAME(value_of(shown.info().properties(), Field::readonly), std::string{"[x]"});

    shown.info().ask(PropertyAsked::What::toggle, Field::readonly);
    Shown::settled(desk, scene);

    OUGHT(!entry_of(desk, "/home/b.txt").attributes.readonly && !entry_of(desk, "/home/c.txt").attributes.readonly);

    tal::fs::Attributes some;

    some.system = true;
    tal::wait(desk.loop, desk.memory->change(Path{"/home/c.txt"}, tal::fs::Changing{some, std::nullopt, std::nullopt}));
    shown.info().relook();
    Shown::settled(desk, scene);

    SAME(value_of(shown.info().properties(), Field::system), std::string{"[-]"});

    shown.info().ask(PropertyAsked::What::toggle, Field::system);
    Shown::settled(desk, scene);

    OUGHT(entry_of(desk, "/home/b.txt").attributes.system && entry_of(desk, "/home/c.txt").attributes.system);
    SAME(shown.screen->journal().records().size(), std::size_t{3});
    SAME(shown.screen->journal().entry(0, 1).text, twa::said::journal::alter(2, "2"));

    scene.press(Key{U'z', Mods{.ctrl = true}});
    Shown::settled(desk, scene);

    OUGHT(!entry_of(desk, "/home/b.txt").attributes.system && entry_of(desk, "/home/c.txt").attributes.system);

    shown.folder().select_all(false);
    Shown::settled(desk, scene);

    SAME(shown.info().entries().size(), std::size_t{1});
}

// In the Info, Ctrl+C copies the value of the row alone; with rows marked by Space (•), their
// lines.
TRIAL("Info: Ctrl+C copies a value, or the lines of the rows marked") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnished(desk);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.active(2);
    scene.wait(0ms);
    scene.press(Key{U'c', Mods{.ctrl = true}});
    Shown::settled(desk, scene);

    OUGHT(!desk.clipboard->copied.empty());
    SAME(desk.clipboard->copied.empty() ? std::string{} : desk.clipboard->copied.back(), std::string{"b.txt"});

    scene.press(*Key::from_string("Space"));
    scene.press(Key{Code::down});
    scene.press(Key{Code::down});
    scene.press(*Key::from_string("Space"));
    scene.wait(0ms);

    OUGHT(shown.info().picked() == (std::set<Field>{Field::name, Field::kind}));
    OUGHT(scene.where("•  " + twa::said::info::names::name()).has_value());
    OUGHT(scene.where("•  " + twa::said::info::names::kind()).has_value());

    scene.press(Key{Code::down});
    scene.press(Key{U'c', Mods{.ctrl = true}});
    Shown::settled(desk, scene);

    SAME(desk.clipboard->copied.back(), twa::said::info::names::name() + ": b.txt\n" + twa::said::info::names::kind() + ": " + twa::said::info::file());
}

// Alt+P, in the Info or in the folder card it follows, carries the properties marked there that
// change from the entry under the cursor onto the others marked, after a window that lists them;
// with nothing to carry, or nothing marked to take it, a window says how it goes. The rights of
// several entries change from those of the first.
TRIAL("Carry: the properties marked carried onto the entries marked") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnished(desk);
    tal::wait(desk.loop, desk.memory->change(Path{"/home/b.txt"}, tal::fs::Changing{std::nullopt, local(2021, 6, 7, 8, 9), std::uint16_t{0600}}));

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const auto none = [&] {
        scene.press(Key{U'p', Mods{.alt = true}});
        scene.wait(0ms);

        const bool said = shown.top<tal::Message>() != nullptr && scene.where(twa::said::forms::carry_none().substr(0, 20)).has_value();

        scene.press(Key{Code::escape});
        scene.wait(0ms);

        return said;
    };

    shown.info().pick(Field::modified);

    OUGHT(none());

    shown.info().pick(Field::modified);
    shown.folder().point("c.txt");
    shown.folder().toggle();
    shown.folder().point("A");
    shown.folder().toggle();
    shown.folder().point("b.txt");
    shown.folder().toggle();
    shown.folder().point("b.txt");
    Shown::settled(desk, scene);

    OUGHT(none());

    shown.active(2);
    shown.view().table().current = 5;
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    SAME(shown.view().editor() != nullptr ? *shown.view().editor()->text : std::string{"none"}, std::string{"rwxr-xr-x"});

    scene.press(Key{Code::escape});
    scene.wait(0ms);
    shown.active(1);
    shown.info().pick(Field::modified);
    shown.info().pick(Field::rights);
    shown.info().pick(Field::name);

    scene.press(Key{U'p', Mods{.alt = true}});
    UNTIL(desk.loop, shown.top<tal::Message>() != nullptr);
    Shown::settled(desk, scene);

    OUGHT(shown.top<tal::Message>() != nullptr);
    OUGHT(scene.where(twa::said::forms::carry_title("b.txt")).has_value());
    OUGHT(scene.where(twa::said::forms::carry_said(2, "2", "1")).has_value());
    OUGHT(scene.where(twa::said::info::names::rights() + ": " + twa::said::info::rights_value("rw-------", "600")).has_value());
    OUGHT(!scene.where("• " + twa::said::info::names::name()).has_value());

    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);

    OUGHT(shown.layers->top() == shown.screen.get());
    OUGHT(entry_of(desk, "/home/c.txt").modified == local(2021, 6, 7, 8, 9));
    SAME(entry_of(desk, "/home/c.txt").rights, std::optional<std::uint16_t>{0600});
    SAME(entry_of(desk, "/home/A").rights, std::optional<std::uint16_t>{0600});
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    SAME(shown.screen->journal().entry(0, 1).text, twa::said::journal::alter(2, "2"));

    scene.press(Key{U'z', Mods{.ctrl = true}});
    Shown::settled(desk, scene);

    SAME(entry_of(desk, "/home/c.txt").rights, std::optional<std::uint16_t>{0644});
    SAME(entry_of(desk, "/home/A").rights, std::optional<std::uint16_t>{0755});
}

namespace {

// The value of the property `field` of `properties` with its label, or nothing.
std::string row_of(const std::vector<Property>& properties, Field field) {
    for (const Property& one : properties)
        if (one.field == field) return one.label + ": " + one.value;

    return {};
}

// A description of a photo taken with a phone, with the fields its edit wrote.
tal::meta::Description photo_described() {
    tal::meta::Description made;

    made.type = "image/jpeg";
    made.photo = tal::meta::Photo{4032, 3024, 6, "Apple", "Apple iPhone 13", "2026-08-12T18:04:00+02:00", tal::meta::Place{54.352, -18.6466, std::nullopt}};
    made.fields = {{tal::meta::Scheme::xmp, "Xmp.xmp.Rating", std::string{"4"}},
                   {tal::meta::Scheme::exif, "Exif.Image.ImageDescription", std::string{"Zachód"}},
                   {tal::meta::Scheme::xmp, "Xmp.dc.subject", std::string{"morze"}},
                   {tal::meta::Scheme::xmp, "Xmp.dc.subject", std::string{"zachód"}},
                   {tal::meta::Scheme::exif, "Exif.Image.Artist", std::string{"hv6erT"}}};

    return made;
}

// A PNG of four grey pixels at `where` on the disk of `desk`, with `edit` written into it.
void photographed(Desk& desk, const char* where, const tal::meta::Edit& edit) {
    const tal::media::Pixels dot{tal::media::Size{2, 2}, {tal::media::Still{tal::Bytes(16, std::byte{0x80}), {}}}};

    tal::wait(desk.loop, desk.memory->write(Path{where}, tal::media::encoded(dot)));
    tal::wait(desk.loop, tal::meta::written(Path{where}, edit, {}, tal::Port<tal::fs::Files>{desk.memory}));
}

}

// The rows of media: a photo with its dimensions, camera, time and place taken, orientation,
// stars, caption, keywords and author (the copyright it lacks as a dash), those that change; a
// film by its length and streams; a sound by its sampling, channels, bit rate and tags; a PDF by
// its version, pages and size of page. Several of one medium show what they share, their lengths
// summed; of several media, nothing; while reading, how far; a damaged file says so.
TRIAL("Info: the rows of a photo, a film, a sound and a PDF") {
    using tal::meta::Description;
    using tal::meta::Stream;

    const std::vector<Property> photo = twa::media_properties({photo_described()}, 1, 1);

    SAME(photo.front().label, twa::said::info::groups::photo());
    SAME(row_of(photo, Field::dimensions), twa::said::info::names::dimensions() + ": " + twa::said::info::pixels("4032", "3024"));
    SAME(row_of(photo, Field::camera), twa::said::info::names::camera() + ": Apple iPhone 13");
    SAME(row_of(photo, Field::taken), twa::said::info::names::taken() + ": " + tal::text::date(local(2026, 8, 12, 18, 4), tal::text::Style::stamp));
    SAME(row_of(photo, Field::place), twa::said::info::names::place() + ": " + twa::said::info::spot(tal::text::number(54.352, 4), "N", tal::text::number(18.6466, 4), "W"));
    SAME(row_of(photo, Field::orientation), twa::said::info::names::orientation() + ": " + twa::said::info::orientations::right());
    SAME(row_of(photo, Field::rating), twa::said::info::names::rating() + ": ★★★★☆");
    SAME(row_of(photo, Field::caption), twa::said::info::names::caption() + ": Zachód");
    SAME(row_of(photo, Field::keywords), twa::said::info::names::keywords() + ": morze, zachód");
    SAME(row_of(photo, Field::author), twa::said::info::names::author() + ": hv6erT");
    SAME(row_of(photo, Field::copyright), twa::said::info::names::copyright() + ": —");
    OUGHT(editable_of(photo) == (std::vector<Field>{Field::taken, Field::orientation, Field::rating, Field::caption, Field::keywords, Field::author, Field::copyright}));

    Description film;

    film.type = "video/x-matroska";
    film.properties.duration = std::chrono::milliseconds{(1 * 3600 + 56 * 60 + 43) * 1000};
    film.streams = {Stream{Stream::Kind::video, "HEVC", "", "", 3840, 2160, 10, tal::meta::Transfer::pq, std::nullopt, std::nullopt, std::nullopt},
                    Stream{Stream::Kind::audio, "TrueHD", "en", "", std::nullopt, std::nullopt, std::nullopt, std::nullopt, 8, std::nullopt, std::nullopt},
                    Stream{Stream::Kind::audio, "AC-3", "pl", "", std::nullopt, std::nullopt, std::nullopt, std::nullopt, 6, std::nullopt, std::nullopt},
                    Stream{Stream::Kind::subtitle, "SRT", "pl", "", std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt},
                    Stream{Stream::Kind::subtitle, "SRT", "en", "", std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt}};

    const std::vector<Property> films = twa::media_properties({film}, 1, 1);

    SAME(films.front().label, twa::said::info::groups::video());
    SAME(value_of(films, Field::duration), std::string{"1:56:43"});
    SAME(value_of(films, Field::video), "HEVC 3840×2160 · " + twa::said::info::bits("10") + " · HDR10");
    SAME(value_of(films, Field::audio), std::string{"TrueHD 7.1 · en; AC-3 5.1 · pl"});
    SAME(value_of(films, Field::subtitles), std::string{"pl, en"});
    SAME(value_of(films, Field::cover), twa::said::info::none());
    OUGHT(editable_of(films).empty());

    Description song;

    song.type = "audio/flac";
    song.properties = tal::meta::Properties{std::chrono::milliseconds{3852000}, 96000, 2, 24, 2914000};
    song.fields = {{tal::meta::Scheme::vorbis, "TITLE", std::string{"Nokturny"}}, {tal::meta::Scheme::vorbis, "ARTIST", std::string{"Pires"}}, {tal::meta::Scheme::vorbis, "DATE", std::string{"1996"}}};
    song.pictures = {tal::meta::Picture{tal::meta::Role::front, "image/jpeg", "", 1000}};

    const std::vector<Property> songs = twa::media_properties({song}, 1, 1);

    SAME(songs.front().label, twa::said::info::groups::sound());
    SAME(value_of(songs, Field::duration), std::string{"1:04:12"});
    SAME(value_of(songs, Field::sampling), twa::said::info::sampled(twa::said::info::kilohertz("96"), "24"));
    SAME(value_of(songs, Field::channels), twa::said::info::stereo());
    SAME(value_of(songs, Field::bitrate), twa::said::info::kilobits(tal::text::number(2914, 0)));
    SAME(value_of(songs, Field::title), std::string{"Nokturny"});
    SAME(value_of(songs, Field::artist), std::string{"Pires"});
    SAME(value_of(songs, Field::year), std::string{"1996"});
    SAME(value_of(songs, Field::cover), twa::said::info::held_picture("image/jpeg"));
    OUGHT(value_of(songs, Field::album).empty());

    Description pdf;

    pdf.type = "application/pdf";
    pdf.document = tal::meta::Document{"1.7", 12, {tal::meta::Sheet{595.28, 841.89, 12}}, 11, 3, 1, 8, 0, false, false};

    const std::vector<Property> pdfs = twa::media_properties({pdf}, 1, 1);

    SAME(value_of(pdfs, Field::version), std::string{"1.7"});
    SAME(value_of(pdfs, Field::pages), std::string{"12"});
    SAME(value_of(pdfs, Field::page_size), std::string{"A4"});
    SAME(value_of(pdfs, Field::text_pages), twa::said::info::of("11", "12"));
    SAME(value_of(pdfs, Field::encrypted), twa::said::info::no());

    pdf.document->sheets.front() = tal::meta::Sheet{300, 400, 1};

    SAME(value_of(twa::media_properties({pdf}, 1, 1), Field::page_size), twa::said::info::millimetres("106", "141"));

    Description other = photo_described();

    other.photo->model = "Pixel 8";
    other.photo->make = "Google";
    other.fields.erase(other.fields.begin());

    const std::vector<Property> two = twa::media_properties({photo_described(), other, std::nullopt}, 2, 2);

    SAME(two.front().label, twa::said::info::groups::photos());
    SAME(value_of(two, Field::camera), twa::said::info::different());
    SAME(value_of(two, Field::rating), twa::said::info::different());
    SAME(value_of(two, Field::caption), std::string{"Zachód"});
    SAME(value_of(twa::media_properties({song, song}, 2, 2), Field::duration), std::string{"2:08:24"});

    Description bare;

    bare.type = "audio/mpeg";
    bare.fields = {{tal::meta::Scheme::id3v2, "TIT2", std::string{"Nokturny"}}, {tal::meta::Scheme::id3v2, "TITLE", std::string{"Nokturny"}}};

    const std::vector<Property> bare_rows = twa::media_properties({bare}, 1, 1);

    SAME(row_of(bare_rows, Field::group), twa::said::info::groups::sound() + ": ");
    SAME(value_of(bare_rows, Field::title), std::string{"Nokturny"});
    OUGHT(twa::media_properties({song, film}, 2, 2).empty());
    SAME(twa::media_properties({song, std::nullopt}, 1, 3).front().value, twa::said::info::read("1", "3"));

    song.damaged = true;

    SAME(value_of(twa::media_properties({song}, 1, 1), Field::damaged), twa::said::info::damaged());
    SAME(twa::taken_stamp("2024-07-08T09:10:11+02:00"), twa::taken_stamp("2024-07-08T09:10:11"));
    OUGHT(twa::taken_stamp("2024-07-08T09:10:11").has_value());
    OUGHT(!twa::taken_stamp("2024-07"));
    OUGHT(!twa::taken_stamp("2024-07-08"));
    SAME(twa::turned(2, true), std::uint8_t{7});
    SAME(twa::turned(7, false), std::uint8_t{2});
    SAME(twa::turned(8, true), std::uint8_t{1});

    Description south = photo_described();

    south.photo->place->latitude = -33.8688;

    SAME(value_of(twa::media_properties({south}, 1, 1), Field::place), twa::said::info::spot(tal::text::number(33.8688, 4), "S", tal::text::number(18.6466, 4), "W"));
}

// The rows of a film's medium from what the container and the picture say: the container with
// its version, the programs that wrote it and when, the picture's profile, frames (rate, whether
// constant, count), aspect, chroma subsampling, HDR (transfer, mastering display, light levels)
// and colours by the names of H.273; each track with its bitrate, bytes and flags set. An HDR10
// film from mkvmerge, an SDR one from ffmpeg of a varying rate, and an HLG one graded on a display
// of its own; the names of the codes of H.273.
TRIAL("Info: the rows of a film's container, picture and tracks") {
    using tal::meta::Description;
    using tal::meta::Stream;
    using namespace std::chrono;

    Description hdr10;
    Stream picture{Stream::Kind::video, "hevc", "", "", 3840, 1600, 10, tal::meta::Transfer::pq};
    const tal::meta::Mastering display{.primaries = {{{0.708, 0.292}, {0.170, 0.797}, {0.131, 0.046}}}, .white = {0.3127, 0.329}, .darkest = 0.0001, .brightest = 1000};
    const system_clock::time_point written = sys_days{year{2022} / 1 / 12} + hours{8} + minutes{14} + seconds{27};

    picture.profile = "Main 10@L5.1@High";
    picture.frame_rate = tal::meta::Ratio{24000, 1001};
    picture.constant_rate = true;
    picture.frames = 223000;
    picture.aspect = tal::meta::Ratio{12, 5};
    picture.chroma = "4:2:0";
    picture.colour = tal::meta::Colour{.primaries = 9, .transfer = 16, .matrix = 9, .full_range = false, .brightest_content = 1003, .brightest_frame = 241, .mastering = display};
    picture.bitrate = 47'300'000;
    picture.bytes = 55'000'000'000;
    picture.by_default = true;

    Stream atmos{Stream::Kind::audio, "truehd", "eng", "", std::nullopt, std::nullopt, std::nullopt, std::nullopt, 8};
    Stream lector{Stream::Kind::audio, "ac3", "pol", "", std::nullopt, std::nullopt, std::nullopt, std::nullopt, 6};
    Stream words{Stream::Kind::subtitle, "srt", "pol"};

    atmos.bitrate = 4'612'000;
    atmos.by_default = true;
    lector.bitrate = 640'000;
    lector.by_default = false;
    lector.commentary = true;
    words.by_default = false;
    words.forced = true;
    hdr10.type = "video/x-matroska";
    hdr10.streams = {picture, atmos, lector, words};
    hdr10.container = tal::meta::Container{.format = "Matroska", .version = "4", .application = "mkvmerge v64.0.0 64-bit",
                                           .library = "libebml v1.4.2 + libmatroska v1.6.4", .made = written};

    const std::vector<Property> rows = twa::media_properties({hdr10}, 1, 1);

    SAME(value_of(rows, Field::container), twa::said::info::versioned("Matroska", "4"));
    SAME(value_of(rows, Field::application), std::string{"mkvmerge v64.0.0 64-bit · libebml v1.4.2 + libmatroska v1.6.4"});
    SAME(value_of(rows, Field::encoded), tal::text::date(written, tal::text::Style::stamp));
    SAME(value_of(rows, Field::profile), std::string{"Main 10@L5.1@High"});
    SAME(value_of(rows, Field::frames), twa::said::info::frame_rate_exact(tal::text::number(23.976, 3), "24000/1001") + " · " + twa::said::info::constant() + " · " +
                                            twa::said::info::frames_count(223000, tal::text::number(223000, 0)));
    SAME(value_of(rows, Field::aspect), tal::text::number(2.4, 2) + ":1");
    SAME(value_of(rows, Field::chroma), std::string{"4:2:0"});
    SAME(value_of(rows, Field::hdr), "PQ · " + twa::said::info::display("BT.2020", tal::text::number(0.0001, 4), tal::text::number(1000, 0)) + " · " +
                                         twa::said::info::light("1003", "241"));
    SAME(value_of(rows, Field::colours), "BT.2020 · PQ · BT.2020 NCL · " + twa::said::info::range_limited());
    SAME(value_of(rows, Field::video), "hevc 3840×1600 · " + twa::said::info::bits("10") + " · HDR10 · " + twa::said::info::megabits(tal::text::number(47.3, 1)) + " · " +
                                           tal::text::size(55'000'000'000) + " · " + twa::said::info::flags::default_());
    SAME(value_of(rows, Field::audio), "truehd 7.1 · eng · " + twa::said::info::kilobits(tal::text::number(4612, 0)) + " · " + twa::said::info::flags::default_() +
                                           "; ac3 5.1 · pol · " + twa::said::info::kilobits(tal::text::number(640, 0)) + " · " + twa::said::info::flags::commentary());
    SAME(value_of(rows, Field::subtitles), "pol · " + twa::said::info::flags::forced());

    Description sdr;
    Stream plain{Stream::Kind::video, "h264", "", "", 1920, 1080};

    plain.profile = "High@L4.1";
    plain.frame_rate = tal::meta::Ratio{25, 1};
    plain.constant_rate = false;
    plain.aspect = tal::meta::Ratio{16, 9};
    plain.colour = tal::meta::Colour{.primaries = 200, .transfer = 2, .matrix = 1, .full_range = true};
    sdr.type = "video/mp4";
    sdr.streams = {plain};
    sdr.container = tal::meta::Container{.format = "MPEG-4", .version = "isom", .application = "Lavf60.3.100"};

    const std::vector<Property> simple = twa::media_properties({sdr}, 1, 1);

    SAME(value_of(simple, Field::container), twa::said::info::versioned("MPEG-4", "isom"));
    SAME(value_of(simple, Field::application), std::string{"Lavf60.3.100"});
    OUGHT(value_of(simple, Field::encoded).empty());
    SAME(value_of(simple, Field::frames), twa::said::info::frame_rate(tal::text::number(25, 0)) + " · " + twa::said::info::varying());
    SAME(value_of(simple, Field::aspect), std::string{"16:9"});
    OUGHT(value_of(simple, Field::hdr).empty());
    OUGHT(value_of(simple, Field::chroma).empty());
    SAME(value_of(simple, Field::colours), twa::said::info::code("200") + " · BT.709 · " + twa::said::info::range_full());
    SAME(value_of(simple, Field::video), std::string{"h264 1920×1080"});

    Description hlg;
    Stream broadcast{Stream::Kind::video, "hevc", "", "", 1920, 1080, 10, tal::meta::Transfer::hlg};
    const tal::meta::Mastering own{.primaries = {{{0.6, 0.3}, {0.2, 0.7}, {0.1, 0.1}}}, .white = {0.3127, 0.329}, .darkest = 0.005, .brightest = 4000};

    broadcast.colour = tal::meta::Colour{.mastering = own};
    hlg.type = "video/mp4";
    hlg.streams = {broadcast};
    hlg.container = tal::meta::Container{.format = "MPEG-4", .library = "Lavf60.3.100"};

    const std::vector<Property> graded = twa::media_properties({hlg}, 1, 1);

    SAME(value_of(graded, Field::container), std::string{"MPEG-4"});
    SAME(value_of(graded, Field::application), std::string{"Lavf60.3.100"});
    SAME(value_of(graded, Field::hdr), "HLG · " + twa::said::info::display_plain(tal::text::number(0.005, 4), tal::text::number(4000, 0)));
    OUGHT(value_of(graded, Field::colours).empty());
    OUGHT(value_of(graded, Field::profile).empty());

    SAME(twa::primaries_named(12), std::string{"Display P3"});
    SAME(twa::primaries_named(1), std::string{"BT.709"});
    SAME(twa::transfer_named(8), twa::said::info::linear());
    SAME(twa::transfer_named(18), std::string{"HLG"});
    SAME(twa::transfer_named(99), twa::said::info::code("99"));
    SAME(twa::matrix_named(0), std::string{"RGB"});
    SAME(twa::matrix_named(10), std::string{"BT.2020 CL"});
    OUGHT(twa::matrix_named(2).empty() && twa::primaries_named(2).empty() && twa::transfer_named(2).empty());
}

// What the frames tell of a film's sounds in their rows: the commercial name in place of the codec
// (or the codec with its profile), the bitrate with its peak, the mode of the bitrate, lossless,
// the delay after the picture when there is one; an MP3 by the mode of its bitrate and its encoder
// with the settings.
TRIAL("Info: the rows of sounds by their frames, and of an MP3 by its encoder") {
    using tal::meta::Description;
    using tal::meta::Stream;

    Description film;
    Stream atmos{Stream::Kind::audio, "truehd", "eng", "", std::nullopt, std::nullopt, std::nullopt, std::nullopt, 8};
    Stream master{Stream::Kind::audio, "dts", "pol", "", std::nullopt, std::nullopt, std::nullopt, std::nullopt, 8};
    Stream small{Stream::Kind::audio, "aac", "eng", "", std::nullopt, std::nullopt, std::nullopt, std::nullopt, 2};

    atmos.commercial = "Dolby TrueHD with Dolby Atmos";
    atmos.bitrate = 4'612'000;
    atmos.peak_bitrate = 7'834'000;
    atmos.bitrate_mode = tal::meta::BitrateMode::variable;
    atmos.lossless = true;
    atmos.delay = std::chrono::milliseconds{0};
    master.commercial = "DTS-HD Master Audio";
    master.peak_bitrate = 6'000'000;
    master.lossless = true;
    master.delay = std::chrono::milliseconds{-5};
    small.profile = "HE-AAC";
    small.bitrate_mode = tal::meta::BitrateMode::constant;
    small.lossless = false;
    film.type = "video/x-matroska";
    film.streams = {Stream{Stream::Kind::video, "hevc"}, atmos, master, small};

    const std::vector<Property> rows = twa::media_properties({film}, 1, 1);

    SAME(value_of(rows, Field::audio), "Dolby TrueHD with Dolby Atmos 7.1 · eng · " + twa::said::info::kilobits(tal::text::number(4612, 0)) + " (" +
                                           twa::said::info::peak(twa::said::info::kilobits(tal::text::number(7834, 0))) + ") · " + twa::said::info::flow_varying() + " · " +
                                           twa::said::info::lossless() + "; DTS-HD Master Audio 7.1 · pol · (" + twa::said::info::peak(twa::said::info::kilobits(tal::text::number(6000, 0))) +
                                           ") · " + twa::said::info::lossless() + " · " + twa::said::info::delay("-5") + "; aac HE-AAC " + twa::said::info::stereo() + " · eng · " +
                                           twa::said::info::flow_constant());

    Description song;
    Stream lame{Stream::Kind::audio, "mp3"};

    lame.bitrate_mode = tal::meta::BitrateMode::variable;
    lame.encoder = "LAME3.100";
    lame.settings = "-V 2 -q 2 -lowpass 19.5";
    song.type = "audio/mpeg";
    song.properties = tal::meta::Properties{std::chrono::milliseconds{200000}, 44100, 2, std::nullopt, 190000};
    song.streams = {lame};

    const std::vector<Property> sounds = twa::media_properties({song}, 1, 1);

    SAME(value_of(sounds, Field::bitrate_mode), twa::said::info::varying());
    SAME(value_of(sounds, Field::encoder), std::string{"LAME3.100 · -V 2 -q 2 -lowpass 19.5"});

    song.streams.front().settings.clear();
    song.streams.front().bitrate_mode = tal::meta::BitrateMode::constant;

    const std::vector<Property> plain = twa::media_properties({song}, 1, 1);

    SAME(value_of(plain, Field::bitrate_mode), twa::said::info::constant());
    SAME(value_of(plain, Field::encoder), std::string{"LAME3.100"});

    song.streams.push_back(Stream{Stream::Kind::audio, "mp3"});

    const std::vector<Property> two = twa::media_properties({song}, 1, 1);

    OUGHT(value_of(two, Field::encoder).empty() && value_of(two, Field::bitrate_mode).empty());
}

// The rows of a film from its encoder, Dolby Vision, chapters and attachments: HDR with Dolby
// Vision first (the profile with the compatibility, the layers, what the base layer is compatible
// with), the encoder and its settings, the count of the chapters, the count of the attachments
// with at most five names; the subtitles with the count of their entries.
TRIAL("Info: the rows of a film's encoder, Dolby Vision, chapters and attachments") {
    using tal::meta::Description;
    using tal::meta::Stream;

    Description film;
    Stream picture{Stream::Kind::video, "hevc", "", "", 3840, 2160, 10, tal::meta::Transfer::pq};
    Stream words{Stream::Kind::subtitle, "srt", "pol"};

    picture.dolby_vision = tal::meta::DolbyVision{.version_major = 1, .profile = 8, .level = 6, .rpu = true, .bl = true, .compatibility = 1};
    picture.encoder = "x265 3.5+1";
    picture.settings = "cpuid=1111039 / frame-threads=4";
    words.frames = 1834;
    film.type = "video/x-matroska";
    film.streams = {picture, words};
    film.chapters = {{std::chrono::milliseconds{0}, std::nullopt, "Początek", ""}, {std::chrono::milliseconds{40}, std::nullopt, "Koniec", ""}};

    for (const std::string_view name : {"cover.jpg", "small_cover.jpg", "a.ttf", "b.ttf", "c.ttf", "d.ttf"})
        film.attachments.push_back(tal::meta::Attachment{std::string{name}, "font/ttf", 10, ""});

    const std::vector<Property> rows = twa::media_properties({film}, 1, 1);

    SAME(value_of(rows, Field::hdr), "Dolby Vision 8.1 · BL+RPU · " + twa::said::info::compatible("HDR10") + " · PQ");
    SAME(value_of(rows, Field::encoder), std::string{"x265 3.5+1"});
    SAME(value_of(rows, Field::settings), std::string{"cpuid=1111039 / frame-threads=4"});
    SAME(value_of(rows, Field::chapters), std::string{"2"});
    SAME(value_of(rows, Field::attachments), std::string{"6 · cover.jpg, small_cover.jpg, a.ttf, b.ttf, c.ttf, …"});
    SAME(value_of(rows, Field::subtitles), "pol · " + twa::said::info::entries(1834, tal::text::number(1834, 0)));

    film.streams.front().dolby_vision = tal::meta::DolbyVision{.profile = 7, .rpu = true, .el = true, .bl = true, .compatibility = 6};
    film.streams.front().transfer.reset();
    film.attachments.resize(1);
    film.chapters.clear();

    const std::vector<Property> second = twa::media_properties({film}, 1, 1);

    SAME(value_of(second, Field::hdr), "Dolby Vision 7.6 · BL+EL+RPU · " + twa::said::info::compatible("Blu-ray"));
    SAME(value_of(second, Field::attachments), std::string{"1 · cover.jpg"});
    OUGHT(value_of(second, Field::chapters).empty());

    film.streams.front().dolby_vision = tal::meta::DolbyVision{.profile = 5, .rpu = true, .bl = true};

    SAME(value_of(twa::media_properties({film}, 1, 1), Field::hdr), std::string{"Dolby Vision 5 · BL+RPU"});
}

// A photo in the Info shows its fields once read, under the head of its group, which takes no mark;
// in its row the caption changes, an empty one clears it, the digit of a rating gives it, ← and →
// turn the photo; each change goes into the journal and Ctrl+Z gives the photo back as it was, its
// last change too. Two photos marked take keywords added to theirs (Enter) or in their place
// (Ctrl+Enter).
TRIAL("Info: the fields of photos changed in their rows, undone") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnished(desk);

    tal::meta::Edit first;

    first.description = "Morze";
    first.keywords = std::vector<std::string>{"lato"};
    photographed(desk, "/home/p.png", first);
    photographed(desk, "/home/q.png", tal::meta::Edit{});

    const auto before = entry_of(desk, "/home/p.png");

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};

    shown.folder().point("p.png");
    Shown::settled(desk, scene);

    OUGHT(scene.where("── " + twa::said::info::groups::photo() + " ──").has_value());
    SAME(value_of(shown.info().properties(), Field::caption), std::string{"Morze"});

    for (const std::string& line : shown.info().lines()) OUGHT(!line.starts_with(twa::said::info::groups::photo()));

    shown.active(2);

    const std::vector<Property> rows = shown.info().properties();
    const auto row = [&rows](Field field) {
        for (std::size_t at = 0; at < rows.size(); ++at)
            if (rows[at].field == field) return at;

        return std::size_t{0};
    };

    shown.view().table().current = row(Field::group);
    scene.press(*Key::from_string("Space"));

    OUGHT(shown.info().picked().empty());

    shown.view().table().current = row(Field::caption);
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    SAME(*shown.field().text, std::string{"Morze"});

    shown.field().text = std::string{"Bałtyk"};
    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);

    SAME(value_of(shown.info().properties(), Field::caption), std::string{"Bałtyk"});

    scene.press(Key{U'4'});
    Shown::settled(desk, scene);

    SAME(*shown.view().table().current, row(Field::caption));

    shown.view().table().current = row(Field::rating);
    scene.press(Key{U'4'});
    Shown::settled(desk, scene);

    SAME(value_of(shown.info().properties(), Field::rating), std::string{"★★★★☆"});

    scene.press(Key{Code::enter});
    scene.wait(0ms);

    SAME(*shown.field().text, std::string{"4"});

    scene.press(Key{Code::escape});
    scene.wait(0ms);

    shown.view().table().current = row(Field::orientation);
    scene.press(Key{Code::right});
    Shown::settled(desk, scene);

    SAME(value_of(shown.info().properties(), Field::orientation), twa::said::info::orientations::right());

    scene.press(Key{Code::left});
    Shown::settled(desk, scene);

    SAME(value_of(shown.info().properties(), Field::orientation), twa::said::info::orientations::normal());

    scene.press(Key{Code::left});
    Shown::settled(desk, scene);

    SAME(value_of(shown.info().properties(), Field::orientation), twa::said::info::orientations::left());

    shown.view().table().current = row(Field::rating);
    scene.press(Key{Code::enter});
    scene.wait(0ms);
    shown.field().text = std::string{"7"};
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    SAME(shown.view().note(), twa::said::info::rating_wrong());

    scene.press(Key{Code::escape});
    shown.view().table().current = row(Field::taken);
    scene.press(Key{Code::enter});
    scene.wait(0ms);
    shown.field().text = std::string{"2025-01-02 03:04"};
    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);

    SAME(value_of(shown.info().properties(), Field::taken), tal::text::date(local(2025, 1, 2, 3, 4), tal::text::Style::stamp));

    shown.view().table().current = row(Field::caption);
    scene.press(Key{Code::enter});
    scene.wait(0ms);
    shown.field().text = std::string{};
    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);

    SAME(value_of(shown.info().properties(), Field::caption), std::string{"—"});
    OUGHT(!twa::photo_text(tal::wait(desk.loop, tal::meta::described(Path{"/home/p.png"}, tal::Port<tal::fs::Files>{desk.memory})), twa::PhotoField::caption));
    SAME(shown.screen->journal().records().size(), std::size_t{7});
    SAME(shown.screen->journal().entry(0, 1).text, twa::said::journal::alter_named("p.png"));

    Journal read;

    OUGHT(read.read(shown.screen->journal().written()));
    SAME(read.records().size(), shown.screen->journal().records().size());

    for (std::size_t at = 0; at < read.records().size(); ++at) OUGHT(read.records()[at].steps == shown.screen->journal().records()[at].steps);

    for (int undo = 0; undo < 7; ++undo) {
        scene.press(Key{U'z', Mods{.ctrl = true}});
        Shown::settled(desk, scene);
    }

    const tal::meta::Description back = tal::wait(desk.loop, tal::meta::described(Path{"/home/p.png"}, tal::Port<tal::fs::Files>{desk.memory}));

    SAME(twa::photo_text(back, twa::PhotoField::caption), std::optional<std::string>{"Morze"});
    OUGHT(!twa::photo_rating(back));
    OUGHT(!twa::photo_text(back, twa::PhotoField::taken));
    SAME(back.photo->orientation, std::uint8_t{1});
    OUGHT(entry_of(desk, "/home/p.png").modified == before.modified);

    shown.folder().point("p.png");
    shown.folder().toggle();
    shown.folder().point("q.png");
    shown.folder().toggle();
    shown.folder().point("A");
    shown.folder().toggle();
    Shown::settled(desk, scene);

    OUGHT(scene.where("── " + twa::said::info::groups::photos() + " ──").has_value());
    OUGHT(!scene.where(twa::said::info::read("1", "2")).has_value());

    const std::vector<Property> both = shown.info().properties();
    std::size_t words = 0;

    for (std::size_t at = 0; at < both.size(); ++at)
        if (both[at].field == Field::keywords) words = at;

    shown.active(2);
    shown.view().table().current = words;
    scene.press(Key{Code::enter});
    scene.wait(0ms);

    SAME(shown.view().note(), twa::said::info::keywords_note());

    shown.field().text = std::string{"lato, morze, góry"};
    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);

    const auto keywords_of = [&desk](const char* where) { return twa::photo_keywords(tal::wait(desk.loop, tal::meta::described(Path{where}, tal::Port<tal::fs::Files>{desk.memory}))); };

    OUGHT(keywords_of("/home/p.png") == (std::vector<std::string>{"lato", "morze", "góry"}));
    OUGHT(keywords_of("/home/q.png") == (std::vector<std::string>{"lato", "morze", "góry"}));

    shown.view().table().current = words;
    scene.press(Key{Code::enter});
    scene.wait(0ms);
    shown.field().text = std::string{"zima"};
    scene.press(Key{Code::enter, Mods{.ctrl = true}});
    Shown::settled(desk, scene);

    OUGHT(keywords_of("/home/p.png") == (std::vector<std::string>{"zima"}));
    OUGHT(keywords_of("/home/q.png") == (std::vector<std::string>{"zima"}));
    SAME(shown.screen->journal().entry(0, 1).text, twa::said::journal::alter(2, "2"));
}

// Alt+P carries the fields of a photo picked in the Info onto the photos marked, each as the photo
// under the cursor holds it and one it lacks cleared, as one change undone together; an entry that
// is no photo is passed over, and from one that is no photo nothing carries.
TRIAL("Carry: the fields of a photo carried onto the photos marked") {
    Desk desk;
    Scene scene{{.screen = {100, 30}}};

    furnished(desk);

    tal::meta::Edit model;
    tal::meta::Edit other;

    model.description = "Morze";
    model.rating = 3;
    model.orientation = 6;
    other.description = "Stare";
    other.creator = "Ktoś";
    other.keywords = std::vector<std::string>{"stare"};
    photographed(desk, "/home/p.png", model);
    photographed(desk, "/home/q.png", other);

    Shown shown{desk, scene, tal::Port<tal::fs::Files>{desk.memory}};
    const auto described = [&desk](const char* where) { return tal::wait(desk.loop, tal::meta::described(Path{where}, tal::Port<tal::fs::Files>{desk.memory})); };
    const auto text = [](const tal::meta::Description& one, twa::PhotoField field) { return twa::photo_text(one, field).value_or("none"); };

    shown.folder().point("p.png");
    Shown::settled(desk, scene);

    for (const Field one : {Field::caption, Field::author, Field::rating, Field::keywords, Field::orientation}) shown.info().pick(one);

    shown.folder().point("q.png");
    shown.folder().toggle();
    shown.folder().point("c.txt");
    shown.folder().toggle();
    shown.folder().point("p.png");
    Shown::settled(desk, scene);

    scene.press(Key{U'p', Mods{.alt = true}});
    UNTIL(desk.loop, shown.top<tal::Message>() != nullptr);
    Shown::settled(desk, scene);

    OUGHT(scene.where(twa::said::forms::carry_title("p.png")).has_value());
    OUGHT(scene.where("• " + twa::said::info::names::caption() + ": Morze").has_value());
    OUGHT(scene.where("• " + twa::said::info::names::rating() + ": ★★★☆☆").has_value());
    OUGHT(scene.where("• " + twa::said::info::names::author() + ": —").has_value());

    scene.press(Key{Code::enter});
    Shown::settled(desk, scene);

    const tal::meta::Description carried = described("/home/q.png");

    SAME(text(carried, twa::PhotoField::caption), std::string{"Morze"});
    SAME(text(carried, twa::PhotoField::author), std::string{"none"});
    SAME(twa::photo_rating(carried), std::optional<std::int64_t>{3});
    OUGHT(twa::photo_keywords(carried).empty());
    SAME(carried.photo->orientation, std::uint8_t{6});
    OUGHT(shown.layers->top() == shown.screen.get());
    SAME(shown.screen->journal().records().size(), std::size_t{1});
    SAME(shown.screen->journal().entry(0, 1).text, twa::said::journal::alter_named("q.png"));

    scene.press(Key{U'z', Mods{.ctrl = true}});
    Shown::settled(desk, scene);

    const tal::meta::Description back = described("/home/q.png");

    SAME(text(back, twa::PhotoField::caption), std::string{"Stare"});
    SAME(text(back, twa::PhotoField::author), std::string{"Ktoś"});
    OUGHT(!twa::photo_rating(back));
    OUGHT(twa::photo_keywords(back) == (std::vector<std::string>{"stare"}));
    SAME(back.photo->orientation, std::uint8_t{1});

    scene.press(Key{U'y', Mods{.ctrl = true}});
    Shown::settled(desk, scene);

    SAME(text(described("/home/q.png"), twa::PhotoField::caption), std::string{"Morze"});

    scene.press(Key{U'z', Mods{.ctrl = true}});
    Shown::settled(desk, scene);

    shown.folder().point("c.txt");
    Shown::settled(desk, scene);
    scene.press(Key{U'p', Mods{.alt = true}});
    UNTIL(desk.loop, shown.top<tal::Message>() != nullptr);
    Shown::settled(desk, scene);

    OUGHT(scene.where(twa::said::forms::carry_none().substr(0, 20)).has_value());
}
