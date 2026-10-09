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

#include "proving.hpp"
#include "stage.hpp"

using twa::Rewrite;

namespace {

namespace stdfs = std::filesystem;

// Świeży katalog na każdą próbę; licznik zamiast nazwy próby, bo ścieżki w próbach mają być nudne.
stdfs::path nook() {
    static std::atomic<int> counted{0};

    return nooked("twa-przepis-" + std::to_string(counted.fetch_add(1)));
}

void planted(const stdfs::path& where, std::string_view text) {
    std::ofstream{where, std::ios::binary} << text;
}

std::string inside(const stdfs::path& where) {
    std::ifstream input{where, std::ios::binary};

    std::ostringstream held;

    held << input.rdbuf();

    return held.str();
}


// Cały zapis: otwarcie, kawałki po kolei, domknięcie.
Rewrite rewritten(const stdfs::path& where, Rewrite::Way way, std::string_view text) {
    const Rewrite one{where, way};

    one.open().await();

    for (std::size_t at = 0; at < text.size(); at += 3) one.write(talcite::bytes(text.substr(at, 3))).await();

    one.seal().await();

    return one;
}

// Pliki `.new` w katalogu — po udanym zapisie i po sprzątnięciu nie ma ich wcale.
std::size_t leftovers(const stdfs::path& folder) {
    std::size_t many = 0;

    for (const stdfs::directory_entry& one : stdfs::directory_iterator{folder})
        if (one.path().extension() == ".new") ++many;

    return many;
}

}

TRIAL("Przepis: słowa ustawienia — safe, auto, direct, a nieznane to auto") {
    same(static_cast<int>(Rewrite::way_of("safe")), static_cast<int>(Rewrite::Way::safe));
    same(static_cast<int>(Rewrite::way_of("auto")), static_cast<int>(Rewrite::Way::automatic));
    same(static_cast<int>(Rewrite::way_of("direct")), static_cast<int>(Rewrite::Way::direct));
    same(static_cast<int>(Rewrite::way_of("Safe")), static_cast<int>(Rewrite::Way::automatic));
    same(static_cast<int>(Rewrite::way_of("")), static_cast<int>(Rewrite::Way::automatic));
}

TRIAL("Przepis: zwykły plik idzie obok i przemianowaniem, nic nie zostaje") {
    const stdfs::path where = nook();
    const stdfs::path one = where / "plik.txt";

    planted(one, "stare");

    const Rewrite made = rewritten(one, Rewrite::Way::automatic, "nowa treść");

    ought(!made.direct());
    same(inside(one), std::string{"nowa treść"});
    same(leftovers(where), std::size_t{0});
}

TRIAL("Przepis: nowy plik powstaje, także przez direct") {
    const stdfs::path where = nook();

    (void)rewritten(where / "nowy.txt", Rewrite::Way::automatic, "abc");
    (void)rewritten(where / "wprost.txt", Rewrite::Way::direct, "def");

    same(inside(where / "nowy.txt"), std::string{"abc"});
    same(inside(where / "wprost.txt"), std::string{"def"});
    same(leftovers(where), std::size_t{0});
}

TRIAL("Przepis: katalog zamiast pliku odrzuca otwarcie") {
    const stdfs::path where = nook();

    stdfs::create_directories(where / "katalog");

    threw(Rewrite(where / "katalog", Rewrite::Way::automatic).open().await());
}

#ifndef _WIN32

// Zapis obok i przemianowanie na potoku nazwanym zamieniłyby go w zwykły plik — a zapis wprost
// czekałby na czytelnika w nieskończoność. Nie-plik odmawia od razu i niczego nie zostawia.
TRIAL("Przepis: potok nazwany odrzuca otwarcie i zostaje potokiem") {
    const stdfs::path where = nook();
    const stdfs::path pipe = where / "potok";

    ought(::mkfifo(pipe.c_str(), 0600) == 0);

    threw(Rewrite(pipe, Rewrite::Way::safe).open().await());

    ought(stdfs::is_fifo(pipe));
    same(leftovers(where), std::size_t{0});
}

#endif

// Dwa zapisy tego samego pliku naraz nie dzielą pliku obok: nazwa ma losowy człon.
TRIAL("Przepis: plik obok ma za każdym razem inną nazwę") {
    const stdfs::path where = nook();
    const stdfs::path one = where / "plik.txt";

    planted(one, "abc");

    const Rewrite first{one, Rewrite::Way::safe};
    const Rewrite second{one, Rewrite::Way::safe};

    first.open().await();
    second.open().await();

    same(leftovers(where), std::size_t{2});

    first.drop();
    second.drop();
}

