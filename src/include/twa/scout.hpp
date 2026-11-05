#pragma once

#include <memory>
#include <string>
#include <vector>

#include "talcite/address.hpp"
#include "talcite/patience.hpp"
#include "talcite/promise.hpp"

namespace twa::share {

class Scout {
public:
    virtual ~Scout() = default;

    Scout(const Scout&) = delete;
    Scout& operator=(const Scout&) = delete;
    Scout(Scout&&) = delete;
    Scout& operator=(Scout&&) = delete;

    [[nodiscard]] virtual talcite::Promise<talcite::net::Address> seen() = 0;

protected:
    Scout() = default;
};

[[nodiscard]] std::shared_ptr<Scout> scouted(std::vector<std::string> servers, talcite::net::Patience patience);

}
