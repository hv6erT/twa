#pragma once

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
class Pane;

struct CardCarried : tal::Carried {
    CardCarried(std::weak_ptr<Card> given, std::weak_ptr<Pane> lifted_by) : card(std::move(given)), by(std::move(lifted_by)) {}

    void landed(bool taken) override;

    [[nodiscard]] std::string said() const override;

    std::weak_ptr<Card> card;
    std::weak_ptr<Pane> by;
};

struct CardLanded : tal::Event {};

struct EntriesCarried : tal::Carried {
    EntriesCarried(tal::Port<tal::fs::Files> given, std::vector<tal::fs::Entry> chosen, std::weak_ptr<FolderCard> taken_from)
        : files(std::move(given)), entries(std::move(chosen)), from(std::move(taken_from)) {}

    void landed(bool taken) override;

    [[nodiscard]] std::string said() const override;

    tal::Port<tal::fs::Files> files;
    std::vector<tal::fs::Entry> entries;
    std::weak_ptr<FolderCard> from;
};

struct EntriesLanded : tal::Event {};

}