// Porzucony zapis: cel nietknięty, plik obok znika — w puli, więc chwilę czekamy.
TRIAL("Przepis: drop zostawia cel i sprząta plik obok") {
    const stdfs::path where = nook();
    const stdfs::path one = where / "plik.txt";

    planted(one, "stare");

    const Rewrite made{one, Rewrite::Way::safe};

    made.open().await();
    made.write(talcite::bytes("połowa")).await();
    made.drop();

    // Nikt nie wraca stąd na pętlę, więc dzwonek nie zadzwoni — `awaited` sprawdza co chwilę.
    talcite::Loop loop;

    (void)awaited(loop, [&where] { return leftovers(where) == 0; });

    same(leftovers(where), std::size_t{0});
    same(inside(one), std::string{"stare"});
}

#ifndef _WIN32

// Twarde dowiązanie: `safe` je zrywa (druga nazwa zostaje przy starej treści), `auto` i `direct`
// piszą wprost, więc obie nazwy widzą nową.
TRIAL("Przepis: twarde dowiązanie — safe zrywa, auto i direct piszą wprost") {
    for (const Rewrite::Way way : {Rewrite::Way::safe, Rewrite::Way::automatic, Rewrite::Way::direct}) {
        const stdfs::path where = nook();
        const stdfs::path one = where / "plik.txt";
        const stdfs::path other = where / "druga nazwa.txt";

        planted(one, "stare");
        stdfs::create_hard_link(one, other);

        const Rewrite made = rewritten(one, way, "nowe");

        same(inside(one), std::string{"nowe"});

        if (way == Rewrite::Way::safe) {
            ought(!made.direct());
            same(inside(other), std::string{"stare"});
        } else {
            ought(made.direct());
            same(inside(other), std::string{"nowe"});
        }

        same(leftovers(where), std::size_t{0});
    }
}

// Dowiązanie symboliczne zostaje dowiązaniem, a nowa treść ląduje w celu.
TRIAL("Przepis: dowiązanie symboliczne zostaje, treść idzie do celu") {
    const stdfs::path where = nook();
    const stdfs::path real = where / "cel.txt";
    const stdfs::path link = where / "skrót.txt";

    planted(real, "stare");
    stdfs::create_symlink(real, link);

    const Rewrite made = rewritten(link, Rewrite::Way::automatic, "nowe");

    ought(!made.direct());
    ought(stdfs::is_symlink(link));
    same(inside(real), std::string{"nowe"});
    same(leftovers(where), std::size_t{0});
}

// Prawa celu przechodzą na plik obok, więc skrypt nie traci `+x`, a plik zamknięty dla innych
// nie otwiera się po zapisie.
TRIAL("Przepis: plik po zapisie ma prawa celu") {
    const stdfs::path where = nook();
    const stdfs::path one = where / "skrypt.sh";

    planted(one, "echo 1");

    const stdfs::perms wanted = stdfs::perms::owner_all | stdfs::perms::group_read | stdfs::perms::group_exec;

    stdfs::permissions(one, wanted, stdfs::perm_options::replace);

    (void)rewritten(one, Rewrite::Way::safe, "echo 2");

    same(stdfs::status(one).permissions(), wanted);
}

// Podane prawa są dla **nowego** pliku i idą przed pierwszym bajtem — tak `Store` chroni klucze.
TRIAL("Przepis: podane prawa trafiają na plik obok, zanim pójdzie treść") {
    const stdfs::path where = nook();
    const stdfs::path one = where / "ustawienia.json";

    planted(one, "{}");

    stdfs::permissions(one, stdfs::perms::owner_read | stdfs::perms::owner_write | stdfs::perms::others_read,
                       stdfs::perm_options::replace);

    const stdfs::perms narrow = stdfs::perms::owner_read | stdfs::perms::owner_write;
    const Rewrite made{one, Rewrite::Way::automatic, narrow};

    made.open().await();

    for (const stdfs::directory_entry& each : stdfs::directory_iterator{where})
        if (each.path().extension() == ".new") same(each.status().permissions(), narrow);

    made.write(talcite::bytes("{\"a\":1}")).await();
    made.seal().await();

    same(stdfs::status(one).permissions(), narrow);
    same(inside(one), std::string{"{\"a\":1}"});
}

#endif
