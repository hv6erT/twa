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

class Following : public Card {
public:
    void follow(FolderCard& source);

    void unfollow();

    [[nodiscard]] FolderCard* source() const;

    [[nodiscard]] const std::string& source_id() const { return source_id_; }

    void arrow(std::optional<std::size_t> pane);

    [[nodiscard]] std::optional<std::size_t> arrow() const { return arrow_; }

    [[nodiscard]] bool programmed() const override { return !source_id_.empty(); }

protected:
    virtual void shown(std::optional<tal::fs::Entry> entry) = 0;

    virtual void marked();

    [[nodiscard]] std::string arrowed(std::string base) const;

    void followed_into(tal::json::Value& record) const;

    void followed_from(const tal::json::Value& record);

private:
    std::weak_ptr<Card> source_;
    std::string source_id_;
    std::optional<std::size_t> arrow_;
    tal::Hook moved_;
    tal::Hook remarked_;
};

}
