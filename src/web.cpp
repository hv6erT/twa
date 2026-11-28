#include "web.hpp"

#include <utility>

namespace twa {

namespace {

// The web of the system: tal's HTTP client, through the proxy the environment names and the TLS of
// the system.
class Http : public Web {
public:
    [[nodiscard]] std::string_view name() const override { return "http"; }

    // `one` fetched as it is.
    [[nodiscard]] tal::Task<tal::net::Response> fetched(tal::net::Request one) override { co_return co_await client_.fetch(std::move(one)); }

private:
    tal::net::Http client_;
};

}

// The web twa reaches the sources of the data of films through, as the system gives it.
std::shared_ptr<Web> Web::builtin() { return std::make_shared<Http>(); }

}
