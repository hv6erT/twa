#include "twa/places.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/historyfield.hpp"
#include "talcite/keybar.hpp"
#include "talcite/keybaritem.hpp"
#include "talcite/loop.hpp"
#include "talcite/menu.hpp"
#include "talcite/menubar.hpp"
#include "talcite/menuitem.hpp"
#include "talcite/modals.hpp"
#include "talcite/root.hpp"
#include "talcite/span.hpp"
#include "talcite/table.hpp"
#include "talcite/term.hpp"
#include "twa/codecs.hpp"
#include "twa/event.hpp"
#include "twa/history.hpp"
#include "twa/lang.hpp"
#include "twa/panel.hpp"
#include "twa/panels.hpp"
#include "twa/program.hpp"
#include "twa/session.hpp"
#include "twa/settings.hpp"

#include "librarymenu.hpp"
#include "proving.hpp"
#include "stage.hpp"

namespace {

namespace stdfs = std::filesystem;

using twa::Place;

// An environment variable replaced for the duration of one test and restored after it; an empty
// value means unset.
class Planted {
public:
    // Remembers the current value of `name` and sets it to `value`.
    Planted(const char* name, const std::string& value) : name_(name) {
        if (const char* was = std::getenv(name)) was_ = was;

        put(value);
    }

    Planted(const Planted&) = delete;
    Planted& operator=(const Planted&) = delete;

    // Restores the remembered value, or unsets the variable when it was not set.
    ~Planted() { put(was_.value_or(std::string{})); }

private:
    // Sets the variable, or unsets it for an empty value.
    void put(const std::string& value) const {
#ifdef _WIN32
        (void)::_putenv_s(name_, value.c_str());
#else
        if (value.empty()) ::unsetenv(name_);
        else ::setenv(name_, value.c_str(), 1);
#endif
    }

    const char* name_;
    std::optional<std::string> was_;
};

// The home folder replaced for a test: `fs::home()` and the known folders follow it.
#ifdef _WIN32
constexpr const char* housed = "USERPROFILE";
#else
constexpr const char* housed = "HOME";
#endif

// A path as UTF-8 text.
std::string spelled(const stdfs::path& one) { return talcite::fs::to_string(one); }

// A place of the given group at `where`, with no details.
Place placed(Place::Group group, const stdfs::path& where) {
    Place made;

    made.group = group;
    made.where = where;

    return made;
}

// Whether the list holds a place of the given group at `where`.
bool listed(const std::vector<Place>& these, Place::Group group, const stdfs::path& where) {
    return std::any_of(these.begin(), these.end(),
                       [&](const Place& one) { return one.group == group && one.where == where; });
}

// A fresh settings file for a test program, with the panel start `start`; the language is English
// explicitly, because the tests read the texts.
stdfs::path aside(const std::string& start) {
    const stdfs::path made = nooked("twa-start-ustawienia") / "settings.json";

    std::ofstream{made, std::ios::binary} << R"({"appearance": {"language": "en-US"}, "panel": {"start": ")"
                                          << start << "\"}}\n";

    return made;
}

// Writes the program state next to the settings file.
void stated(const stdfs::path& settings, const std::string& json) {
    std::ofstream{settings.parent_path() / "state.json", std::ios::binary} << json;
}

// A path as a JSON string literal.
std::string quoted(const stdfs::path& one) {
    std::string made;

    for (const char each : spelled(one)) {
        if (each == '\\' || each == '"') made += '\\';

        made += each;
    }

    return '"' + made + '"';
}

// Turns the loop until the terminal shows the program's panels, and returns them.
twa::ui::Panels& begun(talcite::Loop& loop, talcite::Term& term, twa::ui::Program& program) {
    ought(awaited(loop, [&term, &program] {
        try {
            return term.shown() == &program.panels();
        } catch (const std::logic_error&) {
            return false;
        }
    }));

    return program.panels();
}

// Waits until the panel stands in the folder `where` with its entries listed.
bool stood(talcite::Loop& loop, const twa::ui::Panel& one, const stdfs::path& where) {
    return awaited(loop, [&one, &where] { return !one.computer() && one.where() == where && !one.entries().empty() && !one.shelving(); });
}

// Waits until the panel shows This computer with its places listed.
bool computed(talcite::Loop& loop, const twa::ui::Panel& one) {
    return awaited(loop, [&one] { return one.computer() && !one.places().empty(); });
}

// The root of the volume holding the temporary folder: / on POSIX, a drive letter on Windows.
stdfs::path rooted() { return stdfs::temp_directory_path().root_path(); }

}

// --- Paths: what is above what -------------------------------------------------------------------

TRIAL("Places: above a root is This computer, above a folder its parent") {
    ought(twa::topmost(stdfs::path{}));
    ought(twa::topmost(stdfs::path{"/"}));
    ought(!twa::topmost(stdfs::path{"/dom"}));

    same(twa::above(stdfs::path{"/"}), stdfs::path{});
    same(twa::above(stdfs::path{"/dom"}), stdfs::path{"/"});
    same(twa::above(stdfs::path{"/dom/kat/"}), stdfs::path{"/dom"});
    same(twa::above(stdfs::path{"/dom/./kat"}), stdfs::path{"/dom"});
    same(twa::above(stdfs::path{}), stdfs::path{});

#ifdef _WIN32
    ought(twa::topmost(stdfs::path{"C:\\"}));
    ought(twa::topmost(stdfs::path{"C:"}));
    ought(twa::topmost(stdfs::path{"\\\\nas\\filmy"}));
    ought(twa::topmost(stdfs::path{"\\\\nas\\filmy\\"}));
    ought(!twa::topmost(stdfs::path{"\\\\nas\\filmy\\Heat"}));

    same(twa::above(stdfs::path{"C:\\Filmy"}), stdfs::path{"C:\\"});
    same(twa::above(stdfs::path{"\\\\nas\\filmy\\Heat"}), stdfs::path{"\\\\nas\\filmy"});
    same(twa::above(stdfs::path{"\\\\nas\\filmy"}), stdfs::path{});
#endif
}

TRIAL("Places: the share, and containment by components") {
    same(twa::share_of(stdfs::path{"/dom/kat"}), stdfs::path{});

    ought(twa::within(stdfs::path{"/dom/kat"}, stdfs::path{"/dom"}));
    ought(twa::within(stdfs::path{"/dom"}, stdfs::path{"/dom/"}));
    ought(twa::within(stdfs::path{"/dom"}, stdfs::path{"/"}));
    ought(!twa::within(stdfs::path{"/domek"}, stdfs::path{"/dom"}));
    ought(!twa::within(stdfs::path{"/dom"}, stdfs::path{"/dom/kat"}));
    ought(!twa::within(stdfs::path{"/dom"}, stdfs::path{}));

#ifdef _WIN32
    same(twa::share_of(stdfs::path{"\\\\nas\\filmy\\Heat"}), stdfs::path{"\\\\nas\\filmy"});
    same(twa::share_of(stdfs::path{"C:\\Filmy"}), stdfs::path{});

    ought(twa::within(stdfs::path{"c:\\filmy\\heat"}, stdfs::path{"C:\\Filmy"}));
    ought(twa::within(stdfs::path{"C:/Filmy"}, stdfs::path{"C:\\"}));
    ought(!twa::within(stdfs::path{"D:\\Filmy"}, stdfs::path{"C:\\"}));
#endif
}

