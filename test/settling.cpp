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

#include "settings.hpp"
#include "tal/executor.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/settings.hpp"
#include "tal/task.hpp"

#include "tal/testing.hpp"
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

    SAME(one.get<int>("share", "port"), 0);
    SAME(one.get<std::string>("appearance", "skin"), std::string{"twilight-dark"});
    SAME(one.get<bool>("panel", "hidden"), false);
    SAME(one.get<std::vector<std::string>>("panel", "columns").size(), std::size_t{3});
}

// A read starts afresh: what was in the store but is not in the file goes away. The file is the
// truth about deviations from the defaults, not an addition to what is in memory.
TRIAL("Settings: read starts afresh and drops what the file does not have") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    planted(R"({"share": {"port": 7000}})");

    one.set("panel", "hidden", true);

    OUGHT(reread(loop, one));
    SAME(one.get<int>("share", "port"), 7000);
    SAME(one.get<bool>("panel", "hidden"), false);
    OUGHT(!one.changed("panel", "hidden"));

    fresh(loop, one);
}

TRIAL("Settings: a key outside the built-in ones does not exist and asking for it throws") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    OUGHT(!one.has("share", "brak"));

    THREW((void)one.get<int>("share", "brak"));
}

TRIAL("Settings: set overrides, plain still returns the built-in value") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("share", "port", 5000);

    SAME(one.get<int>("share", "port"), 5000);
    SAME(one.plain<int>("share", "port"), 0);
}

TRIAL("Settings: changed tells a touched value from an untouched one") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    OUGHT(!one.changed("share", "port"));

    one.set("share", "port", 5000);

    OUGHT(one.changed("share", "port"));
    OUGHT(!one.changed("share", "limit"));

    one.reset("share", "port");

    OUGHT(!one.changed("share", "port"));
    SAME(one.get<int>("share", "port"), 0);
}

TRIAL("Settings: reset without arguments drops all changes") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("share", "port", 5000);
    one.set("appearance", "skin", "wieczor");

    one.reset();

    OUGHT(!one.changed("share", "port"));
    OUGHT(!one.changed("appearance", "skin"));
    SAME(one.get<std::string>("appearance", "skin"), std::string{"twilight-dark"});
}

TRIAL("Settings: the file holds only the difference") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("appearance", "skin", "wieczor");

    one.write().get();

    OUGHT(inside() == parsed(R"({"appearance":{"skin":"wieczor"}})"));
}

TRIAL("Settings: a value of the wrong type in the file gives way to the built-in one") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    planted(R"({"share":{"port":"duzo"},"panel":{"hidden":true}})");

    OUGHT(reread(loop, one));

    SAME(one.get<int>("share", "port"), 0);
    SAME(one.get<bool>("panel", "hidden"), true);
}

TRIAL("Settings: a foreign key survives a save") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    planted(R"({"nowe":{"cos":1}})");

    OUGHT(reread(loop, one));
    one.write().get();

    OUGHT(inside() == parsed(R"({"nowe":{"cos":1}})"));

    const std::vector<std::string> made = one.keys();

    OUGHT(std::find(made.begin(), made.end(), std::string{"nowe.cos"}) != made.end());
}

TRIAL("Settings: read reverts what was not saved") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("appearance", "skin", "wieczor");

    one.write().get();

    one.set("appearance", "skin", "poranek");

    OUGHT(reread(loop, one));

    SAME(one.get<std::string>("appearance", "skin"), std::string{"wieczor"});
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
    OUGHT(reread(loop, one));

    SAME(one.get<std::string>("appearance", "skin"), std::string{"poranek"});
    SAME(one.get<int>("share", "port"), 5000);
    SAME(one.get<bool>("panel", "hidden"), true);
    SAME(one.get<std::vector<std::string>>("panel", "columns").size(), std::size_t{2});
}

// A list section is an array of flat objects, the only such type in the settings. The empty list is
// the built-in value, so it does not go to the file; a non-empty one comes back from the file
// whole. Libraries have no such list: a library is a directory with `.twa`.
TRIAL("Settings: a list section is built in empty and comes back from the file whole") {
    talcite::Loop loop;

    using Listed = std::vector<std::map<std::string, std::string>>;

    Settings one;

    fresh(loop, one);

    OUGHT(one.get<Listed>("mailboxes").empty());
    OUGHT(!one.changed("mailboxes"));
    OUGHT(!one.has("libraries"));

    one.set("mailboxes", Listed{{{"name", "Filmy"}, {"here", "/media/films"}}});

    OUGHT(one.changed("mailboxes"));
    one.write().get();

    one.reset();

    OUGHT(one.get<Listed>("mailboxes").empty());
    OUGHT(reread(loop, one));

    const Listed back = one.get<Listed>("mailboxes");

    SAME(back.size(), std::size_t{1});
    SAME(back.front().at("name"), std::string{"Filmy"});
    SAME(back.front().at("here"), std::string{"/media/films"});
    OUGHT(one.has("shelf", "confirm_erase"));
}

