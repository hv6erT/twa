#include "twa/removaldialog.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "talcite/box.hpp"
#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/fs.hpp"
#include "talcite/grid.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "twa/layout.hpp"
#include "twa/sizes.hpp"
#include "dialogs.hpp"
#include "shelfwords.hpp"

// The Remove library window, from the Library submenu or from Remove... in the library's settings.
// Two ways out and both said in full, because the person should know what stays: Forget puts the
// forgotten marker in the description, so twa stops treating the folder as a library while `.twa`
// keeps its history, match memory and trash, and New library... in the same folder brings them
// back; Delete takes the library's part of `.twa` for good (`shelf::erased`), with the counts of
// what goes. The media files, NFO files and pictures stay either way.
//
// Cancel is the button Enter presses, not either of the two. When the trash holds files, Delete
// stays disabled until the person ticks that those files cannot be brought back; an empty trash has
// nothing to confirm. The window does not write: it gives its answer (`answer`), and the screen
// forgets or erases.
namespace twa::ui {

namespace {

// The inside width of the window, which the wrapped sentences fill.
constexpr int inside = 62;

// A wrapped sentence, plain or in the hint color.
template <typename Kind = talcite::ui::Span>
std::shared_ptr<Kind> sentence(std::string text) {
    const auto made = std::make_shared<Kind>(std::move(text));

    made->wrapped(true);

    return made;
}

}

struct RemovalDialog::Held {
    std::optional<Removal> answer;
};

// Builds the window for `library`, with what its `.twa` keeps (`hoard`).
RemovalDialog::RemovalDialog(shelf::Library library, shelf::Hoard hoard)
    : Hooked<talcite::ui::Form>(Lang::instance().get("removal", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();

    const auto whole = std::make_shared<talcite::ui::Column>();

    whole->children().add(std::make_shared<talcite::ui::Span>(talcite::fs::to_string(library.root)));
    whole->children().add(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}));
    whole->children().add(sentence(said.get("removal", "forgetting")));
    whole->children().add(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}));
    whole->children().add(sentence(filled(said.get("removal", "deleting"), {entries_phrase(said, hoard.entries), std::to_string(hoard.kept),
                                                                           files_phrase(said, hoard.trashed), sized(hoard.trash_bytes)})));
    whole->children().add(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}));

    std::shared_ptr<talcite::ui::Tick> sure;

    if (hoard.trashed > 0) {
        sure = ticked(said, "removal", "sure", false);

        whole->children().add(sure);
        whole->children().add(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}));
    }

    whole->children().add(sentence<Hint>(said.get("removal", "stays")));

    // The width is fixed, so the sentences wrap within it rather than across the screen.
    const auto box = std::make_shared<talcite::ui::Box>([whole](talcite::ui::Size room) {
        const int wide = std::min(inside, room.wide);

        return talcite::ui::Size{wide, std::min(room.high, whole->wants({wide, room.high}).high)};
    });

    box->children().add(whole);
    body()->children().add(box);

    const auto forget = buttoned_as(*this, "removal", "forget");
    const auto erase = buttoned_as(*this, "removal", "delete");
    const auto cancel = buttoned_as(*this, "dialog", "cancel");

    cancel->primary(true);
    erase->enabled(!sure);

    keep(escapable(*this));
    keep(helpful(*this, "libraries"));

    if (sure)
        keep(sure->on<talcite::ui::PickEvent>([erase = std::weak_ptr<talcite::ui::Button>{erase}, sure = std::weak_ptr<talcite::ui::Tick>{sure}](talcite::ui::PickEvent&) {
            if (const auto button = erase.lock(); button)
                if (const auto ticked = sure.lock()) button->enabled(ticked->ticked());

            return false;
        }));

    keep(forget->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        kept_->answer = Removal::forget;
        close();

        return true;
    }));

    keep(erase->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        kept_->answer = Removal::erase;
        close();

        return true;
    }));

    keep(cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    }));
}

RemovalDialog::~RemovalDialog() = default;

// Forget or Delete, or nothing after Cancel and Esc.
std::optional<Removal> RemovalDialog::answer() const { return kept_->answer; }

}
