#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/action.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/geometry.hpp"
#include "tal/json.hpp"
#include "tal/node.hpp"

#include "workspace/card.hpp"

namespace twa::workspace {

struct Target {
    std::string words;
    bool here = false;
};

struct CardPicked : tal::Event {
    explicit CardPicked(Card& one) : card(one) {}

    Card& card;
};

struct CardAsked : tal::Event {
    explicit CardAsked(Pane& one) : pane(one) {}

    Pane& pane;
};

struct CardLifted : tal::Event {
    explicit CardLifted(Card& one) : card(one) {}

    Card& card;
};

struct CardMenuAsked : tal::Event {
    CardMenuAsked(Card& one, tal::Spot screen) : card(one), at(screen) {}

    Card& card;
    tal::Spot at;
};

struct OpenAsked : tal::Event {
    explicit OpenAsked(Pane& one) : pane(one) {}

    Pane& pane;
};

class Pane : public tal::Node {
public:
    struct Aim {
        std::optional<std::size_t> slot;

        friend bool operator==(const Aim&, const Aim&) = default;
    };

    struct Spring {
        std::size_t card = 0;
        double done = 0.0;

        friend bool operator==(const Spring&, const Spring&) = default;
    };

    explicit Pane(std::shared_ptr<const Words> words);

    void hold(Deck deck);

    [[nodiscard]] const std::vector<std::shared_ptr<Card>>& cards() const { return cards_; }

    [[nodiscard]] std::optional<std::size_t> place_of(const Card& one) const;

    void put(std::shared_ptr<Card> card, std::size_t at);

    std::shared_ptr<Card> take(const Card& one);

    void show(const Card& one);

    [[nodiscard]] Card* card() const;

    [[nodiscard]] View* view() const { return view_; }

    void focus_in();

    void reword();

    void set_number(std::size_t one);

    [[nodiscard]] std::size_t number() const { return number_; }

    void set_active(bool on);

    void set_target(std::optional<Target> one);

    [[nodiscard]] const std::optional<Target>& target() const { return target_; }

    void set_receiving(bool on);

    void set_note(std::string said);

    [[nodiscard]] const std::string& note() const { return note_; }

    [[nodiscard]] bool receiving() const { return receiving_; }

    void set_leaning(std::optional<bool> down);

    [[nodiscard]] std::optional<bool> leaning() const { return leaning_; }

    void set_spring(std::optional<Spring> one);

    [[nodiscard]] const std::optional<Spring>& spring() const { return spring_; }

    void set_hints(std::vector<std::string> lines);

    void set_holding(const Card* one);

    [[nodiscard]] const Card* holding() const { return holding_; }

    void aim(std::optional<Aim> one);

    [[nodiscard]] const std::optional<Aim>& aimed() const { return aim_; }

    void tell_landed();

    [[nodiscard]] std::optional<Aim> aim_at(tal::Spot screen, const Card& carried) const;

    [[nodiscard]] bool adding_at(tal::Spot screen) const;

    [[nodiscard]] std::optional<std::size_t> card_at(tal::Spot screen) const;

    [[nodiscard]] tal::Node& taker();

    [[nodiscard]] std::size_t first() const { return first_; }

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void arrange(tal::Area inside) override;

    void outline(tal::Canvas& box) const override;

    void paint(tal::Canvas& onto) const override;

private:
    struct Piece {
        enum class Kind { card, earlier, later, add };

        Kind kind = Kind::card;
        std::size_t card = 0;
        int x = 0;
        int wide = 0;
        std::string text;
    };

    struct Fit {
        int start = 0;
        int room = 0;
        int cap = 0;
        bool whole = true;
        std::vector<int> wide;
    };

    struct Hold {
        std::weak_ptr<Card> card;
        tal::Spot at;
    };

    struct Track {
        int y = 0;
        int high = 0;
    };

    class Mark;

    [[nodiscard]] Fit fitted(int wide) const;

    [[nodiscard]] std::size_t last_from(const Fit& fit, std::size_t first) const;

    [[nodiscard]] std::size_t furthest(const Fit& fit) const;

    [[nodiscard]] std::vector<Piece> pieces(int wide) const;

    [[nodiscard]] std::optional<Piece> piece_at(tal::Spot screen) const;

    void set_view();

    void listen();

    void scroll(int by);

    void answer_strip(tal::MouseEvent& what);

    [[nodiscard]] std::optional<Track> track() const;

    void answer_bar(tal::MouseEvent& what);

    void follow_list();

    std::shared_ptr<const Words> words_;
    std::vector<std::shared_ptr<Card>> cards_;
    std::size_t shown_ = 0;
    std::size_t first_ = 0;
    bool reveal_ = true;
    View* view_ = nullptr;
    tal::Button* opener_ = nullptr;
    std::shared_ptr<tal::Action> open_;
    Mark* mark_ = nullptr;
    std::size_t number_ = 0;
    std::optional<Target> target_;
    bool receiving_ = false;
    std::string note_;
    std::optional<bool> leaning_;
    std::optional<Spring> spring_;
    std::vector<std::string> hints_;
    int hinted_at_ = 0;
    std::optional<int> grip_;
    tal::Hooks followed_;
    const Card* holding_ = nullptr;
    std::optional<Aim> aim_;
    std::optional<Hold> pressed_;
    std::vector<tal::Hook> heard_;
    tal::Hooks hooks_;
};

enum class Side { left, right, up, down };

struct CloseHeld : tal::Event {
    explicit CloseHeld(Card& one) : card(one) {}

