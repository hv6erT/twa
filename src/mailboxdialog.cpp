#include "twa/mailboxdialog.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/lang.hpp"
#include "dialogs.hpp"

// The mailbox window: one end where the user stands, shown and not editable, the other in a field,
// filled in at first from the other panel. The kind (outgoing, incoming, two-way) is counted from
// this end: outgoing carries from here to there. The mode: by itself moves safe changes without
// asking (new and changed files that do not run), ask opens the consent window, manually only
// counts what waits. Files: the set of kinds the mailbox carries. Moving instead of copying makes
// sense only in a one-way mailbox.
//
// OK hands over the mailbox (`value`), Close mailbox hands over its removal (`closed`; the button is
// there only for a mailbox that already exists), Cancel hands over nothing. Like the library window,
// this window writes no settings and touches no files. OK rejects ends that lie one inside the other
// or are the same folder, with a sentence under the fields: syncing such a mailbox would carry
// itself.
namespace twa::ui {

namespace {

struct Preset {
    const char* key;
    std::vector<shelf::Media> media;
};

// The file sets offered in the window, each with its key under `mail.media`.
const std::array<Preset, 5>& presets() {
    static const std::array<Preset, 5> made{{
        {"all", {}},
        {"films", {shelf::Media::video, shelf::Media::subtitle, shelf::Media::image, shelf::Media::nfo}},
        {"video", {shelf::Media::video}},
        {"music", {shelf::Media::audio, shelf::Media::image}},
        {"books", {shelf::Media::book}},
    }};

    return made;
}

constexpr std::array<std::string_view, 3> kinds{"sending", "receiving", "both"};

constexpr std::array<std::string_view, 3> modes{"own", "ask", "manual"};

// Whether one path is the other or lies inside it.
bool nested(const std::filesystem::path& one, const std::filesystem::path& two) {
    const std::filesystem::path inner = one.lexically_normal().lexically_relative(two.lexically_normal());

    return !inner.empty() && *inner.begin() != "..";
}

}

struct MailboxDialog::Held {
    mail::Mailbox box;
    bool known = false;
    bool changed = false;
    bool closed = false;

    std::shared_ptr<talcite::ui::Field> there;
    std::shared_ptr<talcite::ui::Select> kind;
    std::shared_ptr<talcite::ui::Select> mode;
    std::shared_ptr<talcite::ui::Select> media;
    std::shared_ptr<talcite::ui::Tick> moving;
    std::shared_ptr<talcite::ui::Span> status;

    // A set that is not one of the presets (written by hand in the settings) stays as it was, under
    // a name of its own.
    bool custom = false;

    // The text of `key` under `mail` in the current language.
    [[nodiscard]] std::string word(std::string_view key) const { return Lang::instance().get("mail", std::string{key}); }

    // The mailbox as the window now describes it.
    [[nodiscard]] mail::Mailbox made() const {
        mail::Mailbox one = box;

        one.there = talcite::fs::from_string(there->text());

        for (std::size_t at = 0; at < kinds.size(); ++at)
            if (kind->value() == word(kinds[at])) one.kind = static_cast<mail::Kind>(at);

        for (std::size_t at = 0; at < modes.size(); ++at)
            if (mode->value() == word(modes[at])) one.mode = static_cast<mail::Mode>(at);

        for (const Preset& each : presets())
            if (media->value() == Lang::instance().get("mail", "media", each.key)) one.media = each.media;

        // A two-way mailbox does not move; the settings writer (`set_mailboxes`) enforces that,
        // not the window.
        one.moving = moving->ticked();

        return one;
    }

