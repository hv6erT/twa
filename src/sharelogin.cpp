#include "twa/sharelogin.hpp"

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/share.hpp"
#include "talcite/span.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"

namespace twa::ui {

// The login to a network share: user, masked password and, where the system can keep credentials,
// Remember in the system, off by default. The window does not connect; it hands the login over once
// (`taken`), and the password leaves the field as soon as OK is pressed, so it does not stay in the
// window.
ShareLogin::ShareLogin(const std::string& address, const std::string& user, bool rememberable,
                       const std::string& trouble)
    : Hooked<talcite::ui::Form>(Lang::instance().get("share", "login", "title")),
      user_(std::make_shared<talcite::ui::Field>(40, user)),
      password_(std::make_shared<talcite::ui::Field>(40)) {
    const Lang& said = Lang::instance();
    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    password_->concealed(true);

    body()->children().add(std::make_shared<talcite::ui::Span>(filled(said.get("share", "login", "asks"), {address})));

    // The refusal of the previous attempt stands above the fields in the error colors: after a
    // wrong password the same window comes back.
    if (!trouble.empty()) {
        const auto told = std::make_shared<talcite::ui::Span>(trouble);

        told->role("twa.error");

        body()->children().add(told);
    }

    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("share", "login", "user")));
    body()->children().add(user_);
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("share", "login", "password")));
    body()->children().add(password_);

    if (rememberable) {
        remember_ = ticked(said, "share", "remember", false);

        body()->children().add(remember_);
    }

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto kept = shared_from_this();

        login_ = Login{user_->text(), password_->text(), remember_ != nullptr && remember_->ticked()};

        password_->text(std::string{});

        close();

        return true;
    }));
}

// Wipes a password that was never taken, so it does not linger in freed memory.
ShareLogin::~ShareLogin() {
    if (login_) talcite::fs::wiped(login_->password);
}

// Hands over the login once; later calls, and calls after a cancel, return nothing.
std::optional<Login> ShareLogin::taken() {
    std::optional<Login> made = std::move(login_);

    login_.reset();

    return made;
}

}
