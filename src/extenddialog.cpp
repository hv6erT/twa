#include "twa/extenddialog.hpp"

#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/grid.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "twa/lang.hpp"
#include "twa/layout.hpp"
#include "cells.hpp"
#include "dialogs.hpp"
#include "periods.hpp"

// Extend an invitation: what its validity is now ("„Weekend” expired yesterday 12:00."), and the
// same choice of periods as when sharing, counted from now, with the moment it then ends shown
// live. A week is chosen, so Enter, Enter extends by a week, as the button of old did.
namespace twa::ui {

struct ExtendDialog::Held {
    std::chrono::sys_seconds now{};

    std::shared_ptr<talcite::ui::Select> valid;
    std::shared_ptr<Hint> until;
    std::shared_ptr<talcite::ui::Button> extend;

    std::optional<std::optional<std::chrono::seconds>> made;

    // The chosen period, or nothing for no end.
    [[nodiscard]] std::optional<std::chrono::seconds> period() const { return periods[valid->which().value_or(usual_period)].lasting; }

    // The end the chosen period gives counted from `now`, or nothing for no end.
    [[nodiscard]] std::optional<std::chrono::sys_seconds> chosen() const {
        const std::optional<std::chrono::seconds> lasting = period();

        return lasting ? std::optional<std::chrono::sys_seconds>{now + *lasting} : std::nullopt;
    }

    // The hint beside the list: when the invitation will end.
    void stirred() {
        const Lang& said = Lang::instance();
        const std::optional<std::chrono::sys_seconds> end = chosen();

        until->text(end ? filled(said.get("invite", "until"), {cells::moment(*end)}) : said.get("invite", "endless"));
    }
};

// Builds the window for the invitation `name`, which ends at `until` (nothing: never).
ExtendDialog::ExtendDialog(const std::string& name, std::optional<std::chrono::sys_seconds> until, std::chrono::sys_seconds now)
    : Hooked<talcite::ui::Form>(Lang::instance().get("extending", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.now = now;

    std::vector<std::string> lastings;

    for (const Period& one : periods) lastings.push_back(said.get("invite", "valid", one.key));

    kept.valid = std::make_shared<talcite::ui::Select>(std::move(lastings), usual_period);
    kept.until = std::make_shared<Hint>(std::string{});

    const std::string state = !until               ? filled(said.get("extending", "never_ends"), {name})
                              : *until <= now ? filled(said.get("extending", "expired_at"), {name, cells::ago(*until, now)})
                                              : filled(said.get("extending", "works"), {name, cells::left(*until, now)});

    const auto lined = std::make_shared<talcite::ui::Row>(1);

    lined->children().add({kept.valid, kept.until});

    const auto rows = std::make_shared<talcite::ui::Grid>(1);

    rows->children().add({ranked({spanning(std::make_shared<talcite::ui::Span>(state))}),
                          ranked({spanning(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}))}),
                          ranked({std::make_shared<talcite::ui::Span>(said.get("extending", "label")), lined})});

    body()->children().add(padded(rows, 1));

    keep(helpful(*this, "sharing"));

    Acted buttons = acted(*this, keyed(said, "extending", "extend"), keyed(said, "dialog", "cancel"), std::make_shared<HintStatus>());

    keep(std::move(buttons.heard));

    kept.extend = buttons.act;

    keep(buttons.act->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        kept_->made = kept_->period();
        close();

        return true;
    }));

    keep(kept.valid->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        kept_->stirred();

        return false;
    }));

    kept.stirred();
}

ExtendDialog::~ExtendDialog() = default;

// The period the user chose (an empty inner value: no end), or nothing when the window was
// cancelled. The period, not the end: the end is counted from the moment the extension goes to the
// daemon, while the moment the window shows the end by (`now`) may be that of the last list.
std::optional<std::optional<std::chrono::seconds>> ExtendDialog::lasting() const { return kept_->made; }

// Puts the focus on Extend once the window stands on the stack, so that Enter extends by the
// period shown: Extend…, Enter, Enter is a week from now.
void ExtendDialog::ready() { kept_->extend->focus(); }

}
