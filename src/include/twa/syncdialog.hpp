#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/form.hpp"
#include "twa/hooked.hpp"
#include "twa/mailbox.hpp"

namespace twa::ui {

[[nodiscard]] std::string addressed(const mail::Mailbox& box);

class SyncDialog : public Hooked<talcite::ui::Form> {
public:
    explicit SyncDialog(mail::Survey survey);

    ~SyncDialog() override;

    [[nodiscard]] const mail::Survey& survey() const;

    [[nodiscard]] std::optional<std::vector<mail::Choice>> chosen() const;

    [[nodiscard]] bool deferred() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
