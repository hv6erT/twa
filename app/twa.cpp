#include <exception>
#include <filesystem>
#include <string>
#include <memory>
#include <utility>
#include <vector>

#include "talcite/clipboard.hpp"
#include "talcite/digest.hpp"
#include "talcite/fs.hpp"
#include "talcite/host.hpp"
#include "talcite/http.hpp"
#include "talcite/picture.hpp"
#include "talcite/seam.hpp"
#include "talcite/term.hpp"
#include "talcite/tls.hpp"
#include "twa/codecs.hpp"
#include "twa/paths.hpp"
#include "twa/program.hpp"
#include "twa/settings.hpp"
#include "twa/source.hpp"
#include "image.hpp"
#include "tags.hpp"
#include "tls.hpp"

#ifndef _WIN32
#include "digest.hpp"
#endif
#include "coverart/coverart.hpp"
#include "listenbrainz/listenbrainz.hpp"
#include "musicbrainz/musicbrainz.hpp"
#include "tmdb/tmdb.hpp"
#include "tvmaze/tvmaze.hpp"
#include "wikidata/wikidata.hpp"
#include "wikipedia/wikipedia.hpp"
#include "xml.hpp"

namespace {

// TLS z systemu: Schannel na Windows, OpenSSL gdzie indziej. Który, wie tylko ten plik i CMake.
std::shared_ptr<talcite::net::TlsProvider> secured() {
#ifdef _WIN32
    return talcite::adapters::schannel::provider();
#else
    return talcite::adapters::openssl::provider();
#endif
}

}

// **Start programu i nic więcej.** Katalog programu, terminal, ustawienia, `Program` — a co znaczy
// F3, F4 i reszta, wie `Program`. Czytanie ustawień, języka i skórki też należy do niego: to łańcuch
// obietnic, który wraca na pętlę, więc tu nie czekamy na dysk ani chwili. Zostaje tylko awaria
// z pętli.
//
// Argumenty to katalogi dla paneli — `twa D:\Filmy` stawia tam lewy, `twa a b` oba — jak `mc a b`.
// Bierzemy je w UTF-8 (`talcite::arguments`), bo na Windows `main` dostaje je w stronie kodowej ANSI.
int main(int count, char** given) {
#ifndef _WIN32
    // Skróty z jądra, a gdzie go brak (kontener, okrojone jądro) — z libcrypto, która niesie TLS.
    talcite::spared(talcite::adapters::openssl::digests());
#endif

    std::vector<std::filesystem::path> asked;

    const std::vector<std::string> words = talcite::arguments(count, given);

    for (std::size_t at = 1; at < words.size(); ++at) asked.push_back(talcite::fs::from_string(words[at]));

    // Katalog programu zakładamy **raz i jawnie**, na starcie. Dawniej robił to po cichu każdy
    // odczyt każdego magazynu; teraz odczyt tylko czyta, a użytkownik i tak ma po pierwszym
    // uruchomieniu gdzie dołożyć swoje `lang/` i `skins/`.
    twa::paths::made(twa::paths::user());

    talcite::Term term;

    // Ustawienia są zwykłym obiektem, jak terminal: tworzy je start, rozdaje i czyta `Program`.
    twa::Settings settings;

    // Źródła metadanych: pobieranie przez HTTP z TLS systemu, klucze z ustawień (sejf czyta je na
    // pętli, więc powstaje po terminalu, który ją zakłada), TMDB, Wikidata i TVmaze — dwa ostatnie bez
    // klucza, TVmaze tylko dla seriali — a dla muzyki MusicBrainz, Cover Art Archive i ListenBrainz;
    // Wikipedia dopełnia jednych i drugich, wszystko bez klucza. Rdzeń zna tylko szew `Source`; które pytać i w jakiej
    // kolejności, mówi lista dziedziny w ustawieniach — `metadata.films`, `metadata.music`. Pośrednika
    // bierzemy ze zmiennych środowiska (`https_proxy`, `no_proxy`), jak curl.
    //
    // User-Agent z wersją i kontaktem z CMake (`TWA_CONTACT`) — Wikimedia go wymaga, reszcie nie szkodzi.
    const std::string contact{TWA_CONTACT};
    const std::string agent = std::string{"twa/"} + TWA_VERSION + (contact.empty() ? std::string{} : " (" + contact + ")");

    const talcite::Seam<twa::shelf::Fetcher> fetcher{twa::shelf::fetcher(
        talcite::net::HttpClient{talcite::Seam<talcite::net::TlsProvider>{secured()}, {},
                                 talcite::net::Proxy::from_environment()},
        agent)};
    const talcite::Seam<twa::shelf::Vault> vault{twa::shelf::vault(settings)};

    std::vector<talcite::Seam<twa::shelf::Source>> sources{
        talcite::Seam<twa::shelf::Source>{twa::sources::tmdb::source(fetcher, vault, twa::codecs::json())},
        talcite::Seam<twa::shelf::Source>{twa::sources::wikidata::source(fetcher, twa::codecs::json())},
        talcite::Seam<twa::shelf::Source>{twa::sources::tvmaze::source(fetcher, twa::codecs::json())},
        talcite::Seam<twa::shelf::Source>{twa::sources::musicbrainz::source(fetcher, twa::codecs::json())},
        talcite::Seam<twa::shelf::Source>{twa::sources::coverart::source(fetcher)},
        talcite::Seam<twa::shelf::Source>{twa::sources::listenbrainz::source(fetcher, twa::codecs::json())},
        talcite::Seam<twa::shelf::Source>{twa::sources::wikipedia::source(fetcher, twa::codecs::json())}};

    // Parser XML, rozbiór znaczników, dekoder obrazów i źródła wchodzą szwem **tu i tylko tu**: panele
    // czytają NFO i znaczniki muzyki, podgląd pokazuje obrazy, porządkowanie pyta źródła, a to, czy stoi za tym pugixml, stb, TMDB
    // czy TVmaze, wie ten, kto składa program. `Program` przekazuje je dalej, sam ich nie zna.
    twa::ui::Program program{term,
                             settings,
                             twa::codecs::Readers{twa::codecs::Xml{talcite::adapters::pugixml::codec()},
                                                  twa::codecs::Meta{talcite::adapters::tags::provider()}},
                             talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()},
                             talcite::clipboard(),
                             std::move(sources),
                             std::move(asked)};

    term.title("Twilight Archivist");

    // Wszystko, co wyleci wyjątkiem z pętli, w środku pracy, kończy się komunikatem na ekranie, nie
    // `terminate` z surowym `what()` na tle rozjechanego terminala — tym samym, którym `Program`
    // kończy start bez angielskiego. Najbliższy przypadek: plik angielskiego starszy niż program,
    // bez klucza, o który ekran pyta — `Lang` rzuca `std::out_of_range`, bo dla niego to pomyłka
    // programisty, a dla użytkownika to stary plik i ma o tym przeczytać.
    try {
        term.run();
    } catch (const std::exception& why) {
        program.fatal(why.what());

        term.run();
    }

    return program.exit_code();
}
