#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/controls.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "habits.hpp"
#include "historycard.hpp"
#include "operations.hpp"
#include "screenpart.hpp"
#include "sources.hpp"
#include "library.hpp"

namespace twa {

class LibraryDesk : public ScreenPart {
public:
    LibraryDesk(tal::Port<tal::fs::Files> files, Workspace& workspace, std::shared_ptr<Operations> operations);

    [[nodiscard]] bool shelved() const;

    [[nodiscard]] bool reviewable() const;

    [[nodiscard]] std::optional<std::pair<tal::Path, Library>> reviewed() const;

    void show_history();

    void show_history(const tal::Path& root);

    [[nodiscard]] tal::Task<void> show_trash(Sorting usual);

    void open_founding();

    void ask_unfounding(tal::Path root);

    void revert(const RevertAsked& asked);

private:
    [[nodiscard]] Pane* pane_beside() const;

    [[nodiscard]] tal::Task<void> ask_removal(tal::Path root);

    [[nodiscard]] tal::Task<void> remove_library(tal::Path root, bool erasing);

    [[nodiscard]] tal::Task<void> revert_entries(tal::Port<tal::fs::Files> files, tal::Path root, std::vector<std::uint64_t> numbers, tal::Pending<std::string> outcome);

    tal::Port<tal::fs::Files> files_;
    std::shared_ptr<Operations> operations_;
};

}
