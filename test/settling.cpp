#include "twa/paths.hpp"
#include "twa/settings.hpp"
#include "talcite/fs.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "talcite/bytes.hpp"
#include "talcite/json.hpp"
#include "talcite/loop.hpp"
#include "twa/codecs.hpp"
#include "twa/lang.hpp"

#include "proving.hpp"
#include "stage.hpp"

namespace {

namespace stdfs = std::filesystem;

using twa::Settings;

// Settings live in the user directory, and tests must not touch it: neither read what the user keeps
// there nor write into it. So we substitute a temporary directory, and we do it before the first
// test starts: `Settings` asks the environment when it is constructed, which happens inside a test,
// long after this static object was built.
struct Nesting {
    // Points the configuration directory at a fresh temporary one and loads English into it.
    Nesting() {
        const stdfs::path where = stdfs::temp_directory_path() / "twa-proby";

        std::error_code why;

        stdfs::remove_all(where, why);
        stdfs::create_directories(where, why);

#ifdef _WIN32
        ::_wputenv_s(L"APPDATA", where.wstring().c_str());
#else
        ::setenv("XDG_CONFIG_HOME", talcite::fs::to_string(where).c_str(), 1);
#endif

        // English is a file like any other language, and without it the screen has nothing to say
        // with, so the bundled `lang/en-US.json` goes into the substituted directory, as it would at
        // installation. Language tests that want the directory without it clean it up themselves.
        const stdfs::path root = stdfs::path{__FILE__}.parent_path().parent_path();

        stdfs::create_directories(where / "twa" / "lang", why);
        stdfs::copy_file(root / "lang" / "en-US.json", where / "twa" / "lang" / "en-US.json",
                         stdfs::copy_options::overwrite_existing, why);

        // `Lang` starts without words, and in the program the startup reads English; here we do it
        // once, before the first test, on a loop set up just for this read (the layers come in on the
        // loop).
        talcite::Loop loop;

        (void)outcome(loop, twa::Lang::instance().read("en-US"));
    }
};

const Nesting nesting;

// The file where `Settings` without an argument keeps the settings, in the substituted directory.
stdfs::path spot() { return twa::paths::user() / "settings.json"; }

// A read carried through to the end on the test's loop: true when the file was there and could be
// read. A missing file and a damaged file both give false; `damaged()` tells which of the two.
bool reread(talcite::Loop& loop, Settings& one) {
    if (!outcome(loop, one.read()).empty()) return false;

    std::error_code why;

    return !one.damaged() && stdfs::is_regular_file(one.where(), why);
}

// Each test has its own instance, but the file is shared, so it starts by removing the file the
// previous test left, a damaged one too: `read` without a file clears the damage flag.
void fresh(talcite::Loop& loop, Settings& one) {
    std::error_code why;

    stdfs::remove(spot(), why);

    (void)reread(loop, one);
}

// The raw contents of a file; empty when it cannot be read.
std::string text(const stdfs::path& where = spot()) {
    std::ifstream input{where, std::ios::binary};

    return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// Where the original of a repaired or restored settings file is set aside.
stdfs::path broken() {
    stdfs::path made = spot();

    made += ".broken";

    return made;
}

// Whether the `.broken` copy is for the owner only, since the original holds keys to services. On
// Windows `std::filesystem` cannot see the rights (they are an access list), so the talcite test of
// `fs::rights` checks this instead.
bool narrowed() {
#ifdef _WIN32
    return true;
#else
    const stdfs::perms rights = stdfs::status(broken()).permissions() & stdfs::perms::all;

    return rights == (stdfs::perms::owner_read | stdfs::perms::owner_write);
#endif
}

// A settings text as a value, through the same seam the program writes with. Our value's `==` also
// compares the order of keys.
talcite::json::Value parsed(std::string_view text) {
    return twa::codecs::json().decoded(talcite::bytes(text));
}

// The settings file as a value.
talcite::json::Value inside() {
    std::ifstream input{spot(), std::ios::binary};

    return parsed(std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}});
}

// Writes the given text as the settings file.
void planted(std::string_view what) {
    std::error_code why;

    stdfs::create_directories(spot().parent_path(), why);

    std::ofstream output{spot(), std::ios::binary | std::ios::trunc};

    output << what;
}

}

