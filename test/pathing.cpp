#include "twa/paths.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/fs.hpp"

#include "proving.hpp"

namespace {

namespace stdfs = std::filesystem;

// Katalog użytkownika, jaki widzi próba: podstawiony w `settling.cpp` zanim ruszyła pierwsza
// próba, więc tu czytamy go ze środowiska tą samą zmienną, którą czyta program.
stdfs::path told() {
#ifdef _WIN32
    const wchar_t* given = ::_wgetenv(L"APPDATA");

    return given != nullptr ? stdfs::path{given} : stdfs::path{};
#else
    const char* given = std::getenv("XDG_CONFIG_HOME");

    return given != nullptr ? stdfs::path{given} : stdfs::path{};
#endif
}

void planted(const stdfs::path& where, const std::string& text) {
    std::error_code why;

    stdfs::create_directories(where.parent_path(), why);

    std::ofstream{where, std::ios::binary} << text;
}

}

// Katalog użytkownika bierze się ze środowiska — `%APPDATA%` na Windows, `$XDG_CONFIG_HOME` na
// POSIX — z dopisanym `twa`, bo tak nazywa się polecenie.
TRIAL("Ścieżki: katalog użytkownika idzie ze środowiska z nazwą programu") {
    const stdfs::path base = told();

    ought(!base.empty());
    same(talcite::fs::to_string(twa::paths::user()), talcite::fs::to_string(base / "twa"));
}

// Katalog obok programu to katalog, w którym leży plik wykonywalny — z systemu, nie z `argv[0]`.
// Próba pyta o swój własny plik, bo tylko o nim wie na pewno.
TRIAL("Ścieżki: obok programu leży plik wykonywalny") {
    const stdfs::path beside = twa::paths::shipped();

    ought(!beside.empty());
    ought(beside.is_absolute());

#ifdef _WIN32
    ought(stdfs::exists(beside / "twa-test.exe"));
#else
    ought(stdfs::exists(beside / "twa-test"));
#endif
}

// Plik dołączony szuka się najpierw u użytkownika, potem obok programu — użytkownik przykrywa
// dołączone. Gdy nie ma go nigdzie, obietnica oddaje pustkę; co ona znaczy, wie wołający. Szuka
// i czyta pula.
TRIAL("Ścieżki: fetched woli plik użytkownika, potem dołączony, a bez obu oddaje pustkę") {
    const stdfs::path relative = stdfs::path{"twa-proby-found"} / "one.txt";
    const stdfs::path own = twa::paths::user() / relative;
    const stdfs::path beside = twa::paths::shipped() / relative;

    const auto fetched = [&relative] {
        const std::optional<talcite::Bytes> got = twa::paths::fetched(relative).await();

        return got ? talcite::text(*got) : std::string{"<nic>"};
    };

    std::error_code why;

    stdfs::remove_all(own.parent_path(), why);
    stdfs::remove_all(beside.parent_path(), why);

    same(fetched(), std::string{"<nic>"});
    ought(!stdfs::exists(own));

    planted(beside, "shipped");

    same(fetched(), std::string{"shipped"});

    planted(own, "own");

    same(fetched(), std::string{"own"});

    stdfs::remove_all(own.parent_path(), why);
    stdfs::remove_all(beside.parent_path(), why);
}

// Po `cmake --install` program leży w `bin/`, a dane w `share/twa` obok — tam szuka ich trzecie
// miejsce. Ścieżka wynika z położenia programu, nie z przedrostka wpisanego przy budowaniu, więc
// przeniesiona instalacja dalej znajduje swoje pliki.
TRIAL("Ścieżki: dane zainstalowane leżą w share/twa obok katalogu programu") {
    const stdfs::path from = twa::paths::shipped();

    same(talcite::fs::to_string(twa::paths::installed()),
         talcite::fs::to_string(from.parent_path() / "share" / "twa"));
}

// Plik obok programu przykrywa zainstalowany, a zainstalowany wystarcza, gdy innego nie ma.
TRIAL("Ścieżki: fetched sięga po dane zainstalowane, gdy nie ma ich obok programu") {
    const stdfs::path relative = stdfs::path{"twa-proby-share"} / "one.txt";
    const stdfs::path beside = twa::paths::shipped() / relative;
    const stdfs::path kept = twa::paths::installed() / relative;

    const auto fetched = [&relative] {
        const std::optional<talcite::Bytes> got = twa::paths::fetched(relative).await();

        return got ? talcite::text(*got) : std::string{"<nic>"};
    };

    std::error_code why;

    stdfs::remove_all(beside.parent_path(), why);
    stdfs::remove_all(kept.parent_path(), why);

    planted(kept, "installed");

    same(fetched(), std::string{"installed"});

    planted(beside, "shipped");

    same(fetched(), std::string{"shipped"});

    stdfs::remove_all(beside.parent_path(), why);
    stdfs::remove_all(kept.parent_path(), why);
    stdfs::remove(twa::paths::installed(), why);
    stdfs::remove(twa::paths::installed().parent_path(), why);
}

// Wykaz nazw ze wszystkich trzech katalogów: bez rozszerzenia, po alfabecie, ta sama nazwa raz, tylko
// pliki o podanym rozszerzeniu; katalogu, którego nie ma, nie widać — ani jako błędu.
TRIAL("Ścieżki: listed zbiera nazwy ze wszystkich katalogów, po alfabecie i bez powtórzeń") {
    const stdfs::path relative = stdfs::path{"twa-proby-listed"};
    const stdfs::path own = twa::paths::user() / relative;
    const stdfs::path beside = twa::paths::shipped() / relative;
    const stdfs::path kept = twa::paths::installed() / relative;

    std::error_code why;

    stdfs::remove_all(own, why);
    stdfs::remove_all(beside, why);
    stdfs::remove_all(kept, why);

    ought(twa::paths::listed(relative, ".json").await().empty());

    planted(own / "zmierzch.json", "{}");
    planted(own / "brzask.json", "{}");
    planted(own / "notatka.txt", "x");
    planted(beside / "brzask.json", "{}");
    planted(beside / "kolor.json", "{}");
    planted(kept / "kolor.json", "{}");
    planted(kept / "akwarela.json", "{}");
    stdfs::create_directories(own / "katalog.json", why);

    same(twa::paths::listed(relative, ".json").await(),
         (std::vector<std::string>{"akwarela", "brzask", "kolor", "zmierzch"}));

    stdfs::remove_all(own, why);
    stdfs::remove_all(beside, why);
    stdfs::remove_all(kept, why);
    stdfs::remove(twa::paths::installed(), why);
    stdfs::remove(twa::paths::installed().parent_path(), why);
}

// Katalog zakłada się **osobno i jawnie**; dawniej robił to po cichu każdy odczyt magazynu.
// Program woła to raz na starcie, żeby użytkownik miał gdzie dołożyć swoje `lang/` i `skins/`,
// zanim cokolwiek zapisze.
TRIAL("Ścieżki: made zakłada katalog w głąb i milczy, gdy już stoi") {
    const stdfs::path where = stdfs::temp_directory_path() / "twa-proby-made" / "glebiej";

    std::error_code why;

    stdfs::remove_all(where.parent_path(), why);

    twa::paths::made(where);

    ought(stdfs::is_directory(where));

    twa::paths::made(where);

    ought(stdfs::is_directory(where));

    stdfs::remove_all(where.parent_path(), why);
}
