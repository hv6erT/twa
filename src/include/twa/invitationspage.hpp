#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "twa/hooked.hpp"
#include "twa/sharing.hpp"

namespace twa::ui {

class InvitationsPage : public Hooked<talcite::ui::Column> {
public:
    struct Answer {
        enum class Act : std::uint8_t { share, pause, resume, extend, revoke, key, forget };

        Act act = Act::key;
        std::string id;
        std::string name;
        std::optional<std::chrono::sys_seconds> until;
    };

    explicit InvitationsPage(const Seen& seen);

    ~InvitationsPage() override;

    void refreshed(const Seen& seen);

    void seek(const std::string& id);

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

class InvitationEvent : public talcite::ui::Event {
public:
    explicit InvitationEvent(InvitationsPage::Answer answer) : answer_(std::move(answer)) {}

    [[nodiscard]] const InvitationsPage::Answer& answer() const { return answer_; }

private:
    InvitationsPage::Answer answer_;
};

}