TRIAL("Settings: the built-in value is there before anyone saved anything") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    same(one.get<int>("share", "port"), 9418);
    same(one.get<std::string>("appearance", "skin"), std::string{"twilight-dark"});
    same(one.get<bool>("panel", "hidden"), false);
    same(one.get<std::vector<std::string>>("panel", "columns").size(), std::size_t{3});
}

// A read starts afresh: what was in the store but is not in the file goes away. The file is the
// truth about deviations from the defaults, not an addition to what is in memory.
TRIAL("Settings: read starts afresh and drops what the file does not have") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    planted(R"({"share": {"port": 7000}})");

    one.set("panel", "hidden", true);

    ought(reread(loop, one));
    same(one.get<int>("share", "port"), 7000);
    same(one.get<bool>("panel", "hidden"), false);
    ought(!one.changed("panel", "hidden"));

    fresh(loop, one);
}

TRIAL("Settings: a key outside the built-in ones does not exist and asking for it throws") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    ought(!one.has("share", "brak"));

    threw((void)one.get<int>("share", "brak"));
}

TRIAL("Settings: set overrides, plain still returns the built-in value") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("share", "port", 5000);

    same(one.get<int>("share", "port"), 5000);
    same(one.plain<int>("share", "port"), 9418);
}

TRIAL("Settings: changed tells a touched value from an untouched one") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    ought(!one.changed("share", "port"));

    one.set("share", "port", 5000);

    ought(one.changed("share", "port"));
    ought(!one.changed("share", "limit"));

    one.reset("share", "port");

    ought(!one.changed("share", "port"));
    same(one.get<int>("share", "port"), 9418);
}

TRIAL("Settings: reset without arguments drops all changes") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("share", "port", 5000);
    one.set("appearance", "skin", "wieczor");

    one.reset();

    ought(!one.changed("share", "port"));
    ought(!one.changed("appearance", "skin"));
    same(one.get<std::string>("appearance", "skin"), std::string{"twilight-dark"});
}

TRIAL("Settings: the file holds only the difference") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("appearance", "skin", "wieczor");

    one.write().get();

    ought(inside() == parsed(R"({"appearance":{"skin":"wieczor"}})"));
}

TRIAL("Settings: a value of the wrong type in the file gives way to the built-in one") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    planted(R"({"share":{"port":"duzo"},"panel":{"hidden":true}})");

    ought(reread(loop, one));

    same(one.get<int>("share", "port"), 9418);
    same(one.get<bool>("panel", "hidden"), true);
}

TRIAL("Settings: a foreign key survives a save") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    planted(R"({"nowe":{"cos":1}})");

    ought(reread(loop, one));
    one.write().get();

    ought(inside() == parsed(R"({"nowe":{"cos":1}})"));

    const std::vector<std::string> made = one.keys();

    ought(std::find(made.begin(), made.end(), std::string{"nowe.cos"}) != made.end());
}

TRIAL("Settings: read reverts what was not saved") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("appearance", "skin", "wieczor");

    one.write().get();

    one.set("appearance", "skin", "poranek");

    ought(reread(loop, one));

    same(one.get<std::string>("appearance", "skin"), std::string{"wieczor"});
}

TRIAL("Settings: a string, a number, a boolean and a list come back as what they are") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    const std::string named = "poranek";

    one.set("appearance", "skin", named);
    one.set("share", "port", 5000);
    one.set("panel", "hidden", true);
    one.set("panel", "columns", std::vector<std::string>{"name", "size"});

    one.write().get();
    ought(reread(loop, one));

    same(one.get<std::string>("appearance", "skin"), std::string{"poranek"});
    same(one.get<int>("share", "port"), 5000);
    same(one.get<bool>("panel", "hidden"), true);
    same(one.get<std::vector<std::string>>("panel", "columns").size(), std::size_t{2});
}

