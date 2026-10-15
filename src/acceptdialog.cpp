#include "twa/acceptdialog.hpp"

#include <string>
#include <utility>

#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/fetch.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"

// The Accept invitation window: the code to type in, the addresses (empty means look in this
// network), the library the files go into, and a request to become friends when the invitation
// allows it. The window checks the code and the addresses the same way the daemon will (`heard`,
// `reaches_of`), so a typo keeps the window open with a sentence on what to correct. Without a film
// library there is nowhere to accept into, and the window says how to create one.
namespace twa::ui {

struct AcceptDialog::Held {
    std::vector<std::filesystem::path> libraries;

    std::shared_ptr<talcite::ui::Field> code;
    std::shared_ptr<talcite::ui::Field> reaches;
    std::shared_ptr<talcite::ui::Select> library;
    std::shared_ptr<talcite::ui::Tick> befriend;
    std::shared_ptr<talcite::ui::Span> status;

    std::optional<Accepted> made;

    // The accepted invitation as typed, or nothing together with the sentence that explains what is
    // wrong.
    [[nodiscard]] std::pair<std::optional<Accepted>, std::string> read() const {
        const Lang& said = Lang::instance();

        if (libraries.empty()) return {std::nullopt, said.get("accept", "no_library")};

        const std::optional<share::Code> heard = share::heard(code->text());

        if (!heard) return {std::nullopt, said.get("accept", "bad_code")};

        if (!share::reaches_of(reaches->text())) return {std::nullopt, said.get("accept", "bad_address")};

        return {Accepted{*heard, reaches->text(), libraries[library->which().value_or(0)], befriend->ticked()}, {}};
    }
};

// Builds the window over the known film libraries. OK closes it only when `read` accepts the
// input; otherwise the reason is shown in the status line.
AcceptDialog::AcceptDialog(std::vector<std::filesystem::path> libraries)
    : Hooked<talcite::ui::Form>(Lang::instance().get("accept", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.libraries = std::move(libraries);

    std::vector<std::string> named;

    for (const std::filesystem::path& one : kept.libraries) named.push_back(talcite::fs::to_string(one));

    if (named.empty()) named.push_back(said.get("accept", "none"));

    kept.code = std::make_shared<talcite::ui::Field>(30);
    kept.reaches = std::make_shared<talcite::ui::Field>(50);
    kept.library = std::make_shared<talcite::ui::Select>(std::move(named), 0);

    kept.status = std::make_shared<talcite::ui::Span>(kept.libraries.empty() ? said.get("accept", "no_library") : std::string{" "});
    kept.status->role("twa.hint");

    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("accept", "code")));
    body()->children().add(kept.code);
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("accept", "address")));
    body()->children().add(kept.reaches);
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("accept", "library")));
    body()->children().add(kept.library);

    kept.befriend = ticked(said, "accept", "befriend", false);

    body()->children().add(kept.befriend);
    body()->children().add(kept.status);

    keep(helpful(*this, "sharing"));

    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    keep(escapable(*this));

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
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
}

AcceptDialog::~AcceptDialog() = default;

// What the user accepted, or nothing when the window was cancelled.
std::optional<Accepted> AcceptDialog::accepted() const { return kept_->made; }

}
