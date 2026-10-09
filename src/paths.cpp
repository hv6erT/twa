#include "twa/paths.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__FreeBSD__) || defined(__DragonFly__)
#include <sys/types.h>
#include <sys/sysctl.h>
#endif

namespace twa::paths {

namespace {

namespace stdfs = std::filesystem;

// Nazwa katalogu programu. Jedna, bo i program jeden — polecenie nazywa się `twa`, więc i katalog.
constexpr const char* mine = "twa";

#ifdef _WIN32
// Zmienna środowiska wprost z Windows, w UTF-16. `_wdupenv_s` było wygodniejsze, ale nie istnieje
// w starszym środowisku MinGW (msvcrt) i łączenie twa padało tam na brakującym symbolu.
std::wstring around(const wchar_t* name) {
    std::wstring made(256, L'\0');

    for (;;) {
        const DWORD much = GetEnvironmentVariableW(name, made.data(), static_cast<DWORD>(made.size()));

        if (much == 0) return {};

        if (much < made.size()) {
            made.resize(much);

            return made;
        }

        made.resize(much);
    }
}
#else
std::string around(const char* name) {
    const char* given = std::getenv(name);

    return given != nullptr ? std::string{given} : std::string{};
}
#endif

}

// Katalog, w którym program trzyma swoje pliki: `%APPDATA%\twa` na Windows, `$XDG_CONFIG_HOME/twa`
// albo `~/.config/twa` na POSIX. Sam go nie zakłada — od tego jest `made`.
stdfs::path user() {
#ifdef _WIN32
    if (const std::wstring roaming = around(L"APPDATA"); !roaming.empty())
        return stdfs::path{roaming} / mine;
#else
    if (const std::string given = around("XDG_CONFIG_HOME"); !given.empty())
        return stdfs::path{given} / mine;

    if (const std::string home = around("HOME"); !home.empty())
        return stdfs::path{home} / ".config" / mine;
#endif

    // Środowisko nie powiedziało nic. Pusta ścieżka byłaby gorsza niż jakakolwiek — plik lądowałby
    // wtedy w katalogu bieżącym pod gołą nazwą i nikt by go tam nie szukał. Katalog obok wykonania
    // przynajmniej daje się znaleźć.
    std::error_code why;

    const stdfs::path here = stdfs::current_path(why);

    return why ? stdfs::path{mine} : here / mine;
}

// Katalog obok pliku wykonywalnego — tam leżą pliki dołączone do programu (`lang/`, `skins/`),
// jak `/usr/share/mc` obok `mc`. Ścieżka z systemu, nie z `argv[0]`, bo tamto może być gołą nazwą
// znalezioną przez PATH. Pusta, gdy system nie powie.
stdfs::path shipped() {
#ifdef _WIN32
    std::wstring made(MAX_PATH, L'\0');

    for (;;) {
        const DWORD got = ::GetModuleFileNameW(nullptr, made.data(), static_cast<DWORD>(made.size()));

        if (got == 0) return {};

        if (got < made.size()) {
            made.resize(got);

            return stdfs::path{made}.parent_path();
        }

        made.resize(made.size() * 2);
    }
#elif defined(__APPLE__)
    std::uint32_t size = 0;

    (void)::_NSGetExecutablePath(nullptr, &size);

    std::string made(size, '\0');

    if (::_NSGetExecutablePath(made.data(), &size) != 0) return {};

    made.resize(std::strlen(made.c_str()));

    std::error_code why;

    const stdfs::path whole = stdfs::canonical(made, why);

    return why ? stdfs::path{made}.parent_path() : whole.parent_path();
#elif defined(__FreeBSD__) || defined(__DragonFly__)
    // FreeBSD nie montuje /proc domyślnie; ścieżkę programu mówi sysctl.
    int asked[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};

    std::size_t size = 0;

    if (::sysctl(asked, 4, nullptr, &size, nullptr, 0) != 0 || size == 0) return {};

    std::string made(size, '\0');

    if (::sysctl(asked, 4, made.data(), &size, nullptr, 0) != 0) return {};

    made.resize(std::strlen(made.c_str()));

    return stdfs::path{made}.parent_path();
#else
    std::error_code why;

    const stdfs::path told = stdfs::read_symlink("/proc/self/exe", why);

    return why ? stdfs::path{} : told.parent_path();
#endif
}

// Katalog danych po instalacji: `share/twa` obok `bin/`, w którym leży program — tak układa pliki
// `cmake --install` (`/usr/local/bin/twa` i `/usr/local/share/twa/lang`), a na Windows
// `C:\Program Files\twa\bin` i `...\share\twa`. Pusty, gdy nie wiadomo, skąd program ruszył.
stdfs::path installed() {
    const stdfs::path from = shipped();

    return from.empty() ? stdfs::path{} : from.parent_path() / "share" / mine;
}

namespace {

// Miejsca na plik dołączony, w kolejności pierwszeństwa: katalog użytkownika, katalog obok programu
// (budowanie i rozpakowane archiwum), katalog danych po instalacji. Puste miejsca — gdy system nie
// powie, skąd program ruszył — wypadają, zamiast znaczyć katalog bieżący.
std::vector<stdfs::path> places() {
    std::vector<stdfs::path> made{user()};

    for (const stdfs::path& one : {shipped(), installed()})
        if (!one.empty()) made.push_back(one);

    return made;
}

talcite::Promise<std::optional<talcite::Bytes>> first_of(std::shared_ptr<const std::vector<stdfs::path>> among,
                                                         std::size_t at) {
    if (at >= among->size())
        return talcite::Promise<std::optional<talcite::Bytes>>{[](auto resolve, auto) { resolve(std::nullopt); }};

    const stdfs::path here = (*among)[at];

    return talcite::fs::kind(here).then([among, at, here](talcite::fs::Kind kind) {
        if (kind == talcite::fs::Kind::none) return first_of(among, at + 1);

        return talcite::fs::read(here).then(
            [](talcite::Bytes given) { return std::optional<talcite::Bytes>{std::move(given)}; });
    });
}

}

// Plik dołączony do programu albo dopisany przez użytkownika: ścieżka względna szukana kolejno
// w miejscach z `places` — użytkownik przykrywa dołączone, a dołączone obok programu przykrywa
// zainstalowane. **Na puli**, jak każdy dostęp do dysku: dawniej rozstrzygało to `exists` na wątku,
// który akurat pytał, czyli zwykle na pętli. Pustka znaczy „nie ma nigdzie" — co to znaczy, wie
// wołający (bez angielskiego nie ma programu, bez wybranego języka zostaje angielski); odrzucenie
// to plik, który jest, a nie daje się przeczytać.
talcite::Promise<std::optional<talcite::Bytes>> fetched(const stdfs::path& relative) {
    auto among = std::make_shared<std::vector<stdfs::path>>();

    for (const stdfs::path& one : places()) among->push_back(one / relative);

    return first_of(std::move(among), 0);
}

// Nazwy plików o danym rozszerzeniu ze wszystkich miejsc z `places`, bez rozszerzenia, po
// alfabecie, ta sama nazwa w kilku liczy się raz — wykazy skórek i języków. Katalog, którego nie ma
// albo nie daje się przeczytać, wnosi pustkę, a nie błąd: wykaz mówi tym, co leży na dysku. Każdy
// katalog czyta pula do swojego wektora, więc nie ma czego pilnować.
talcite::Promise<std::vector<std::string>> listed(const stdfs::path& relative, std::string_view extension) {
    const std::string wanted{extension};

    std::vector<std::shared_ptr<std::vector<std::string>>> found;
    std::vector<talcite::Promise<void>> reads;

    for (const stdfs::path& one : places()) {
        auto into = std::make_shared<std::vector<std::string>>();

        found.push_back(into);

        reads.push_back(talcite::fs::list(one / relative).then([wanted, into](std::vector<talcite::fs::Entry> seen) {
            for (const talcite::fs::Entry& entry : seen) {
                if (entry.kind != talcite::fs::Kind::file && entry.kind != talcite::fs::Kind::link) continue;
                if (talcite::fs::to_string(entry.where.extension()) != wanted) continue;

                into->push_back(talcite::fs::to_string(entry.where.stem()));
            }
        }));
    }

    return talcite::Promise<void>::all_settled(std::move(reads)).then([found] {
        std::vector<std::string> made;

        for (const auto& one : found) made.insert(made.end(), one->begin(), one->end());

        std::sort(made.begin(), made.end());
        made.erase(std::unique(made.begin(), made.end()), made.end());

        return made;
    });
}

// Założenie katalogu. **Osobno i jawnie**, bo to sprawa programu, a nie dokumentu: dawniej robił to
// każdy odczyt każdego magazynu, przy okazji i po cichu. Program woła to raz na starcie, żeby
// użytkownik miał gdzie dołożyć swoje `lang/` i `skins/`, zanim cokolwiek zapisze; `Disk::write`
// woła to dla siebie, bo bez katalogu nie ma gdzie pisać. Milczy, gdy katalog już stoi albo gdy
// się nie udało — to nie jest obietnica, tylko staranie.
void made(const stdfs::path& where) {
    if (where.empty()) return;

    std::error_code why;

    stdfs::create_directories(where, why);
}

}
