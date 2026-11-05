#include "twa/scout.hpp"

#include <charconv>
#include <cstdint>
#include <exception>
#include <optional>
#include <string_view>
#include <utility>

#include "talcite/executor.hpp"
#include "talcite/stunclient.hpp"
#include "talcite/trouble.hpp"
#include "talcite/udp.hpp"

// Our public address as servers on the internet see it (STUN), behind the `Scout` seam so that the
// daemon can be tested without the internet. The daemon asks only when the router gave no external
// address of its own: a router without port mapping, where a person forwarded the port by hand.
// The servers come from `share.discovery` as "name:port"; each question resolves them anew, since
// the computer may have moved to another network, and asks them in turn over one fresh IPv4 socket.
// Only the address counts: the port the servers see belongs to that socket, not to the server.
namespace twa::share {

namespace {

constexpr std::uint16_t stun_port = 3478;

// A server from its "name:port" form, or from a bare name with the STUN port; an IPv6 literal goes
// in brackets. Nothing when the text is empty or the port is not a port.
std::optional<std::pair<std::string, std::uint16_t>> server_of(std::string_view text) {
    std::string_view host = text;
    std::string_view port;

    if (text.starts_with('[')) {
        const std::size_t closed = text.find(']');

        if (closed == std::string_view::npos) return std::nullopt;

        host = text.substr(1, closed - 1);

        const std::string_view rest = text.substr(closed + 1);

        if (!rest.empty()) {
            if (!rest.starts_with(':')) return std::nullopt;

            port = rest.substr(1);
        }
    } else if (const std::size_t colon = text.rfind(':'); colon != std::string_view::npos && text.find(':') == colon) {
        host = text.substr(0, colon);
        port = text.substr(colon + 1);
    }

    if (host.empty()) return std::nullopt;

    std::uint16_t number = stun_port;

    if (!port.empty()) {
        const auto [end, why] = std::from_chars(port.data(), port.data() + port.size(), number);

        if (why != std::errc{} || end != port.data() + port.size() || number == 0) return std::nullopt;
    }

    return std::pair{std::string{host}, number};
}

class Stunned : public Scout {
public:
    Stunned(std::vector<std::string> servers, talcite::net::Patience patience)
        : servers_(std::move(servers)), patience_(patience) {}

    // Resolves the servers and asks them in turn, on a pool thread, until one tells our address.
    // Names that do not resolve are skipped; when none does, the first reason is the trouble.
    [[nodiscard]] talcite::Promise<talcite::net::Address> seen() override {
        return talcite::run(talcite::io(), [servers = servers_, patience = patience_]() -> talcite::net::Address {
            const talcite::net::Udp post{talcite::net::Address::any(talcite::net::Family::four, 0)};
            talcite::net::StunClient scout{post, patience};
            std::string first;

            for (const std::string& one : servers) {
                const auto server = server_of(one);

                if (!server) {
                    if (first.empty()) first = "Not a server: " + one + ".";

                    continue;
                }

                try {
                    const std::vector<talcite::net::Address> found =
                        talcite::net::resolve(server->first, server->second, talcite::net::Family::four).get();

                    if (!found.empty()) scout.add(found.front());
                    else if (first.empty()) first = "No address for " + one + ".";
                } catch (const std::exception& why) {
                    if (first.empty()) first = why.what();
                }
            }

            if (scout.servers().empty()) throw talcite::Trouble{"No discovery server could be found: " + first};

            try {
                return scout.seen().get();
            } catch (const talcite::Overdue&) {
                throw talcite::Trouble{"No discovery server answered."};
            }
        });
    }

private:
    std::vector<std::string> servers_;
    talcite::net::Patience patience_;
};

}

// The program's scout, on the servers from the settings, each question within `patience`; none when
// there are no servers.
std::shared_ptr<Scout> scouted(std::vector<std::string> servers, talcite::net::Patience patience) {
    if (servers.empty()) return nullptr;

    return std::make_shared<Stunned>(std::move(servers), patience);
}

}