// One rule says where a place lies, everywhere in twa (`inside`): its path from the folder, "." for
// the folder itself; normal forms are one place, a relative path lies in the empty one unless it
// climbs out, and names are compared as the system compares them.
TRIAL("Places: inside gives the path from the folder, by one rule") {
    using std::optional;

    same(twa::inside(stdfs::path{"/dom/kat/plik"}, stdfs::path{"/dom"}), optional{stdfs::path{"kat"} / "plik"});
    same(twa::inside(stdfs::path{"/dom/"}, stdfs::path{"/dom"}), optional{stdfs::path{"."}});
    same(twa::inside(stdfs::path{"/dom/x/../kat"}, stdfs::path{"/dom/./"}), optional{stdfs::path{"kat"}});
    ought(!twa::inside(stdfs::path{"/dom/../inny"}, stdfs::path{"/dom"}).has_value());
    ought(!twa::inside(stdfs::path{"/domek"}, stdfs::path{"/dom"}).has_value());

    same(twa::inside(stdfs::path{"a/b"}, stdfs::path{}), optional{stdfs::path{"a"} / "b"});
    same(twa::inside(stdfs::path{}, stdfs::path{}), optional{stdfs::path{"."}});
    ought(!twa::inside(stdfs::path{"../a"}, stdfs::path{}).has_value());
    ought(!twa::inside(stdfs::path{"/a"}, stdfs::path{}).has_value());

    ought(twa::beneath(stdfs::path{"/dom/kat"}, stdfs::path{"/dom"}));
    ought(!twa::beneath(stdfs::path{"/dom/"}, stdfs::path{"/dom"}));

    ought((twa::same)(stdfs::path{"/dom/./kat/"}, stdfs::path{"/dom/kat"}));
    ought(!(twa::same)(stdfs::path{"/dom/kat"}, stdfs::path{"/dom"}));

#ifdef _WIN32
    ought((twa::same)(stdfs::path{"C:\\Filmy"}, stdfs::path{"c:/filmy"}));
    ought(twa::within(talcite::fs::from_string("C:\\\xC4\x84kcja\\Heat"), talcite::fs::from_string("c:\\\xC4\x85kcja")));
    same(twa::inside(stdfs::path{"\\\\NAS\\Filmy\\Heat"}, stdfs::path{"\\\\nas\\filmy"}), optional{stdfs::path{"Heat"}});
#else
    ought(!(twa::same)(stdfs::path{"/Filmy"}, stdfs::path{"/filmy"}));
#endif
}

// A path carried through a planned move: the moved folder itself becomes the target, what lies
// under it lies under the target the same way, and anything outside stays out.
TRIAL("Places: a path moves along with its folder, and only inside it") {
    using std::optional;

    same(twa::moved_along(stdfs::path{"Heat"} / "Heat.mkv", stdfs::path{"Heat"}, stdfs::path{"Heat (1995)"}),
         optional{stdfs::path{"Heat (1995)"} / "Heat.mkv"});
    same(twa::moved_along(stdfs::path{"Heat"}, stdfs::path{"Heat"}, stdfs::path{"Heat (1995)"}), optional{stdfs::path{"Heat (1995)"}});
    ought(!twa::moved_along(stdfs::path{"Heatwave"}, stdfs::path{"Heat"}, stdfs::path{"Heat (1995)"}).has_value());
    ought(!twa::moved_along(stdfs::path{"Inny"} / "Heat", stdfs::path{"Heat"}, stdfs::path{"Heat (1995)"}).has_value());
}

// The language from the list closest to the wanted one: the same tag, or else the same language.
TRIAL("Language: the nearest from the list") {
    const std::vector<std::string> known{"en-US", "pl-PL", "en-GB"};

    same(twa::Lang::nearest("pl-PL", known), std::string{"pl-PL"});
    same(twa::Lang::nearest("PL-pl", known), std::string{"pl-PL"});
    same(twa::Lang::nearest("pl", known), std::string{"pl-PL"});
    same(twa::Lang::nearest("en-GB", known), std::string{"en-GB"});
    same(twa::Lang::nearest("en-AU", known), std::string{"en-US"});
    same(twa::Lang::nearest("de-DE", known), std::string{});
    same(twa::Lang::nearest("", known), std::string{});

    same(twa::Lang::spoken("de-DE"), std::string{"de-DE"});
    ought(!twa::Lang::spoken("auto").empty());
}

#ifndef _WIN32

TRIAL("Language: descriptions with auto follow the system, and without a language are in English") {
    const Planted all{"LC_ALL", ""};
    const Planted messages{"LC_MESSAGES", ""};

    {
        const Planted lang{"LANG", "pl_PL.UTF-8"};

        same(twa::Lang::spoken("auto"), std::string{"pl-PL"});
    }

    const Planted lang{"LANG", "C"};

    same(twa::Lang::spoken("auto"), std::string{"en-US"});
}

#endif

// --- This computer: the list and the details -----------------------------------------------------

TRIAL("Places: folders, volumes, shares and libraries, in order, without repeats") {
    talcite::Loop loop;

    const stdfs::path house = nooked("twa-start-dom");

    stdfs::create_directories(house / "Videos");

    const Planted home{housed, spelled(house)};

    const stdfs::path shelf = nooked("twa-start-polka");

    const stdfs::path share = rooted() / "udzial";

    std::vector<Place> made;

    same(outcome(loop, twa::places({shelf}, {share, share, stdfs::path{}}).then([&made](std::vector<Place> got) {
             made = std::move(got);
         })),
         std::string{});

    // Every place has a path: a known folder that does not exist and an empty share are not listed.
    for (const Place& one : made) ought(!one.where.empty());

    ought(!made.empty());

    if (made.empty()) return;

    // Home is first. On Windows the system tells where it is (the profile's known folder), not the
    // environment variable.
    same(made.front().group, Place::Group::folder);
#ifdef _WIN32
    same(std::optional<stdfs::path>{made.front().where}, talcite::fs::folder(talcite::fs::Known::home).get());
#else
    same(made.front().where, house);
#endif
    ought(made.front().known == talcite::fs::Known::home);

    ought(listed(made, Place::Group::volume, rooted()));
    ought(listed(made, Place::Group::library, shelf));
    same(std::count_if(made.begin(), made.end(), [](const Place& one) { return one.group == Place::Group::share; }),
         std::ptrdiff_t{1});

    // The order of groups: folders, volumes, shares, libraries.
    for (std::size_t at = 1; at < made.size(); ++at) ought(made[at - 1].group <= made[at].group);

    // What a library is comes with its details, from its description.
    same(made.back().group, Place::Group::library);
    ought(!made.back().realm.has_value());
}

