#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/store.hpp"

#include <array>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "proving.hpp"

namespace {

namespace stdfs = std::filesystem;

// The lower layer comes in through the protected `lay()`, because the program supplies it, not
// anyone from outside. So the trial stands where `Settings` and `Lang` stand: in a subclass. If
// `lay()` were public, any code in the program could swap the defaults on the fly and `changed()`
// would stop meaning anything. The same holds for the file (`disk()`): only a subclass can switch
// it, so nobody can swap the settings file without a `reset`.
class Kept : public twa::Store {
public:
    using twa::Store::Store;

    // An alias, not a using-declaration of twa::Store::Reach: MSVC rejects a using-declaration of
    // an enumeration type from the protected part (C2248), although GCC and Clang accept it.
    using Reach = twa::Store::Reach;
    using twa::Store::disk;
    using twa::Store::lay;
    using twa::Store::text;
};

// A separate file for every trial. A counter, not the trial's name, because the name would bring
// spaces and punctuation into the path, and paths in trials should be boring.
stdfs::path nearby(std::string_view what) {
    static std::atomic<int> counted{0};

    return stdfs::temp_directory_path() /
           ("twa-magazyn-" + std::string{what} + '-' + std::to_string(counted.fetch_add(1)) +
            ".json");
}

// The whole content of the file; empty when there is none.
std::string slurped(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    std::ostringstream held;

    held << input.rdbuf();

    return held.str();
}

constexpr const char* spare =
    R"({"panel":{"width":80,"rows":25,"sort":"name"},"log":{"level":"warned"}})";

}

// The whole rule of the store in one trial: the layers do not merge. The lower one gives the value,
// the upper one covers it, and the file gets only the deviation. Without that last part, a changed
// default in a new version of the program would never reach anyone who had saved their settings
// once.
TRIAL("Store: the lower layer gives the value, the upper one covers it, and the file holds only the difference") {
    const stdfs::path where = nearby("warstwy");

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    same(one.get<int>("panel", "width"), 80);

    one.set("panel", "width", 40);

    same(one.get<int>("panel", "width"), 40);
    same(one.plain<int>("panel", "width"), 80);

    one.disk().write().await();

    same(slurped(where), std::string{"{\n  \"panel\": {\n    \"width\": 40\n  }\n}\n"});

    stdfs::remove(where);
}

// `changed` tells "a person touched this" from "the program has it so", and `reset` removes the
// deviation instead of writing the default; that is not the same, because a written default would
// stop keeping up with the program.
TRIAL("Store: changed shows what was touched, and reset removes the deviation rather than writing the default") {
    Kept one{nearby("ruszone"), twa::codecs::json()};

    one.lay(spare);

    ought(!one.changed("panel", "width"));
    ought(one.has("panel", "width"));

    one.set("panel", "width", 40);

    ought(one.changed("panel", "width"));
    ought(!one.changed("panel", "rows"));

    one.reset("panel", "width");

    ought(!one.changed("panel", "width"));
    same(one.get<int>("panel", "width"), 80);
}

TRIAL("Store: reset without arguments removes all deviations and leaves the lower layer alone") {
    Kept one{nearby("wszystkie"), twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);
    one.set("log", "level", "told");

    one.reset();

    ought(!one.changed("panel", "width"));
    ought(!one.changed("log", "level"));

    same(one.get<int>("panel", "width"), 80);
    same(one.get<std::string>("log", "level"), std::string{"warned"});
}

// A key missing from the lower layer is missing from the program: that is a programmer's mistake
// and must hurt at once. The message names the key, because otherwise it would have to be searched
// for in the whole tree.
TRIAL("Store: a key missing from the lower layer throws, and has denies it") {
    Kept one{nearby("nieznany"), twa::codecs::json()};

    one.lay(spare);

    ought(!one.has("panel", "nie-ma"));

    threw((void)one.get<int>("panel", "nie-ma"));
    threw((void)one.plain<int>("panel", "nie-ma"));

    // A stored foreign key does exist: it is most likely a setting of a newer version of the
    // program, and erasing it is not our business. There is still no default, so `plain` keeps
    // throwing.
    one.set("panel", "nie-ma", 1);

    ought(one.has("panel", "nie-ma"));

    same(one.get<int>("panel", "nie-ma"), 1);

    threw((void)one.plain<int>("panel", "nie-ma"));
}

