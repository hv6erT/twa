#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>

#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/window.hpp"

#include "commands.hpp"
#include "folder.hpp"
#include "workspace.hpp"

namespace twa {

struct Quit : tal::Event {};

class Screen : public tal::Window {
public:
    Screen(tal::Port<tal::fs::Files> files, tal::Path home, std::optional<std::string> layout = std::nullopt);

    [[nodiscard]] Workspace& workspace() const { return *workspace_; }

    [[nodiscard]] const Commands& commands() const { return commands_; }

    [[nodiscard]] const std::string& broken() const { return broken_; }

    [[nodiscard]] std::optional<std::string> layout() const;

    void begun();

private:
    void commanded();

    void split(Side side);

    [[nodiscard]] FolderView* folder_view() const;

    [[nodiscard]] std::shared_ptr<View> fresh() const;

    tal::Port<tal::fs::Files> files_;
    tal::Path home_;
    Commands commands_;
    Workspace* workspace_ = nullptr;
    tal::Label* hint_ = nullptr;
    std::string broken_;
    std::string first_;
    std::size_t starting_ = 1;
    bool splitting_ = false;
    tal::Hooks hooks_;
};

}
