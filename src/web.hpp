#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "tal/bytes.hpp"
#include "tal/http.hpp"
#include "tal/path.hpp"
#include "tal/progress.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

namespace twa {

inline constexpr std::string_view user_agent = "twa/0.2 (https://github.com/hv6erT/twa)";

class Web : public tal::Adapter {
public:
    static constexpr std::string_view kind = "web";

    [[nodiscard]] static std::shared_ptr<Web> builtin();

    [[nodiscard]] virtual tal::Task<tal::net::Response> fetched(tal::net::Request one) = 0;

    [[nodiscard]] virtual tal::Task<tal::net::Response> downloaded(tal::net::Request one, tal::Path into, std::shared_ptr<tal::Progress> progress);
};

[[nodiscard]] tal::Task<tal::Bytes> picture_from(tal::Port<Web> web, std::string address);

}
