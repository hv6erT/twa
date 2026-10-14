#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/cipher.hpp"
#include "talcite/handshake.hpp"
#include "talcite/json.hpp"
#include "talcite/patience.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "talcite/stream.hpp"
#include "twa/codecs.hpp"
#include "twa/shelf.hpp"

namespace twa::share {

inline constexpr std::int64_t wire_version = 1;

inline constexpr std::size_t packet_size = std::size_t{1} << 20;

inline constexpr std::uint64_t widest_read = 8 * packet_size;

inline constexpr std::size_t widest_forest = 20'000;

inline constexpr std::size_t widest_greeting = 4096;

inline constexpr std::uint16_t beacon_port = 9421;

struct Shared {
    std::uint64_t index = 0;
    std::filesystem::path shown;
    std::uint64_t size = 0;
    std::chrono::sys_seconds changed{};
    shelf::Media media = shelf::Media::other;
    bool runnable = false;

    friend bool operator==(const Shared&, const Shared&) = default;
};

class Agreements {
public:
    virtual ~Agreements() = default;

    Agreements(const Agreements&) = delete;
    Agreements& operator=(const Agreements&) = delete;
    Agreements(Agreements&&) = delete;
    Agreements& operator=(Agreements&&) = delete;

    [[nodiscard]] virtual std::shared_ptr<talcite::net::Handshake> made(talcite::net::Side side, const std::string& word,
                                                                        const std::string& context) const = 0;

protected:
    Agreements() = default;
};

[[nodiscard]] std::shared_ptr<const Agreements> paced(talcite::Seam<talcite::CipherProvider> cipher);

struct Envelope {
    talcite::json::Value head;
    talcite::Bytes body;
};

[[nodiscard]] std::string context_of(const std::string& label);

[[nodiscard]] talcite::Bytes beacon_tag(const std::string& label);

[[nodiscard]] talcite::Bytes beaconed(const codecs::Json& json, std::uint16_t port);

[[nodiscard]] std::optional<std::uint16_t> unbeaconed(const codecs::Json& json, const talcite::Bytes& payload);

[[nodiscard]] talcite::Bytes enveloped(const codecs::Json& json, const talcite::json::Value& head,
                                       const talcite::Bytes& body = {});

[[nodiscard]] Envelope unenveloped(const codecs::Json& json, const talcite::Bytes& message);

enum class Naming : std::uint8_t { spelled, exact };

[[nodiscard]] std::vector<std::size_t> sendable(std::vector<Shared>& forest, Naming naming);

[[nodiscard]] talcite::json::Value described(const std::vector<Shared>& forest);

[[nodiscard]] std::vector<Shared> checked(const talcite::json::Value& forest, bool gapless = true);

[[nodiscard]] std::string hex_of(const talcite::Bytes& bytes);

[[nodiscard]] talcite::Promise<talcite::Bytes> exactly(talcite::net::Stream stream, std::size_t much,
                                                       talcite::net::Patience patience);

[[nodiscard]] talcite::Promise<talcite::json::Value> greeted(talcite::net::Stream stream, codecs::Json json,
                                                             talcite::net::Patience patience);

[[nodiscard]] talcite::Promise<void> greet(talcite::net::Stream stream, const codecs::Json& json,
                                           const talcite::json::Value& what, talcite::net::Patience patience);

}
