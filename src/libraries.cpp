#include "libraries.hpp"

#include <map>
#include <string>


namespace twa {

namespace {

using Listed = std::vector<std::map<std::string, std::string>>;

}

// Biblioteki z ustawień, jedną drogą dla ekranu i strony opcji.
std::vector<shelf::Library> libraries(const Settings& settings) {
    return shelf::libraries(settings.get<Listed>("libraries"));
}

// Plik trzyma same odstępstwa: lista równa wbudowanej (pusta) zdejmuje wpis, zamiast zapisać
// `"libraries": []` — jak każde inne ustawienie w `Setting::apply`. Lista równa obecnej nie
// pisze nic.
void set_libraries(Settings& settings, const std::vector<shelf::Library>& these) {
    const Listed made = shelf::listed(these);

    if (made == settings.plain<Listed>("libraries")) settings.reset("libraries");
    else if (made != settings.get<Listed>("libraries")) settings.set("libraries", made);
}

}