TRIAL("Places: the details of a volume, whether a library is reachable and what it is") {
    talcite::Loop loop;

    const stdfs::path shelf = nooked("twa-start-polka");
    const stdfs::path bare = nooked("twa-start-polka-pusta");
    const stdfs::path left = nooked("twa-start-polka-zapomniana");

    std::optional<Place> volume;
    std::optional<Place> present;
    std::optional<Place> absent;
    std::optional<Place> folder;
    std::optional<Place> file;
    std::optional<Place> empty;
    std::optional<Place> forgotten;

    std::ofstream{shelf / "plik.txt"} << "x";

    twa::shelf::Library music{shelf};

    music.realm = twa::shelf::Realm::music;

    twa::shelf::founded(music, twa::codecs::json()).get();
    twa::shelf::founded(twa::shelf::Library{left}, twa::codecs::json()).get();
    twa::shelf::forgotten(left, twa::codecs::json()).get();

    same(outcome(loop, twa::detailed(placed(Place::Group::volume, rooted())).then([&volume](Place got) { volume = got; })),
         std::string{});
    same(outcome(loop, twa::detailed(placed(Place::Group::library, shelf)).then([&present](Place got) { present = got; })),
         std::string{});
    same(outcome(loop, twa::detailed(placed(Place::Group::library, shelf / "nie ma")).then([&absent](Place got) {
             absent = got;
         })),
         std::string{});
    same(outcome(loop, twa::detailed(placed(Place::Group::folder, shelf)).then([&folder](Place got) { folder = got; })),
         std::string{});
    same(outcome(loop, twa::detailed(placed(Place::Group::library, shelf / "plik.txt")).then([&file](Place got) {
             file = got;
         })),
         std::string{});
    same(outcome(loop, twa::detailed(placed(Place::Group::library, bare)).then([&empty](Place got) { empty = got; })),
         std::string{});
    same(outcome(loop, twa::detailed(placed(Place::Group::library, left)).then([&forgotten](Place got) {
             forgotten = got;
         })),
         std::string{});

    ought(volume && volume->reachable && volume->volume.has_value() && volume->volume->space.total > 0);
    ought(present && present->reachable && !present->vacant && present->realm == twa::shelf::Realm::music);
    ought(absent && !absent->reachable);
    ought(folder && folder->reachable && !folder->volume.has_value());

    // A library whose root is a file is not a library.
    ought(file && !file->reachable);

    // A root that is there but holds no library in use is vacant: the screen forgets it.
    ought(empty && empty->reachable && empty->vacant && !empty->realm.has_value());
    ought(forgotten && forgotten->reachable && forgotten->vacant);
    ought(absent && !absent->vacant);
}

#ifdef _WIN32

// A letter that does not exist is unreachable; that is what a disconnected network drive looks
// like.
TRIAL("Places: a volume the system knows nothing about is unreachable") {
    talcite::Loop loop;

    const std::vector<stdfs::path> roots = talcite::fs::roots().get();

    std::wstring letter;

    for (wchar_t one = L'Z'; one >= L'D' && letter.empty(); --one)
        if (std::find(roots.begin(), roots.end(), stdfs::path{std::wstring{one} + L":\\"}) == roots.end())
            letter = std::wstring{one} + L":\\";

    ought(!letter.empty());

    std::optional<Place> got;

    same(outcome(loop, twa::detailed(placed(Place::Group::volume, stdfs::path{letter})).then([&got](Place made) {
             got = made;
         })),
         std::string{});

    ought(got && !got->reachable);
}

#else

// A link to a folder is a place one can enter.
TRIAL("Places: a link to a folder is the nearest folder") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-dowiazanie");

    stdfs::create_directories(base / "prawdziwy");
    stdfs::create_directory_symlink(base / "prawdziwy", base / "skrot");

    stdfs::path found;

    same(outcome(loop, twa::reached(base / "skrot").then([&found](stdfs::path got) { found = got; })), std::string{});
    same(found, base / "skrot");
}

#endif

// The nearest existing folder: itself, or else an ancestor; an empty path stays empty.
TRIAL("Places: the nearest existing folder") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-przodek");

    stdfs::create_directories(base / "a");

    stdfs::path found;

    same(outcome(loop, twa::reached(base / "a").then([&found](stdfs::path got) { found = got; })), std::string{});
    same(found, base / "a");

    same(outcome(loop, twa::reached(base / "a" / "b" / "c").then([&found](stdfs::path got) { found = got; })),
         std::string{});
    same(found, base / "a");

    same(outcome(loop, twa::reached(stdfs::path{}).then([&found](stdfs::path got) { found = got; })), std::string{});
    same(found, stdfs::path{});
}

// --- A panel on This computer --------------------------------------------------------------------

TRIAL("Panel: This computer, its rows, the cursor on a place, seeking and Enter") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>();

    top.children().add(one);

    Place home = placed(Place::Group::folder, stdfs::path{"/dom/ala"});

    home.known = talcite::fs::Known::home;

    Place disk = placed(Place::Group::volume, stdfs::path{"/"});
    Place films = placed(Place::Group::library, stdfs::path{"/dom/ala/Filmy"});

    films.realm = twa::shelf::Realm::film;

    // The panel is on screen before the content arrives, so the table knows its height.
    (void)top.render({{0, 0}, {40, 10}});

    one->hold(std::vector<Place>{home, disk, films}, stdfs::path{"/dom/ala/Filmy/Heat (1995)"});

    ought(one->computer());
    ought(one->where().empty());
    ought(one->current() == nullptr);
    ought(one->entries().empty());
    ought(one->targets().empty());

    // The cursor is on the deepest place holding the focus path: the library, not home or the disk.
    ought(one->place() != nullptr && one->place()->where == films.where);

    const talcite::Snapshot view = top.render({{0, 0}, {40, 10}});

    ought(anywhere(view, "This computer"));
    ought(anywhere(view, "/Home"));
    ought(anywhere(view, "Free"));
    ought(anywhere(view, "Films"));
    ought(anywhere(view, "/dom/ala/Filmy"));

    // The volume's details arrive later and go into its row.
    Place detailed = disk;

    talcite::fs::Volume volume;

    volume.where = disk.where;
    volume.space.total = 2048ull * 1024 * 1024;
    volume.space.free = 1024ull * 1024 * 1024;

    detailed.volume = volume;

    one->detailed(detailed);

    ought(anywhere(top.render({{0, 0}, {40, 10}}), "1024M"));

    // A volume that does not answer says it is unreachable.
    detailed.reachable = false;

    one->detailed(detailed);

    ought(anywhere(top.render({{0, 0}, {40, 10}}), "unreachable"));

    // Seeking goes by the row names, without the folder slash.
    one->table()->focus();
    one->seek();

    ought(pressed(top, U'h'));
    ought(one->place() != nullptr && one->place()->where == home.where);

    ought(pressed(top, talcite::ui::Code::escape));

    // Marking marks nothing, since places are not files.
    one->flip();
    one->mark_all();
    ought(one->table()->chosen().empty());

    // Picking a place (Enter on the screen, `Act::open`) asks to enter it, like a folder.
    int asked = 0;

    const talcite::ui::Hook heard_pick = one->on<talcite::ui::PickEvent>([&asked](talcite::ui::PickEvent&) {
        ++asked;

        return true;
    });

    one->pick();
    same(asked, 1);

    // A change of language builds the rows again (with the headers of places, not files), and the
    // cursor stays.
    const twa::Place* before = one->place();

    one->reword();

    ought(one->place() != nullptr && before != nullptr && one->place()->where == before->where);
    ought(anywhere(top.render({{0, 0}, {40, 10}}), "Free"));

    // A folder takes This computer off the panel, and the trail remembers This computer as a stop
    // on the way.
    one->hold(stdfs::path{"/dom"}, {});

    ought(!one->computer());
    ought(one->places().empty());
    ought(one->place() == nullptr);

    same(one->trail().many(), std::size_t{2});

    if (one->trail().many() == 2) ought((*one->trail().current()) == stdfs::path{"/dom"} && one->trail().front().empty());

    // Without places, picking asks for nothing.
    one->hold(std::vector<Place>{});

    asked = 0;

    one->pick();
    same(asked, 0);
}

