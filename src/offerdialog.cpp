#include "twa/offerdialog.hpp"

#include <array>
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
#include "twa/lang.hpp"
#include "dialogs.hpp"

// The "Mailbox with a friend" window: our end is the folder in the active panel; the user picks a
// name, the friend, the direction from our side (to the friend, from the friend, both ways) and
// the kinds of files. Without friends there is no one to offer it to, so the window says how to
// add one.
namespace twa::ui {

namespace {

struct Kinded {
    const char* key;
    shelf::Media media;
    bool usual;
};

constexpr std::array<Kinded, 5> kinds{{{"video", shelf::Media::video, true},
                                       {"subtitles", shelf::Media::subtitle, true},
                                       {"images", shelf::Media::image, true},
                                       {"card", shelf::Media::nfo, true},
                                       {"other", shelf::Media::other, false}}};

constexpr std::array<mail::Kind, 3> ways{mail::Kind::sending, mail::Kind::receiving, mail::Kind::both};

}

struct OfferDialog::Held {
    std::vector<std::pair<std::string, std::string>> friends;

    std::shared_ptr<talcite::ui::Field> name;
    std::shared_ptr<talcite::ui::Select> kin;
    std::shared_ptr<talcite::ui::Select> way;
    std::vector<std::shared_ptr<talcite::ui::Tick>> media;
    std::shared_ptr<talcite::ui::Span> status;

    std::optional<Offered> made;

    // The offer as the fields stand, or the message saying what is missing: a friend, a name or
    // at least one kind of files.
    [[nodiscard]] std::pair<std::optional<Offered>, std::string> read() const {
        const Lang& said = Lang::instance();

        if (friends.empty()) return {std::nullopt, said.get("boxes", "no_friend")};

        if (name->text().empty()) return {std::nullopt, said.get("boxes", "no_name")};

        Offered one;

        one.name = name->text();
        one.kin = friends[kin->which().value_or(0)].first;
        one.kind = ways[way->which().value_or(0)];

        for (std::size_t at = 0; at < kinds.size(); ++at)
            if (media[at]->ticked()) one.media.push_back(kinds[at].media);

        if (one.media.empty()) return {std::nullopt, said.get("invite", "no_kind")};

        return {one, {}};
    }
};

// Builds the window for the folder `here` and the friends as (id, name) pairs. OK closes it only
// when the offer is complete; otherwise the status line says what is missing.
OfferDialog::OfferDialog(std::filesystem::path here, std::vector<std::pair<std::string, std::string>> friends)
    : Hooked<talcite::ui::Form>(Lang::instance().get("boxes", "offer_title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.friends = std::move(friends);

    std::vector<std::string> names;

    for (const auto& [id, name] : kept.friends) names.push_back(name);

    if (names.empty()) names.push_back(said.get("boxes", "nobody"));

    std::vector<std::string> spelled;

    for (const mail::Kind one : ways) spelled.push_back(said.get("boxes", "way", std::string{mail::word(one)}));

    kept.name = std::make_shared<talcite::ui::Field>(40, talcite::fs::to_string(here.filename()));
    kept.kin = std::make_shared<talcite::ui::Select>(std::move(names), 0);
    kept.way = std::make_shared<talcite::ui::Select>(std::move(spelled), 0);
    kept.status = std::make_shared<talcite::ui::Span>(kept.friends.empty() ? said.get("boxes", "no_friend") : std::string{" "});
    kept.status->role("twa.hint");

    body()->children().add(std::make_shared<talcite::ui::Span>(filled(said.get("boxes", "here"), {talcite::fs::to_string(here)})));
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("boxes", "name_label")));
    body()->children().add(kept.name);

    const auto rows = std::make_shared<talcite::ui::Row>(2);
    const auto labels = std::make_shared<talcite::ui::Column>();
    const auto picks = std::make_shared<talcite::ui::Column>();

    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("boxes", "friend_label")));
    labels->children().add(std::make_shared<talcite::ui::Span>(said.get("boxes", "way_label")));
    picks->children().add(kept.kin);
    picks->children().add(kept.way);
    rows->children().add(labels);
    rows->children().add(picks);

    body()->children().add(rows);
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("invite", "kinds")));

    const auto kinded = std::make_shared<talcite::ui::Row>(2);

    for (const Kinded& one : kinds) {
        kept.media.push_back(ticked(said, "invite", one.key, one.usual));
        kinded->children().add(kept.media.back());
    }

    body()->children().add(kinded);
    body()->children().add(kept.status);

    keep(helpful(*this, "sharing"));

    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    keep(escapable(*this));

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        auto [offered, why] = kept_->read();

        if (!offered) {
            kept_->status->text(why);

            return true;
        }

        kept_->made = std::move(offered);
        close();

        return true;
    }));
}

OfferDialog::~OfferDialog() = default;

// The offer accepted with OK, or nothing when the window was left otherwise.
std::optional<Offered> OfferDialog::offered() const { return kept_->made; }

}
