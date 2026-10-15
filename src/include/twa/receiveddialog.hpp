#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/form.hpp"
#include "twa/fetch.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

struct Received {
    share::Fetch fetch;
    bool running = false;
};

class ReceivedDialog : public Hooked<talcite::ui::Form> {
public:
    struct Answer {
        enum class Act : std::uint8_t { accept, pause, resume, cancel, forget, place };

        Act act = Act::accept;
        std::string id;
    };

    explicit ReceivedDialog(std::vector<Received> received, std::optional<std::string> cursor = {});

    ~ReceivedDialog() override;

    void refreshed(std::vector<Received> received);

    [[nodiscard]] std::optional<Answer> answer() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

[[nodiscard]] std::string reason_of(const std::string& code);

}
