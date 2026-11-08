#include "sweep.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/settings.hpp"

#include "tal/testing.hpp"
#include "scanner.hpp"
#include "stage.hpp"

// Scanning what came over the network, on the twa side: the files under the roots one by one, the
// result with the names of dangerous files and the count of unanswered ones, the roots that hold a
// dangerous file, and the setting. On POSIX a scanner is planted in PATH (`Scanner`) under the
// ClamAV name, reporting an infection through its exit code.

namespace {

namespace stdfs = std::filesystem;

using namespace twa::ui;
using sharing::Scanner;

// Writes a file with the given contents, creating its folders.
void written(const stdfs::path& where, const std::string& what) {
    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);
    std::ofstream{where, std::ios::binary} << what;
}

}

TRIAL("Scan: a root holds a file below it or is the file itself, a neighbor with a similar name does not") {
    const stdfs::path base = stdfs::path{"poczekalnia"};
    const std::vector<stdfs::path> bad{base / "Heat (1995)" / "Heat.mkv"};

    OUGHT(holds(base / "Heat (1995)", bad));
    OUGHT(holds(base / "Heat (1995)" / "Heat.mkv", bad));
    OUGHT(holds(base / "Heat (1995)" / "." / "Heat.mkv", bad));
    OUGHT(!holds(base / "Heat (1995) 2", bad));
    OUGHT(!holds(base / "Heat (1995)" / "Heat.srt", bad));
    OUGHT(!holds(base / "Heat (1995)", {}));
}

TRIAL("Scan: the setting is automatic, after asking or off, and an unknown value means automatic") {
    twa::Settings settings{nooked("twa-skan-ustawienie") / "settings.json"};

    OUGHT(sweeping_of(settings) == Sweeping::automatic);

    settings.set("share", "scan", std::string{"ask"});
    OUGHT(sweeping_of(settings) == Sweeping::asking);

    settings.set("share", "scan", std::string{"off"});
    OUGHT(sweeping_of(settings) == Sweeping::off);
}

TRIAL("Scan: the message names the dangerous files by name") {
    const std::string said = flagged({stdfs::path{"a"} / "Heat.mkv", stdfs::path{"b"} / "codec.exe"});

    OUGHT(said.find("Heat.mkv, codec.exe") != std::string::npos);
    OUGHT(said.find(talcite::fs::to_string(stdfs::path{"a"} / "Heat.mkv")) == std::string::npos);
}

// The hint line speaks only when the scanner answered for none of the files: a scan of nothing,
// or one with some answers, says nothing there.
TRIAL("Scan: the hint line tells only when no file got an answer") {
    OUGHT(!unanswered(Swept{{}, 3, 3}).empty());
    OUGHT(unanswered(Swept{{}, 3, 2}).empty());
    OUGHT(unanswered(Swept{{}, 0, 0}).empty());
}

TRIAL("Scan: files under the roots one by one, a dangerous one by name, no answer without a scanner") {
#ifndef _WIN32
    const stdfs::path root = nooked("twa-skan-pliki");

    written(root / "Heat (1995)" / "Heat.mkv", "obraz");
    written(root / "Heat (1995)" / "Extras" / "codec.exe", "ZARAZA");
    written(root / "Heat.srt", "napisy");

    {
        const Scanner scanner{root / "bin"};

        const Swept got = swept({root / "Heat (1995)", root / "Heat.srt"}, "twa").get();

        SAME(got.files, std::size_t{3});
        SAME(got.unanswered, std::size_t{0});
        SAME(got.infected.size(), std::size_t{1});
        OUGHT(!got.infected.empty() && got.infected.front().filename() == "codec.exe");
        OUGHT(holds(root / "Heat (1995)", got.infected));
        OUGHT(!holds(root / "Heat.srt", got.infected));
    }

    {
        const Scanner none{root / "pusto", false};

        const Swept got = swept({root / "Heat (1995)"}, "twa").get();

        SAME(got.files, std::size_t{2});
        SAME(got.unanswered, std::size_t{2});
        OUGHT(got.infected.empty());
    }

    const Swept nothing = swept({}, "twa").get();

    SAME(nothing.files, std::size_t{0});
#endif
}
