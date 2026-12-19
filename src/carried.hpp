#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/port.hpp"

#include "card.hpp"

namespace twa {

class FolderCard;
class IntakeForm;
class Pane;

enum class Aiming { target, remove };

inline constexpr std::chrono::milliseconds spring_step{100};
inline constexpr int spring_steps = 8;

class Carriage : public tal::Carried {
public:
    void set_aim(std::string where, Aiming how, bool holding = false);

    void clear_aim();

    [[nodiscard]] std::string said() const final;

    [[nodiscard]] std::string tone() const final;

    [[nodiscard]] const std::string& aim() const { return aim_; }

    [[nodiscard]] Aiming aiming() const { return aiming_; }

    [[nodiscard]] bool holding() const { return holding_; }

protected:
    [[nodiscard]] virtual std::string what() const = 0;

private:
    std::string aim_;
    Aiming aiming_ = Aiming::target;
    bool holding_ = false;
};

struct CardCarried : Carriage {
    CardCarried(std::weak_ptr<Card> given, std::weak_ptr<Pane> lifted_by) : card(std::move(given)), by(std::move(lifted_by)) {}

    void land(bool taken) override;

    [[nodiscard]] std::string what() const override;

    std::weak_ptr<Card> card;
    std::weak_ptr<Pane> by;
};

struct CardLanded : tal::Event {};

struct EntriesCarried : Carriage {
    EntriesCarried(tal::Port<tal::fs::Files> given, std::vector<tal::fs::Entry> chosen, std::weak_ptr<FolderCard> taken_from)
        : files(std::move(given)), entries(std::move(chosen)), from(std::move(taken_from)) {}

    void land(bool taken) override;

    [[nodiscard]] std::string what() const override;

    tal::Port<tal::fs::Files> files;
    std::vector<tal::fs::Entry> entries;
    std::weak_ptr<FolderCard> from;
};

struct EntriesLanded : tal::Event {};

struct ReviewedCarried : Carriage {
    ReviewedCarried(std::size_t given, std::string named, std::uint64_t sized, std::weak_ptr<IntakeForm> lifted_by)
        : item(given), name(std::move(named)), bytes(sized), by(std::move(lifted_by)) {}

    void land(bool taken) override;

    [[nodiscard]] std::string what() const override;

    std::size_t item;
    std::string name;
    std::uint64_t bytes;
    std::weak_ptr<IntakeForm> by;
};

}
