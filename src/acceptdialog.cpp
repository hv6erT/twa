#include "twa/acceptdialog.hpp"

#include <string>
#include <utility>

#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/grid.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/fetch.hpp"
#include "twa/lang.hpp"
#include "twa/layout.hpp"
#include "dialogs.hpp"
#include "keying.hpp"

// The Accept invitation window: the key (covered until Show the key), the addresses (empty means
// look in this network), the library the files go into, and a request to become friends when the
// invitation allows it. The whole message from the giver's key window may be pasted into the key
// field, and the key and the address are picked out of it (`recognized`). The window checks the key
// and the addresses the same way the daemon will (`heard`, `reaches_of`), so a typo keeps the
// window open with a sentence on what to correct. Without a film library there is nowhere to accept
// into, and the window says how to create one.
namespace twa::ui {

struct AcceptDialog::Held {
    std::vector<std::filesystem::path> libraries;

    Keying keyed;
    std::shared_ptr<talcite::ui::Select> library;
    std::shared_ptr<talcite::ui::Tick> befriend;
    std::shared_ptr<talcite::ui::Span> status;

    std::optional<Accepted> made;

    // The accepted invitation as typed, or nothing together with the sentence that explains what is
    // wrong.
    [[nodiscard]] std::pair<std::optional<Accepted>, std::string> read() const {
        const Lang& said = Lang::instance();

        if (libraries.empty()) return {std::nullopt, said.get("accept", "no_library")};

        const std::optional<share::Key> heard = share::heard(keyed.key->text());

        if (!heard) return {std::nullopt, said.get("accept", "bad_key")};

        if (!share::reaches_of(keyed.reaches->text())) return {std::nullopt, said.get("accept", "bad_address")};

        return {Accepted{*heard, keyed.reaches->text(), libraries[library->which().value_or(0)], befriend->ticked()}, {}};
    }

    // After a key or a paste: what the key field holds; without a library, that there is none.
    void stirred() {
        const std::string told = recognized(keyed);

        status->text(libraries.empty() ? Lang::instance().get("accept", "no_library") : told);
    }
};

// Builds the window over the known film libraries. Accept closes it only when `read` accepts the
// input; otherwise the reason is shown in the last row.
AcceptDialog::AcceptDialog(std::vector<std::filesystem::path> libraries)
    : Hooked<talcite::ui::Form>(Lang::instance().get("accept", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.libraries = std::move(libraries);

    std::vector<std::string> named;

    for (const std::filesystem::path& one : kept.libraries) named.push_back(talcite::fs::to_string(one));

    if (named.empty()) named.push_back(said.get("accept", "none"));

    kept.keyed = keying(said);
    kept.library = std::make_shared<talcite::ui::Select>(std::move(named), 0);
    kept.befriend = ticked(said, "accept", "befriend", false);
    kept.status = std::make_shared<HintStatus>(kept.libraries.empty() ? said.get("accept", "no_library") : std::string{});

    keep(std::move(kept.keyed.heard));

    const auto rows = std::make_shared<talcite::ui::Grid>(1);

    rowed(*rows, kept.keyed, said, "accept");

    rows->children().add({ranked({std::make_shared<talcite::ui::Span>(said.get("accept", "library")), kept.library}),
                          ranked({std::make_shared<talcite::ui::Blank>(), kept.befriend})});

    body()->children().add(padded(rows, 1));

    keep(helpful(*this, "sharing"));

    Acted buttons = acted(*this, keyed(said, "accept", "accept"), keyed(said, "dialog", "cancel"), kept.status);

    keep(std::move(buttons.heard));

    keep(buttons.act->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        auto [accepted, why] = kept_->read();

        if (!accepted) {
            kept_->status->text(why);

            return true;
        }

        kept_->made = std::move(accepted);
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

AcceptDialog::~AcceptDialog() = default;

// What the user accepted, or nothing when the window was cancelled.
std::optional<Accepted> AcceptDialog::accepted() const { return kept_->made; }

}