// A list section is an array of flat objects, the only such type in the settings. The empty list is
// the built-in value, so it does not go to the file; a non-empty one comes back from the file
// whole. Libraries have no such list: a library is a directory with `.twa`.
TRIAL("Settings: a list section is built in empty and comes back from the file whole") {
    talcite::Loop loop;

    using Listed = std::vector<std::map<std::string, std::string>>;

    Settings one;

    fresh(loop, one);

    ought(one.get<Listed>("mailboxes").empty());
    ought(!one.changed("mailboxes"));
    ought(!one.has("libraries"));

    one.set("mailboxes", Listed{{{"name", "Filmy"}, {"here", "/media/films"}}});

    ought(one.changed("mailboxes"));
    one.write().get();

    one.reset();

    ought(one.get<Listed>("mailboxes").empty());
    ought(reread(loop, one));

    const Listed back = one.get<Listed>("mailboxes");

    same(back.size(), std::size_t{1});
    same(back.front().at("name"), std::string{"Filmy"});
    same(back.front().at("here"), std::string{"/media/films"});
    ought(one.has("shelf", "confirm_erase"));
}

TRIAL("Settings: the list of keys uses dots and knows all built-in ones") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    const std::vector<std::string> made = one.keys();

    ought(std::find(made.begin(), made.end(), std::string{"share.port"}) != made.end());
    ought(std::find(made.begin(), made.end(), std::string{"keys.tmdb"}) != made.end());
    ought(std::find(made.begin(), made.end(), std::string{"metadata.key"}) == made.end());
    ought(std::find(made.begin(), made.end(), std::string{"appearance.skin"}) != made.end());
    ought(std::find(made.begin(), made.end(), std::string{"share"}) == made.end());

    // Every value lies in a section: no top-level key is a leaf, except the list sections
    // `mailboxes` and `programs`, which are lists and therefore count as leaves.
    for (const std::string& key : made)
        if (key.find('.') == std::string::npos) ought(key == "mailboxes" || key == "programs");
}

#ifndef _WIN32

TRIAL("Settings: the saved file cannot be read by just anyone") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("appearance", "skin", "wieczor");

    one.write().get();

    struct stat told{};

    same(::stat(spot().c_str(), &told), 0);
    same(told.st_mode & static_cast<::mode_t>(0077), static_cast<::mode_t>(0));
}

#endif

// A file that cannot be read stays untouched until the user decides what to do: overwriting it
// would lose everything in it, keys to services included.
TRIAL("Settings: a broken file is damaged, and saving leaves it alone") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    ought(!one.damaged());

    const std::string broken = R"({"appearance": {"skin": "wieczor",}, "keys": {"tmdb": "tajne"})";

    planted(broken);

    ought(!reread(loop, one));
    ought(one.damaged());

    // The program runs on the built-in values.
    same(one.get<std::string>("appearance", "skin"), std::string{"twilight-dark"});

    one.set("panel", "hidden", true);

    threw(one.write().get());

    same(text(), broken);

    // A missing file is an ordinary first run, not damage.
    fresh(loop, one);

    ought(!one.damaged());

    one.write().get();

    ought(!one.damaged());
}

// Repair: what people usually break by hand (comments, a trailing comma, a BOM) goes away, and the
// content stays. The original lies next to it as `.broken`, the file is readable again, and the
// flag is cleared.
TRIAL("Settings: repair removes comments, commas and the BOM, the original stays next to it") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    const std::string broken_text = "\xEF\xBB\xBF{\n"
                                    "  // skórka na wieczór\n"
                                    "  \"appearance\": {\"skin\": \"wieczor\", /* było: sand */},\n"
                                    "  \"keys\": {\"tmdb\": \"tajne // nie komentarz\",},\n"
                                    "  \"panel\": {\"columns\": [\"name\", \"size\",],},\n"
                                    "}\n";

    planted(broken_text);

    ought(!reread(loop, one));
    ought(one.damaged());

    same(outcome(loop, one.repair()), std::string{});

    ought(!one.damaged());
    same(one.get<std::string>("appearance", "skin"), std::string{"wieczor"});
    same(one.get<std::string>("keys", "tmdb"), std::string{"tajne // nie komentarz"});
    same(one.get<std::vector<std::string>>("panel", "columns"), (std::vector<std::string>{"name", "size"}));
    same(text(broken()), broken_text);
    ought(narrowed());

    ought(reread(loop, one));
    ought(!one.damaged());
    same(one.get<std::string>("appearance", "skin"), std::string{"wieczor"});

    std::error_code why;

    stdfs::remove(broken(), why);
}