// A person writes the file, so a string may stand where a number belongs. Such an entry must not
// break the program at startup; it gives way to the lower value as if it were not there. A read
// returns the value and changes nothing; only `take` applies the layer, where the store is read.
// `take` rejects a non-object before touching anything.
TRIAL("Store: read returns the layer, and only take applies it") {
    const stdfs::path where = nearby("wartosc");

    {
        std::ofstream out{where};

        out << R"({"panel":{"rows":3}})";
    }

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    const twa::Store::Disk& disk = one.disk();

    const talcite::json::Value layer = disk.read().await();

    same(one.get<int>("panel", "rows"), 25);
    ought(!one.changed("panel", "rows"));

    one.disk().take(layer);

    same(one.get<int>("panel", "rows"), 3);

    threw(one.disk().take(talcite::json::Value{42.0}));
    same(one.get<int>("panel", "rows"), 3);

    stdfs::remove(where);
}

// A number outside int in the file is a wrong shape: it gives way to the lower layer instead of
// going through a cast, which for it is undefined behavior.
TRIAL("Store: a number outside int gives way to the lower layer, while a boundary one passes") {
    const stdfs::path where = nearby("zakres");

    {
        std::ofstream out{where};

        out << R"({"panel":{"width":1e10,"rows":-3e9,"sort":2147483647}})";
    }

    Kept one{where, twa::codecs::json()};

    one.lay(R"({"panel":{"width":80,"rows":25,"sort":1}})");

    one.disk().take(one.disk().read().await());

    same(one.get<int>("panel", "width"), 80);
    same(one.get<int>("panel", "rows"), 25);
    same(one.get<int>("panel", "sort"), 2147483647);

    stdfs::remove(where);
}

TRIAL("Store: a value of the wrong type in the upper layer gives way to the lower one") {
    const stdfs::path where = nearby("typ");

    {
        std::ofstream out{where};

        out << R"({"panel":{"width":"duzo","rows":3}})";
    }

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.disk().take(one.disk().read().await());

    same(one.get<int>("panel", "width"), 80);
    same(one.get<int>("panel", "rows"), 3);

    // The key is changed, although no value can be taken from it; otherwise the settings window
    // would show the default and silently overwrite what a person typed into the file by hand.
    ought(one.changed("panel", "width"));

    stdfs::remove(where);
}

// `text` exists only so that `Lang` does not copy every label of the program each time a screen is
// built. Asking for the same key must return the same object, but that equality alone proves
// nothing: code that copies the string into one shared place passes it too. The property that
// decides is two strings held at once: a screen holds references to many labels at the same time,
// so a shared place would turn them all into the last one fetched.
TRIAL("Store: text returns a reference into the document, not a string from elsewhere") {
    Kept one{nearby("napis"), twa::codecs::json()};

    one.lay(spare);

    const std::array<std::string_view, 2> level{"log", "level"};
    const std::array<std::string_view, 2> sort{"panel", "sort"};

    const std::string& first = one.text(level, Kept::Reach::whole);
    const std::string& again = one.text(level, Kept::Reach::whole);
    const std::string& other = one.text(sort, Kept::Reach::whole);

    ought(&first == &again);
    ought(&first != &other);

    same(first, std::string{"warned"});
    same(other, std::string{"name"});

    one.set("log", "level", "told");

    same(one.text(level, Kept::Reach::whole), std::string{"told"});
    same(one.text(level, Kept::Reach::plain), std::string{"warned"});
}

