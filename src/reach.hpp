#pragma once

#include <string>
#include <variant>
#include <vector>

#include "talcite/address.hpp"
#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/daemon.hpp"
#include "twa/invitation.hpp"
#include "twa/visit.hpp"

namespace twa::share {

using Knock = std::variant<Code, Kin>;

struct Reached {
    Visit visit;
    talcite::net::Address where;
};

[[nodiscard]] talcite::Promise<std::vector<talcite::net::Address>> whereabouts(std::vector<std::string> reaches,
                                                                               std::string label, bool nearby_too,
                                                                               const Taking& how, codecs::Json json);

[[nodiscard]] talcite::Promise<Reached> visited(std::vector<talcite::net::Address> candidates, Knock knock,
                                                std::string person, const Taking& how, codecs::Json json);

}