// A cut-off end, as in a file written halfway, is closed: the string first, then the brackets. A
// pair cut off before its value or in the middle of a word is dropped whole.
TRIAL("Settings: repair closes a cut-off file and drops a cut-off pair") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    const std::vector<std::pair<std::string, std::string>> cases{
        {R"({"appearance": {"skin": "wiec)", "wiec"},
        {R"({"appearance": {"skin": "wieczor"}, "panel": {"hidden": tru)", "wieczor"},
        {R"({"appearance": {"skin": "wieczor", "language":)", "wieczor"},
        {R"({"appearance": {"skin": "wieczor", "lang)", "wieczor"},
        {R"({"appearance": {"skin": "wieczor"}, "panel": {"columns": ["name", "si)", "wieczor"},
        {R"({"appearance": {"skin": "a\)", "a"},
    };

    for (const auto& [given, skin] : cases) {
        fresh(loop, one);

        planted(given);

        ought(!reread(loop, one));

        same(outcome(loop, one.repair()), std::string{});

        ought(!one.damaged());
        same(one.get<std::string>("appearance", "skin"), skin);
        same(one.get<bool>("panel", "hidden"), false);
        same(one.get<std::string>("appearance", "language"), std::string{"auto"});
    }

    // An array cut off in the middle of a word: the word is dropped, whatever was whole stays.
    fresh(loop, one);

    planted(R"({"panel": {"columns": ["name", "size", nul)");

    ought(!reread(loop, one));

    same(outcome(loop, one.repair()), std::string{});
    same(one.get<std::vector<std::string>>("panel", "columns"), (std::vector<std::string>{"name", "size"}));

    // An array cut off in the middle of a string: the string is closed and stays, like any cut-off
    // string.
    fresh(loop, one);

    planted(R"({"panel": {"columns": ["name", "si)");

    ought(!reread(loop, one));

    same(outcome(loop, one.repair()), std::string{});
    same(one.get<std::vector<std::string>>("panel", "columns"), (std::vector<std::string>{"name", "si"}));

    std::error_code why;

    stdfs::remove(broken(), why);
}

// What cannot be repaired without guessing, repair does not touch: a rejection, the file untouched,
// the flag kept, no copy next to it.
TRIAL("Settings: repair refuses when the text cannot be repaired") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    std::error_code why;

    stdfs::remove(broken(), why);

    for (const std::string given : {"to nie jest JSON", "[1, 2, 3]", "{\"a\" 1}"}) {
        planted(given);

        ought(!reread(loop, one));

        const std::string said = outcome(loop, one.repair());

        ought(said.find("cannot be repaired") != std::string::npos);
        ought(one.damaged());
        same(text(), given);
        ought(!stdfs::exists(broken()));
    }
}

// Restoring the built-in values: the original next to it, the file empty, the flag cleared. Keys to
// services go too, which is why the copy is kept.
TRIAL("Settings: restore keeps the original next to it and starts from the built-in values") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    const std::string given = R"({"appearance": {"skin": "wieczor"}, "keys": {"tmdb": "tajne")";

    planted(given);

    ought(!reread(loop, one));

    // A change in memory goes too: "built-in" means built-in, not "built-in plus whatever was
    // already changed".
    one.set("panel", "hidden", true);

    same(outcome(loop, one.restore()), std::string{});

    ought(!one.damaged());
    same(one.get<std::string>("appearance", "skin"), std::string{"twilight-dark"});
    same(one.get<bool>("panel", "hidden"), false);
    same(text(broken()), given);
    ought(narrowed());
    ought(inside() == parsed("{}"));

    std::error_code why;

    stdfs::remove(broken(), why);
}

// A BOM at the start is not damage: the decoder skips it, so repair has nothing to do here.
TRIAL("Settings: a BOM at the start of the file reads without repair") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    planted("\xEF\xBB\xBF{\"appearance\": {\"skin\": \"wieczor\"}}");

    ought(reread(loop, one));
    ought(!one.damaged());
    same(one.get<std::string>("appearance", "skin"), std::string{"wieczor"});

    fresh(loop, one);
}