// A value that is not a string counts as absent for `text`: in the upper layer it gives way to the
// lower one, in the lower one it throws. This is the same rule as for `get`, only without an
// attempt at conversion.
TRIAL("Store: text skips a value that is not a string") {
    Kept one{nearby("nienapis"), twa::codecs::json()};

    one.lay(R"({"log":{"level":"warned","keep":1}})");

    one.set("log", "level", 5);

    const std::array<std::string_view, 2> level{"log", "level"};
    const std::array<std::string_view, 2> keep{"log", "keep"};

    same(one.text(level, Kept::Reach::whole), std::string{"warned"});

    threw((void)one.text(keep, Kept::Reach::whole));
}

// A path with no parts does not compile at all; a static_assert guards that, which is stronger
// than any trial. What remains is an empty part, which can be typed on a keyboard and which JSON
// allows; here it is rejected where it comes in, not where it hurts.
TRIAL("Store: an empty part is not a path") {
    Kept one{nearby("pusty"), twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    ought(!one.has("panel", ""));
    ought(!one.changed(""));

    threw(one.set("panel", "", 1));
    threw((void)one.get<int>("panel", ""));

    one.reset("panel", "");

    same(one.get<int>("panel", "width"), 40);
}

// A value rather than a branch may stand on the way; then the new shape wins, because it knows
// what it wants.
TRIAL("Store: a value on the way gives way to a branch") {
    Kept one{nearby("galaz"), twa::codecs::json()};

    one.lay(spare);

    one.set("panel", 5);
    one.set("panel", "width", 40);

    same(one.get<int>("panel", "width"), 40);
}

TRIAL("Store: loading overlays the upper layer rather than replacing it") {
    const stdfs::path where = nearby("naklada");

    {
        std::ofstream out{where};

        out << R"({"panel":{"width":60}})";
    }

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "rows", 3);
    one.set("panel", "width", 10);

    one.disk().take(one.disk().read().await());

    same(one.get<int>("panel", "width"), 60);
    same(one.get<int>("panel", "rows"), 3);

    stdfs::remove(where);
}