    Card& card;
};

struct Joined : tal::Event {
    explicit Joined(Card& one) : card(one) {}

    Card& card;
};

struct Emptied : tal::Event {
    Emptied(Pane& left, Card& gone) : pane(left), last(gone) {}

    Pane& pane;
    Card& last;
};

struct Shown : tal::Event {};

class Choice {
public:
    Choice() = default;

    virtual ~Choice() = default;

    Choice(const Choice&) = delete;
    Choice& operator=(const Choice&) = delete;

    [[nodiscard]] virtual Target offered(const Pane& pane, bool active) const = 0;

    [[nodiscard]] virtual std::shared_ptr<Card> moving() const { return nullptr; }
};

class CardChoice : public Choice {
public:
    CardChoice(std::shared_ptr<const Words> words, std::weak_ptr<Card> one, bool lifted) : words_(std::move(words)), card_(std::move(one)), carried_(lifted) {}

    [[nodiscard]] Target offered(const Pane& pane, bool active) const override;

    [[nodiscard]] std::shared_ptr<Card> moving() const override { return card_.lock(); }

    [[nodiscard]] bool carried() const { return carried_; }

private:
    std::shared_ptr<const Words> words_;
    std::weak_ptr<Card> card_;
    bool carried_;
};

struct PaneChosen : tal::Event {
    PaneChosen(std::shared_ptr<const Choice> made, Pane& into, bool fresh) : choice(std::move(made)), pane(into), anew(fresh) {}

    std::shared_ptr<const Choice> choice;
    Pane& pane;
    bool anew;
};

class Workspace : public tal::Node {
public:
    explicit Workspace(std::shared_ptr<const Words> words);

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

    void choose(std::shared_ptr<const Choice> one);

    [[nodiscard]] const std::shared_ptr<const Choice>& choosing() const { return choice_; }

    bool choose_pane(Pane& pane, bool anew = false);

    void give_up_choice();

    void clear_aims();

    void set_hints(std::vector<std::string> lines);

    [[nodiscard]] tal::json::Value saved() const;

private:
    struct Spring {
        std::weak_ptr<tal::Node> pane;
        std::size_t row = 0;
        std::optional<std::size_t> card;
        int ticks = 0;
        tal::Timer timer;
    };

    void place(std::vector<std::shared_ptr<Pane>> panes, const std::string& layout, const std::vector<double>& parts);

    void listen_to(Pane& pane);

    void take_over(tal::DragOver& what);

    void join(Card& card);

    void renumber();

    void take_drop(Pane& onto, const tal::Dropped& what);

    void lift(Card& card);

    std::shared_ptr<Card> take_out(Pane& pane, Card& card);

    void land();

    void light(const Pane* pane);

    void touch(Pane& pane);

    void follow_row_spring(Pane& pane, std::size_t row);

    void follow_card_spring(Pane& pane, std::size_t card);

    void begin_spring(Pane& pane);

    void end_spring();

    [[nodiscard]] static std::optional<std::size_t> shown_place(const Pane& pane);

    [[nodiscard]] static std::optional<std::size_t> hidden_at(const Pane& pane, tal::Spot screen);

    void tick(tal::Timer& self);

    [[nodiscard]] tal::Area located(const tal::Node& one) const;

    void veil();

    void tell_shown();

    std::shared_ptr<const Words> words_;
    std::string layout_;
    std::weak_ptr<tal::Node> active_;
    std::weak_ptr<tal::Node> focusing_;
    std::map<const Pane*, tal::Hooks> heard_;
    tal::Spot over_;
    std::vector<std::weak_ptr<tal::Node>> recent_;
    std::shared_ptr<const Choice> choice_;
    std::vector<std::string> hints_;
    std::optional<Spring> spring_;
    tal::Hooks hooks_;
};

struct Throwing {
    std::string words;
    std::string where;
};

class Bin : public tal::Node {
public:
    explicit Bin(std::shared_ptr<const Words> words);

    [[nodiscard]] bool throwable(const tal::Carried* load) const { return load != nullptr && throwing(*load).has_value(); }

    void show_drop(const std::shared_ptr<tal::Carried>& load);

    [[nodiscard]] std::shared_ptr<tal::Carried> carried() const { return load_.lock(); }

    [[nodiscard]] std::string words() const;

protected:
    [[nodiscard]] virtual std::optional<Throwing> throwing(const tal::Carried& load) const;

    virtual void throw_away(const tal::Carried& load);

    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void paint(tal::Canvas& onto) const override;

private:
    std::shared_ptr<const Words> words_;
    std::weak_ptr<tal::Carried> load_;
    tal::Hooks hooks_;
};

struct Arrangement {
    std::vector<Deck> decks;
    std::string layout;
    std::size_t active = 1;
    std::vector<double> parts;
    bool newer = false;
};

inline constexpr std::int64_t layout_version = 1;

class CardSource {
public:
    CardSource() = default;

    virtual ~CardSource() = default;

    CardSource(const CardSource&) = delete;
    CardSource& operator=(const CardSource&) = delete;

    [[nodiscard]] virtual std::shared_ptr<Card> restored(const tal::json::Value& record) = 0;
};

[[nodiscard]] Arrangement arranged(const tal::json::Value& record, CardSource& cards);

}
