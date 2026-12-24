#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/action.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/geometry.hpp"
#include "tal/node.hpp"
#include "tal/path.hpp"

#include "card.hpp"
#include "view.hpp"

namespace twa {

class Pane;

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

    Pane();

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

    void set_last_folder(tal::Path one);

    [[nodiscard]] const std::optional<tal::Path>& last_folder() const { return last_folder_; }

    void set_number(std::size_t one);

    [[nodiscard]] std::size_t number() const { return number_; }

    void set_active(bool on);

    void set_target(std::optional<Target> one);

    [[nodiscard]] const std::optional<Target>& target() const { return target_; }

    void set_receiving(bool on);

    void set_sent_here(std::string said);

    [[nodiscard]] bool sent_here() const { return !sent_here_.empty(); }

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

    std::vector<std::shared_ptr<Card>> cards_;
    std::size_t shown_ = 0;
    std::size_t first_ = 0;
    bool reveal_ = true;
    View* view_ = nullptr;
    tal::Button* opener_ = nullptr;
    std::shared_ptr<tal::Action> open_;
    std::optional<tal::Path> last_folder_;
    Mark* mark_ = nullptr;
    std::size_t number_ = 0;
    std::optional<Target> target_;
    bool receiving_ = false;
    std::string sent_here_;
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

}
