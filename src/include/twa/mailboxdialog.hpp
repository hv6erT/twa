#pragma once

#include <memory>

#include "talcite/form.hpp"
#include "twa/hooked.hpp"
#include "twa/mailbox.hpp"

namespace twa::ui {

class MailboxDialog : public Hooked<talcite::ui::Form> {
public:
    MailboxDialog(mail::Mailbox box, bool known);

    ~MailboxDialog() override;

    [[nodiscard]] mail::Mailbox value() const;

    [[nodiscard]] bool closed() const;

    [[nodiscard]] bool changed() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