    // What is wrong with the ends, or an empty string when nothing is.
    [[nodiscard]] std::string wrong() const {
        const std::filesystem::path far = talcite::fs::from_string(there->text());

        if (there->text().empty() || !far.is_absolute()) return word("absolute");

        if (nested(far, box.here) || nested(box.here, far)) return word("nested");

        return {};
    }
};

// Builds the window for `box`; `known` says whether the mailbox already exists, which adds
// Close mailbox and changes the title.
MailboxDialog::MailboxDialog(mail::Mailbox box, bool known)
    : Hooked<talcite::ui::Form>(std::string{}), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.box = std::move(box);
    kept.known = known;

    std::vector<std::string> kinded;
    std::vector<std::string> moded;
    std::vector<std::string> mediated;

    for (const std::string_view one : kinds) kinded.push_back(kept.word(one));
    for (const std::string_view one : modes) moded.push_back(kept.word(one));
    for (const Preset& one : presets()) mediated.push_back(said.get("mail", "media", one.key));

    kept.custom = true;

    for (const Preset& one : presets())
        if (one.media == kept.box.media) kept.custom = false;

    if (kept.custom) mediated.push_back(said.get("mail", "media", "custom"));

    kept.kind = std::make_shared<talcite::ui::Select>(std::move(kinded));
    kept.mode = std::make_shared<talcite::ui::Select>(std::move(moded));
    kept.media = std::make_shared<talcite::ui::Select>(std::move(mediated));

    kept.kind->value(kept.word(kinds[static_cast<std::size_t>(kept.box.kind)]));
    kept.mode->value(kept.word(modes[static_cast<std::size_t>(kept.box.mode)]));

    for (const Preset& one : presets())
        if (one.media == kept.box.media) kept.media->value(said.get("mail", "media", one.key));

    if (kept.custom) kept.media->value(said.get("mail", "media", "custom"));

    kept.there = std::make_shared<talcite::ui::Field>(50, talcite::fs::to_string(kept.box.there));
    kept.moving = ticked(said, "mailbox", "moving", kept.box.moving);

    kept.status = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.status->role("twa.hint");

    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("mail", "here")));
    body()->children().add(std::make_shared<talcite::ui::Span>(talcite::fs::to_string(kept.box.here)));
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("mail", "there")));
    body()->children().add(kept.there);
    body()->children().add(std::make_shared<talcite::ui::Span>(std::string{" "}));

    const auto rows = std::make_shared<talcite::ui::Row>(2);
    const auto labels = std::make_shared<talcite::ui::Column>();
    const auto picks = std::make_shared<talcite::ui::Column>();

    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("mail", "kind")));
    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("mail", "mode")));
    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("mail", "files")));
    picks->children().add(kept.kind);
    picks->children().add(kept.mode);
    picks->children().add(kept.media);

    rows->children().add(labels);
    rows->children().add(picks);

    body()->children().add(rows);
    body()->children().add(kept.moving);
    body()->children().add(kept.status);

    title(said.get("mail", known ? "existing" : "fresh_title"));

    keep(helpful(*this, "mail"));

    const auto ok = buttoned_as(*this, "dialog", "ok");

    if (known) {
        const auto closing = buttoned_as(*this, "mailbox", "close");

        keep(closing->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            const auto held = shared_from_this();

            kept_->closed = true;
            kept_->changed = true;
            close();

            return true;
        }));
    }

    const auto cancel = buttoned_as(*this, "dialog", "cancel");

    ok->primary(true);

    keep(escapable(*this));

    keep(ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        if (const std::string why = kept_->wrong(); !why.empty()) {
            kept_->status->text(why);

            return true;
        }

        kept_->changed = true;
        close();

        return true;
    }));

    keep(cancel->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        close();

        return true;
    }));
}

MailboxDialog::~MailboxDialog() = default;

// The mailbox as the user left it in the window.
mail::Mailbox MailboxDialog::value() const { return kept_->made(); }

// Whether the user chose Close mailbox.
bool MailboxDialog::closed() const { return kept_->closed; }

// Whether the window ended with OK or Close mailbox rather than Cancel.
bool MailboxDialog::changed() const { return kept_->changed; }

}
