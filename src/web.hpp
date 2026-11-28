#pragma once

#include <memory>
#include <string_view>

#include "tal/http.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

namespace twa {

class Web : public tal::Adapter {
public:
    static constexpr std::string_view kind = "web";

    [[nodiscard]] static std::shared_ptr<Web> builtin();

    [[nodiscard]] virtual tal::Task<tal::net::Response> fetched(tal::net::Request one) = 0;
};

}
