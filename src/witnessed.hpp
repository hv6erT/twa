#pragma once

#include <atomic>
#include <memory>
#include <optional>

#include "talcite/bytes.hpp"
#include "talcite/handshake.hpp"

namespace twa::share {

class Witnessed final : public talcite::net::Handshake {
public:
    explicit Witnessed(std::shared_ptr<talcite::net::Handshake> inner);

    [[nodiscard]] std::optional<talcite::Bytes> said() override;

    void heard(const talcite::Bytes& one) override;

    [[nodiscard]] bool ready() const override;

    [[nodiscard]] const talcite::net::Keying& keys() const override;

    [[nodiscard]] bool refused() const;

    [[nodiscard]] bool answered() const;

private:
    std::shared_ptr<talcite::net::Handshake> inner_;
    std::atomic<bool> heard_{false};
    std::atomic<bool> refused_{false};
    std::atomic<bool> answered_{false};
};

}