TRIAL("Settings: the list of keys uses dots and knows all built-in ones") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    const std::vector<std::string> made = one.keys();

    OUGHT(std::find(made.begin(), made.end(), std::string{"share.port"}) != made.end());
    OUGHT(std::find(made.begin(), made.end(), std::string{"keys.tmdb"}) != made.end());
    OUGHT(std::find(made.begin(), made.end(), std::string{"metadata.key"}) == made.end());
    OUGHT(std::find(made.begin(), made.end(), std::string{"appearance.skin"}) != made.end());
    OUGHT(std::find(made.begin(), made.end(), std::string{"share"}) == made.end());

    // Every value lies in a section: no top-level key is a leaf, except the list sections
    // `mailboxes` and `programs`, which are lists and therefore count as leaves.
    for (const std::string& key : made)
        if (key.find('.') == std::string::npos) OUGHT(key == "mailboxes" || key == "programs");
}

#ifndef _WIN32

TRIAL("Settings: the saved file cannot be read by just anyone") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    one.set("appearance", "skin", "wieczor");

    one.write().get();

    struct stat told{};

    SAME(::stat(spot().c_str(), &told), 0);
    SAME(told.st_mode & static_cast<::mode_t>(0077), static_cast<::mode_t>(0));
}

#endif

// A file that cannot be read stays untouched until the user decides what to do: overwriting it
// would lose everything in it, keys to services included.
TRIAL("Settings: a broken file is damaged, and saving leaves it alone") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    OUGHT(!one.damaged());

    const std::string broken = R"({"appearance": {"skin": "wieczor",}, "keys": {"tmdb": "tajne"})";

    planted(broken);

    OUGHT(!reread(loop, one));
    OUGHT(one.damaged());

    // The program runs on the built-in values.
    SAME(one.get<std::string>("appearance", "skin"), std::string{"twilight-dark"});

    one.set("panel", "hidden", true);

    THREW(one.write().get());

    SAME(text(), broken);

    // A missing file is an ordinary first run, not damage.
    fresh(loop, one);

    OUGHT(!one.damaged());

    one.write().get();

    OUGHT(!one.damaged());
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

    OUGHT(!reread(loop, one));
    OUGHT(one.damaged());

    SAME(outcome(loop, one.repair()), std::string{});

    OUGHT(!one.damaged());
    SAME(one.get<std::string>("appearance", "skin"), std::string{"wieczor"});
    SAME(one.get<std::string>("keys", "tmdb"), std::string{"tajne // nie komentarz"});
    SAME(one.get<std::vector<std::string>>("panel", "columns"), (std::vector<std::string>{"name", "size"}));
    SAME(text(broken()), broken_text);
    OUGHT(narrowed());

    OUGHT(reread(loop, one));
    OUGHT(!one.damaged());
    SAME(one.get<std::string>("appearance", "skin"), std::string{"wieczor"});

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

        OUGHT(!reread(loop, one));

        SAME(outcome(loop, one.repair()), std::string{});

        OUGHT(!one.damaged());
        SAME(one.get<std::string>("appearance", "skin"), skin);
        SAME(one.get<bool>("panel", "hidden"), false);
        SAME(one.get<std::string>("appearance", "language"), std::string{"auto"});
    }

    // An array cut off in the middle of a word: the word is dropped, whatever was whole stays.
    fresh(loop, one);

    planted(R"({"panel": {"columns": ["name", "size", nul)");

    OUGHT(!reread(loop, one));

    SAME(outcome(loop, one.repair()), std::string{});
    SAME(one.get<std::vector<std::string>>("panel", "columns"), (std::vector<std::string>{"name", "size"}));

    // An array cut off in the middle of a string: the string is closed and stays, like any cut-off
    // string.
    fresh(loop, one);

    planted(R"({"panel": {"columns": ["name", "si)");

    OUGHT(!reread(loop, one));

    SAME(outcome(loop, one.repair()), std::string{});
    SAME(one.get<std::vector<std::string>>("panel", "columns"), (std::vector<std::string>{"name", "si"}));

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

        OUGHT(!reread(loop, one));

        const std::string said = outcome(loop, one.repair());

        OUGHT(said.find("cannot be repaired") != std::string::npos);
        OUGHT(one.damaged());
        SAME(text(), given);
        OUGHT(!stdfs::exists(broken()));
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

    OUGHT(!reread(loop, one));

    // A change in memory goes too: "built-in" means built-in, not "built-in plus whatever was
    // already changed".
    one.set("panel", "hidden", true);

    SAME(outcome(loop, one.restore()), std::string{});

    OUGHT(!one.damaged());
    SAME(one.get<std::string>("appearance", "skin"), std::string{"twilight-dark"});
    SAME(one.get<bool>("panel", "hidden"), false);
    SAME(text(broken()), given);
    OUGHT(narrowed());
    OUGHT(inside() == parsed("{}"));

    std::error_code why;

    stdfs::remove(broken(), why);
}

