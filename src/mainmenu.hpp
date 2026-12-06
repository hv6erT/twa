#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/action.hpp"
#include "tal/event.hpp"
#include "tal/menu.hpp"

#include "commands.hpp"

namespace twa {

[[nodiscard]] std::vector<std::optional<char32_t>> lettered(const std::vector<std::string>& texts);

class MainMenu {
public:
    struct Planned;

    MainMenu(tal::MenuBar& bar, const Commands& commands);

    MainMenu(const MainMenu&) = delete;
    MainMenu& operator=(const MainMenu&) = delete;

    void check(std::string_view id, std::optional<bool> on, std::string_view mark = {});

    [[nodiscard]] std::shared_ptr<tal::Action> position(std::string_view id) const;

    [[nodiscard]] std::vector<std::string> ids() const;

private:
    struct Position {
        std::string id;
        std::shared_ptr<tal::Action> shown;
        std::shared_ptr<tal::Action> command;
        std::string mark;
    };

    void filled(tal::Menu& menu, const std::vector<Planned>& plan);

    void followed(Position& one);

    tal::MenuBar& bar_;
    const Commands& commands_;
    std::vector<std::unique_ptr<Position>> positions_;
    tal::Hooks hooks_;
};

}
