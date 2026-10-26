#pragma once

#include <chrono>
#include <string>
#include <vector>

#include "talcite/json.hpp"
#include "twa/fetch.hpp"
#include "twa/friend.hpp"
#include "twa/invitation.hpp"

namespace twa::ui {

struct Received {
    share::Fetch fetch;
    bool running = false;
};

struct Acquainted {
    share::Friend known;
    share::Bond bond = share::Bond::asking;
    std::string print;
};

struct Seen {
    std::vector<share::Invitation> invitations;
    std::vector<Received> received;
    std::vector<Acquainted> friends;
    std::chrono::sys_seconds now{};
};

[[nodiscard]] std::vector<Acquainted> acquainted_of(const talcite::json::Value* list);

[[nodiscard]] std::string reason_of(const std::string& code);

[[nodiscard]] std::string person_named(const Seen& seen, const std::string& person);

}
