#include "twa/keydialog.hpp"

#include <string>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/grid.hpp"
#include "talcite/row.hpp"
#include "talcite/span.hpp"
#include "twa/lang.hpp"
#include "twa/layout.hpp"
#include "cells.hpp"
#include "dialogs.hpp"
#include "text.hpp"

// The window with the key, right after an invitation is made and from Show key in the list: the
// key, what it shares and until when, and the addresses the other side can reach this computer at,
// with a warning when the world cannot get in. The key stays covered until Show (someone may be
// looking over the shoulder). Copy is the window's deed: a ready message with the key and, when the
// world can get in, the address goes to the clipboard, and the other side pastes the whole message
// into Accept invitation, which picks the key and the address out of it (`share::handed`).
namespace twa::ui {

namespace {

// What the invitation shares (`cells::items`); an invitation without a scope only makes friends.
std::string shared_of(const std::vector<std::filesystem::path>& scope) {
    return scope.empty() ? Lang::instance().get("sharing", "friendship_only") : cells::items(scope);
}

// How long the invitation works and for how many computers: "until November 1, 12:00 · 1 computer".
std::string valid_of(const share::Limits& limits) {
    const Lang& said = Lang::instance();

    const std::string until = limits.until ? filled(said.get("invite", "until"), {cells::moment(*limits.until)}) : said.get("invite", "endless");
    const std::string computers = limits.persons ? filled(said.counted(*limits.persons, "invite", "computers"), {std::to_string(*limits.persons)})
                                                 : said.get("invite", "any_computers");

    return until + " · " + computers;
}

}

struct KeyDialog::Held {
    Invited invited;
    Reach reach;
    talcite::Seam<talcite::Clipboard> clipboard;

    std::shared_ptr<Secret> key;
    std::shared_ptr<talcite::ui::Button> show;
    std::shared_ptr<talcite::ui::Span> status;

    // Whether the other side can come from the world: there is a public address, and the router
    // opened the port or the port asked for in the options is held, which a person may have
    // forwarded on the router by hand.
    [[nodiscard]] bool open() const {
        return reach.known && !reach.shared && !reach.far.empty() && (reach.door || reach.fixed);
    }
};

// Builds the window for the key of `invited`, with the addresses of `reach`; Copy puts the message
// on `clipboard`.
KeyDialog::KeyDialog(Invited invited, Reach reach, talcite::Seam<talcite::Clipboard> clipboard)
    : Hooked<talcite::ui::Form>(Lang::instance().get("sharing", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.invited = std::move(invited);
    kept.reach = std::move(reach);
    kept.clipboard = std::move(clipboard);

    kept.key = std::make_shared<Secret>(kept.invited.key);
    kept.show = keyed(said, "sharing", "show");
    kept.status = std::make_shared<HintStatus>();

    const auto label = [&said](const char* key) { return std::make_shared<talcite::ui::Span>(said.get("sharing", key)); };
    const auto told = [](std::string text) { return std::make_shared<talcite::ui::Span>(std::move(text)); };
    const auto gap = [] { return ranked({spanning(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}))}); };

    const auto keyed_row = std::make_shared<talcite::ui::Row>(2);

    keyed_row->children().add({kept.key, kept.show});

    const auto rows = std::make_shared<talcite::ui::Grid>(1);

    rows->children().add({ranked({label("key_label"), keyed_row}),
                          ranked({label("shares"), told(shared_of(kept.invited.scope))}),
                          ranked({label("valid"), told(valid_of(kept.invited.limits))}),
                          gap()});

    if (!kept.reach.known) {
        rows->children().add(ranked({spanning(told(said.get("sharing", "no_where")))}));
    } else {
        const std::string none = said.get("sharing", "none");

        rows->children().add({ranked({label("near"), told(kept.reach.near.empty() ? none : joined(kept.reach.near))}),
                              ranked({label("far"), told(kept.reach.far.empty() ? none : joined(kept.reach.far))})});

        // The world: a router behind another address (CGNAT) lets nobody in; a closed port may,
        // and with the port from the options and a public address it does once that port is
        // forwarded by hand. A port asked for in the options and held by another program goes
        // first: a forwarding on the router for it reaches nothing.
        std::vector<std::string> warnings;

        if (kept.reach.taken) {
            const std::string port = std::to_string(*kept.reach.taken);

            warnings.push_back(filled(said.get("sharing", "taken"), {port, port}));
        }

        if (kept.reach.shared)
            warnings.push_back(said.get("sharing", "shared"));
        else if (!kept.reach.door)
            warnings.push_back(kept.reach.fixed && !kept.reach.far.empty()
                                   ? filled(said.get("sharing", "forwarded"), {std::to_string(*kept.reach.fixed)})
                                   : said.get("sharing", "no_door"));

        for (const std::string& one : warnings) {
            const auto warning = told(one);

            warning->role("twa.warning");
            warning->wrapped(true);

            rows->children().add(ranked({spanning(warning)}));
        }
    }

    rows->children().add({gap(), ranked({spanning(std::make_shared<Hint>(said.get("sharing", "hint")))})});

    body()->children().add(padded(rows, 1));

    keep(helpful(*this, "sharing"));

    Acted buttons = acted(*this, keyed(said, "sharing", "copy"), keyed(said, "sharing", "close"), kept.status);

    keep(std::move(buttons.heard));

    keep(kept.show->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const Lang& words = Lang::instance();

        kept_->key->shown(!kept_->key->shown());
        kept_->show->text(words.get("sharing", kept_->key->shown() ? "hide" : "show", "text"));

        return true;
    }));

    keep(buttons.act->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const Lang& words = Lang::instance();
        const bool copied = kept_->clipboard.bound() && kept_->clipboard.provider().copy(message());

        kept_->status->text(words.get("sharing", copied ? "copied" : "not_copied"));

        return true;
    }));
}

KeyDialog::~KeyDialog() = default;

// What Copy puts on the clipboard: the key, and the addresses from the world when the world can get
// in; in the same network the key alone is enough.
std::string KeyDialog::message() const {
    const Lang& said = Lang::instance();

    if (kept_->open()) return filled(said.get("sharing", "message"), {kept_->invited.key, joined(kept_->reach.far)});

    return filled(said.get("sharing", "message_near"), {kept_->invited.key});
}

}
