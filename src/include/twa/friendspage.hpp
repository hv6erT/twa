#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>

#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "twa/hooked.hpp"
#include "twa/sharing.hpp"

namespace twa::ui {

class FriendsPage : public Hooked<talcite::ui::Column> {
public:
    struct Answer {
        enum class Act : std::uint8_t { invite, add, rename, mine, call, remove, boxes };

        Act act = Act::invite;
        std::string id;
        std::string name;
        bool mine = false;
    };

    explicit FriendsPage(const Seen& seen);

    ~FriendsPage() override;

    void refreshed(const Seen& seen);

    void seek(const std::string& id);

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

class FriendEvent : public talcite::ui::Event {
public:
    explicit FriendEvent(FriendsPage::Answer answer) : answer_(std::move(answer)) {}

    [[nodiscard]] const FriendsPage::Answer& answer() const { return answer_; }

private:
    FriendsPage::Answer answer_;
};

}