// The same path can be a volume and a library at once; the volume's details do not take the
// library's row. The volume name: a /dev/... device says nothing and is not shown, a label is, a
// network drive shows its share, and a trailing slash on the root is dropped. A volume that does
// not answer has the color of a broken link. A library whose root no longer holds one (erased, or
// forgotten, perhaps on another computer) leaves This computer when its details say so; the cursor
// stays on its place, or goes to the place the library lay in when it stood on the library.
TRIAL("Panel: a vacant library leaves This computer, and the cursor goes to where it lay") {
    talcite::ui::Root top;

    const auto one = std::make_shared<twa::ui::Panel>();

    top.children().add(one);

    Place disk = placed(Place::Group::volume, stdfs::path{"/"});
    Place films = placed(Place::Group::library, stdfs::path{"/dom/ala/Filmy"});
    Place music = placed(Place::Group::library, stdfs::path{"/dom/ala/Muzyka"});

    (void)top.render({{0, 0}, {40, 10}});

    one->hold(std::vector<Place>{disk, films, music}, films.where);

    ought(one->place() != nullptr && one->place()->where == films.where);

    Place gone = films;

    gone.vacant = true;

    one->detailed(gone);

    same(one->places().size(), std::size_t{2});
    ought(one->place() != nullptr && one->place()->where == disk.where);
    ought(!anywhere(top.render({{0, 0}, {40, 10}}), "/dom/ala/Filmy"));

    // The cursor elsewhere stays where it was, and details of a place no longer listed change
    // nothing.
    one->table()->which(1);

    Place quiet = music;

    quiet.vacant = true;

    one->detailed(gone);

    same(one->places().size(), std::size_t{2});
    ought(one->place() != nullptr && one->place()->where == music.where);

    one->table()->which(0);
    one->detailed(quiet);

    same(one->places().size(), std::size_t{1});
    ought(one->place() != nullptr && one->place()->where == disk.where);
}

TRIAL("Panel: This computer, volume names, the same path twice, the color of an unreachable one") {
    talcite::ui::Root top;

    talcite::Style red;

    red.foreground.transparent = false;
    red.foreground.red = 255;

    top.skin(talcite::ui::Skin{{{"twa.file.stalelink", red}}});

    const auto one = std::make_shared<twa::ui::Panel>();

    top.children().add(one);

    (void)top.render({{0, 0}, {60, 12}});

    Place root = placed(Place::Group::volume, stdfs::path{"/"});
    Place usb = placed(Place::Group::volume, stdfs::path{"/media/usb/"});
    Place nas = placed(Place::Group::volume, stdfs::path{"/mnt/nas"});
    Place shelf = placed(Place::Group::library, stdfs::path{"/"});

    shelf.realm = twa::shelf::Realm::film;

    one->hold(std::vector<Place>{root, usb, nas, shelf});

    talcite::fs::Volume device;

    device.label = "/dev/sda1";
    device.space.total = 1024;

    root.volume = device;

    talcite::fs::Volume labelled;

    labelled.label = "Dane";

    usb.volume = labelled;

    talcite::fs::Volume remote;

    remote.mount = talcite::fs::Mount::remote;
    remote.source = stdfs::path{"//serwer/filmy"};

    nas.volume = remote;
    nas.reachable = false;

    one->detailed(root);
    one->detailed(usb);
    one->detailed(nas);

    same(std::count_if(one->places().begin(), one->places().end(),
                       [](const Place& each) { return each.group == Place::Group::library; }),
         std::ptrdiff_t{1});

    const talcite::Snapshot view = top.render({{0, 0}, {60, 12}});

    ought(!anywhere(view, "/dev/sda1"));
    ought(anywhere(view, "/media/usb  Dane"));
    ought(!anywhere(view, "/media/usb/"));
    ought(anywhere(view, "/mnt/nas  //serwer/filmy"));

    // Rows: 2 is /, 3 is /media/usb, 4 is /mnt/nas (unreachable).
    same(view.at({1, 4}).style.foreground, red.foreground);
    ought(!(view.at({1, 3}).style.foreground == red.foreground));
}

// --- Screen --------------------------------------------------------------------------------------

// .. in a root leads to This computer with the cursor on the volume we came from; the bar disables
// F2 to F8, and switching to the other panel, which is in a folder, enables them. The File menu
// dims its actions on files and its selections the same way, and keeps Stop and Quit as they were.
TRIAL("Screen: .. from a root opens This computer, the bar and the File menu disable file actions") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    const stdfs::path root = rooted();

    one.visit(one.left(), root);
    one.visit(one.right(), root);

    ought(stood(loop, *one.left(), root));
    ought(stood(loop, *one.right(), root));

    int placed = 0;

    const talcite::ui::Hook heard_placed = one.on<twa::ui::PlacedEvent>([&placed](twa::ui::PlacedEvent&) {
        ++placed;

        return true;
    });

    one.left()->table()->which(0);

    ought(pressed(one, talcite::ui::Code::enter));
    ought(computed(loop, *one.left()));
    ought(placed >= 1);

    ought(one.left()->place() != nullptr && one.left()->place()->group == Place::Group::volume);
    ought(one.left()->place() != nullptr && twa::within(root, one.left()->place()->where));

    const auto& items = one.keybar()->items();

    ought(items.size() == 10);

    if (items.size() != 10) return;

    ought(items[0]->enabled());

    for (std::size_t at = 1; at <= 7; ++at) ought(!items[at]->enabled());

    ought(items[8]->enabled() && items[9]->enabled());

    const talcite::ui::Menu& file = *one.menubar()->menus()[1];

    // Whether the File menu item at `at` can be picked.
    const auto live = [&file](std::size_t at) {
        const auto* item = dynamic_cast<const talcite::ui::MenuItem*>(file.children()[at].get());

        return item != nullptr && item->enabled();
    };

    // Open opens the place; Open with... and the actions on files have nothing to work on.
    for (const std::size_t at : {1, 3, 4, 5, 6, 7, 8, 9, 10, 13, 14, 15}) ought(!live(at));

    ought(live(0));
    ought(!live(11));
    ought(live(17));

    // F7 and F2 on This computer open nothing.
    (void)pressed(one, talcite::ui::Code::f7);
    (void)pressed(one, talcite::ui::Code::f2);
    ought(one.modals()->current() == nullptr);

    ought(pressed(one, talcite::ui::Code::tab));

    for (std::size_t at = 1; at <= 7; ++at) ought(items[at]->enabled());

    for (const std::size_t at : {0, 1, 3, 4, 5, 6, 7, 8, 9, 10, 13, 14, 15}) ought(live(at));

    ought(pressed(one, talcite::ui::Code::tab));

    // The volumes' details reach their rows.
    ought(awaited(loop, [&one] {
        for (const Place& each : one.left()->places())
            if (each.group == Place::Group::volume && each.volume.has_value()) return true;

        return false;
    }));

    // Enter on a place enters it: the bar comes back, and the screen says the panel has settled.
    const int before = placed;

    ought(pressed(one, talcite::ui::Code::enter));
    ought(awaited(loop, [&one] { return !one.left()->computer() && !one.left()->entries().empty(); }));

    for (std::size_t at = 1; at <= 7; ++at) ought(items[at]->enabled());

    for (const std::size_t at : {0, 1, 3, 4, 5, 6, 7, 8, 9, 10, 13, 14, 15}) ought(live(at));

    ought(placed > before);
}

