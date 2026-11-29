#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "tal/controls.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "historycard.hpp"
#include "operations.hpp"
#include "screenpart.hpp"

namespace twa {

class LibraryDesk : public ScreenPart {
public:
    LibraryDesk(tal::Port<tal::fs::Files> files, Workspace& workspace, std::shared_ptr<Operations> operations, tal::Label& summary);

    [[nodiscard]] bool shelved() const;

    [[nodiscard]] bool tidiable() const;

    void tidying();

    void historied();

    void duplicated();

    void printing_whole();

    void founding();

    void titling(const std::string& item);

    void revert(std::shared_ptr<HistoryCard> card, std::vector<std::uint64_t> numbers);

private:
    [[nodiscard]] tal::Task<void> printed_whole(tal::Port<tal::fs::Files> files, tal::Path root, std::vector<tal::Path> films);

    [[nodiscard]] tal::Task<void> reverting(std::weak_ptr<HistoryCard> card, std::vector<std::uint64_t> numbers);

    tal::Port<tal::fs::Files> files_;
    std::shared_ptr<Operations> operations_;
    tal::Label& summary_;
};

}
