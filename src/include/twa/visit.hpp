#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "talcite/address.hpp"
#include "talcite/bytes.hpp"
#include "talcite/cipher.hpp"
#include "talcite/json.hpp"
#include "talcite/patience.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/invitation.hpp"
#include "twa/wire.hpp"

namespace twa::share {

class Refused : public std::runtime_error {
public:
    explicit Refused(std::string reason);

    [[nodiscard]] const std::string& reason() const { return reason_; }

private:
    std::string reason_;
};

[[nodiscard]] talcite::Promise<std::vector<talcite::net::Address>> nearby(std::string label, std::uint16_t beacon,
                                                                          codecs::Json json,
                                                                          talcite::net::Patience patience,
                                                                          std::vector<talcite::net::Address> to = {});

struct Kin {
    std::string id;
    talcite::Bytes secret;
};

struct Bearings {
    std::optional<std::uint16_t> port;
    std::vector<std::string> reaches;
};

struct Befriended {
    talcite::Bytes half;
    std::vector<std::string> reaches;
};

class Visit {
public:
    struct Held;

    Visit() = default;

    [[nodiscard]] static talcite::Promise<Visit> made(talcite::net::Address where, Key key, std::string person,
                                                       std::shared_ptr<const Agreements> agreements,
                                                       talcite::Seam<talcite::CipherProvider> cipher, codecs::Json json);

    [[nodiscard]] static talcite::Promise<Visit> called(talcite::net::Address where, Kin kin, std::string person,
                                                         talcite::Seam<talcite::CipherProvider> cipher, codecs::Json json);

    [[nodiscard]] bool held() const { return held_ != nullptr; }

    [[nodiscard]] talcite::Promise<std::vector<Shared>> opened(std::optional<std::string> box = std::nullopt) const;

    [[nodiscard]] talcite::Promise<talcite::Bytes> read(std::uint64_t index, std::uint64_t from, std::uint64_t much) const;

    [[nodiscard]] talcite::Promise<Befriended> befriend(std::string id, talcite::Bytes half, Bearings ours) const;

    [[nodiscard]] talcite::Promise<std::vector<std::string>> pinged(Bearings ours) const;

    [[nodiscard]] talcite::Promise<void> unfriend() const;

    [[nodiscard]] talcite::Promise<talcite::json::Value> asked(talcite::json::Object head) const;

    void close();

private:
    explicit Visit(std::shared_ptr<Held> held) : held_(std::move(held)) {}

    std::shared_ptr<Held> held_;
};

}
