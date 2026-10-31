#include "twa/programs.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/fs.hpp"

// The programs the person chose to always open files of a kind with ("Always open .mkv files with
// this program" in Open with..., the Programs page of the options): a list section of the settings,
// `programs`, one entry per extension, since an extension is the key the person sees. An entry
// names either a program the system lists for the file (`id`, the system's own name for it, and
// `name` for the person) or a program the person named (`program`: a name from PATH or a full
// path). They live in twa's settings alone: the system's own defaults stay as they are, so nothing
// outside twa changes behind the person's back, and Windows lets no program set them quietly
// anyway. Only Open (Enter, a double click, Info) follows them; Open with... still lists every
// program.
namespace twa {

namespace {

using Listed = std::vector<std::map<std::string, std::string>>;

}

// The extension of a file as the list keys it: with its dot and in lower case, ".mkv" for
// "Film.MKV"; empty for a file without one.
std::string extension_of(const std::filesystem::path& file) {
    std::string made = talcite::fs::to_string(file.extension());

    std::transform(made.begin(), made.end(), made.begin(), [](unsigned char one) { return static_cast<char>(std::tolower(one)); });

    return made == "." ? std::string{} : made;
}

// The extension a person typed for the Programs page, as the list keys it: "mkv", ".MKV" and
// "*.mkv" are all ".mkv", spaces around it aside; empty for anything else, such as a word with a
// dot, a space or a separator inside, or nothing.
std::string extension_typed(std::string_view typed) {
    while (!typed.empty() && typed.front() == ' ') typed.remove_prefix(1);
    while (!typed.empty() && typed.back() == ' ') typed.remove_suffix(1);

    if (typed.starts_with('*')) typed.remove_prefix(1);
    if (typed.starts_with('.')) typed.remove_prefix(1);

    if (typed.empty()) return {};

    for (const char one : typed)
        if (one == '.' || one == '/' || one == '\\' || std::isspace(static_cast<unsigned char>(one)) != 0 || one == '*') return {};

    return extension_of(talcite::fs::from_string("x." + std::string{typed}));
}

// The entries of the list. One without an extension, or with neither a listed program nor a named
// one, is left out, and of two for one extension the first counts.
std::vector<Program> programs(const Settings& settings) {
    std::vector<Program> made;

    for (const auto& one : settings.get<Listed>("programs")) {
        const auto field = [&one](const char* key) {
            const auto found = one.find(key);

            return found == one.end() ? std::string{} : found->second;
        };

        Program each{extension_of(talcite::fs::from_string("x" + field("extension"))), field("id"), field("name"), field("program")};

        if (each.extension.empty() || (each.id.empty() && each.program.empty())) continue;

        if (std::any_of(made.begin(), made.end(), [&each](const Program& had) { return had.extension == each.extension; })) continue;

        made.push_back(std::move(each));
    }

    return made;
}

// Writes the list to the settings in the order given. A list equal to the built-in one resets the
// key instead, and an unchanged list is not written at all.
void set_programs(Settings& settings, const std::vector<Program>& these) {
    Listed made;

    for (const Program& one : these) {
        std::map<std::string, std::string> entry{{"extension", one.extension}};

        if (!one.id.empty()) {
            entry.emplace("id", one.id);
            entry.emplace("name", one.name);
        } else {
            entry.emplace("program", one.program);
        }

        made.push_back(std::move(entry));
    }

    if (made == settings.plain<Listed>("programs")) settings.reset("programs");
    else if (made != settings.get<Listed>("programs")) settings.set("programs", made);
}

// The program chosen for the file's kind, when one is.
std::optional<Program> program_for(const Settings& settings, const std::filesystem::path& file) {
    const std::string extension = extension_of(file);

    if (extension.empty()) return std::nullopt;

    for (Program& one : programs(settings))
        if (one.extension == extension) return std::move(one);

    return std::nullopt;
}

// Puts the program into the list for its extension, in place of the one chosen before; a new
// extension comes last, and one without an extension stays out.
void placed(std::vector<Program>& into, Program one) {
    one.extension = extension_of(talcite::fs::from_string("x" + one.extension));

    if (one.extension.empty()) return;

    const auto found = std::find_if(into.begin(), into.end(), [&one](const Program& had) { return had.extension == one.extension; });

    if (found != into.end()) *found = std::move(one);
    else into.push_back(std::move(one));
}

// Keeps the program for its extension in the settings (`placed`).
void remember_program(Settings& settings, Program one) {
    std::vector<Program> all = programs(settings);

    placed(all, std::move(one));
    set_programs(settings, all);
}

// Forgets the program chosen for the extension: files of that kind open in the system's program
// again.
void forget_program(Settings& settings, const std::string& extension) {
    std::vector<Program> all = programs(settings);

    std::erase_if(all, [&extension](const Program& had) { return had.extension == extension; });

    set_programs(settings, all);
}

}
