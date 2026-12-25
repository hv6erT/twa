#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/geometry.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/trouble.hpp"

#include "backedfiles.hpp"

namespace twa {

class View;

class Card;

class Operation;

struct Retitled : tal::Event {};

struct Moved : tal::Event {};

struct Remarked : tal::Event {};

struct Restated : tal::Event {};

struct Situated : tal::Event {};

struct CloseAsked : tal::Event {
    explicit CloseAsked(Card& one) : card(one) {}

    Card& card;
};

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

class Card : public std::enable_shared_from_this<Card> {
public:
    Card();

    virtual ~Card();

    Card(const Card&) = delete;
    Card& operator=(const Card&) = delete;

    [[nodiscard]] const std::string& id() const { return id_; }

    void set_id(std::string given);

    [[nodiscard]] virtual std::string kind() const = 0;

    [[nodiscard]] virtual std::string title() const = 0;

    [[nodiscard]] virtual bool programmed() const = 0;

    [[nodiscard]] virtual std::string sign() const;

    [[nodiscard]] virtual tal::json::Value saved() const = 0;

    [[nodiscard]] virtual std::shared_ptr<View> viewed() = 0;

    [[nodiscard]] virtual bool lasting() const { return true; }

    [[nodiscard]] virtual bool busy() const { return false; }

    [[nodiscard]] virtual const Card* pointed() const { return nullptr; }

    void set_arrow(std::optional<std::size_t> pane);

    [[nodiscard]] tal::Task<Lending> ask_rights(std::string title, tal::Port<tal::fs::Files> files, tal::Trouble met, tal::Path about) const;

    [[nodiscard]] std::optional<std::size_t> arrow() const { return arrow_; }

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

protected:
    void tell(tal::Event& one) const;

    void tell_retitled() const;

    [[nodiscard]] tal::json::Value recorded() const;

    void take_id(const tal::json::Value& record);

    [[nodiscard]] std::string arrowed(std::string base) const;

private:
    tal::Bell bell_;
    std::string id_;
    std::optional<std::size_t> arrow_;
};

struct Deck {
    std::vector<std::shared_ptr<Card>> cards;
    std::size_t shown = 0;
};

}
