#include "twa/invitedialog.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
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

// The "Share" window: what is selected in the panel and the limits of the invitation: a name for
// oneself, the kinds of files, validity, at most how many files, how much data, how many computers
// and what speed, the alphabet of the code, and whether the taker may also become a friend. An
// empty number field means no limit; a number out of range puts a sentence under the fields and
// the window stays open. OK hands back the request (`proposal`); the daemon creates the invitation,
// not the window.
namespace twa::ui {

namespace {

struct Valid {
    const char* key;
    std::optional<std::chrono::seconds> lasting;
};

constexpr std::array<Valid, 5> valids{{{"hour", std::chrono::hours{1}},
                                       {"day", std::chrono::hours{24}},
                                       {"week", std::chrono::hours{24 * 7}},
                                       {"month", std::chrono::hours{24 * 30}},
                                       {"forever", std::nullopt}}};

constexpr std::array<const char*, 3> alphabets{"mixed", "letters", "digits"};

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

constexpr std::uint64_t giga = 1'000'000'000;

constexpr std::uint64_t kilo = 1024;

// The number in a field: empty means no limit (an empty inner optional), digits from 1 to `most`
// give the limit, and anything else is an error (no value at all).
std::optional<std::optional<std::uint64_t>> counted(const std::string& text, std::uint64_t most) {
    if (text.empty()) return std::optional<std::uint64_t>{};

    if (text.size() > 12) return std::nullopt;

    std::uint64_t made = 0;

    for (const char one : text) {
        if (one < '0' || one > '9') return std::nullopt;

        made = made * 10 + static_cast<std::uint64_t>(one - '0');
    }

    if (made == 0 || made > most) return std::nullopt;

    return std::optional<std::uint64_t>{made};
}

// The default name of an invitation: the name of the first shared item, with "+N" for the others.
std::string named_after(const std::vector<std::filesystem::path>& scope) {
    if (scope.empty()) return {};

    std::string made = talcite::fs::to_string(scope.front().filename());

    if (scope.size() > 1) made += " +" + std::to_string(scope.size() - 1);

    return made;
}

}

struct InviteDialog::Held {
    std::vector<std::filesystem::path> scope;
    std::chrono::sys_seconds now{};

    std::shared_ptr<talcite::ui::Field> name;
    std::vector<std::shared_ptr<talcite::ui::Tick>> media;
    std::shared_ptr<talcite::ui::Select> valid;
    std::shared_ptr<talcite::ui::Field> files;
    std::shared_ptr<talcite::ui::Field> data;
    std::shared_ptr<talcite::ui::Field> persons;
    std::shared_ptr<talcite::ui::Field> speed;
    std::shared_ptr<talcite::ui::Select> alphabet;
    std::shared_ptr<talcite::ui::Tick> friendship;
    std::shared_ptr<talcite::ui::Span> status;

    std::optional<share::Proposal> made;

