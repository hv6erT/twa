#include "twa/rewrite.hpp"

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

#include "talcite/fs.hpp"
#include "talcite/loop.hpp"

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "tal/testing.hpp"
#include "stage.hpp"

using twa::Rewrite;

namespace {

namespace stdfs = std::filesystem;

// A fresh directory for every trial; a counter instead of the trial's name, because paths in
// trials should be boring.
stdfs::path nook() {
    static std::atomic<int> counted{0};

    return nooked("twa-przepis-" + std::to_string(counted.fetch_add(1)));
}

// Writes the text into a file, replacing what was there.
void planted(const stdfs::path& where, std::string_view text) {
    std::ofstream{where, std::ios::binary} << text;
}

// The whole contents of a file.
std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    std::ostringstream held;

    held << input.rdbuf();

    return held.str();
}


// A whole write: open, the pieces in order (three bytes each), seal.
Rewrite rewritten(const stdfs::path& where, Rewrite::Way way, std::string_view text) {
    const Rewrite one{where, way};

    one.open().get();

    for (std::size_t at = 0; at < text.size(); at += 3) one.write(talcite::bytes(text.substr(at, 3))).get();

    one.seal().get();

    return one;
}

// The number of `.new` files in the directory; after a successful write and after cleanup there
// are none at all.
std::size_t leftovers(const stdfs::path& folder) {
    std::size_t many = 0;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{folder})
        if (one.path().extension() == ".new") ++many;

    return many;
}

}

TRIAL("Rewrite: the setting's words are safe, auto and direct, and an unknown one is auto") {
    SAME(static_cast<int>(Rewrite::way_of("safe")), static_cast<int>(Rewrite::Way::safe));
    SAME(static_cast<int>(Rewrite::way_of("auto")), static_cast<int>(Rewrite::Way::automatic));
    SAME(static_cast<int>(Rewrite::way_of("direct")), static_cast<int>(Rewrite::Way::direct));
    SAME(static_cast<int>(Rewrite::way_of("Safe")), static_cast<int>(Rewrite::Way::automatic));
    SAME(static_cast<int>(Rewrite::way_of("")), static_cast<int>(Rewrite::Way::automatic));
}

TRIAL("Rewrite: a regular file goes through a side file and a rename, nothing is left behind") {
    const stdfs::path where = nook();
    const stdfs::path one = where / "plik.txt";

    planted(one, "stare");

    const Rewrite made = rewritten(one, Rewrite::Way::automatic, "nowa treść");

    OUGHT(!made.direct());
    SAME(inside(one), std::string{"nowa treść"});
    SAME(leftovers(where), std::size_t{0});
}

TRIAL("Rewrite: a new file gets created, also with direct") {
    const stdfs::path where = nook();

    (void)rewritten(where / "nowy.txt", Rewrite::Way::automatic, "abc");
    (void)rewritten(where / "wprost.txt", Rewrite::Way::direct, "def");

    SAME(inside(where / "nowy.txt"), std::string{"abc"});
    SAME(inside(where / "wprost.txt"), std::string{"def"});
    SAME(leftovers(where), std::size_t{0});
}

TRIAL("Rewrite: a directory in place of a file rejects the open") {
    const stdfs::path where = nook();

    stdfs::create_directories(where / "katalog");

    THREW(Rewrite(where / "katalog", Rewrite::Way::automatic).open().get());
}

#ifndef _WIN32

// A side file and a rename would turn a named pipe into a regular file, and a direct write would
// wait for a reader forever. A non-file refuses at once and leaves nothing behind.
TRIAL("Rewrite: a named pipe rejects the open and stays a pipe") {
    const stdfs::path where = nook();
    const stdfs::path pipe = where / "potok";

    OUGHT(::mkfifo(pipe.c_str(), 0600) == 0);

    THREW(Rewrite(pipe, Rewrite::Way::safe).open().get());

    OUGHT(stdfs::is_fifo(pipe));
    SAME(leftovers(where), std::size_t{0});
}

#endif

// Two writes of the same file at once do not share a side file: its name has a random part.
TRIAL("Rewrite: the side file has a different name every time") {
    const stdfs::path where = nook();
    const stdfs::path one = where / "plik.txt";

    planted(one, "abc");

    const Rewrite first{one, Rewrite::Way::safe};
    const Rewrite second{one, Rewrite::Way::safe};

    first.open().get();
    second.open().get();

    SAME(leftovers(where), std::size_t{2});

    first.drop();
    second.drop();
}

