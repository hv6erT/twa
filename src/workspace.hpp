#pragma once

#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "tal/fs.hpp"
#include "tal/layouts.hpp"
#include "tal/node.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/workspace.hpp"

#include "card.hpp"
#include "carried.hpp"
#include "folder.hpp"
#include "weighing.hpp"

namespace twa {

using tal::workspace::CardAsked;
using tal::workspace::CardLifted;
using tal::workspace::CardMenuAsked;
using tal::workspace::CardPicked;
using tal::workspace::CloseHeld;
using tal::workspace::Gallery;
using tal::workspace::LayoutAsked;
using tal::workspace::LayoutPicked;
using tal::workspace::LayoutsBar;
using tal::workspace::LayoutsForm;
using tal::workspace::OpenAsked;
using tal::workspace::Pane;
using tal::workspace::PaneChosen;
using tal::workspace::Shown;
using tal::workspace::Side;
using tal::workspace::Target;

struct Choice {
    enum class Kind { open, card, move };

    Choice(Kind what, bool of_folder, std::weak_ptr<Card> about = {}, std::optional<tal::Port<tal::fs::Files>> through = std::nullopt, tal::fs::Entry opened = {})
        : kind(what), folder(of_folder), card(std::move(about)), files(std::move(through)), entry(std::move(opened)) {}

    Kind kind;
    bool folder;
    std::weak_ptr<Card> card;
    std::optional<tal::Port<tal::fs::Files>> files;
    tal::fs::Entry entry;
};

struct EntryChoice : tal::workspace::Choice {
    explicit EntryChoice(twa::Choice made) : opening(std::move(made)) {}

    [[nodiscard]] Target offered(const Pane& pane, bool active) const override;

    twa::Choice opening;
};

class Workspace : public tal::workspace::Workspace {
public:
    Workspace();

    using tal::workspace::Workspace::choose;

    void choose(Choice one);

    [[nodiscard]] std::optional<Choice::Kind> chosen_kind() const;

    [[nodiscard]] std::optional<tal::Path> last_folder(const Pane& pane) const;

    [[nodiscard]] Habits& habits() const { return *habits_; }

    [[nodiscard]] Places& places() const { return *places_; }

    [[nodiscard]] Visits& visits() const { return *visits_; }

    [[nodiscard]] ListingRecall& recall() const { return *recall_; }

    void recall_in(tal::Port<tal::fs::Files> files, tal::Path place);

    void set_favourites(std::vector<tal::Path> all);

    void forget_visits();

    [[nodiscard]] const std::shared_ptr<Places>& places_held() const { return places_; }

    [[nodiscard]] const std::shared_ptr<SystemTrash>& trash() const { return trash_; }

    [[nodiscard]] Weights& weights() const { return *weights_; }

    void set_trash(std::shared_ptr<SystemTrash> one);

private:
    struct Left {
        std::weak_ptr<tal::Node> pane;
        tal::Path folder;
    };

    void give_habits();

    void give_habits_to(Card& card) const;

    void keep_last_folder(Pane& pane, const Card& last);

    std::shared_ptr<Habits> habits_ = std::make_shared<Habits>();
    std::shared_ptr<Places> places_ = std::make_shared<Places>();
    std::shared_ptr<Visits> visits_ = std::make_shared<Visits>();
    std::shared_ptr<ListingRecall> recall_ = std::make_shared<ListingRecall>();
    std::shared_ptr<SystemTrash> trash_;
    std::shared_ptr<Weights> weights_ = std::make_shared<Weights>();
    std::vector<tal::Path> favourites_;
    std::vector<Left> left_;
    tal::Hooks heard_;
};

}
