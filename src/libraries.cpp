#include "libraries.hpp"

#include <map>
#include <string>


namespace twa {

namespace {

using Listed = std::vector<std::map<std::string, std::string>>;

}

// The libraries from the settings, read in one place for the screen and for the options page.
std::vector<shelf::Library> libraries(const Settings& settings) {
    return shelf::libraries(settings.get<Listed>("libraries"));
}

// Stores the libraries in the settings. The file keeps only departures from the defaults: a list
// equal to the built-in one (empty) removes the entry instead of writing `"libraries": []`, just as
// `Setting::apply` does for every other setting. A list equal to the current one writes nothing.
void set_libraries(Settings& settings, const std::vector<shelf::Library>& these) {
    const Listed made = shelf::listed(these);

    if (made == settings.plain<Listed>("libraries")) settings.reset("libraries");
    else if (made != settings.get<Listed>("libraries")) settings.set("libraries", made);
}

}
