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

// **Okno „Dodaj z kodem"** (S2c): kod od znajomego, jego adresy (puste — szukaj w tej sieci)
// i nazwa, pod którą będzie u nas. Kod i adresy sprawdza okno tak samo, jak sprawdzi je demon, więc
// literówka zostaje w oknie ze zdaniem, co poprawić.
namespace twa::ui {

struct BefriendDialog::Held {
    std::shared_ptr<talcite::ui::Field> code;
    std::shared_ptr<talcite::ui::Field> reaches;
    std::shared_ptr<talcite::ui::Field> name;
    std::shared_ptr<talcite::ui::Span> status;

    std::optional<Asked> made;

    [[nodiscard]] std::pair<std::optional<Asked>, std::string> read() const {
        const Lang& said = Lang::instance();

        const std::optional<share::Code> heard = share::heard(code->text());

        if (!heard) return {std::nullopt, said.get("accept", "bad_code")};

        if (!share::reaches_of(reaches->text())) return {std::nullopt, said.get("accept", "bad_address")};

        if (name->text().empty()) return {std::nullopt, said.get("befriend", "no_name")};

        return {Asked{*heard, reaches->text(), name->text()}, {}};
    }
};

BefriendDialog::BefriendDialog() : talcite::ui::Form(Lang::instance().get("befriend", "title")), kept_(std::make_unique<Held>()) {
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

    helpful(*this, "sharing");

    const Okayed buttons = okayed(*this, said);

    escapable(*this);

    (void)buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        auto [asked, why] = kept_->read();

        if (!asked) {
            kept_->status->text(why);

            return true;
        }

        kept_->made = std::move(asked);
        close();

        return true;
    });
}

BefriendDialog::~BefriendDialog() = default;

std::optional<Asked> BefriendDialog::asked() const { return kept_->made; }

}