// Alt+F1 and Alt+F2 open This computer in their panel, with the focus; a refresh leaves it in
// place.
TRIAL("Screen: Alt+F1 and Alt+F2 open This computer in their panel") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    const stdfs::path where = nooked("twa-start-ekran");

    one.visit(one.left(), where);
    one.visit(one.right(), where);

    ought(awaited(loop, [&one, &where] { return one.left()->where() == where && one.right()->where() == where; }));

    ought(pressed(one, talcite::ui::Code::f2, talcite::ui::Mods{.alt = true}));
    ought(computed(loop, *one.right()));
    ought(one.active() == one.right());
    ought(!one.left()->computer());

    // The cursor is on the volume holding the folder we came from.
    ought(one.right()->place() != nullptr && twa::within(where, one.right()->place()->where));

    ought(pressed(one, U'r', talcite::ui::Mods{.ctrl = true}));
    ought(computed(loop, *one.right()));

    ought(pressed(one, talcite::ui::Code::f1, talcite::ui::Mods{.alt = true}));
    ought(computed(loop, *one.left()));
    ought(one.active() == one.left());
}

// Entering a remembered folder that no longer exists: the nearest ancestor, and a sentence in the
// hint line until the next entry.
TRIAL("Screen: arrive at a vanished folder leads to an ancestor and says why") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    const stdfs::path base = nooked("twa-start-przyjscie");

    stdfs::create_directories(base / "a");
    std::ofstream{base / "a" / "plik.txt"} << "x";

    one.arrive(one.left(), base / "a" / "nie ma");

    ought(stood(loop, *one.left(), base / "a"));
    ought(one.hint()->text().find("nie ma") != std::string::npos);
    ought(one.hint()->text().find("unreachable") != std::string::npos);

    // An entry in the other panel does not touch the sentence, which is about the left one; the
    // next entry in the left panel removes it.
    one.visit(one.right(), base);

    ought(stood(loop, *one.right(), base));
    ought(!one.hint()->text().empty());

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));
    ought(one.hint()->text().empty());

    // An empty path is This computer.
    one.arrive(one.right(), {});

    ought(computed(loop, *one.right()));
}

// Esc abandons waiting for a remembered place: a panel that has not been anywhere yet goes to This
// computer, and a late answer from the pool does nothing any more.
TRIAL("Screen: Esc abandons waiting for a place") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    const stdfs::path base = nooked("twa-start-esc");

    std::ofstream{base / "plik.txt"} << "x";

    one.arrive(one.left(), base);

    // A panel that holds nothing yet says where it is going and that it is reading.
    const talcite::Snapshot waiting = one.render({{0, 0}, {100, 30}});

    // The title holds the full path: in the frame, a long Windows temporary path does not fit.
    same(one.left()->title(), talcite::fs::to_string(base));
    ought(anywhere(waiting, "Reading"));

    ought(pressed(one, talcite::ui::Code::escape));
    ought(computed(loop, *one.left()));

    settled(loop);

    ought(one.left()->computer());

    // Without waiting, Esc does not belong to the screen.
    ought(!pressed(one, talcite::ui::Code::escape) || one.left()->computer());
}

// An entry the user made while waiting for a remembered place wins; the late answer from the pool
// does nothing any more.
TRIAL("Screen: an entry while waiting wins over the remembered place") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    const stdfs::path base = nooked("twa-start-wyprzedzenie");

    stdfs::create_directories(base / "pamiec");
    stdfs::create_directories(base / "teraz");
    std::ofstream{base / "pamiec" / "plik.txt"} << "x";
    std::ofstream{base / "teraz" / "plik.txt"} << "x";

    one.arrive(one.left(), base / "pamiec");
    one.visit(one.left(), base / "teraz");

    ought(stood(loop, *one.left(), base / "teraz"));

    settled(loop);

    same(one.left()->where(), base / "teraz");
}

// Commands that would take an empty path for the program's current folder return at once on This
// computer, also from the menu, where the key bar does not disable them. New library... takes the
// place under the cursor, and This computer from a side's menu gives that side the focus.
TRIAL("Screen: the menu on This computer, what returns and what takes the place under the cursor") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    const auto item = [&one](std::size_t menu, const std::string& text) -> talcite::ui::MenuItem* {
        const talcite::ui::Menu& among = *one.menubar()->menus()[menu];

        for (std::size_t at = 0; at < among.children().many(); ++at)
            if (auto* found = dynamic_cast<talcite::ui::MenuItem*>(among.children()[at].get());
                found != nullptr && found->text() == text)
                return found;

        return nullptr;
    };

    talcite::ui::MenuItem* computer = item(4, "This computer");

    ought(computer != nullptr);

    if (computer == nullptr) return;

    computer->pick();

    ought(computed(loop, *one.right()));
    ought(one.active() == one.right());

    for (const char* text : {"Mkdir"})
        if (talcite::ui::MenuItem* found = item(1, text)) found->pick();

    if (talcite::ui::MenuItem* user = item(2, "User menu")) user->pick();

    ought(pressed(one, U't', talcite::ui::Mods{.alt = true}));

    settled(loop);

    ought(one.modals()->current() == nullptr);

    // New library..., from the Library submenu of the Right menu, for the place under the cursor.
    talcite::ui::MenuItem* library = library_item(one, LibraryItem::found, 1);

    ought(library != nullptr);

    if (library == nullptr) return;

    library->pick();

    ought(awaited(loop, [&one] { return one.modals()->current() != nullptr; }));
    ought(one.right()->place() != nullptr &&
          anywhere(one.render({{0, 0}, {100, 30}}), talcite::fs::to_string(one.right()->place()->where)));
}

