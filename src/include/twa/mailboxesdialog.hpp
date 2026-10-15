#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/form.hpp"
#include "twa/hooked.hpp"
#include "twa/mailbox.hpp"

namespace twa::ui {

class MailboxesDialog : public Hooked<talcite::ui::Form> {
public:
    struct Answer {
        enum class Act : std::uint8_t { fresh, edit, sync };

        Act act = Act::fresh;
        std::size_t at = 0;
    };

    MailboxesDialog(std::vector<mail::Mailbox> boxes, std::map<std::string, std::size_t> waiting,
                    std::optional<std::size_t> cursor = {});

    ~MailboxesDialog() override;

    [[nodiscard]] std::optional<Answer> answer() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
