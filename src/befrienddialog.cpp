#include "twa/befrienddialog.hpp"

#include <string>
#include <utility>

#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/grid.hpp"
#include "talcite/span.hpp"
#include "twa/fetch.hpp"
#include "twa/lang.hpp"
#include "twa/layout.hpp"
#include "dialogs.hpp"
#include "keying.hpp"

// The Add a friend window: the key from a friend (covered until Show the key), the friend's
// addresses (empty means look in this network) and the name the friend will have here. As in Accept
// invitation, the whole message may be pasted into the key field (`recognized`), and a recognized
// key suggests a name from its label when none is typed yet. The window checks the key and the
// addresses the same way the daemon will, so a typo keeps the window open with a sentence on what to
// correct.
namespace twa::ui {

namespace {

// The field for the name.
constexpr int name_wide = 40;

}

struct BefriendDialog::Held {
    Keying keyed;
    std::shared_ptr<talcite::ui::Field> name;
    std::shared_ptr<talcite::ui::Span> status;

    std::optional<Asked> made;

    // The request as typed, or nothing together with the sentence that explains what is wrong.
    [[nodiscard]] std::pair<std::optional<Asked>, std::string> read() const {
        const Lang& said = Lang::instance();

        const std::optional<share::Key> heard = share::heard(keyed.key->text());

        if (!heard) return {std::nullopt, said.get("accept", "bad_key")};

        if (!share::reaches_of(keyed.reaches->text())) return {std::nullopt, said.get("accept", "bad_address")};

        if (name->text().empty()) return {std::nullopt, said.get("befriend", "no_name")};

        return {Asked{*heard, keyed.reaches->text(), name->text()}, {}};
    }

    // After a key or a paste: what the key field holds, and a name from the key's label when the
    // name field is still empty.
    void stirred() {
        status->text(recognized(keyed));

        if (!name->text().empty()) return;

        if (const std::optional<share::Key> heard = share::heard(keyed.key->text()))
            name->text(filled(Lang::instance().get("befriend", "suggested"), {heard->label}));
    }
};

// Builds the window. Add closes it only when `read` accepts the input; otherwise the reason is
// shown in the last row.
BefriendDialog::BefriendDialog() : Hooked<talcite::ui::Form>(Lang::instance().get("befriend", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.keyed = keying(said);
    kept.name = std::make_shared<talcite::ui::Field>(name_wide);
    kept.status = std::make_shared<HintStatus>();

    keep(std::move(kept.keyed.heard));

    const auto rows = std::make_shared<talcite::ui::Grid>(1);

    rowed(*rows, kept.keyed, said, "befriend");

    rows->children().add({ranked({std::make_shared<talcite::ui::Span>(said.get("befriend", "name")), kept.name}),
                          ranked({std::make_shared<talcite::ui::Blank>(), std::make_shared<Hint>(said.get("befriend", "name_hint"))})});

    body()->children().add(padded(rows, 1));

    keep(helpful(*this, "sharing"));

    Acted buttons = acted(*this, keyed(said, "befriend", "add"), keyed(said, "dialog", "cancel"), kept.status);

    keep(std::move(buttons.heard));

    keep(buttons.act->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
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

    // A key or a paste may bring a key, or a whole message with one.
    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent&) {
        kept_->stirred();

        return false;
    }));

    keep(on<talcite::ui::PasteEvent>([this](talcite::ui::PasteEvent&) {
        kept_->stirred();

        return false;
    }));
}

BefriendDialog::~BefriendDialog() = default;

// The friendship request the user entered, or nothing when the window was cancelled.
std::optional<Asked> BefriendDialog::asked() const { return kept_->made; }

}
