#include "commands.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace twa {

namespace {

// The commands that show an icon in the menus, the glyph "command.<id>" of the skin.
constexpr std::array<std::string_view, 35> iconed{"open",   "open-in",    "open-with", "preview",        "properties", "copy",       "cut",
                                                  "paste",  "copy-to",    "move-to",   "folder-new",     "rename",     "trash",      "erase",
                                                  "folder-refresh", "trash-go", "restore", "restore-to", "empty-trash", "unpack-here", "unpack-named", "unpack-to", "pack", "compare-with",
                                                  "select-shown", "unselect-shown", "select-invert", "folder-sizes", "copy-path", "copy-name", "edit", "file-new", "paste-link", "eject", "elevation-end"};

// The commands that cannot be undone.
constexpr std::array<std::string_view, 2> destructive{"erase", "empty-trash"};

}

// Adds the command `id`, named `text` in the language of the program, on `key` when it has one,
// and gives its action, for the program to hook what it does; a command of the menus of files has
// its icon (the glyph "command.<id>"), and Erase is destructive. An id already taken throws
// std::logic_error: a command is one thing wherever it shows (the palette, a menu, a button).
std::shared_ptr<tal::Action> Commands::add(std::string id, std::string text, std::optional<tal::Key> key) {
    if (find(id) != nullptr) throw std::logic_error{"twa::Commands::add: the command \"" + id + "\" is there already"};

    auto made = std::make_shared<tal::Action>(std::move(text), std::nullopt, key);

    if (std::find(iconed.begin(), iconed.end(), id) != iconed.end()) made->set_icon("command." + id);

    made->set_destructive(std::find(destructive.begin(), destructive.end(), id) != destructive.end());

    commands_.push_back(Command{std::move(id), made});

    return made;
}

// The action of the command `id`, or none.
std::shared_ptr<tal::Action> Commands::find(std::string_view id) const {
    const auto found = std::find_if(commands_.begin(), commands_.end(), [id](const Command& one) { return one.id == id; });

    return found == commands_.end() ? nullptr : found->action;
}

// The actions of all the commands in the order they were added: what the palette lists.
std::vector<std::shared_ptr<tal::Action>> Commands::all() const {
    std::vector<std::shared_ptr<tal::Action>> made;

    for (const Command& one : commands_) made.push_back(one.action);

    return made;
}

// The ids of all the commands in the order they were added.
std::vector<std::string> Commands::ids() const {
    std::vector<std::string> made;

    for (const Command& one : commands_) made.push_back(one.id);

    return made;
}

// Runs the first enabled command on `key` (keys alike as tal compares them) and says whether one
// ran.
bool Commands::run(tal::Key key) const {
    for (const Command& one : commands_) {
        const tal::Action& action = *one.action;

        if (action.enabled() && action.key() && tal::alike(*action.key(), key)) {
            one.action->run();

            return true;
        }
    }

    return false;
}

}
