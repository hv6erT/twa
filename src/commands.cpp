#include "commands.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace twa {

// Adds the command `id`, named `text` in the language of the program, on `key` when it has one,
// and gives its action, for the program to hook what it does. An id already taken throws
// std::logic_error: a command is one thing wherever it shows (the palette, a menu, a button).
std::shared_ptr<tal::Action> Commands::add(std::string id, std::string text, std::optional<tal::Key> key) {
    if (find(id) != nullptr) throw std::logic_error{"twa::Commands::add: the command \"" + id + "\" is there already"};

    auto made = std::make_shared<tal::Action>(std::move(text), std::nullopt, key);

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
