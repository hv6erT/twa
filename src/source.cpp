#include "twa/source.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "talcite/loop.hpp"
#include "twa/settings.hpp"

// The seams of the metadata sources: `Source` says what a source can do, `Fetcher` downloads over
// HTTP, and `Vault` keeps secrets, the keys to services. The core of twa knows only the seams; the
// sources (TMDB, TVmaze, Wikidata and others) live beside it, in sources/, and get a `Fetcher` and
// a `Vault` from whoever assembles the program. That way a source's trial runs on a fake fetcher
// with recorded answers and a screen's trial on a fake source, and neither goes to the network.
namespace twa::shelf {

// A POST with the request's body (GraphQL services ask that way). A fetcher that only fetches
// refuses it, so a source that needs it reports a broken exchange instead of sending a GET.
talcite::Promise<talcite::net::Response> Fetcher::post(talcite::net::Request) {
    return talcite::Promise<talcite::net::Response>{[](auto, auto reject) {
        reject(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, "This fetcher does not send POST."}));
    }};
}

// A download of the answer's body into a file (a data set of hundreds of megabytes). A fetcher that
// only fetches refuses it, as it refuses a POST.
talcite::Promise<talcite::net::Response> Fetcher::save(talcite::net::Request, std::filesystem::path) {
    return talcite::Promise<talcite::net::Response>{[](auto, auto reject) {
        reject(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::broken, "This fetcher does not download into files."}));
    }};
}

// Candidates by a database id the item already carries (an IMDb id from the release's NFO). A
// source that cannot look ids up answers with an empty list, and the title search goes on.
talcite::Promise<std::vector<Candidate>> Source::identified(std::map<std::string, std::string>, Tongue) {
    return talcite::Promise<std::vector<Candidate>>{[](auto resolve, auto) { resolve(std::vector<Candidate>{}); }};
}

// A source that does not know series does not know their episodes either, so by default it answers
// with an empty list rather than a refusal: missing episodes are not a fault of the source, only
// the limit of what it can do.
talcite::Promise<std::vector<Card>> Source::episodes(Candidate, int, Tongue) {
    return talcite::Promise<std::vector<Card>>{[](auto resolve, auto) { resolve(std::vector<Card>{}); }};
}

// Completion by identifier: a source that does not search, or searches for something else, can add
// to an already recognized card what it knows from the card's identifiers (`knows`, `added`). By
// default a source knows nothing about a card.
bool Source::knows(const Card&) const { return false; }

// What the source adds to a card it knows; by default an empty description.
talcite::Promise<Description> Source::added(Card, Tongue) {
    return talcite::Promise<Description>{[](auto resolve, auto) { resolve(Description{}); }};
}

// Picture by identifier: a source that keeps pictures under the card's identifiers (Cover Art
// Archive covers) says yes here and provides the picture without an address in the candidate. By
// default it says no: film posters come as an address from the source that found the candidate.
bool Source::pictures(const Card&) const { return false; }

// The address of the card's entry at the source, for "Sources:" next to a suggestion. Empty when the
// source does not know the card.
std::string Source::address(const Card&) const { return {}; }

// A local base: a source that keeps a copy of its data on the disk (the IMDb data sets) says yes
// here, and the options window offers to download it and to refresh it. By default a source asks
// over the network and keeps nothing.
bool Source::stocks() const { return false; }

// The state of the local base: when it was made and how many entries it holds; nothing made means
// there is none. A source without a base has none.
talcite::Promise<Stock> Source::stock() {
    return talcite::Promise<Stock>{[](auto resolve, auto) { resolve(Stock{}); }};
}

// Builds the local base anew, reporting the progress in `progress`; the old base serves until the
// new one is whole. A source without a base refuses.
talcite::Promise<Stock> Source::restocked(Tongue, std::shared_ptr<Stocking>) {
    return talcite::Promise<Stock>{[](auto, auto reject) {
        reject(std::make_exception_ptr(SourceTrouble{SourceTrouble::Why::refused, "This source keeps no local base."}));
    }};
}

// The progress of building a local base, written by the source's work on the pool and read by the
// screen on every frame: the step (downloading, reading, writing), which part of how many (a data
// set is one part), and the share of the step done. While a part downloads, the share is the
// download's own progress, so the work does not have to wake up just to copy it over.
void Stocking::stepped(Step step, std::size_t part, std::size_t parts) {
    const std::lock_guard<std::mutex> held{guard_};

    step_ = step;
    part_ = part;
    parts_ = parts;
    share_ = 0;
}

// The download whose progress stands for the share, or nothing once it is over.
void Stocking::watched(std::optional<talcite::Promise<talcite::net::Response>> download) {
    const std::lock_guard<std::mutex> held{guard_};

    download_ = std::move(download);
}

// The share of the current step done, between 0 and 1.
void Stocking::shared(double share) {
    const std::lock_guard<std::mutex> held{guard_};

    share_ = share;
}

// The current step.
Stocking::Step Stocking::step() const {
    const std::lock_guard<std::mutex> held{guard_};

    return step_;
}

// The current part, counted from 1; zero for a step that is not about one part.
std::size_t Stocking::part() const {
    const std::lock_guard<std::mutex> held{guard_};

    return part_;
}

// How many parts there are.
std::size_t Stocking::parts() const {
    const std::lock_guard<std::mutex> held{guard_};

    return parts_;
}

// The share of the current step done: the watched download's progress while there is one.
double Stocking::share() const {
    const std::lock_guard<std::mutex> held{guard_};

    return download_ ? download_->progress() : share_;
}

