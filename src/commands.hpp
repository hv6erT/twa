#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/action.hpp"
#include "tal/key.hpp"

namespace twa {

class Commands {
public:
    std::shared_ptr<tal::Action> add(std::string id, std::string text, std::optional<tal::Key> key = std::nullopt);

    [[nodiscard]] std::shared_ptr<tal::Action> find(std::string_view id) const;

    [[nodiscard]] std::vector<std::shared_ptr<tal::Action>> all() const;

    [[nodiscard]] std::vector<std::string> ids() const;

    bool run(tal::Key key) const;

private:
    struct Command {
        std::string id;
        std::shared_ptr<tal::Action> action;
    };

    std::vector<Command> commands_;
};

}
