#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/geometry.hpp"
#include "tal/json.hpp"
#include "tal/node.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"

#include "card.hpp"
#include "carried.hpp"
#include "folder.hpp"
#include "pane.hpp"
#include "weighing.hpp"

namespace twa {

enum class Side { left, right, up, down };

struct CloseHeld : tal::Event {
    explicit CloseHeld(Card& one) : card(one) {}

    Card& card;
};

struct Delivered : tal::Event {
    Delivered(tal::Port<tal::fs::Files> given, std::vector<tal::fs::Entry> carried, tal::Path into, tal::Spot screen, bool linked = false)
        : files(std::move(given)), entries(std::move(carried)), folder(std::move(into)), at(screen), linking(linked) {}

    tal::Port<tal::fs::Files> files;
    std::vector<tal::fs::Entry> entries;
    tal::Path folder;
    tal::Spot at;
    bool linking;
};

struct Shown : tal::Event {};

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

struct PaneChosen : tal::Event {
    PaneChosen(Choice made, Pane& into, bool fresh) : choice(std::move(made)), pane(into), anew(fresh) {}

    Choice choice;
    Pane& pane;
    bool anew;
};

class Workspace : public tal::Node {
public:
    Workspace();

    void hold(std::vector<Deck> decks, std::string_view layout, std::vector<double> parts = {});

    [[nodiscard]] std::vector<Card*> cards() const;

    Card& add(std::shared_ptr<Card> card, Pane& into);

    bool close(Card& card, bool anyway = false);

    bool move(Card& card, Pane& into, std::optional<std::size_t> slot);

    bool replace(Card& card, std::shared_ptr<Card> made);

    void pick(Card& card);

    void cycle(bool back);

    void lay(std::string_view layout, std::optional<std::size_t> chosen = std::nullopt);

    [[nodiscard]] const std::string& layout() const { return layout_; }

    [[nodiscard]] std::vector<Pane*> panes() const;

    [[nodiscard]] Pane* active() const;

    void activate(Pane& pane);

    void reword();

    bool focus(std::size_t number);

    bool focus(Side side);

    void activate_next(bool back);

    [[nodiscard]] std::vector<Pane*> recent() const;

    [[nodiscard]] Pane* pane_of(const Card& one) const;

    void point_arrows();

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

    void choose(Choice one);

    [[nodiscard]] bool choosing() const { return choice_.has_value(); }

    [[nodiscard]] std::optional<Choice::Kind> chosen_kind() const;

    bool choose_pane(Pane& pane, bool anew = false);

    void give_up_choice();

    void clear_aims();

    void set_hints(std::vector<std::string> lines);

    [[nodiscard]] tal::json::Value saved() const;

private:
    struct Landing {
        std::size_t row = 0;
        tal::Path folder;
        bool fits = false;
    };

    struct Spring {
        std::weak_ptr<tal::Node> pane;
        std::size_t row = 0;
        std::optional<std::size_t> card;
        int ticks = 0;
        tal::Timer timer;
    };

    void place(std::vector<std::shared_ptr<Pane>> panes, const std::string& layout, const std::vector<double>& parts);

    void give_habits();

    void listen_to(Pane& pane);

    template <typename... E>
    void relay(tal::Hooks& hooks, Pane& pane);

    void renumber();

    void take_drop(Pane& onto, const tal::Dropped& what);

    void lift(Card& card);

    std::shared_ptr<Card> take_out(Pane& pane, Card& card);

    void land();

    void light(const Pane* pane);

    [[nodiscard]] bool receives(Pane& pane, const EntriesCarried& entries) const;

    [[nodiscard]] std::optional<Landing> landing(Pane& pane, const EntriesCarried& entries, tal::Spot screen) const;

    void touch(Pane& pane);

    void follow_spring(Pane* pane, const std::optional<Landing>& landed);

    void follow_card_spring(Pane& pane, std::size_t card);

    void begin_spring(Pane& pane);

    void end_spring();

    [[nodiscard]] static std::optional<std::size_t> shown_place(const Pane& pane);

    [[nodiscard]] std::optional<std::size_t> strip_landing(const Pane& pane, const EntriesCarried& entries, tal::Spot screen) const;

    void tick(tal::Timer& self);

    [[nodiscard]] tal::Area located(const tal::Node& one) const;

    void veil();

    void tell_shown();

    std::string layout_;
    std::weak_ptr<tal::Node> active_;
    std::weak_ptr<tal::Node> focusing_;
    std::map<const Pane*, tal::Hooks> heard_;
    tal::Spot over_;
    std::vector<std::weak_ptr<tal::Node>> recent_;
    std::shared_ptr<Habits> habits_ = std::make_shared<Habits>();
    std::shared_ptr<Places> places_ = std::make_shared<Places>();
    std::shared_ptr<Visits> visits_ = std::make_shared<Visits>();
    std::shared_ptr<ListingRecall> recall_ = std::make_shared<ListingRecall>();
    std::shared_ptr<SystemTrash> trash_;
    std::shared_ptr<Weights> weights_ = std::make_shared<Weights>();
    std::vector<tal::Path> favourites_;
    std::optional<Choice> choice_;
    std::vector<std::string> hints_;
    std::optional<Spring> spring_;
    tal::Hooks hooks_;
};

}
