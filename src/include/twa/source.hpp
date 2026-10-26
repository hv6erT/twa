#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/http.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "talcite/tls.hpp"
#include "talcite/trouble.hpp"
#include "twa/card.hpp"

namespace twa {

class Settings;

}

namespace twa::shelf {

struct Tongue {
    std::string language;
    std::string fallback;

    friend bool operator==(const Tongue&, const Tongue&) = default;
};

struct Candidate {
    Card card;
    std::string source;
    std::string id;
    std::string poster{};
    std::vector<std::string> also{};
    std::vector<std::string> filled{};
    std::string pictured{};
    bool pointed = false;
    std::map<int, int> seasons{};
    std::map<int, std::string> season_posters{};

    friend bool operator==(const Candidate&, const Candidate&) = default;
};

struct Episodes {
    std::vector<Card> cards{};
    std::string poster{};

    friend bool operator==(const Episodes&, const Episodes&) = default;
};

struct Collection {
    std::string source;
    std::string id;
    std::string name;
    std::vector<Candidate> films{};

    friend bool operator==(const Collection&, const Collection&) = default;
};

struct Stock {
    std::optional<std::chrono::sys_seconds> made{};
    std::uint64_t entries = 0;
    std::string region{};

    friend bool operator==(const Stock&, const Stock&) = default;
};

class Stocking {
public:
    enum class Step : std::uint8_t { fetching, reading, writing };

    void stepped(Step step, std::size_t part, std::size_t parts);

    void watched(talcite::SharedPromise<talcite::net::Response> download);

    void shared(double share);

    [[nodiscard]] Step step() const;

    [[nodiscard]] std::size_t part() const;

    [[nodiscard]] std::size_t parts() const;

    [[nodiscard]] double share() const;

private:
    mutable std::mutex guard_;
    Step step_ = Step::fetching;
    std::size_t part_ = 0;
    std::size_t parts_ = 0;
    double share_ = 0;
    talcite::SharedPromise<talcite::net::Response> download_;
};

class SourceTrouble : public talcite::Trouble {
public:
    enum class Why : std::uint8_t { keyless, refused, broken };

    SourceTrouble(Why why, const std::string& said, std::optional<int> status = std::nullopt);

    [[nodiscard]] Why why() const { return why_; }

    [[nodiscard]] std::optional<int> status() const;

private:
    Why why_;
    std::optional<int> status_;
};

[[nodiscard]] std::string keyed(const Candidate& one);

[[nodiscard]] const talcite::net::TlsTrouble* insecure(const std::exception& why);

[[nodiscard]] std::optional<std::vector<std::string>> pathed(std::string_view address, std::string_view host);

class Fetcher : public talcite::Provider {
public:
    [[nodiscard]] static constexpr std::string_view kind() { return "fetcher"; }

    [[nodiscard]] virtual talcite::Promise<talcite::net::Response> get(talcite::net::Request request) = 0;

    [[nodiscard]] virtual talcite::Promise<talcite::net::Response> post(talcite::net::Request request);

    [[nodiscard]] virtual talcite::Promise<talcite::net::Response> save(talcite::net::Request request,
                                                                        std::filesystem::path into);
};

class Vault : public talcite::Provider {
public:
    [[nodiscard]] static constexpr std::string_view kind() { return "vault"; }

    [[nodiscard]] virtual talcite::Promise<std::optional<std::string>> secret(std::string name) = 0;

    [[nodiscard]] virtual talcite::Promise<void> keep(std::string name, std::string value) = 0;
};

class Source : public talcite::Provider {
public:
    [[nodiscard]] static constexpr std::string_view kind() { return "source"; }

    [[nodiscard]] virtual std::string_view id() const = 0;

    [[nodiscard]] virtual bool suits(Kind kind) const = 0;

    [[nodiscard]] virtual talcite::Promise<std::vector<Candidate>> seek(Identity wanted, Tongue tongue) = 0;

    [[nodiscard]] virtual talcite::Promise<std::vector<Candidate>> identified(std::map<std::string, std::string> ids,
                                                                              Tongue tongue);

    [[nodiscard]] virtual talcite::Promise<Candidate> detail(Candidate one, Tongue tongue) = 0;

    [[nodiscard]] virtual talcite::Promise<Episodes> episodes(Candidate show, int season, Tongue tongue);

    [[nodiscard]] virtual talcite::Promise<std::map<int, int>> seasons(Candidate show);

    [[nodiscard]] virtual talcite::Promise<std::vector<Collection>> collections(Identity wanted, Tongue tongue);

    [[nodiscard]] virtual talcite::Promise<talcite::Bytes> poster(Candidate one) = 0;

    [[nodiscard]] virtual bool knows(const Card& one) const;

    [[nodiscard]] virtual bool pictures(const Card& one) const;

    [[nodiscard]] virtual talcite::Promise<Description> added(Card known, Tongue tongue);

    [[nodiscard]] virtual std::string address(const Card& one) const;

    [[nodiscard]] virtual std::optional<talcite::Promise<std::vector<Candidate>>> linked(std::string_view address, Kind wanted);

    [[nodiscard]] virtual bool stocks() const;

    [[nodiscard]] virtual talcite::Promise<Stock> stock();

    [[nodiscard]] virtual talcite::Promise<Stock> restocked(Tongue tongue, std::shared_ptr<Stocking> progress);
};

[[nodiscard]] std::shared_ptr<Fetcher> fetcher(talcite::net::HttpClient client, std::string agent = {});

[[nodiscard]] std::shared_ptr<Vault> vault(Settings& settings);

}