// A BOM at the start is not damage: the decoder skips it, so repair has nothing to do here.
TRIAL("Settings: a BOM at the start of the file reads without repair") {
    talcite::Loop loop;

    Settings one;

    fresh(loop, one);

    planted("\xEF\xBB\xBF{\"appearance\": {\"skin\": \"wieczor\"}}");

    OUGHT(reread(loop, one));
    OUGHT(!one.damaged());
    SAME(one.get<std::string>("appearance", "skin"), std::string{"wieczor"});

    fresh(loop, one);
}

namespace {

// A setting of the built-in values (`settings::builtin()`): its road, split and whole, and the
// shape of its value.
struct Each {
    std::vector<std::string> parts;
    std::string road;
    tal::json::Kind kind;
    bool records;
};

// The settings under `node` at `parts`, with the top-level lists as lists of records.
void gathered(const tal::json::Value& node, std::vector<std::string>& parts, std::vector<Each>& into) {
    for (std::size_t at = 0; at < node.size(); ++at) {
        const tal::json::Value& value = node.at(at);

        parts.push_back(node.names()[at]);

        if (value.kind() == tal::json::Kind::object) {
            gathered(value, parts, into);
        } else {
            std::string road;

            for (const std::string& one : parts) road += (road.empty() ? "" : ".") + one;

            into.push_back(Each{parts, road, value.kind(), parts.size() == 1});
        }

        parts.pop_back();
    }
}

// Every setting of the built-in values.
std::vector<Each> every() {
    std::vector<Each> made;
    std::vector<std::string> parts;

    gathered(tal::json::parsed(settings::builtin()), parts, made);

    return made;
}

// The parts of `one` as a road of the alpha's store.
std::vector<std::string_view> viewed(const Each& one) { return {one.parts.begin(), one.parts.end()}; }

// The settings on which the alpha's `one` and tal's `two` differ, in value or in being changed.
std::vector<std::string> differ(const Settings& one, const tal::Settings& two) {
    using Records = std::vector<std::map<std::string, std::string>>;

    std::vector<std::string> made;

    for (const Each& each : every()) {
        const std::vector<std::string_view> road = viewed(each);
        bool same = one.changed(twa::Store::Road{road}) == two.changed(tal::Setting<bool>{each.road});

        if (each.records) same = same && one.get<Records>(twa::Store::Road{road}) == two.get(tal::Setting<tal::Records>{each.road});
        else if (each.kind == tal::json::Kind::boolean) same = same && one.get<bool>(twa::Store::Road{road}) == two.get(tal::Setting<bool>{each.road});
        else if (each.kind == tal::json::Kind::integer) same = same && one.get<int>(twa::Store::Road{road}) == two.get(tal::Setting<int>{each.road});
        else if (each.kind == tal::json::Kind::string)
            same = same && one.get<std::string>(twa::Store::Road{road}) == two.get(tal::Setting<std::string>{each.road});
        else same = same && one.get<std::vector<std::string>>(twa::Store::Road{road}) == two.get(tal::Setting<std::vector<std::string>>{each.road});

        if (!same) made.push_back(each.road);
    }

    return made;
}

// Every setting of the alpha's `one` changed from its built-in value, with texts that need
// escaping and characters beyond ASCII, and two records in each list.
void changed_all(Settings& one) {
    using Records = std::vector<std::map<std::string, std::string>>;

    for (const Each& each : every()) {
        const std::vector<std::string_view> road = viewed(each);
        const twa::Store::Road at{road};

        if (each.records) one.set(at, Records{{{"name", "Filmy \"stare\""}, {"here", "C:\\filmy"}}, {{"name", "日本語 ąę"}}});
        else if (each.kind == tal::json::Kind::boolean) one.set(at, !one.get<bool>(at));
        else if (each.kind == tal::json::Kind::integer) one.set(at, one.get<int>(at) + 7);
        else if (each.kind == tal::json::Kind::string) one.set(at, one.get<std::string>(at) + " · \"zmiana\" \\ \n\t żółć");
        else {
            std::vector<std::string> list = one.get<std::vector<std::string>>(at);

            list.push_back("nowy ✓");
            one.set(at, list);
        }
    }
}

// The settings file seen by tal, beside the alpha's own when `beside` names another file.
tal::Settings next(const stdfs::path& where = spot()) { return tal::Settings{settings::builtin(), tal::Path{talcite::fs::to_string(where)}}; }

}

