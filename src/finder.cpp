#include "finder.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>

#include "talcite/comb.hpp"
#include "talcite/event.hpp"
#include "twa/lang.hpp"
#include "filewindow.hpp"
#include "messages.hpp"
#include "prompts.hpp"

// Search, replace, repeat and go-to-line on an editor page. There is one pattern per screen, not
// per window, the same as in mcedit. The editor a search dialog works on is held weakly: a file
// window closed in the meantime has nothing left to search.
namespace twa::ui {

// A finder that opens its dialogs on the given modal layer.
Finder::Finder(std::shared_ptr<talcite::ui::Modals> modals) : modals_(std::move(modals)) {}

// Searches the editor for what the user entered, starting at the cursor: forward from the end of
// the selection, so that a second search does not stop on the same hit, and backward from its
// start. There is no wrapping: reaching the end of the document says "Search string not found",
// as in mcedit. A bad pattern (an expression the comb rejected) reports its own message.
bool Finder::found(Draft& draft, const Sought& how) {
    const Lang& said = Lang::instance();
    talcite::ui::Editor& page = *draft.editor();

    const talcite::Comb comb{how.what, how.how};

    if (!comb.ready()) {
        failed(*modals_, comb.wrong());

        return false;
    }

    const std::size_t from = how.backwards ? std::min(page.cursor(), page.selection().anchor())
                                           : std::max(page.cursor(), page.selection().anchor());

    if (page.find(comb, from, how.backwards).has_value()) return true;

    noted(*modals_, said.get("search", "title"), said.get("search", "missing"), nullptr);

    return false;
}

// F7 and F4: the search or replace dialog filled with the last request (`sought_`); after OK, the
// search or replacement runs on the page the dialog was opened on. Without "Replace all" a
// replacement replaces the highlighted text if it is a match and shows the next one; with "Replace
// all" a message tells the number of replacements.
void Finder::search(const std::shared_ptr<Draft>& draft, SearchDialog::Mode mode) {
    if (!held(*draft)) return;

    const auto made = std::make_shared<SearchDialog>(mode, sought_);
    const std::weak_ptr<SearchDialog> weak = made;
    const std::weak_ptr<Draft> aimed = draft;

    made->keep(made->on<talcite::ui::CloseEvent>([this, weak, aimed](talcite::ui::CloseEvent&) {
        const auto kept = weak.lock();
        const auto target = aimed.lock();

        if (!kept || !target || !kept->changed()) return false;

        sought_ = kept->value();

        if (sought_.what.empty()) return false;

        if (kept->mode() == SearchDialog::Mode::find) {
            (void)found(*target, sought_);

            return false;
        }

        const Lang& said = Lang::instance();
        talcite::ui::Editor& page = *target->editor();
        const talcite::Comb comb{sought_.what, sought_.how};

        if (!comb.ready()) {
            (void)failed(*modals_, comb.wrong());

            return false;
        }

        if (sought_.all) {
            const std::size_t much = page.replace_all(comb, sought_.with);

            (void)noted(*modals_, said.get("search", "replace"),
                        filled(said.counted(much, "search", "replaced"), {std::to_string(much)}), nullptr);

            return false;
        }

        if (page.selection().empty() && !found(*target, Sought{sought_.what, {}, sought_.how, false, false}))
            return false;

        (void)page.replace(comb, sought_.with);

        return false;
    }));

    modals_->open(made);
}

// Shift+F7: the last search once more, without a dialog. With no last search it opens the dialog,
// like F7.
void Finder::repeat(const std::shared_ptr<Draft>& draft) {
    if (!held(*draft)) return;

    if (sought_.what.empty()) {
        search(draft, SearchDialog::Mode::find);

        return;
    }

    (void)found(*draft, sought_);
}

// Alt+L: a dialog with one field for a line number counted from one, as in the status line; the
// field starts with the current line. A non-number and zero do nothing; an empty text never
// arrives anyway (`Prompt`).
void Finder::jump(const std::shared_ptr<Draft>& draft) {
    if (!held(*draft)) return;

    const Lang& said = Lang::instance();
    const std::weak_ptr<Draft> aimed = draft;

    const auto asked = std::make_shared<Prompt>(said.get("jump", "title"), said.get("jump", "prompt"),
                                                std::to_string(draft->editor()->line() + 1));
    const std::weak_ptr<Prompt> weak = asked;

    asked->keep(asked->on<talcite::ui::CloseEvent>([aimed, weak](talcite::ui::CloseEvent&) {
        const std::shared_ptr<Prompt> one = weak.lock();
        const std::shared_ptr<Draft> target = aimed.lock();

        if (!one || !target || !one->changed()) return false;

        std::size_t which = 0;

        for (const char sign : one->value()) {
            if (sign < '0' || sign > '9' || which > 100'000'000) return false;

            which = which * 10 + static_cast<std::size_t>(sign - '0');
        }

        if (which != 0) target->editor()->line(which - 1);

        return false;
    }));

    modals_->open(asked);
}

}
