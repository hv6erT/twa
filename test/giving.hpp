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
#include "twa/visit.hpp"
#include "twa/wire.hpp"

// Wspólne dla prób udostępniania: demon z serwerem na pętli zwrotnej (`Giving`), szyfry systemu,
// droga uzgodnienia programu i katalog filmu do udostępnienia.
namespace sharing {

inline constexpr std::chrono::milliseconds patience{10'000};

[[nodiscard]] talcite::Seam<talcite::CipherProvider> ciphers();

[[nodiscard]] const std::shared_ptr<const twa::share::Agreements>& agreed();

void written(const std::filesystem::path& where, const std::string& what);

// Treść, w której każda paczka jest inna — przestawiona albo zgubiona paczka nie przejdzie.
[[nodiscard]] std::string ladder(std::size_t much);

[[nodiscard]] std::string text(const talcite::Bytes& got);

[[nodiscard]] std::string text_of(const talcite::json::Value* one);

// Co próba ustawia demonowi poza zwykłym: port podany wprost, majak, router, przerwa po nieudanym
// otwarciu portu i to, czy demon także pobiera (tak stoi twad w programie — znajomi tego potrzebują).
struct Arranged {
    std::uint16_t fixed = 0;
    std::optional<std::uint16_t> beacon;
    std::shared_ptr<twa::share::Porter> porter;
    std::chrono::milliseconds retry{300'000};
    bool taking = false;
};

// Demon na własnym wątku, z tym, co próba mu da; na końcu prośba o koniec, żeby próba nie zawisła.
class Standing {
public:
    Standing(twa::share::Place place, std::optional<twa::share::Serving> serving, std::optional<twa::share::Taking> taking,
             std::chrono::milliseconds retry);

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

// Demon z serwerem — udostępniający.
class Giving {
public:
    explicit Giving(const std::filesystem::path& root, Arranged arranged = {});

    [[nodiscard]] twa::share::Answer asked(std::string what, talcite::json::Object with = {}) const;

    // Nowe zaproszenie: znak i kod do podania biorącemu.
    [[nodiscard]] std::pair<std::string, twa::share::Code> invited(const twa::share::Proposal& wanted) const;

    [[nodiscard]] std::optional<twa::share::Invitation> invitation(const std::string& id) const;

    [[nodiscard]] std::string state(const std::string& what, const std::string& id) const;

    [[nodiscard]] const talcite::net::Address& address() const { return where_; }

    [[nodiscard]] std::optional<std::uint16_t> beacon() const { return beacon_; }

    [[nodiscard]] talcite::Promise<twa::share::Visit> visit(twa::share::Code code, std::string person = "komputer-ani") const;

    [[nodiscard]] const twa::share::Link& link() const { return standing_.link(); }

    [[nodiscard]] const std::filesystem::path& runtime() const { return standing_.runtime(); }

private:
    Standing standing_;
    talcite::net::Address where_;
    std::optional<std::uint16_t> beacon_;
};

// Demon, który pobiera — biorący. Majak pyta pod podany port, na pętli zwrotnej.
class Taker {
public:
    Taker(const std::filesystem::path& root, std::optional<std::uint16_t> beacon, std::chrono::milliseconds retry = std::chrono::milliseconds{300});

    [[nodiscard]] twa::share::Answer asked(std::string what, talcite::json::Object with = {}) const;

    // Nowe zlecenie: znak albo powód odmowy demona.
    [[nodiscard]] std::string fetched(const twa::share::Code& code, const std::string& reaches,
                                      const std::filesystem::path& library) const;

    // Zlecenie tak, jak je widzi rozmowa (z etapem i postępem), albo nic.
    [[nodiscard]] std::optional<talcite::json::Value> fetch(const std::string& id) const;

    [[nodiscard]] std::string stage(const std::string& id) const;

    // Czekanie, aż zlecenie dojdzie do etapu — najwyżej `patience` razy `times`.
    [[nodiscard]] bool reached(const std::string& id, const std::string& stage, int times = 3) const;

    [[nodiscard]] const twa::share::Link& link() const { return standing_.link(); }

    [[nodiscard]] const std::filesystem::path& runtime() const { return standing_.runtime(); }

private:
    Standing standing_;
};

// Odmowa z tym powodem — i niczym innym.
template <typename T>
std::string refusal(talcite::Promise<T> one) {
    try {
        static_cast<void>(one.timeout(patience).await());
    } catch (const twa::share::Refused& why) {
        return why.reason();
    } catch (const std::exception& why) {
        return std::string{"inny kłopot: "} + why.what();
    }

    return "bez odmowy";
}

struct Film {
    std::filesystem::path root;
    std::filesystem::path folder;
    std::string video;
    std::string subtitles;
};

// Katalog filmu z tym, co ma iść, i tym, co iść nie może.
[[nodiscard]] Film filmed(const std::string& name);

[[nodiscard]] twa::share::Proposal proposed_for(const Film& film, twa::share::Limits limits = {});

}