// The alpha (`twa::Settings`) writes the files and tal reads them: every value must come back as
// the alpha has it, and what the alpha took as changed tal takes as changed too.
TRIAL("Settings: tal reads the files the alpha wrote without loss: nothing, and a change in every setting") {
    talcite::Loop loop;
    tal::Loop beside;

    Settings one;
    tal::Settings two = next();

    fresh(loop, one);
    tal::wait(beside, two.read());
    OUGHT(every().size() > 100);
    OUGHT(differ(one, two).empty());

    one.write().get();
    tal::wait(beside, two.read());
    OUGHT(!two.damaged());
    OUGHT(differ(one, two).empty());

    changed_all(one);
    one.write().get();
    tal::wait(beside, two.read());
    OUGHT(!two.damaged());

    const std::vector<std::string> different = differ(one, two);

    SAME(different.size(), std::size_t{0});

    for (const std::string& each : different) OUGHT(each.empty());

    fresh(loop, one);
}

TRIAL("Settings: the alpha reads what tal wrote without loss") {
    talcite::Loop loop;
    tal::Loop beside;

    Settings one;

    fresh(loop, one);
    changed_all(one);
    one.write().get();

    tal::Settings two = next();

    tal::wait(beside, two.read());
    planted("{}");
    tal::wait(beside, two.write());

    Settings three;

    OUGHT(reread(loop, three));
    OUGHT(differ(three, two).empty());
    OUGHT(differ(three, two) == differ(one, two));

    fresh(loop, one);
}

TRIAL("Settings: own shortcuts from before step 1 read the same, before the step and after it") {
    talcite::Loop loop;
    tal::Loop beside;

    Settings one;
    tal::Settings two = next();

    fresh(loop, one);
    planted(R"({"shortcuts": {"panels": {"mark": "Ins"}}, "mailboxes": [{"name": "Filmy", "here": "/media/films"}]})");

    OUGHT(reread(loop, one));
    tal::wait(beside, two.read());
    OUGHT(differ(one, two).empty());
    SAME(two.get(settings::revision::number), 0);
    SAME(two.get(settings::shortcuts::panels::mark), std::string{"Ins"});

    OUGHT(twa::revised(one));
    one.write().get();
    tal::wait(beside, two.read());
    OUGHT(differ(one, two).empty());
    SAME(two.get(settings::revision::number), 1);
    SAME(two.get(settings::shortcuts::panels::mark), std::string{"Ins, RightClick, Ctrl+Click"});
    SAME(two.get(settings::mailboxes).size(), std::size_t{1});

    fresh(loop, one);
}

TRIAL("Settings: a file edited by hand is damaged for both, and both repairs give the same values") {
    talcite::Loop loop;
    tal::Loop beside;

    const std::string edited = "\xEF\xBB\xBF{\n"
                               "  // skórka na wieczór\n"
                               "  \"appearance\": {\"skin\": \"wieczor\", /* było: sand */},\n"
                               "  \"keys\": {\"tmdb\": \"tajne // nie komentarz\",},\n"
                               "  \"panel\": {\"columns\": [\"name\", \"size\",], \"guard\": 12.7},\n"
                               "  \"mailboxes\": [{\"name\": \"a\", \"here\": \"b\",},],\n"
                               "  \"share\": {\"port\": 7000, \"blocked\": [\"*.exe\"\n";
    const stdfs::path again = spot().parent_path() / "settings-tal.json";

    Settings one;
    tal::Settings two = next(again);

    fresh(loop, one);
    planted(edited);

    {
        std::ofstream output{again, std::ios::binary | std::ios::trunc};

        output << edited;
    }

    OUGHT(!reread(loop, one));
    OUGHT(one.damaged());
    tal::wait(beside, two.read());
    OUGHT(two.damaged());

    SAME(outcome(loop, one.repair()), std::string{});
    tal::wait(beside, two.repair());
    OUGHT(!one.damaged() && !two.damaged());
    OUGHT(differ(one, two).empty());
    SAME(two.get(settings::panel::guard), 12);
    SAME(two.get(settings::share::blocked), (std::vector<std::string>{"*.exe"}));

    for (const std::string_view broken : {"to nie jest JSON", "[1, 2, 3]"}) {
        planted(broken);

        {
            std::ofstream output{again, std::ios::binary | std::ios::trunc};

            output << broken;
        }

        OUGHT(!reread(loop, one));
        tal::wait(beside, two.read());
        OUGHT(one.damaged() && two.damaged());
        OUGHT(differ(one, two).empty());
    }

    std::error_code why;
    stdfs::path kept = again;

    kept += ".broken";

    for (const stdfs::path& gone : {again, kept, broken()}) stdfs::remove(gone, why);

    fresh(loop, one);
}
