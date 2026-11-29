#include "computer.hpp"

#include <algorithm>
#include <utility>

#include "tal/trouble.hpp"

namespace twa {

// Whether `one` and `other` are the same share of the same server, in any case of letters.
bool same_share(const tal::fs::Share& one, const tal::fs::Share& other) {
    const auto lowered = [](std::string text) {
        for (char& letter : text)
            if (letter >= 'A' && letter <= 'Z') letter = static_cast<char>(letter - 'A' + 'a');

        return text;
    };

    return lowered(one.server) == lowered(other.server) && lowered(one.name) == lowered(other.name);
}

// Keeps the place of the network `one` (a share, or a server alone), without the rest of its
// path, unless the same server and share are kept already, in any case of letters; whether it was
// kept.
bool Places::add(tal::fs::Share one) {
    one.rest.clear();

    if (std::any_of(kept_.begin(), kept_.end(), [&one](const tal::fs::Share& kept) { return same_share(kept, one); })) return false;

    kept_.push_back(std::move(one));

    return true;
}

// Forgets the place `one`; whether it was kept.
bool Places::remove(const tal::fs::Share& one) {
    const auto found = std::find_if(kept_.begin(), kept_.end(), [&one](const tal::fs::Share& kept) { return same_share(kept, one); });

    if (found == kept_.end()) return false;

    kept_.erase(found);

    return true;
}

// Whether the place `one` is kept.
bool Places::holds(const tal::fs::Share& one) const {
    return std::any_of(kept_.begin(), kept_.end(), [&one](const tal::fs::Share& kept) { return same_share(kept, one); });
}

// The places as they are kept with the state: their addresses, as the system writes them.
tal::json::Value Places::saved() const {
    tal::json::Value made = tal::json::Value::array();

    for (const tal::fs::Share& one : kept_) made.push(tal::fs::written(one));

    return made;
}

// Takes the places kept from `record` (`saved`), in place of those there were; what is not the
// address of a share or a server is passed over.
void Places::read(const tal::json::Value& record) {
    kept_.clear();

    if (record.kind() != tal::json::Kind::array) return;

    for (std::size_t at = 0; at < record.size(); ++at)
        if (record.at(at).kind() == tal::json::Kind::string)
            if (std::optional<tal::fs::Share> one = tal::fs::addressed(record.at(at).string())) (void)add(std::move(*one));
}

// The places of the network of this computer: the shares the system is connected to or remembers
// (`connections`), then the shares and the servers kept in `kept`, those not among them.
std::vector<Place> networked(const std::vector<tal::fs::Connection>& connections, const Places* kept) {
    std::vector<Place> made;
    std::vector<tal::fs::Share> listed;

    for (const tal::fs::Connection& one : connections) {
        made.push_back(Place{Place::Kind::share, tal::fs::written(one.share), one.share, one.connected});
        listed.push_back(one.share);
    }

    if (kept != nullptr)
        for (const tal::fs::Share& one : kept->all()) {
            if (std::any_of(listed.begin(), listed.end(), [&one](const tal::fs::Share& there) { return same_share(there, one); })) continue;

            const bool server = one.name.empty();

            made.push_back(Place{server ? Place::Kind::server : Place::Kind::share, server ? one.server : tal::fs::written(one), one, false});
        }

    return made;
}

// The places of the network of this computer (`networked`): the connections `files` tells, none
// when it cannot tell them, and the places kept in `kept`.
tal::Task<std::vector<Place>> network_of(tal::Port<tal::fs::Files> files, std::shared_ptr<const Places> kept) {
    std::vector<tal::fs::Connection> connections;

    try {
        connections = co_await files->connections();
    } catch (const tal::Trouble&) {
    }

    co_return networked(connections, kept.get());
}

}
