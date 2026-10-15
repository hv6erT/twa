#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/form.hpp"
#include "twa/friend.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

struct Acquainted {
    share::Friend known;
    share::Bond bond = share::Bond::asking;
    std::string print;
};

class FriendsDialog : public Hooked<talcite::ui::Form> {
public:
    struct Answer {
        enum class Act : std::uint8_t { invite, add, rename, mine, call, remove, boxes };

        Act act = Act::invite;
        std::string id;
    };

    FriendsDialog(std::vector<Acquainted> friends, std::chrono::sys_seconds now, std::optional<std::string> cursor = {});

    ~FriendsDialog() override;

    void refreshed(std::vector<Acquainted> friends, std::chrono::sys_seconds now);

    [[nodiscard]] std::optional<Answer> answer() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

[[nodiscard]] std::vector<Acquainted> acquainted_of(const talcite::json::Value* list);

}
