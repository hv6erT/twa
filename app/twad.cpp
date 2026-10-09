#include <exception>
#include <filesystem>

#include "talcite/address.hpp"
#include "talcite/digest.hpp"
#include "talcite/fs.hpp"
#include "talcite/listener.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/daemon.hpp"
#include "twa/paths.hpp"
#include "twa/porter.hpp"
#include "twa/settings.hpp"
#include "twa/wire.hpp"

#include "cipher.hpp"
#include "xml.hpp"

#ifndef _WIN32
#include "digest.hpp"
#endif

// **Demon udostępniania — start i nic więcej.** Zaproszenia mieszkają w katalogu użytkownika twa
// (`share`), blokada i gniazdo w katalogu ulotnym tego użytkownika (`twa`). Co demon robi, wie
// `served`; przy logowaniu wstaje ten sam program, póki coś jest czynne. Biorący łączą się na
// wszystkich adresach tego komputera (IPv6 i IPv4 jednym gniazdem), uzgodnienie to CPace na słowie,
// szyfry z systemu; majak na znanym porcie odpowiada w tej sieci, a port na routerze otwiera
// `routed` (PCP, NAT-PMP, UPnP IGD). Pobiera też: zlecenia z twa idą w tle, po kolei, z wznowieniem. Kod wyjścia: 0 — skończył, 1 — inna kopia już działa, 2 — nie dało się wstać.
namespace {

talcite::Seam<talcite::CipherProvider> ciphers() {
#ifdef _WIN32
    return talcite::Seam<talcite::CipherProvider>{talcite::adapters::cng::cipher()};
#else
    return talcite::Seam<talcite::CipherProvider>{talcite::adapters::openssl::cipher()};
#endif
}

// IPv6 i IPv4 jednym gniazdem; system bez IPv6 (wyłączonym w jądrze albo w karcie) — samo IPv4.
talcite::net::Address everywhere() {
    try {
        talcite::net::Listener probe{talcite::net::Address::any(talcite::net::Family::six, 0)};

        probe.close();

        return talcite::net::Address::any(talcite::net::Family::six, 0);
    } catch (const std::exception&) {
        return talcite::net::Address::any(talcite::net::Family::four, 0);
    }
}

}

int main() {
#ifndef _WIN32
    // Skróty z jądra, a gdzie go brak (kontener, okrojone jądro) — z libcrypto, jak TLS.
    talcite::spared(talcite::adapters::openssl::digests());
#endif

    std::filesystem::path runtime;

    try {
        twa::paths::made(twa::paths::user());

        runtime = talcite::fs::runtime().await() / "twa";
    } catch (const std::exception&) {
        return 2;
    }

    // Przy logowaniu wstaje ten sam program, z tego samego miejsca — chyba że ustawienie twa mówi,
    // żeby nie wstawał. Ustawienia nieczytelne to domyślne: start przy logowaniu.
    twa::Settings settings;

    try {
        settings.read().await();
    } catch (const std::exception&) {
    }

    twa::share::Place place{twa::paths::user() / "share", runtime, twa::share::daemon_in(twa::paths::shipped())};

    place.autostart = settings.get<bool>("share", "autostart");

    const talcite::Seam<talcite::CipherProvider> cipher = ciphers();
    const twa::share::Serving serving{twa::share::paced(cipher), cipher, everywhere(), twa::share::beacon_port,
                                      twa::share::routed(twa::codecs::Xml{talcite::adapters::pugixml::codec()})};

    twa::share::Taking taking{twa::share::paced(cipher), cipher};

    // Sito na to, co przychodzi, z ustawień twa; zmiana w twa dochodzi do demona pytaniem `sieve`.
    taking.sieve = twa::share::sieve_of(settings);

    switch (twa::share::served(place, twa::codecs::json(), twa::share::Pace{}, serving, taking)) {
        case twa::share::Ending::finished: return 0;
        case twa::share::Ending::already: return 1;
        case twa::share::Ending::failed: return 2;
    }

    return 2;
}