// "Go to...": the path from the field, also a relative one; the field's history is the past
// entries, newest at the top.
TRIAL("Screen: Ctrl+G goes to the typed path and remembers it") {
    talcite::Loop loop;

    twa::Settings settings;

    twa::ui::Panels one{settings};

    const stdfs::path base = nooked("twa-start-przejdz");

    stdfs::create_directories(base / "podkatalog");
    std::ofstream{base / "podkatalog" / "plik.txt"} << "x";

    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));

    ought(pressed(one, U'g', talcite::ui::Mods{.ctrl = true}));
    ought(one.modals()->current() != nullptr);

    // The field holds the active panel's folder; we append the subfolder.
    typed(one, native("/podkatalog"));

    ought(pressed(one, talcite::ui::Code::enter));

    ought(stood(loop, *one.left(), base / "podkatalog"));

    same(one.went().size(), std::size_t{1});

    if (!one.went().empty()) same(one.went().front(), base / "podkatalog");

    // A relative path counts from the panel's folder.
    ought(pressed(one, U'g', talcite::ui::Mods{.ctrl = true}));

    const auto* field = dynamic_cast<talcite::ui::Form*>(one.modals()->current());

    ought(field != nullptr);

    // The field cleared completely, then .. goes up.
    for (std::size_t at = 0; at < spelled(base / "podkatalog").size() + 2; ++at)
        ought(pressed(one, talcite::ui::Code::backspace));

    typed(one, "..");

    ought(pressed(one, talcite::ui::Code::enter));

    ought(stood(loop, *one.left(), base));
    same(one.went().size(), std::size_t{2});

    if (one.went().size() == 2) {
        same(one.went().front(), base);
        same(one.went().back(), base / "podkatalog");
    }

    // The field's history is the past entries; the same place a second time is not repeated but
    // moves to the top.
    ought(pressed(one, U'g', talcite::ui::Mods{.ctrl = true}));

    std::vector<talcite::ui::HistoryField*> fields;

    const std::function<void(talcite::ui::Node&)> gather = [&](talcite::ui::Node& under) {
        if (auto* mine = dynamic_cast<talcite::ui::HistoryField*>(&under)) fields.push_back(mine);

        for (std::size_t at = 0; at < under.children().many(); ++at) gather(*under.children()[at]);
    };

    if (one.modals()->current() != nullptr) gather(*one.modals()->current());

    ought(fields.size() == 1 && fields.front()->options().many() == 2);

    typed(one, native("/podkatalog"));

    ought(pressed(one, talcite::ui::Code::enter));
    ought(stood(loop, *one.left(), base / "podkatalog"));
    same(one.went().size(), std::size_t{2});

    if (!one.went().empty()) same(one.went().front(), base / "podkatalog");

    // An empty answer changes nothing: neither Esc nor OK with an empty field.
    ought(pressed(one, U'g', talcite::ui::Mods{.ctrl = true}));
    ought(pressed(one, talcite::ui::Code::escape));
    ought(one.modals()->current() == nullptr);
    same(one.went().size(), std::size_t{2});

    // The panel stands in a folder the history does not know; an empty OK does not add it.
    stdfs::create_directories(base / "inny");
    std::ofstream{base / "inny" / "plik.txt"} << "x";

    one.visit(one.left(), base / "inny");

    ought(stood(loop, *one.left(), base / "inny"));

    ought(pressed(one, U'g', talcite::ui::Mods{.ctrl = true}));

    for (std::size_t at = 0; at < spelled(base / "inny").size() + 2; ++at)
        ought(pressed(one, talcite::ui::Code::backspace));

    ought(pressed(one, talcite::ui::Code::enter));
    ought(one.modals()->current() == nullptr);

    settled(loop);

    same(one.left()->where(), base / "inny");
    same(one.went().size(), std::size_t{2});
}

// --- Program: where the panels stand at start -----------------------------------------------------

TRIAL("Program: the first start puts the left panel at home, the right on This computer") {
    talcite::Loop loop;

    const stdfs::path house = nooked("twa-start-dom");

    std::ofstream{house / "plik.txt"} << "x";

    const Planted home{housed, spelled(house)};

    twa::Settings settings{aside("last")};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(stood(loop, *one.left(), house));
    ought(computed(loop, *one.right()));
    ought(one.active() == one.left());
}

TRIAL("Program: computer puts both panels on This computer") {
    talcite::Loop loop;

    twa::Settings settings{aside("computer")};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(computed(loop, *one.left()));
    ought(computed(loop, *one.right()));
}

// "last": the panels, the trail, the active panel, the "Go to..." history and the shares from the
// previous time.
TRIAL("Program: last puts everything where it was at exit") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-ostatnio");

    stdfs::create_directories(base / "a");
    stdfs::create_directories(base / "b");
    stdfs::create_directories(base / "Filmy");
    std::ofstream{base / "a" / "plik.txt"} << "x";

    twa::shelf::founded(twa::shelf::Library{base / "Filmy"}, twa::codecs::json()).get();

    const stdfs::path file = aside("last");

    stated(file, "{\"left\": {\"where\": " + quoted(base / "a") + ", \"trail\": [" + quoted(base / "b") + ", " +
                     quoted(base / "a") + "]}, \"right\": {\"where\": \"\"}, \"panels\": {\"active\": \"right\", "
                     "\"went\": [" + quoted(base / "b") + "], \"shares\": [" + quoted(base / "udzial") + "], "
                     "\"libraries\": [" + quoted(base / "Filmy") + "]}}");

    twa::Settings settings{file};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(stood(loop, *one.left(), base / "a"));
    ought(computed(loop, *one.right()));
    ought(one.active() == one.right());

    same(one.left()->trail().many(), std::size_t{2});

    if (one.left()->trail().many() == 2) same(one.left()->trail().front(), base / "b");

    same(one.went().size(), std::size_t{1});

    // The shares and the libraries from the previous time are listed on This computer, the library
    // with its realm once its details come.
    ought(listed(one.right()->places(), Place::Group::share, base / "udzial"));
    ought(listed(one.right()->places(), Place::Group::library, base / "Filmy"));
    ought(awaited(loop, [&one] {
        return std::any_of(one.right()->places().begin(), one.right()->places().end(),
                           [](const Place& each) { return each.group == Place::Group::library && each.realm.has_value(); });
    }));

    // Alt+↑ on the left panel walks the loaded trail.
    one.left()->table()->focus();

    ought(pressed(one, talcite::ui::Code::up, talcite::ui::Mods{.alt = true}));
    ought(awaited(loop, [&one, &base] { return one.left()->where() == base / "b"; }));
}