namespace {

// talcite's `HttpClient` behind the seam, the default way of fetching. A User-Agent goes with every
// request to every source, unless the source gave its own: Wikimedia requires one with a name, a
// version and a contact, and requests without it fall under the tightest rate limit and get 429.
// Whoever assembles the program builds the string (version and contact come from CMake), so the
// core knows neither.
class Http : public Fetcher {
public:
    // Wraps `client` and remembers the User-Agent string to add; an empty one adds nothing.
    Http(talcite::net::HttpClient client, std::string agent) : client_(std::move(client)), agent_(std::move(agent)) {}

    // The fetcher's name for diagnostics.
    [[nodiscard]] std::string_view name() const override { return "talcite HTTP"; }

    // Sends a GET with the User-Agent (`agented`).
    [[nodiscard]] talcite::Promise<talcite::net::Response> get(talcite::net::Request request) override {
        agented(request);

        return client_.get(std::move(request));
    }

    // Sends a POST of the request's body with the User-Agent (`agented`).
    [[nodiscard]] talcite::Promise<talcite::net::Response> post(talcite::net::Request request) override {
        agented(request);

        talcite::Bytes body = std::move(request.body);

        request.body.clear();

        return client_.post(std::move(request), std::move(body));
    }

    // Downloads the body into the file with the User-Agent (`agented`); talcite's client streams it.
    [[nodiscard]] talcite::Promise<talcite::net::Response> save(talcite::net::Request request, std::filesystem::path into) override {
        agented(request);

        return client_.save(std::move(request), std::move(into));
    }

private:
    // Adds the User-Agent header unless the request already has one (the header name is compared
    // case-insensitively).
    void agented(talcite::net::Request& request) const {
        const bool told = std::any_of(request.headers.begin(), request.headers.end(), [](const talcite::net::Header& one) {
            constexpr std::string_view wanted = "user-agent";

            return std::equal(one.name.begin(), one.name.end(), wanted.begin(), wanted.end(), [](char left, char right) {
                return (left >= 'A' && left <= 'Z' ? static_cast<char>(left - 'A' + 'a') : left) == right;
            });
        });

        if (!agent_.empty() && !told) request.headers.push_back(talcite::net::Header{"User-Agent", agent_});
    }

    talcite::net::HttpClient client_;
    std::string agent_;
};

// Secrets kept in the settings, in the keys section: one entry per service, and the name in the
// vault is the name of the entry. So there is a single settings file, created with owner-only
// permissions before its first byte, and a key is entered on the "Keys" page of the options window,
// where it is shown as dots.
//
// The settings store is read and written on the loop thread, while a source asks the vault from
// anywhere, also from the pool after a retry. So the vault remembers the loop it was created on and
// moves every question onto it. An empty entry means no key, just like a missing entry.
class Keyring : public Vault {
public:
    // Binds the vault to `settings` and to the current loop; throws `std::logic_error` when there is
    // no loop on this thread.
    explicit Keyring(Settings& settings) : settings_(&settings), loop_(talcite::Loop::current()) {
        if (loop_ == nullptr) throw std::logic_error{"The settings vault needs the loop that reads the settings."};
    }

    // The vault's name for diagnostics.
    [[nodiscard]] std::string_view name() const override { return "settings"; }

    // The key stored under `name`, read on the loop; nothing when the entry is missing or empty.
    [[nodiscard]] talcite::Promise<std::optional<std::string>> secret(std::string name) override {
        Settings* const settings = settings_;

        return arrived().on(*loop_).then([settings, name = std::move(name)]() -> std::optional<std::string> {
            if (!settings->has("keys", name)) return std::nullopt;

            std::string made = settings->get<std::string>("keys", name);

            if (made.empty()) return std::nullopt;

            return made;
        });
    }

    // Stores `value` under `name` and writes the settings, on the loop.
    [[nodiscard]] talcite::Promise<void> keep(std::string name, std::string value) override {
        Settings* const settings = settings_;

        return arrived().on(*loop_).then([settings, name = std::move(name), value = std::move(value)] {
            settings->set("keys", name, value);

            return settings->write();
        });
    }

private:
    // An already resolved promise, used as the start of a chain moved onto the loop.
    [[nodiscard]] static talcite::Promise<void> arrived() {
        return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
    }

    Settings* settings_;
    talcite::Loop* loop_;
};

}

// A failure of a source, with its kind and the message for the user.
SourceTrouble::SourceTrouble(Why why, const std::string& said, std::optional<int> status)
    : talcite::Trouble(said), why_(why), status_(status) {}

// The HTTP status of the answer that broke the exchange, when the source got one.
std::optional<int> SourceTrouble::status() const { return status_; }

// The TLS handshake failure for which the adapter could give a reason (ciphers, trust, expiry,
// name), or null. A failure without a reason is reported like any other broken exchange with the
// source.
const talcite::net::TlsTrouble* insecure(const std::exception& why) {
    const auto* made = dynamic_cast<const talcite::net::TlsTrouble*>(&why);

    return made != nullptr && made->why() != talcite::net::TlsTrouble::Why::other ? made : nullptr;
}

// The default fetcher: talcite's HTTP client, sending `agent` as the User-Agent.
std::shared_ptr<Fetcher> fetcher(talcite::net::HttpClient client, std::string agent) {
    return std::make_shared<Http>(std::move(client), std::move(agent));
}

// The default vault: keys kept in the keys section of `settings`.
std::shared_ptr<Vault> vault(Settings& settings) { return std::make_shared<Keyring>(settings); }

}
