#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "talcite/address.hpp"
#include "talcite/bytes.hpp"
#include "talcite/cipher.hpp"
#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "twa/daemon.hpp"
#include "twa/invitation.hpp"
#include "twa/link.hpp"
#include "twa/porter.hpp"
#include "twa/scout.hpp"
#include "twa/visit.hpp"
#include "twa/wire.hpp"

namespace sharing {

inline constexpr std::chrono::milliseconds patience{10'000};

[[nodiscard]] talcite::Seam<talcite::CipherProvider> ciphers();

[[nodiscard]] const std::shared_ptr<const twa::share::Agreements>& agreed();

void written(const std::filesystem::path& where, const std::string& what);

[[nodiscard]] std::string ladder(std::size_t much);

[[nodiscard]] std::string text(const talcite::Bytes& got);

[[nodiscard]] std::string text_of(const talcite::json::Value* one);

struct Arranged {
    std::uint16_t fixed = 0;
    std::optional<std::uint16_t> beacon{};
    std::shared_ptr<twa::share::Porter> porter{};
    std::chrono::milliseconds retry{300'000};
    bool taking = false;
    std::chrono::milliseconds forsaken{twa::share::Pace{}.forsaken};
    std::uint64_t limit = 0;
    std::shared_ptr<twa::share::Scout> scout{};
};

class Standing {
public:
    Standing(twa::share::Place place, std::optional<twa::share::Serving> serving, std::optional<twa::share::Taking> taking,
             twa::share::Pace pace);

    Standing(const Standing&) = delete;
    Standing& operator=(const Standing&) = delete;

    ~Standing();

    [[nodiscard]] twa::share::Answer asked(std::string what, talcite::json::Object with = {}) const;

    [[nodiscard]] const twa::share::Link& link() const { return *link_; }

    [[nodiscard]] const std::filesystem::path& runtime() const { return runtime_; }

private:
    std::filesystem::path runtime_;
    std::future<twa::share::Ending> ended_;
    std::optional<twa::share::Link> link_;
};

class Giving {
public:
    explicit Giving(const std::filesystem::path& root, Arranged arranged = {});

    [[nodiscard]] twa::share::Answer asked(std::string what, talcite::json::Object with = {}) const;

    [[nodiscard]] std::pair<std::string, twa::share::Key> invited(const twa::share::Proposal& wanted) const;

    [[nodiscard]] std::optional<twa::share::Invitation> invitation(const std::string& id) const;

    [[nodiscard]] std::string state(const std::string& what, const std::string& id) const;

    [[nodiscard]] const talcite::net::Address& address() const { return where_; }

    [[nodiscard]] std::optional<std::uint16_t> beacon() const { return beacon_; }

    [[nodiscard]] talcite::Promise<twa::share::Visit> visit(twa::share::Key key, std::string person = "komputer-ani") const;

    [[nodiscard]] const twa::share::Link& link() const { return standing_.link(); }

    [[nodiscard]] const std::filesystem::path& runtime() const { return standing_.runtime(); }

private:
    Standing standing_;
    talcite::net::Address where_;
    std::optional<std::uint16_t> beacon_;
};

class Taker {
public:
    Taker(const std::filesystem::path& root, std::optional<std::uint16_t> beacon, std::chrono::milliseconds retry = std::chrono::milliseconds{300},
          std::chrono::milliseconds forsaken = twa::share::Pace{}.forsaken);

    [[nodiscard]] twa::share::Answer asked(std::string what, talcite::json::Object with = {}) const;

    [[nodiscard]] std::string fetched(const twa::share::Key& key, const std::string& reaches,
                                      const std::filesystem::path& library) const;

    [[nodiscard]] std::optional<talcite::json::Value> fetch(const std::string& id) const;

    [[nodiscard]] std::string stage(const std::string& id) const;

    [[nodiscard]] bool reached(const std::string& id, const std::string& stage, int times = 3) const;

    [[nodiscard]] const twa::share::Link& link() const { return standing_.link(); }

    [[nodiscard]] const std::filesystem::path& runtime() const { return standing_.runtime(); }

private:
    Standing standing_;
};

template <typename T>
std::string refusal(talcite::Promise<T> one) {
    try {
        static_cast<void>(std::move(one).timeout(patience).get());
    } catch (const twa::share::Refused& why) {
        return why.reason();
    } catch (const std::exception& why) {
        return std::string{"other trouble: "} + why.what();
    }

    return "no refusal";
}

struct Film {
    std::filesystem::path root;
    std::filesystem::path folder;
    std::string video;
    std::string subtitles;
};

[[nodiscard]] Film filmed(const std::string& name);

[[nodiscard]] twa::share::Proposal proposed_for(const Film& film, twa::share::Limits limits = {});

}
