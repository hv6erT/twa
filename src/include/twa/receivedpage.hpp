#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>

#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "twa/hooked.hpp"
#include "twa/sharing.hpp"

namespace twa::ui {

class ReceivedPage : public Hooked<talcite::ui::Column> {
public:
    struct Answer {
        enum class Act : std::uint8_t { accept, pause, resume, cancel, forget, place };

        Act act = Act::accept;
        std::string id;
    };

    explicit ReceivedPage(const Seen& seen);

    ~ReceivedPage() override;

    void refreshed(const Seen& seen);

    void seek(const std::string& id);

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

class FetchEvent : public talcite::ui::Event {
public:
    explicit FetchEvent(ReceivedPage::Answer answer) : answer_(std::move(answer)) {}

    [[nodiscard]] const ReceivedPage::Answer& answer() const { return answer_; }

private:
    ReceivedPage::Answer answer_;
};

}
