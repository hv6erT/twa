#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/form.hpp"
#include "twa/hooked.hpp"
#include "twa/invitation.hpp"

namespace twa::ui {

class InvitationsDialog : public Hooked<talcite::ui::Form> {
public:
    struct Answer {
        enum class Act : std::uint8_t { pause, resume, extend, revoke, code, forget };

        Act act = Act::code;
        std::string id;
    };

    InvitationsDialog(std::vector<share::Invitation> invitations, std::chrono::sys_seconds now,
                      std::optional<std::string> cursor = {});

    ~InvitationsDialog() override;

    void refreshed(std::vector<share::Invitation> invitations, std::chrono::sys_seconds now);

    [[nodiscard]] std::optional<Answer> answer() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
