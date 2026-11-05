#include <exception>
#include <filesystem>

#include "talcite/address.hpp"
#include "talcite/digest.hpp"
#include "talcite/fs.hpp"
#include "talcite/listener.hpp"
#include "talcite/patience.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/daemon.hpp"
#include "twa/paths.hpp"
#include "twa/porter.hpp"
#include "twa/scout.hpp"
#include "twa/settings.hpp"
#include "twa/wire.hpp"

#include "cipher.hpp"
#include "xml.hpp"

#ifndef _WIN32
#include "digest.hpp"
#endif

// The sharing daemon: startup and nothing more. Invitations live in twa's user directory (`share`),
// the lock and the socket in that user's runtime directory (`twa`). What the daemon does is up to
// `served`; at login the same program starts again as long as something is active. Takers connect on
// every address of this computer (IPv6 and IPv4 on one socket), the handshake is CPace over the
// shared word, and the ciphers come from the system; a beacon on a known port answers on the local
// network, and `routed` opens the port on the router (PCP, NAT-PMP, UPnP IGD); when the router
// gives no external address, `scouted` asks the discovery servers (STUN). The daemon also
// downloads: jobs from twa run in the background, one after another, with resumption. Exit code:
// 0 - finished, 1 - another copy is already running, 2 - could not start.
namespace {

// The system's cipher provider: CNG on Windows, OpenSSL elsewhere.
talcite::Seam<talcite::CipherProvider> ciphers() {
#ifdef _WIN32
    return talcite::Seam<talcite::CipherProvider>{talcite::adapters::cng::cipher()};
#else
    return talcite::Seam<talcite::CipherProvider>{talcite::adapters::openssl::cipher()};
#endif
}

// The address to listen on, at `port` (zero: one the system gives): IPv6 and IPv4 on one socket,
// found by opening a trial listener; on a system without IPv6 (disabled in the kernel or on the
// adapter), IPv4 alone.
talcite::net::Address everywhere(std::uint16_t port) {
    try {
        talcite::net::Listener probe{talcite::net::Address::any(talcite::net::Family::six, 0)};

        probe.close();

        return talcite::net::Address::any(talcite::net::Family::six, port);
    } catch (const std::exception&) {
        return talcite::net::Address::any(talcite::net::Family::four, port);
    }
}

}

// Starts the daemon and maps how it ended to the exit code.
int main() {
#ifndef _WIN32
    // Digests come from the kernel; where it lacks them (a container, a stripped-down kernel), from
    // libcrypto, as TLS does.
    talcite::spared(talcite::adapters::openssl::digests());
#endif

    std::filesystem::path runtime;

    try {
        twa::paths::made(twa::paths::user());

        runtime = talcite::fs::runtime().get() / "twa";
    } catch (const std::exception&) {
        return 2;
    }

    // At login the same program starts again from the same place, unless a twa setting says it
    // should not. Unreadable settings count as the defaults: start at login.
    twa::Settings settings;

    try {
        settings.read().get();
    } catch (const std::exception&) {
    }

    twa::share::Place place{twa::paths::user() / "share", runtime, twa::share::daemon_in(twa::paths::shipped())};

    place.autostart = settings.get<bool>("share", "autostart");

    const talcite::Seam<talcite::CipherProvider> cipher = ciphers();
    twa::share::Serving serving{twa::share::paced(cipher), cipher, everywhere(twa::share::port_of(settings)), twa::share::beacon_port,
                                      twa::share::routed(twa::codecs::Xml{talcite::adapters::pugixml::codec()})};

    serving.limit = twa::share::limit_of(settings);

    // The discovery servers are asked for the public address only when the router gives none; a
    // round over all of them gets five seconds.
    serving.scout = twa::share::scouted(twa::share::discovery_of(settings), talcite::net::Patience{5000});

    twa::share::Taking taking{twa::share::paced(cipher), cipher};

    // The filter for incoming items comes from twa's settings; a change made in twa reaches the
    // daemon through the `sieve` request.
    taking.sieve = twa::share::sieve_of(settings);

    switch (twa::share::served(place, twa::codecs::json(), twa::share::Pace{}, serving, taking)) {
        case twa::share::Ending::finished: return 0;
        case twa::share::Ending::already: return 1;
        case twa::share::Ending::failed: return 2;
    }

    return 2;
}