// The panel filter comes back with the folder, what it asks the card included: written at entry,
// read at a "last" start.
TRIAL("Program: last brings the filter back with the folder") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-filtr");

    std::ofstream{base / "film.mkv"} << "x";
    std::ofstream{base / "notatka.txt"} << "x";

    const stdfs::path file = aside("last");
    const stdfs::path state = file.parent_path() / "state.json";

    stated(file, "{\"left\": {\"where\": " + quoted(base) + ", \"filter\": \"*.mkv\", \"files\": true, "
                 "\"exact\": false, \"card\": {\"dropped\": [\"tidy\", \"nonsense\"], \"genres\": [\"Drama\"], "
                 "\"years\": {\"from\": 1980, \"upto\": 0}, \"minutes\": {\"from\": 0, \"upto\": 120}, "
                 "\"rated\": \"PG\"}}, \"right\": {\"where\": \"\"}}");

    twa::Settings settings{file};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(stood(loop, *one.left(), base));

    same(one.left()->filter().pattern, std::string{"*.mkv"});
    same(one.left()->entries().size(), std::size_t{2});
    same(one.right()->filter().pattern, std::string{});

    // What the filter asks the card comes back too, though outside a library it asks nothing; an
    // unknown mark is left out, a bound of zero is none.
    const twa::ui::Filter& back = one.left()->filter();

    ought(back.dropped == std::set<twa::ui::Mark>{twa::ui::Mark::tidy});
    ought(back.genres == std::vector<std::string>{"Drama"});
    ought(back.years == (twa::ui::Bounds{1980, std::nullopt}));
    ought(back.minutes == (twa::ui::Bounds{std::nullopt, 120}));
    same(back.rated, std::string{"PG"});

    // A changed filter goes into the state at the next write.
    twa::ui::Filter changed{"*.txt", true, true};

    changed.dropped = {twa::ui::Mark::clashing, twa::ui::Mark::unknown};
    changed.years = twa::ui::Bounds{std::nullopt, 1999};

    one.left()->filter(changed);
    one.visit(one.left(), base);

    std::string written;

    ought(awaited(loop, [&] {
        written = peeked(state);

        return written.find("*.txt") != std::string::npos;
    }));

    twa::Session read{state};

    same(outcome(loop, read.read()), std::string{});
    same(read.get<std::string>("left", "filter"), std::string{"*.txt"});
    ought(read.get<bool>("left", "exact"));
    ought(read.get<std::vector<std::string>>("left", "card", "dropped") == (std::vector<std::string>{"clashing", "unknown"}));
    ought(read.get<std::vector<std::string>>("left", "card", "genres").empty());
    same(read.get<int>("left", "card", "years", "from"), 0);
    same(read.get<int>("left", "card", "years", "upto"), 1999);
    same(read.get<std::string>("left", "card", "rated"), std::string{});
}

// The commands the command line ran come back from the state, newest first, and a command run now
// goes into it at the top.
TRIAL("Program: the command line's history comes back from the state, and a new command goes into it") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-polecenia");

    std::ofstream{base / "a.txt"} << "x";

    const stdfs::path file = aside("last");
    const stdfs::path state = file.parent_path() / "state.json";

    stated(file, "{\"left\": {\"where\": " + quoted(base) + "}, \"right\": {\"where\": \"\"}, "
                 "\"panels\": {\"commands\": [\"ls -l\", \"pwd\"]}}");

    twa::Settings settings{file};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(stood(loop, *one.left(), base));
    ought(one.commands() == (std::vector<std::string>{"ls -l", "pwd"}));

    typed(one, "cd .");
    ought(pressed(one, talcite::ui::Code::enter));

    std::string written;

    ought(awaited(loop, [&] {
        written = peeked(state);

        return written.find("cd .") != std::string::npos;
    }));

    twa::Session read{state};

    same(outcome(loop, read.read()), std::string{});
    ought(read.get<std::vector<std::string>>("panels", "commands") == (std::vector<std::string>{"cd .", "ls -l", "pwd"}));
}

// Each panel keeps its own sort order in the state, as each panel of Midnight Commander keeps its
// own: it comes back after the start, and a header click on one panel goes into the state of that
// panel alone. A side the state knows no order of starts with the default from the settings.
TRIAL("Program: each panel's sort order comes back from the state, and a change goes into it") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-porzadek");

    std::ofstream{base / "a.txt"} << "x";

    const stdfs::path file = nooked("twa-start-ustawienia") / "settings.json";
    const stdfs::path state = file.parent_path() / "state.json";

    std::ofstream{file, std::ios::binary}
        << R"({"appearance": {"language": "en-US"}, "panel": {"start": "last", "sort": "written"}})" << "\n";

    stated(file, "{\"left\": {\"where\": " + quoted(base) +
                     ", \"sort\": {\"order\": \"size\", \"reverse\": true}}, \"right\": {\"where\": " + quoted(base) +
                     "}}");

    twa::Settings settings{file};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(stood(loop, *one.left(), base));

    ought(one.left()->sort().order == twa::ui::Order::size);
    ought(one.left()->sort().reverse);
    ought(one.right()->sort().order == twa::ui::Order::modified);
    ought(!one.right()->sort().reverse);

    // Sort order from the Right menu, Reverse ticked: the right panel alone changes.
    auto* sorting = dynamic_cast<talcite::ui::MenuItem*>(one.menubar()->menus().back()->children()[10].get());

    ought(sorting != nullptr);

    sorting->pick();

    talcite::ui::KeyEvent reverse{talcite::ui::Key{U'R'}};
    talcite::ui::KeyEvent ok{talcite::ui::Key{U'O'}};

    ought(one.dispatch(reverse));
    ought(one.dispatch(ok));

    ought(one.right()->sort().order == twa::ui::Order::modified);
    ought(one.right()->sort().reverse);
    ought(one.left()->sort().order == twa::ui::Order::size);

    // The state is written a second after the change; before it the file knows no "written".
    ought(awaited(loop, [&] { return peeked(state).find("written") != std::string::npos; }));

    twa::Session read{state};

    same(outcome(loop, read.read()), std::string{});
    same(read.get<std::string>("right", "sort", "order"), std::string{"written"});
    ought(read.get<bool>("right", "sort", "reverse"));
    same(read.get<std::string>("left", "sort", "order"), std::string{"size"});
    ought(read.get<bool>("left", "sort", "reverse"));
    same(settings.get<std::string>("panel", "sort"), std::string{"written"});
}

