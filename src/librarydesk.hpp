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

#include "historycard.hpp"
#include "operations.hpp"
#include "screenpart.hpp"
#include "sources.hpp"
#include "intake.hpp"
#include "library.hpp"

namespace twa {

class LibraryDesk : public ScreenPart {
public:
    LibraryDesk(tal::Port<tal::fs::Files> files, Workspace& workspace, std::shared_ptr<Operations> operations);

    [[nodiscard]] bool shelved() const;

    [[nodiscard]] bool reviewable() const;

    [[nodiscard]] std::optional<std::pair<tal::Path, Library>> reviewed() const;

    void historied();

    void founding();

    void unfounding(tal::Path root);

    void searched(const std::shared_ptr<Intake>& intake, std::size_t item, std::string typed = {});

    void consult(std::vector<std::shared_ptr<Source>> music) { music_ = std::move(music); }

    void titling(std::weak_ptr<Intake> intake, std::size_t item, std::string typed = {}, std::weak_ptr<tal::Window> over = {});

    void episodes(const std::shared_ptr<Intake>& intake, std::size_t item, Recognized series);

    void revert(std::shared_ptr<HistoryCard> card, std::vector<std::uint64_t> numbers);

private:
    void album_searched(const std::shared_ptr<Intake>& intake, std::size_t item, std::string typed);

    [[nodiscard]] tal::Task<void> searched_next(std::weak_ptr<Intake> intake, std::size_t item);

    [[nodiscard]] tal::Task<void> episodes_asked(std::weak_ptr<Intake> intake, std::size_t item, Recognized series);

    [[nodiscard]] tal::Task<void> unfound_asked(tal::Path root);

    [[nodiscard]] tal::Task<void> unfounded(tal::Path root, std::vector<tal::fs::Entry> thrown, bool erasing);

    [[nodiscard]] tal::Task<void> reverting(std::weak_ptr<HistoryCard> card, std::vector<std::uint64_t> numbers);

    tal::Port<tal::fs::Files> files_;
    std::shared_ptr<Operations> operations_;
    std::vector<std::shared_ptr<Source>> music_;
};

}
