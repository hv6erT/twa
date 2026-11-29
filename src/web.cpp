#include "web.hpp"

#include <utility>

#include "tal/trouble.hpp"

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

// The picture at `address` (a poster, a thumbnail) through `web`, as its bytes; an answer other
// than 2xx is broken, an address that does not parse malformed.
tal::Task<tal::Bytes> picture_from(tal::Port<Web> web, std::string address) {
    const std::optional<tal::net::Url> url = tal::net::Url::parsed(address);

    if (!url) throw tal::Trouble{tal::Kind::malformed, "Not an address: " + address};

    tal::net::Request one;

    one.url = *url;
    one.headers.push_back(tal::net::Header{"User-Agent", std::string{user_agent}});
    one.headers.push_back(tal::net::Header{"Accept", "image/*"});

    tal::net::Response got = co_await web->fetched(std::move(one));

    if (got.status < 200 || got.status >= 300) throw tal::Trouble{tal::Kind::broken, "HTTP " + std::to_string(got.status), url->host, got.status};

    co_return std::move(got.body);
}

}
