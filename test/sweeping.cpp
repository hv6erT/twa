#include "sweep.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/fs.hpp"
#include "twa/settings.hpp"

#include "proving.hpp"
#include "scanner.hpp"
#include "stage.hpp"

// **Skan tego, co przyszło przez sieć** (S2e), po stronie twa: pliki spod korzeni po kolei, wynik
// z nazwami groźnych i liczbą bez odpowiedzi, korzenie, które trzymają groźny plik, i ustawienie.
// Na POSIX-ie skaner podstawiony w PATH (`Scanner`) — nazwą ClamAV, kodem wyjścia o „zarazie".

namespace {

namespace stdfs = std::filesystem;

using namespace twa::ui;
using sharing::Scanner;

void written(const stdfs::path& where, const std::string& what) {
    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);
    std::ofstream{where, std::ios::binary} << what;
}

}

TRIAL("Skan: korzeń trzyma plik pod sobą albo sam nim jest, a sąsiad o podobnej nazwie nie") {
    const stdfs::path base = stdfs::path{"poczekalnia"};
    const std::vector<stdfs::path> bad{base / "Heat (1995)" / "Heat.mkv"};

    ought(holds(base / "Heat (1995)", bad));
    ought(holds(base / "Heat (1995)" / "Heat.mkv", bad));
    ought(holds(base / "Heat (1995)" / "." / "Heat.mkv", bad));
    ought(!holds(base / "Heat (1995) 2", bad));
    ought(!holds(base / "Heat (1995)" / "Heat.srt", bad));
    ought(!holds(base / "Heat (1995)", {}));
}

TRIAL("Skan: ustawienie — sam, po pytaniu albo wcale, nieznane to sam") {
    twa::Settings settings{nooked("twa-skan-ustawienie") / "settings.json"};

    ought(sweeping_of(settings) == Sweeping::automatic);

    settings.set("share", "scan", std::string{"ask"});
    ought(sweeping_of(settings) == Sweeping::asking);

    settings.set("share", "scan", std::string{"off"});
    ought(sweeping_of(settings) == Sweeping::off);
}

TRIAL("Skan: zdanie wymienia groźne pliki po nazwie") {
    const std::string said = flagged({stdfs::path{"a"} / "Heat.mkv", stdfs::path{"b"} / "codec.exe"});

    ought(said.find("Heat.mkv, codec.exe") != std::string::npos);
    ought(said.find(talcite::fs::to_string(stdfs::path{"a"} / "Heat.mkv")) == std::string::npos);
}

TRIAL("Skan: pliki spod korzeni po kolei — groźny po nazwie, bez skanera bez odpowiedzi") {
#ifndef _WIN32
    const stdfs::path root = nooked("twa-skan-pliki");

    written(root / "Heat (1995)" / "Heat.mkv", "obraz");
    written(root / "Heat (1995)" / "Extras" / "codec.exe", "ZARAZA");
    written(root / "Heat.srt", "napisy");

    {
        const Scanner scanner{root / "bin"};

        const Swept got = swept({root / "Heat (1995)", root / "Heat.srt"}, "twa").await();

        same(got.files, std::size_t{3});
        same(got.unanswered, std::size_t{0});
        same(got.infected.size(), std::size_t{1});
        ought(!got.infected.empty() && got.infected.front().filename() == "codec.exe");
        ought(holds(root / "Heat (1995)", got.infected));
        ought(!holds(root / "Heat.srt", got.infected));
    }

    {
        const Scanner none{root / "pusto", false};

        const Swept got = swept({root / "Heat (1995)"}, "twa").await();

        same(got.files, std::size_t{2});
        same(got.unanswered, std::size_t{2});
        ought(got.infected.empty());
    }

    const Swept nothing = swept({}, "twa").await();

    same(nothing.files, std::size_t{0});
#endif
}
