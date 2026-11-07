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
#include "anilist/anilist.hpp"
#include "coverart/coverart.hpp"
#include "imdb/imdb.hpp"
#include "listenbrainz/listenbrainz.hpp"
#include "musicbrainz/musicbrainz.hpp"
#include "tmdb/tmdb.hpp"
#include "tvmaze/tvmaze.hpp"
#include "wikidata/wikidata.hpp"
#include "wikipedia/wikipedia.hpp"
#include "unpack.hpp"
#include "xml.hpp"

namespace {

// The system's TLS: Schannel on Windows, OpenSSL elsewhere. Only this file and CMake know which.
std::shared_ptr<talcite::net::TlsProvider> secured() {
#ifdef _WIN32
    return talcite::adapters::schannel::provider();
#else
    return talcite::adapters::openssl::provider();
#endif
}

}

// Starts the program and nothing more: the program directory, the terminal, the settings and the
// `Program`. What F3, F4 and the other keys mean is up to `Program`. Reading the settings, the
// language and the skin belongs to it as well: that is a chain of promises that returns to the
// loop, so nothing here waits for the disk. All that is left here is a crash out of the loop.
//
// The arguments are directories for the panels, like mc a b: twa D:\Films opens the left panel
// there, twa a b sets both. They are taken in UTF-8 (`talcite::arguments`), because on Windows
// `main` receives them in the ANSI code page.
int main(int count, char** given) {
#ifndef _WIN32
    // Digests come from the kernel, and where it lacks them (a container, a stripped-down kernel)
    // from libcrypto, which ships with TLS anyway.
    talcite::spared(talcite::adapters::openssl::digests());
#endif

    std::vector<std::filesystem::path> asked;

    const std::vector<std::string> words = talcite::arguments(count, given);

    for (std::size_t at = 1; at < words.size(); ++at) asked.push_back(talcite::fs::from_string(words[at]));

    // The program directory is created once and explicitly, at startup, so that reading a store
    // only ever reads. After the first run the user also has a place to add their own lang/ and
    // skins/.
    twa::paths::made(twa::paths::user());

    talcite::Term term;

    // The settings are a plain object, like the terminal: startup creates them, `Program` hands them
    // out and reads them.
    twa::Settings settings;

    // The metadata sources: fetching over HTTP with the system's TLS, API keys from the settings (the
    // vault reads them on the loop, so it is created after the terminal, which sets the loop up), then
    // TMDB, Wikidata, TVmaze, AniList and IMDb for films (the last four need no key, TVmaze serves
    // only series, AniList only anime, and IMDb answers from a local base built from its data sets,
    // which it keeps in the cache folder and unpacks with miniz), and MusicBrainz, Cover Art Archive
    // and ListenBrainz for music.
    // Wikipedia completes both, also without a key. The core knows only the `Source` seam; which
    // sources to ask, and in what order, is the domain's list in the settings: `metadata.films`,
    // `metadata.music`. The proxy comes from the environment variables (https_proxy, no_proxy), as in
    // curl.
    //
    // The User-Agent carries the version and the contact address from CMake (`TWA_CONTACT`).
    // Wikimedia requires it, and it does no harm elsewhere.
    const std::string contact{TWA_CONTACT};
    const std::string agent = std::string{"twa/"} + TWA_VERSION + (contact.empty() ? std::string{} : " (" + contact + ")");

    const talcite::Seam<twa::shelf::Fetcher> fetcher{twa::shelf::fetcher(
        talcite::net::HttpClient{talcite::Seam<talcite::net::TlsProvider>{secured()}, {},
                                 talcite::net::Proxy::from_environment()},
        agent)};
    const talcite::Seam<twa::shelf::Vault> vault{twa::shelf::vault(settings)};
    const talcite::Seam<talcite::UnpackProvider> unpacking{talcite::adapters::miniz::provider()};

    std::vector<talcite::Seam<twa::shelf::Source>> sources{
        talcite::Seam<twa::shelf::Source>{twa::sources::tmdb::source(fetcher, vault, twa::codecs::json())},
        talcite::Seam<twa::shelf::Source>{twa::sources::wikidata::source(fetcher, twa::codecs::json())},
        talcite::Seam<twa::shelf::Source>{twa::sources::tvmaze::source(fetcher, twa::codecs::json())},
        talcite::Seam<twa::shelf::Source>{twa::sources::anilist::source(fetcher, twa::codecs::json())},
        talcite::Seam<twa::shelf::Source>{twa::sources::imdb::source(
            fetcher, unpacking, twa::paths::cached() / "imdb")},
        talcite::Seam<twa::shelf::Source>{twa::sources::musicbrainz::source(fetcher, twa::codecs::json())},
        talcite::Seam<twa::shelf::Source>{twa::sources::coverart::source(fetcher)},
        talcite::Seam<twa::shelf::Source>{twa::sources::listenbrainz::source(fetcher, twa::codecs::json())},
        talcite::Seam<twa::shelf::Source>{twa::sources::wikipedia::source(fetcher, twa::codecs::json())}};

    // The XML parser, the tag reader (with the unpacker for PDF streams), the unpacker of the
    // archives the panels enter, the image decoder and the sources come in through seams here and
    // only here. The panels read NFO files and music tags, the preview shows images and tidying
    // asks the sources, but whether pugixml, miniz, stb, TMDB or TVmaze stands behind them is known
    // only to whoever assembles the program. `Program` passes them on without knowing them.
    twa::ui::Program program{term,
                             settings,
                             twa::codecs::Readers{twa::codecs::Xml{talcite::adapters::pugixml::codec()},
                                                  twa::codecs::Meta{talcite::adapters::tags::provider(unpacking)}, unpacking},
                             talcite::Seam<talcite::ImageProvider>{talcite::adapters::stb::provider()},
                             talcite::clipboard(),
                             std::move(sources),
                             std::move(asked),
                             twa::paths::cached(),
                             twa::paths::state()};

    term.title("Twilight Archivist");

    // Any exception that escapes the loop in the middle of work ends with a message on the screen,
    // the same one `Program` uses when it starts without the English language file, rather than
    // std::terminate with a raw what() over a garbled terminal. The likeliest case is an English
    // file older than the program, missing a key a screen asks for: `Lang` throws
    // std::out_of_range, because to it this is a programming error, but to the user it is an old
    // file, and they should be told so.
    try {
        term.run();
    } catch (const std::exception& why) {
        program.fatal(why.what());

        term.run();
    }

    return program.exit_code();
}
