#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"

#include "card.hpp"
#include "folder.hpp"

namespace twa {

class Following;

struct RefitAsked : tal::Event {
    explicit RefitAsked(Following& from) : card(from) {}

    Following& card;
};

class Following : public Card {
public:
    void follow(FolderCard& source);

    void unfollow();

    [[nodiscard]] FolderCard* source() const;

    [[nodiscard]] const std::string& source_id() const { return source_id_; }

    [[nodiscard]] const Card* pointed() const override { return source(); }

    [[nodiscard]] bool programmed() const override { return !source_id_.empty(); }

    [[nodiscard]] bool fits() const;

protected:
    virtual void show(std::optional<tal::fs::Entry> entry) = 0;

    virtual void follow_marks();

    [[nodiscard]] virtual bool fitting(const FolderCard& source) const;

    void ask_refit();

    void put_followed(tal::json::Value& record) const;

    void take_followed(const tal::json::Value& record);

private:
    std::weak_ptr<Card> source_;
    std::string source_id_;
    tal::Hook moved_;
    tal::Hook remarked_;
    tal::Hook restated_;
    tal::Hook situated_;
};

}
