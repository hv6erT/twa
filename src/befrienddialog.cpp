#include "twa/befrienddialog.hpp"

#include <string>
#include <utility>

#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/span.hpp"
#include "twa/fetch.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"

// The Add with a code window: the code from a friend, the friend's addresses (empty means look in
// this network) and the name the friend will have here. The window checks the code and the
// addresses the same way the daemon will, so a typo keeps the window open with a sentence on what to
// correct.
namespace twa::ui {

struct BefriendDialog::Held {
    std::shared_ptr<talcite::ui::Field> code;
    std::shared_ptr<talcite::ui::Field> reaches;
    std::shared_ptr<talcite::ui::Field> name;
    std::shared_ptr<talcite::ui::Span> status;

    std::optional<Asked> made;

    // The request as typed, or nothing together with the sentence that explains what is wrong.
    [[nodiscard]] std::pair<std::optional<Asked>, std::string> read() const {
        const Lang& said = Lang::instance();

        const std::optional<share::Code> heard = share::heard(code->text());

        if (!heard) return {std::nullopt, said.get("accept", "bad_code")};

        if (!share::reaches_of(reaches->text())) return {std::nullopt, said.get("accept", "bad_address")};

        if (name->text().empty()) return {std::nullopt, said.get("befriend", "no_name")};

        return {Asked{*heard, reaches->text(), name->text()}, {}};
    }
};

// Builds the window. OK closes it only when `read` accepts the input; otherwise the reason is
// shown in the status line.
BefriendDialog::BefriendDialog() : Hooked<talcite::ui::Form>(Lang::instance().get("befriend", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.code = std::make_shared<talcite::ui::Field>(30);
    kept.reaches = std::make_shared<talcite::ui::Field>(50);
    kept.name = std::make_shared<talcite::ui::Field>(40);
    kept.status = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.status->role("twa.hint");

    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("accept", "code")));
    body()->children().add(kept.code);
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("accept", "address")));
    body()->children().add(kept.reaches);
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("befriend", "name")));
    body()->children().add(kept.name);
    body()->children().add(kept.status);

    keep(helpful(*this, "sharing"));

    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    keep(escapable(*this));

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        auto [asked, why] = kept_->read();

        if (!asked) {
            kept_->status->text(why);

            return true;
        }

        kept_->made = std::move(asked);
        close();

        return true;
    }));
}

BefriendDialog::~BefriendDialog() = default;

// The friendship request the user entered, or nothing when the window was cancelled.
std::optional<Asked> BefriendDialog::asked() const { return kept_->made; }

}
