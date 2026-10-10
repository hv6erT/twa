#include "reach.hpp"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <memory>
#include <utility>

#include "talcite/trouble.hpp"
#include "twa/fetch.hpp"

// How to reach the other side, shared by a download from an invitation, a friendship request and a
// talk with a friend. First the addresses: typed in by a person or remembered from the previous
// talk, and without them the beacon on this network. Then a talk with each in turn until one
// accepts.
namespace twa::share {

namespace {

using Addresses = std::vector<talcite::net::Address>;

// Splits `host:port` or `[IPv6]:port` into host and port. The text is already in the form
// `reaches_of` produces, so the split checks nothing.
std::pair<std::string, std::uint16_t> split(const std::string& reach) {
    const std::size_t colon = reach.rfind(':');

    std::string host = reach.substr(0, colon);

    if (host.size() >= 2 && host.front() == '[') host = host.substr(1, host.size() - 2);

    return {host, static_cast<std::uint16_t>(std::stoi(reach.substr(colon + 1)))};
}

// Appends the addresses from `more` that `into` does not hold yet, keeping their order.
void added(Addresses& into, const Addresses& more) {
    for (const talcite::net::Address& each : more)
        if (std::find(into.begin(), into.end(), each) == into.end()) into.push_back(each);
}

// Resolves the reaches one after another from index `at`, gathering every address each name
// resolves to (a name may have several). A reach that cannot be resolved drops out silently.
talcite::Promise<Addresses> resolved(std::shared_ptr<const std::vector<std::string>> reaches, std::size_t at, Addresses found) {
    if (at == reaches->size())
        return talcite::Promise<Addresses>{[found = std::move(found)](auto resolve, auto) mutable { resolve(std::move(found)); }};

    const auto [host, port] = split((*reaches)[at]);
    const auto gathered = std::make_shared<Addresses>(std::move(found));

    talcite::Promise<Addresses> looked = talcite::net::resolve(host, port);

    return talcite::Promise<void>::all_settled(looked).then([reaches, at, gathered, looked]() mutable {
            try {
                added(*gathered, looked.await());
            } catch (const std::exception&) {
            }

            return resolved(reaches, at + 1, std::move(*gathered));
        });
}

// Opens one talk at `where`, introducing ourselves with the knock: an invitation code or a
// friendship key.
talcite::Promise<Visit> knocked(talcite::net::Address where, const Knock& knock, const std::string& person, const Taking& how,
                                const codecs::Json& json) {
    if (const Code* code = std::get_if<Code>(&knock)) return Visit::made(std::move(where), *code, person, how.agreements, how.cipher, json);

    return Visit::called(std::move(where), std::get<Kin>(knock), person, how.cipher, json);
}

// Tries the candidates from index `at` in turn until one accepts, collecting the reason of every
// refusal (a failed connection counts as "unreachable"). When none accepts, rejects as described
// at `visited`.
talcite::Promise<Reached> tried(std::shared_ptr<const Addresses> candidates, std::size_t at, std::shared_ptr<const Knock> knock,
                                std::string person, Taking how, codecs::Json json, std::vector<std::string> refusals) {
    if (at == candidates->size()) {
        return talcite::Promise<Reached>{[empty = candidates->empty(), refusals = std::move(refusals)](auto, auto reject) {
            if (empty) return reject(std::make_exception_ptr(talcite::Trouble{"nowhere"}));

            if (std::all_of(refusals.begin(), refusals.end(), [](const std::string& each) { return lasting(each); }))
                return reject(std::make_exception_ptr(Refused{refusals.front()}));

            reject(std::make_exception_ptr(talcite::Trouble{refusals.back()}));
        }};
    }

    const talcite::net::Address where = (*candidates)[at];

    talcite::Promise<Visit> knocking = knocked(where, *knock, person, how, json);

    return talcite::Promise<void>::all_settled(knocking)
        .then([candidates, at, knock, person, how, json, refusals = std::move(refusals), where,
               knocking]() mutable -> talcite::Promise<Reached> {
            try {
                Reached made{knocking.await(), where};

                return talcite::Promise<Reached>{[made = std::move(made)](auto resolve, auto) mutable { resolve(std::move(made)); }};
            } catch (const Refused& why) {
                refusals.push_back(why.reason());
            } catch (const std::exception&) {
                refusals.emplace_back("unreachable");
            }

            return tried(candidates, at + 1, knock, std::move(person), std::move(how), std::move(json), std::move(refusals));
        });
}

}

// Where to look for the other side: the addresses with ports, each resolved (a name may have
// several), and, without them or on request, also the beacon on this network under the label. An
// address that cannot be resolved drops out silently.
talcite::Promise<Addresses> whereabouts(std::vector<std::string> reaches, std::string label, bool nearby_too, const Taking& how,
                                        codecs::Json json) {
    const bool seeking = reaches.empty() || nearby_too;
    const Taking kept = how;

    return resolved(std::make_shared<const std::vector<std::string>>(std::move(reaches)), 0, {})
        .then([seeking, label = std::move(label), kept, json](Addresses found) -> talcite::Promise<Addresses> {
            if (!seeking) return talcite::Promise<Addresses>{[found = std::move(found)](auto resolve, auto) mutable { resolve(std::move(found)); }};

            const auto gathered = std::make_shared<Addresses>(std::move(found));

            talcite::Promise<Addresses> seen = nearby(label, kept.beacon, json, kept.seeking, kept.beacon_to);

            return talcite::Promise<void>::all_settled(seen).then([gathered, seen]() mutable {
                    try {
                        added(*gathered, seen.await());
                    } catch (const std::exception&) {
                    }

                    return *gathered;
                });
        });
}

// Tries the addresses in turn until one accepts and resolves to the accepted talk together with
// the address it took place at; a friend remembers that address for the next time. A lasting
// refusal (`Refused`) comes only when all of them refused, since another computer may have
// answered at one of the addresses. Otherwise the rejection is a `talcite::Trouble` with the code
// of the last reason: "nowhere" without addresses, "unreachable" without an answer.
talcite::Promise<Reached> visited(Addresses candidates, Knock knock, std::string person, const Taking& how, codecs::Json json) {
    return tried(std::make_shared<const Addresses>(std::move(candidates)), 0, std::make_shared<const Knock>(std::move(knock)),
                 std::move(person), how, std::move(json), {});
}

}