// A missing file is not a trouble but a state, and `talcite::fs::kind` is there to ask about it.
// Reading what is not there is the caller's mistake and therefore throws.
TRIAL("Store: reading without a file throws and touches nothing") {
    Kept one{nearby("brak"), twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    ought(!stdfs::exists(one.disk().where()));
    threw(one.disk().read().await());

    same(one.get<int>("panel", "width"), 40);
}

TRIAL("Store: a broken file throws and touches nothing") {
    const stdfs::path where = nearby("zepsuty");

    {
        std::ofstream out{where};

        out << "{to nie jest json";
    }

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    ought(stdfs::exists(one.disk().where()));
    threw(one.disk().read().await());

    same(one.get<int>("panel", "width"), 40);

    stdfs::remove(where);
}

// Content that is not an object is breakage: treated as an object, a file holding just 42 could put
// the key "" into the document, the same key that `set` and `get` reject everywhere else. The same
// applies to text given to `lay()`.
TRIAL("Store: content that is not an object throws instead of inserting an empty key") {
    for (const char* what : {"42", "\"napis\"", "[1,2,3]", "true", ""}) {
        const stdfs::path where = nearby("nieobiekt");

        {
            std::ofstream out{where};

            out << what;
        }

        Kept one{where, twa::codecs::json()};

        one.set("panel", "width", 40);

        threw(one.disk().read().await());
        threw(one.lay(what));

        same(one.keys().size(), std::size_t{1});
        same(one.keys()[0], std::string{"panel.width"});

        stdfs::remove(where);
    }
}

// The listing is for showing to a person: only leaves, both layers together, without repeats. The
// branch panel is not a setting, while panel.width is.
TRIAL("Store: the key listing joins both layers, returns only leaves and has no repeats") {
    Kept one{nearby("wykaz"), twa::codecs::json()};

    one.lay(R"({"panel":{"width":80,"sort":"name"},"pusty":{}})");

    one.set("panel", "width", 40);
    one.set("nowe", "cos", 1);

    const std::vector<std::string> made = one.keys();

    same(made.size(), std::size_t{4});
    same(made[0], std::string{"nowe.cos"});
    same(made[1], std::string{"panel.sort"});
    same(made[2], std::string{"panel.width"});
    same(made[3], std::string{"pusty"});
}

TRIAL("Store: removing a key takes the empty branches with it") {
    const stdfs::path where = nearby("sprzatanie");

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("log", "level", "told");
    one.set("panel", "width", 40);

    one.reset("log", "level");

    ought(!one.changed("log", "level"));

    one.disk().write().await();

    same(slurped(where), std::string{"{\n  \"panel\": {\n    \"width\": 40\n  }\n}\n"});

    stdfs::remove(where);
}

// Switching to another file leaves the document untouched; `Lang` changes the language this way
// and clears the layer separately, through `reset()`.
TRIAL("Store: where switches the file and leaves the content alone") {
    const stdfs::path first = nearby("aim-pierwszy");
    const stdfs::path second = nearby("aim-drugi");

    Kept one{first, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    one.disk().where(second);

    same(one.get<int>("panel", "width"), 40);
    ought(one.disk().where() == second);
    ought(!stdfs::exists(one.disk().where()));

    one.disk().write().await();

    ought(!stdfs::exists(first));
    ought(stdfs::exists(second));

    stdfs::remove(second);
}

TRIAL("Store: no file beside is left after a save") {
    const stdfs::path where = nearby("obok");

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    one.disk().write().await();

    stdfs::path beside = where;

    beside += ".new";

    ought(!stdfs::exists(beside));
    ought(stdfs::exists(where));

    Kept two{where, twa::codecs::json()};

    two.lay(spare);

    two.disk().take(two.disk().read().await());

    same(two.get<int>("panel", "width"), 40);

    stdfs::remove(where);
}

// A failed rename cannot be caused by interrupting the program, but it can by a folder standing
// where the file is to go. The save must then throw and leave no file beside behind.
TRIAL("Store: a failed save leaves no file beside") {
    const stdfs::path where = nearby("nieudany");

    std::error_code why;

    stdfs::create_directories(where, why);

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    threw(one.disk().write().await());

    stdfs::path beside = where;

    beside += ".new";

    ought(!stdfs::exists(beside));

    stdfs::remove_all(where, why);
}

// An encoder that refuses to save (a string the adapter does not accept): the refusal comes as a
// promise, not as an exception from the call itself, because the window that saves the settings
// waits for the promise and shows the trouble. There is no file, because the save never started.
TRIAL("Store: an encoder refusal is a rejected promise, not an exception from the call") {
    class Refusing : public talcite::Codec<talcite::json::Value> {
    public:
        // The codec's name.
        [[nodiscard]] std::string_view name() const override { return "refusing"; }

        // Decodes with the program's real JSON codec.
        [[nodiscard]] std::string decode(const talcite::Bytes& given, talcite::json::Value& into) override {
            return twa::codecs::json().provider().decode(given, into);
        }

        // Refuses every encoding.
        [[nodiscard]] std::string encode(const talcite::json::Value&, talcite::Bytes&) override { return "no"; }
    };

    const stdfs::path where = nearby("odmowa");

    Kept one{where, twa::codecs::Json{std::make_shared<Refusing>()}};

    one.lay(spare);

    one.set("panel", "width", 40);

    bool sync = false;
    std::optional<talcite::Promise<void>> written;

    try {
        written.emplace(one.disk().write());
    } catch (const std::exception&) {
        sync = true;
    }

    ought(!sync);
    ought(written.has_value());

    if (written) threw(written->await());

    std::error_code why;

    ought(!stdfs::exists(where, why));
}

// Saves run one after another, in the order of calls. Forty saves started at once, each with a
// different snapshot: the last one stays on disk, and none ends in an error. Without the queue the
// renames would run in parallel on the pool, the one that reached the disk later would win, and on
// Windows a second rename onto the same file would be refused.
TRIAL("Store: saves run in order and the last one stays on disk") {
    const stdfs::path where = nearby("kolejka");

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    std::vector<talcite::Promise<void>> writes;

    for (int width = 1; width <= 40; ++width) {
        one.set("panel", "width", width);

        writes.push_back(one.disk().write());
        writes.back().start();
    }

    for (talcite::Promise<void>& each : writes) each.await();

    Kept two{where, twa::codecs::json()};

    two.lay(spare);

    two.disk().take(two.disk().read().await());

    same(two.get<int>("panel", "width"), 40);

    stdfs::remove(where);
}

// The queue waits for the previous save however it ended: a failed one does not block the next.
TRIAL("Store: a failed save does not stop the next one") {
    const stdfs::path where = nearby("po-nieudanym");

    std::error_code why;

    stdfs::create_directories(where, why);

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    threw(one.disk().write().await());

    stdfs::remove_all(where, why);

    one.disk().write().await();

    same(slurped(where).empty(), false);

    stdfs::remove(where);
}

// A read does not create the folder: a question should answer, not change the world.
TRIAL("Store: reading does not create the folder") {
    const stdfs::path where =
        stdfs::temp_directory_path() / "twa-magazyn-odczyt" / "glebiej" / "settings.json";

    std::error_code why;

    stdfs::remove_all(where.parent_path().parent_path(), why);

    Kept one{where, twa::codecs::json()};

    ought(!stdfs::exists(one.disk().where()));
    threw(one.disk().read().await());
    ought(!stdfs::exists(where.parent_path()));

    stdfs::remove_all(where.parent_path().parent_path(), why);
}

TRIAL("Store: the folder is created on save") {
    const stdfs::path where =
        stdfs::temp_directory_path() / "twa-magazyn-zapis" / "glebiej" / "settings.json";

    std::error_code why;

    stdfs::remove_all(where.parent_path().parent_path(), why);

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    one.disk().write().await();

    ought(stdfs::exists(where));

    stdfs::remove_all(where.parent_path().parent_path(), why);
}

#ifndef _WIN32

// Permissions make sense where the file mode decides access. On Windows the folder's access
// control list decides, and this trial has nothing to ask.
TRIAL("Store: the saved file cannot be read by just anyone") {
    const stdfs::path where = nearby("prawa");

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    one.disk().write().await();

    struct stat told{};

    same(::stat(where.c_str(), &told), 0);
    same(told.st_mode & static_cast<::mode_t>(0077), static_cast<::mode_t>(0));

    stdfs::remove(where);
}

#endif

TRIAL("Store: an object in the file where a value belongs does not break the read") {
    const stdfs::path where = nearby("ksztalt");

    {
        std::ofstream out{where};

        out << R"({"panel":{"width":{"x":1}},"log":"napis"})";
    }

    Kept one{where, twa::codecs::json()};

    one.lay(spare);

    one.set("panel", "width", 40);

    one.disk().take(one.disk().read().await());

    same(one.get<int>("panel", "width"), 80);
    same(one.get<std::string>("log", "level"), std::string{"warned"});
}

// Without a JSON provider the store has nothing to read or write with: `read`, `write` and `lay`
// throw `talcite::Unbound`, and the file stays untouched, as does the folder above it, because the
// encoding comes before the folder is created. The document in memory keeps working, since it does
// not need the seam.
TRIAL("Store: without a JSON provider the disk refuses with Unbound, while memory works") {
    const stdfs::path where = nearby("bez-dostawcy");

    std::error_code why;

    stdfs::remove(where, why);

    Kept one{where};

    one.set("panel", "width", 40);

    same(one.get<int>("panel", "width"), 40);

    bool amiss = false;

    try {
        one.disk().write().await();
    } catch (const talcite::Unbound&) {
        amiss = true;
    }

    ought(amiss);
    ought(!stdfs::exists(one.disk().where()));

    amiss = false;

    try {
        one.lay(spare);
    } catch (const talcite::Unbound&) {
        amiss = true;
    }

    ought(amiss);

    std::ofstream{where, std::ios::binary} << "{}";

    amiss = false;

    try {
        one.disk().take(one.disk().read().await());
    } catch (const talcite::Unbound&) {
        amiss = true;
    }

    ought(amiss);

    stdfs::remove(where, why);
}