    // The request read from the fields, or a sentence saying what is wrong. Data is entered in GB
    // (10^9 bytes) and speed in KB/s (1024 bytes per second).
    [[nodiscard]] std::pair<std::optional<share::Proposal>, std::string> read() const {
        const Lang& said = Lang::instance();

        share::Proposal one;

        one.name = name->text().empty() ? named_after(scope) : name->text();
        one.scope = scope;

        for (std::size_t at = 0; at < kinds.size(); ++at)
            if (media[at]->ticked()) one.media.push_back(kinds[at].media);

        if (one.media.empty()) return {std::nullopt, said.get("invite", "no_kind")};

        const std::optional<std::optional<std::uint64_t>> most_files = counted(files->text(), 1'000'000);
        const std::optional<std::optional<std::uint64_t>> most_data = counted(data->text(), 1'000'000);
        const std::optional<std::optional<std::uint64_t>> most_persons = counted(persons->text(), 1'000);
        const std::optional<std::optional<std::uint64_t>> most_speed = counted(speed->text(), 10'000'000);

        if (!most_files || !most_data || !most_persons || !most_speed) return {std::nullopt, said.get("invite", "numbers")};

        const Valid& lasting = valids[valid->which().value_or(2)];

        if (lasting.lasting) one.limits.until = now + *lasting.lasting;

        one.limits.files = *most_files;
        one.limits.bytes = *most_data ? std::optional<std::uint64_t>{**most_data * giga} : std::nullopt;
        one.limits.persons = *most_persons ? std::optional<std::uint32_t>{static_cast<std::uint32_t>(**most_persons)} : std::nullopt;
        one.limits.speed = *most_speed ? std::optional<std::uint64_t>{**most_speed * kilo} : std::nullopt;
        one.alphabet = static_cast<share::Alphabet>(alphabet->which().value_or(0));
        one.friendship = friendship->ticked();

        return {one, {}};
    }
};

// Builds the window for sharing `scope`; validity is counted from `now`. The defaults are a week of
// validity, one computer and the mixed alphabet.
InviteDialog::InviteDialog(std::vector<std::filesystem::path> scope, std::chrono::sys_seconds now)
    : Hooked<talcite::ui::Form>(Lang::instance().get("invite", "title")), kept_(std::make_unique<Held>()) {
    const Lang& said = Lang::instance();
    Held& kept = *kept_;

    kept.scope = std::move(scope);
    kept.now = now;

    kept.name = std::make_shared<talcite::ui::Field>(40, named_after(kept.scope));

    std::vector<std::string> lastings;
    std::vector<std::string> spelled;

    for (const Valid& one : valids) lastings.push_back(said.get("invite", "valid", one.key));
    for (const char* one : alphabets) spelled.push_back(said.get("invite", "alphabet", one));

    kept.valid = std::make_shared<talcite::ui::Select>(std::move(lastings), 2);
    kept.alphabet = std::make_shared<talcite::ui::Select>(std::move(spelled), 0);

    kept.files = std::make_shared<talcite::ui::Field>(12);
    kept.data = std::make_shared<talcite::ui::Field>(12);
    kept.persons = std::make_shared<talcite::ui::Field>(12, "1");
    kept.speed = std::make_shared<talcite::ui::Field>(12);

    kept.status = std::make_shared<talcite::ui::Span>(std::string{" "});
    kept.status->role("twa.hint");

    const std::string what = kept.scope.size() == 1 ? talcite::fs::to_string(kept.scope.front())
                                                    : filled(said.counted(kept.scope.size(), "invite", "items"), {std::to_string(kept.scope.size())});

    body()->children().add(std::make_shared<talcite::ui::Span>(filled(said.get("invite", "what"), {what})));
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("invite", "name")));
    body()->children().add(kept.name);
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("invite", "kinds")));

    const auto kinded = std::make_shared<talcite::ui::Row>(2);

    for (const Kinded& one : kinds) {
        kept.media.push_back(ticked(said, "invite", one.key, one.usual));
        kinded->children().add(kept.media.back());
    }

    body()->children().add(kinded);

    const auto rows = std::make_shared<talcite::ui::Row>(2);
    const auto labels = std::make_shared<talcite::ui::Column>();
    const auto picks = std::make_shared<talcite::ui::Column>();

    for (const char* one : {"valid_label", "files", "data", "persons", "speed", "alphabet_label"})
        labels->children().add(std::make_shared<talcite::ui::Span>(said.get("invite", one)));

    picks->children().add(kept.valid);
    picks->children().add(kept.files);
    picks->children().add(kept.data);
    picks->children().add(kept.persons);
    picks->children().add(kept.speed);
    picks->children().add(kept.alphabet);

    rows->children().add(labels);
    rows->children().add(picks);

    body()->children().add(rows);

    kept.friendship = ticked(said, "invite", "friendship", false);

    body()->children().add(kept.friendship);
    body()->children().add(std::make_shared<talcite::ui::Span>(said.get("invite", "empty_is_none")));
    body()->children().add(kept.status);

    keep(helpful(*this, "sharing"));

    Okayed buttons = okayed(*this, said);

    keep(std::move(buttons.heard));

    keep(escapable(*this));

    keep(buttons.ok->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
        const auto held = shared_from_this();

        auto [proposal, why] = kept_->read();

        if (!proposal) {
            kept_->status->text(why);

            return true;
        }

        kept_->made = std::move(proposal);
        close();

        return true;
    }));
}

InviteDialog::~InviteDialog() = default;

// The request the user confirmed with OK, or nothing when the window was cancelled.
std::optional<share::Proposal> InviteDialog::proposal() const { return kept_->made; }

}
