#include "web.hpp"

#include <utility>

#include "tal/fs.hpp"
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

    // `one` fetched into `into` as its body comes, through tal's client, which goes on from where a
    // download cut short stood.
    [[nodiscard]] tal::Task<tal::net::Response> downloaded(tal::net::Request one, tal::Path into, std::shared_ptr<tal::Progress> progress) override {
        co_return co_await client_.fetch(std::move(one), std::move(into), progress.get());
    }

private:
    tal::net::Http client_;
};

}

// `one` fetched, the body of a 2xx answer written into `into` and counted in `progress`, the answer
// given without it; any other answer leaves `into` as it was. A web that streams bodies to files
// does it as they come.
tal::Task<tal::net::Response> Web::downloaded(tal::net::Request one, tal::Path into, std::shared_ptr<tal::Progress> progress) {
    tal::net::Response got = co_await fetched(std::move(one));

    if (got.status >= 200 && got.status < 300) {
        if (progress != nullptr) progress->expect(got.body.size());

        const std::size_t much = got.body.size();

        co_await tal::fs::write(into, std::exchange(got.body, tal::Bytes{}));

        if (progress != nullptr) progress->add(much);
    }

    co_return got;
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
