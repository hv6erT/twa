#include "twa/openwithdialog.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/list.hpp"
#include "talcite/listitem.hpp"
#include "talcite/row.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "twa/programs.hpp"
#include "dialogs.hpp"
#include "hotkey.hpp"

// "Open with...": the programs the system gives the file, its default one first, and at the end
// Other program..., which leads to the field under the list, where a program is named by a name
// from PATH or a full path. Enter or a double click on a program opens the file with it; Open
// takes the field when something is written there, otherwise the program under the cursor. On
// Windows the window offers the system's own choice too (System choice...). The note at the top
// says why the window came by itself: the system has no default program for the file, or the one
// chosen for its kind is gone. For a file with an extension the window asks whether to always open
// that kind with the program chosen (`Answer::always`, kept by the screen in `programs`); the
// system's own choice is no program twa can keep, so it does not count there. The window only
// hands over the answer (`answer`); opening belongs to the screen.
namespace twa::ui {

struct OpenWithDialog::Held {
    std::vector<talcite::Application> applications;
    std::shared_ptr<talcite::ui::List> list;
    std::shared_ptr<talcite::ui::Field> field;
    std::shared_ptr<talcite::ui::Tick> always;
    std::optional<Answer> answer;

    // Whether the person asked to always open files of this kind so.
    [[nodiscard]] bool kept() const { return always && always->ticked(); }
};

namespace {

// The text without spaces at its ends.
std::string trimmed(std::string_view text) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);

    return std::string{text};
}

}

// Builds the window for the file with the programs, the note (empty for none), when `system` the
// button of the system's own choice, and for a file with an extension the tick of always opening
// that kind so, ticked at first when `always`.
OpenWithDialog::OpenWithDialog(const std::filesystem::path& file, std::vector<talcite::Application> applications, std::string note, bool system,
                               bool always)
    : Hooked<talcite::ui::Form>(Lang::instance().get("openwith", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.applications = std::move(applications);

    if (!note.empty()) {
        const auto noted = std::make_shared<talcite::ui::Span>(std::move(note));

        noted->role("twa.hint");
        noted->wrapped(true);

        body()->children().add(noted);
    }

    body()->children().add(std::make_shared<talcite::ui::Span>(filled(said.get("openwith", "file"), {talcite::fs::to_string(file.filename())})));

    const std::size_t rows = std::min(kept.applications.size() + 1, std::size_t{10});

    kept.list = std::make_shared<talcite::ui::List>(talcite::ui::plenty, static_cast<int>(rows));
    kept.field = std::make_shared<talcite::ui::Field>(40);

    for (std::size_t at = 0; at < kept.applications.size(); ++at) {
        const talcite::Application& one = kept.applications[at];
        const auto item =
            std::make_shared<talcite::ui::ListItem>(one.preferred ? filled(said.get("openwith", "usual"), {one.name}) : one.name);

        keep(item->on<talcite::ui::PickEvent>([this, at](talcite::ui::PickEvent&) {
            const auto held = shared_from_this();

            kept_->answer = Answer{kept_->applications[at], {}, false, kept_->kept()};
            close();

            return true;
        }));

        kept.list->children().add(item);
    }

    const auto other = std::make_shared<talcite::ui::ListItem>(said.get("openwith", "other"));

    keep(other->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        kept_->field->focus();

        return true;
    }));

    kept.list->children().add(other);

    body()->children().add(kept.list);

    const auto row = std::make_shared<talcite::ui::Row>(1);

    row->children().add(std::make_shared<talcite::ui::Span>(said.get("openwith", "program")));
    row->children().add(kept.field);

    body()->children().add(row);

    const auto hint = std::make_shared<talcite::ui::Span>(said.get("openwith", "hint"));

    hint->role("twa.hint");
    hint->wrapped(true);

    body()->children().add(hint);

    if (const std::string extension = extension_of(file); !extension.empty()) {
        kept.always = std::make_shared<talcite::ui::Tick>(filled(said.get("openwith", "always", "text"), {extension}), always);

        hotkeyed(kept.always->keys(), said.get("openwith", "always", "key"));

        body()->children().add(kept.always);
    }

    const auto open = buttoned_as(*this, "openwith", "open");

    open->primary(true);

    if (system) {
        const auto chosen = buttoned_as(*this, "openwith", "system");

        keep(chosen->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            const auto held = shared_from_this();

            kept_->answer = Answer{std::nullopt, {}, true, false};
            close();

            return true;
        }));
    }

    const auto cancel = buttoned_as(*this, "dialog", "cancel");

    // Open: the field when it names a program, otherwise the program under the cursor; on Other
    // program... with an empty field, the field takes the focus and waits for the name.
    keep(open->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();
        Held& kept = *kept_;

        if (std::string named = trimmed(kept.field->text()); !named.empty()) {
            kept.answer = Answer{std::nullopt, std::move(named), false, kept.kept()};
            close();

            return true;
        }

        const std::optional<std::size_t> at = kept.list->which();

        if (at.has_value() && *at < kept.applications.size()) {
            kept.answer = Answer{kept.applications[*at], {}, false, kept.kept()};
            close();

            return true;
        }

        kept.field->focus();

        return true;
    }));

    // Enter in the field means Open.
    keep(on<talcite::ui::SubmitEvent>([&opening = *open](talcite::ui::SubmitEvent&) {
        opening.pick();

        return true;
    }));

    closes(*cancel);

    keep(escapable(*this));
}

OpenWithDialog::~OpenWithDialog() = default;

// What the user chose, or nothing when the window was closed without a choice.
std::optional<OpenWithDialog::Answer> OpenWithDialog::answer() const { return kept_->answer; }

// Puts the cursor on the first program, once the window stands on the stack; without programs, on
// the field.
void OpenWithDialog::begin() {
    if (kept_->applications.empty()) {
        kept_->field->focus();

        return;
    }

    kept_->list->which(0);
    kept_->list->focus();
}

}
