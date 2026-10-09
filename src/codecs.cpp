#include "twa/codecs.hpp"

#include "json.hpp"

namespace twa::codecs {

// Jedyne miejsce, w którym twa wybiera, kto parsuje JSON. Standard szwu zabrania rejestru na cały
// proces po stronie biblioteki — talcite nikomu nic nie narzuca — ale program jest tym
// użytkownikiem, który decyduje, i decyduje tu, raz. `Settings`, `Lang`, skórki (`twa::skins`) i `Handbook` nie
// mają konstruktora, do którego `app/twa.cpp` mógłby coś wstrzyknąć (dwa pierwsze to singletony),
// więc biorą szew stąd; `Store` w próbach dostaje atrapę wprost, bo jego konstruktor szew bierze.
//
// Dostawca jest jeden na proces i dzielony przez `shared_ptr` — kodek jest bezstanowy, więc nic
// nie stoi na przeszkodzie, a każdy wołający dostaje własny uchwyt `Seam`.
Json json() {
    static const std::shared_ptr<talcite::Codec<talcite::json::Value>> one = talcite::adapters::nlohmann::codec();

    return Json{one};
}

}
