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

// Czym się przedstawić drugiej stronie: kodem zaproszenia albo kluczem przyjaźni.
using Knock = std::variant<Code, Kin>;

// Rozmowa, która przyjęła, i adres, pod którym to się stało — znajomy zapamiętuje go na następny raz.
struct Reached {
    Visit visit;
    talcite::net::Address where;
};

// Gdzie szukać drugiej strony: adresy z portem (każdy rozwiązany — nazwa może mieć kilka), a bez
// nich albo na życzenie także majak w tej sieci pod etykietą. Adres, którego nie da się rozwiązać,
// wypada bez słowa.
[[nodiscard]] talcite::Promise<std::vector<talcite::net::Address>> whereabouts(std::vector<std::string> reaches,
                                                                               std::string label, bool nearby_too,
                                                                               const Taking& how, codecs::Json json);

// Adresy po kolei, aż któryś przyjmie. Odmowa na stałe (`Refused`) tylko wtedy, gdy odmówiły
// wszystkie — pod jednym z adresów mógł być inny komputer; inaczej kłopot (`talcite::Trouble`)
// z kodem ostatniego powodu: `nowhere` bez adresów, `unreachable` bez odpowiedzi.
[[nodiscard]] talcite::Promise<Reached> visited(std::vector<talcite::net::Address> candidates, Knock knock,
                                                std::string person, const Taking& how, codecs::Json json);

}