// An abandoned write: the target is untouched and the side file goes away, on the pool, so the
// trial waits a moment.
TRIAL("Rewrite: drop leaves the target and cleans up the side file") {
    const stdfs::path where = nook();
    const stdfs::path one = where / "plik.txt";

    planted(one, "stare");

    const Rewrite made{one, Rewrite::Way::safe};

    made.open().get();
    made.write(talcite::bytes("połowa")).get();
    made.drop();

    // Nothing comes back from here to the loop, so the bell will not ring; `awaited` polls instead.
    talcite::Loop loop;

    (void)awaited(loop, [&where] { return leftovers(where) == 0; });

    SAME(leftovers(where), std::size_t{0});
    SAME(inside(one), std::string{"stare"});
}

#ifndef _WIN32

// A hard link: `safe` breaks it (the other name keeps the old contents), while `auto` and `direct`
// write in place, so both names see the new contents.
TRIAL("Rewrite: a hard link is broken by safe, while auto and direct write in place") {
    for (const Rewrite::Way way : {Rewrite::Way::safe, Rewrite::Way::automatic, Rewrite::Way::direct}) {
        const stdfs::path where = nook();
        const stdfs::path one = where / "plik.txt";
        const stdfs::path other = where / "druga nazwa.txt";

        planted(one, "stare");
        stdfs::create_hard_link(one, other);

        const Rewrite made = rewritten(one, way, "nowe");

        SAME(inside(one), std::string{"nowe"});

        if (way == Rewrite::Way::safe) {
            OUGHT(!made.direct());
            SAME(inside(other), std::string{"stare"});
        } else {
            OUGHT(made.direct());
            SAME(inside(other), std::string{"nowe"});
        }

        SAME(leftovers(where), std::size_t{0});
    }
}

// A symbolic link stays a link, and the new contents land in its target.
TRIAL("Rewrite: a symbolic link stays, the contents go to its target") {
    const stdfs::path where = nook();
    const stdfs::path real = where / "cel.txt";
    const stdfs::path link = where / talcite::fs::from_string("skrót.txt");

    planted(real, "stare");
    stdfs::create_symlink(real, link);

    const Rewrite made = rewritten(link, Rewrite::Way::automatic, "nowe");

    OUGHT(!made.direct());
    OUGHT(stdfs::is_symlink(link));
    SAME(inside(real), std::string{"nowe"});
    SAME(leftovers(where), std::size_t{0});
}

// The target's permissions pass to the side file, so a script does not lose +x, and a file closed
// to others does not open up after a write.
TRIAL("Rewrite: after the write the file has the target's permissions") {
    const stdfs::path where = nook();
    const stdfs::path one = where / "skrypt.sh";

    planted(one, "echo 1");

    const stdfs::perms wanted = stdfs::perms::owner_all | stdfs::perms::group_read | stdfs::perms::group_exec;

    stdfs::permissions(one, wanted, stdfs::perm_options::replace);

    (void)rewritten(one, Rewrite::Way::safe, "echo 2");

    SAME(stdfs::status(one).permissions(), wanted);
}

// Given permissions are for the new file and are applied before the first byte; that is how
// `Store` protects keys.
TRIAL("Rewrite: given permissions reach the side file before the contents go") {
    const stdfs::path where = nook();
    const stdfs::path one = where / "ustawienia.json";

    planted(one, "{}");

    stdfs::permissions(one, stdfs::perms::owner_read | stdfs::perms::owner_write | stdfs::perms::others_read,
                       stdfs::perm_options::replace);

    const stdfs::perms narrow = stdfs::perms::owner_read | stdfs::perms::owner_write;
    const Rewrite made{one, Rewrite::Way::automatic, narrow};

    made.open().get();

    for (const stdfs::directory_entry& each : stdfs::directory_iterator{where})
        if (each.path().extension() == ".new") SAME(each.status().permissions(), narrow);

    made.write(talcite::bytes("{\"a\":1}")).get();
    made.seal().get();

    SAME(stdfs::status(one).permissions(), narrow);
    SAME(inside(one), std::string{"{\"a\":1}"});
}

#endif