// A folder with a name outside UTF-8 (Latin-1 from an old archive): the state holds it in stored
// form, the panel stands in it after start, and writing the state gives that form again rather than
// refusing the whole write.
TRIAL("Program: last brings back a folder named outside UTF-8 after start, and writes it") {
#ifndef _WIN32
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-latin");
    const stdfs::path odd = base / stdfs::path{std::string{"Am\xE9lie"}};

    std::error_code why;

    stdfs::create_directories(odd, why);

    if (!stdfs::exists(odd, why)) return;

    std::ofstream{odd / "film.mkv"} << "x";
    std::ofstream{base / "inny.txt"} << "x";

    const std::string kept = talcite::fs::stored(odd);

    ought(kept.find('"') == std::string::npos && kept.find('\\') == std::string::npos);

    const stdfs::path file = aside("last");
    const stdfs::path state = file.parent_path() / "state.json";

    // The trail holds a different non-UTF-8 folder than the one the panel stands in; otherwise it
    // would be in the trail even without reading, because the panel adds the place where it stands.
    const stdfs::path other = base / stdfs::path{std::string{"Ren\xE9" "e"}};

    stdfs::create_directories(other, why);

    const std::string remembered = talcite::fs::stored(other);

    stated(file, "{\"left\": {\"where\": \"" + kept + "\", \"trail\": [\"" + remembered + "\", \"" + kept +
                     "\"]}, \"right\": {\"where\": \"\"}}");

    twa::Settings settings{file};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(stood(loop, *one.left(), odd));

    ought(one.left()->trail().contains(other));

    // First a state without this name; only then does it return to the write, which shows that the
    // write carries it.
    one.visit(one.left(), base);

    ought(stood(loop, *one.left(), base));
    ought(awaited(loop, [&] { return peeked(state).find("\"where\": " + quoted(base)) != std::string::npos; }));

    one.visit(one.left(), odd);

    ought(stood(loop, *one.left(), odd));
    ought(awaited(loop, [&] { return peeked(state).find("\"where\": \"" + kept) != std::string::npos; }));
    ought(awaited(loop, [&] {
        const std::string now = peeked(state);
        const std::size_t first = now.find(kept);

        return first != std::string::npos && now.find(kept, first + 1) != std::string::npos;
    }));

    twa::Session read{state};

    same(outcome(loop, read.read()), std::string{});
    ought(talcite::fs::restored(read.get<std::string>("left", "where")) == odd);
#endif
}

// The stored folder has vanished: the nearest ancestor, and the hint line says why.
TRIAL("Program: last leads from a vanished folder to an ancestor") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-zniknal");

    std::ofstream{base / "plik.txt"} << "x";

    const stdfs::path file = aside("last");

    stated(file, "{\"left\": {\"where\": " + quoted(base / "nie ma") + ", \"trail\": [" + quoted(base) + ", " +
                     quoted(base / "nie ma") + "]}, \"right\": {\"where\": " + quoted(base) + "}}");

    twa::Settings settings{file};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(stood(loop, *one.left(), base));
    ought(stood(loop, *one.right(), base));
    ought(one.hint()->text().find("nie ma") != std::string::npos);

    // The trail stays whole, with the place that is gone, and the ancestor comes after it, so Alt+↑
    // returns to where the user really was.
    same(one.left()->trail().many(), std::size_t{3});
}

// Reading the state starts clean: a second read keeps nothing from the first.
TRIAL("State: reading starts clean") {
    talcite::Loop loop;

    const stdfs::path where = nooked("twa-start-stan-odczyt") / "state.json";

    std::ofstream{where, std::ios::binary} << R"({"left": {"where": "/a"}, "panels": {"active": "right"}})";

    twa::Session one{where};

    same(outcome(loop, one.read()), std::string{});
    same(one.get<std::string>("panels", "active"), std::string{"right"});

    std::ofstream{where, std::ios::binary | std::ios::trunc} << R"({"left": {"where": "/b"}})";

    same(outcome(loop, one.read()), std::string{});
    same(one.get<std::string>("left", "where"), std::string{"/b"});
    same(one.get<std::string>("panels", "active"), std::string{"left"});
}

// Paths from the command line win over the setting; the other side follows the setting.
TRIAL("Program: a command line path wins, a relative one counts from the current folder") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-argument");

    stdfs::create_directories(base / "kat");
    std::ofstream{base / "kat" / "plik.txt"} << "x";

    std::error_code why;

    const stdfs::path was = stdfs::current_path(why);

    stdfs::current_path(base, why);

    {
        twa::Settings settings{aside("computer")};

        talcite::Term term{{}, muted()};
        twa::ui::Program program{term, settings, {}, {}, pocketed(), {}, {stdfs::path{"kat"}}};

        twa::ui::Panels& one = begun(loop, term, program);

        ought(stood(loop, *one.left(), base / "kat"));
        ought(computed(loop, *one.right()));
    }

    stdfs::current_path(was, why);
}

// The state goes to disk a second after an entry and once more at exit, with the active panel.
TRIAL("Program: the state is written after an entry and at exit") {
    talcite::Loop loop;

    const stdfs::path base = nooked("twa-start-stan");

    stdfs::create_directories(base / "kat");
    std::ofstream{base / "kat" / "plik.txt"} << "x";

    const stdfs::path file = aside("computer");
    const stdfs::path state = file.parent_path() / "state.json";

    twa::Settings settings{file};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(computed(loop, *one.left()));

    one.visit(one.left(), base / "kat");

    ought(stood(loop, *one.left(), base / "kat"));

    std::string written;

    ought(awaited(loop, [&] {
        written = peeked(state);

        return written.find("kat") != std::string::npos;
    }));

    ought(pressed(one, talcite::ui::Code::tab));
    ought(pressed(one, talcite::ui::Code::f10));

    written = peeked(state);

    ought(written.find("\"right\"") != std::string::npos);

    twa::Session read{state};

    same(outcome(loop, read.read()), std::string{});
    same(read.get<std::string>("left", "where"), spelled(base / "kat"));
    same(read.get<std::string>("panels", "active"), std::string{"right"});
}

// A broken state file does not stop the start: the program starts as if for the first time.
TRIAL("Program: a broken state is the first time") {
    talcite::Loop loop;

    const stdfs::path house = nooked("twa-start-dom");

    std::ofstream{house / "plik.txt"} << "x";

    const Planted home{housed, spelled(house)};

    const stdfs::path file = aside("last");

    stated(file, "{\"left\": {\"where\": ");

    twa::Settings settings{file};

    talcite::Term term{{}, muted()};
    twa::ui::Program program{term, settings, {}, {}, pocketed()};

    twa::ui::Panels& one = begun(loop, term, program);

    ought(stood(loop, *one.left(), house));
    ought(computed(loop, *one.right()));
}

#ifndef _WIN32

// The program language "auto" follows the system; afterwards the test returns to English, which
// the other tests speak.
TRIAL("Program: the language auto speaks the system language") {
    talcite::Loop loop;

    const Planted all{"LC_ALL", ""};
    const Planted messages{"LC_MESSAGES", ""};
    const Planted lang{"LANG", "pl_PL.UTF-8"};

    const stdfs::path file = nooked("twa-start-ustawienia") / "settings.json";

    std::ofstream{file, std::ios::binary} << R"({"panel": {"start": "computer"}})";

    // Polish in the user's language folder, as an installation would put it there.
    const Bundled tongue{"pl-PL"};

    {
        twa::Settings settings{file};

        talcite::Term term{{}, muted()};
        twa::ui::Program program{term, settings, {}, {}, pocketed()};

        (void)begun(loop, term, program);

        same(twa::Lang::instance().code(), std::string{"pl-PL"});

        // Back to English while the terminal is alive, since the loop still turns with its work
        // then.
        same(outcome(loop, twa::Lang::instance().read("en-US")), std::string{});
    }
}

#endif
