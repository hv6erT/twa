#include "naming.hpp"

#include <algorithm>

#include "tal/text.hpp"

#include "said.hpp"

namespace twa {

namespace {

// Whether `name` is among `taken`, as the system tells names apart: on Windows (`windows`) case
// aside.
bool among(std::string_view name, const std::vector<std::string>& taken, bool windows) {
    if (!windows) return std::find(taken.begin(), taken.end(), name) != taken.end();

    const std::string folded = tal::text::folded(name);

    return std::any_of(taken.begin(), taken.end(), [&folded](const std::string& one) { return tal::text::folded(one) == folded; });
}

}

// Why `name` cannot be the name given on the spot, or nothing: what no entry may be called
// (`flaw`), or a name among `taken`, the names of the folder but the one renamed.
std::string naming_flaw(std::string_view name, const std::vector<std::string>& taken, bool windows) {
    if (const std::optional<std::string> wrong = flaw(name, windows)) return *wrong;

    if (among(name, taken, windows)) return said::naming::taken(std::string{name});

    return {};
}

// The name a new folder left unnamed gets: "New folder", or "New folder (2)" and on when that is
// among `taken`.
std::string fresh_folder(const std::vector<std::string>& taken, bool windows) {
    std::string made = said::browse::new_folder();

    for (int count = 2; among(made, taken, windows); ++count) made = said::browse::numbered(said::browse::new_folder(), std::to_string(count));

    return made;
}

// The name a new file left unnamed gets: "New file.txt", or "New file (2).txt" and on when that is
// among `taken`.
std::string fresh_file(const std::vector<std::string>& taken, bool windows) {
    std::string made = said::naming::new_file() + ".txt";

    for (int count = 2; among(made, taken, windows); ++count) made = said::browse::numbered(said::naming::new_file(), std::to_string(count)) + ".txt";

    return made;
}

// Where the cursor stands when `name` is edited: before its extension, so that the name is
// changed and the kind kept, at its end for a folder (`folder`) or a name without one (a dot only
// at its start is no extension).
std::size_t name_cursor(std::string_view name, bool folder) {
    const std::size_t dot = folder ? std::string_view::npos : name.rfind('.');

    return dot != std::string_view::npos && dot > 0 ? dot : name.size();
}

}
