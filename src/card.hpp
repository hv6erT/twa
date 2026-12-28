#pragma once

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "tal/card.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/geometry.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/trouble.hpp"

#include "backedfiles.hpp"

namespace twa {

using tal::workspace::Aiming;
using tal::workspace::Card;
using tal::workspace::CloseAsked;
using tal::workspace::Deck;
using tal::workspace::Retitled;
using tal::workspace::View;
using tal::workspace::Welcome;

class Operation;

struct Moved : tal::Event {};

struct Remarked : tal::Event {};

struct Restated : tal::Event {};

struct Situated : tal::Event {};

struct FileOpenAsked : tal::Event {
    FileOpenAsked(tal::Port<tal::fs::Files> given, tal::fs::Entry chosen) : files(std::move(given)), entry(std::move(chosen)) {}

    tal::Port<tal::fs::Files> files;
    tal::fs::Entry entry;
};

struct OptionAsked : tal::Event {
    enum class What { key, rule, sample, fill, secret, imdb, unfound, unvisited, editor };

    OptionAsked(What asked, std::string about) : what(asked), id(std::move(about)) {}

    What what;
    std::string id;
};

struct TaskAsked : tal::Event {
    enum class What { stop, menu, target, open };

    TaskAsked(What asked, std::shared_ptr<Operation> one, std::optional<tal::Spot> where = std::nullopt) : what(asked), operation(std::move(one)), at(where) {}

    What what;
    std::shared_ptr<Operation> operation;
    std::optional<tal::Spot> at;
};

class LendingCard : public Card {
public:
    [[nodiscard]] tal::Task<Lending> ask_rights(std::string title, tal::Port<tal::fs::Files> files, tal::Trouble met, tal::Path about) const;
};

}
