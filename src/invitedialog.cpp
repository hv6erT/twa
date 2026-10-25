#include "twa/invitedialog.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/fs.hpp"
#include "talcite/grid.hpp"
#include "talcite/line.hpp"
#include "talcite/row.hpp"
#include "talcite/select.hpp"
#include "talcite/span.hpp"
#include "talcite/tick.hpp"
#include "twa/digits.hpp"
#include "twa/lang.hpp"
#include "twa/layout.hpp"
#include "cells.hpp"
#include "dialogs.hpp"

// The "Share" window: what is pointed at in the panel and the invitation's limits, with the labels
// in one column (`Grid`). A name for oneself, the kinds of files, then under a line with a caption
// the limits: validity (with the moment it ends, live), how many computers, files, how much data
// and what speed, each with its unit beside the field; whether the taker may also become a friend
// and the alphabet of the key, with an example. An empty number field means no limit, as the
// caption says. The last row sums up what is being given ("1 computer, for a week") or says what is
// wrong, before the button is pressed; Share then hands back the request (`proposal`) and the
// daemon creates the invitation, not the window.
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

// The cells of each number field: up to a million fits with room for the caret.
constexpr int fields_wide = 8;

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

// A key of each alphabet for the example beside the list, in the order of `alphabets`; fixed, so
// the window looks the same each time.
const std::array<share::Key, 3> examples{{{"k7m2", "a8x3q7hp2k"}, {"kmtr", "abxqhpkzwef"}, {"4821", "309571184627305"}}};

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
    std::shared_ptr<Hint> until;
    std::shared_ptr<talcite::ui::Field> persons;
    std::shared_ptr<talcite::ui::Field> files;
    std::shared_ptr<talcite::ui::Field> data;
    std::shared_ptr<talcite::ui::Field> speed;
    std::shared_ptr<talcite::ui::Tick> friendship;
    std::shared_ptr<talcite::ui::Select> alphabet;
    std::shared_ptr<Hint> example;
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

    // After every change: when the chosen validity ends, an example of the chosen alphabet, and in
    // the last row what the invitation gives ("1 computer, for a week") or what is wrong with it.
    void stirred() {
        const Lang& said = Lang::instance();
        const std::size_t which = valid->which().value_or(2);
        const Valid& lasting = valids[which];

        until->text(lasting.lasting ? filled(said.get("invite", "until"), {cells::moment(now + *lasting.lasting)})
                                    : said.get("invite", "endless"));
        example->text(filled(said.get("invite", "example"), {share::spelled(examples[alphabet->which().value_or(0)])}));

        const auto [proposal, why] = read();

        if (!proposal) {
            status->text(why);

            return;
        }

        const std::string computers =
            proposal->limits.persons ? filled(said.counted(*proposal->limits.persons, "invite", "computers"), {std::to_string(*proposal->limits.persons)})
                                     : said.get("invite", "any_computers");

        status->text(filled(said.get("invite", "summary"), {computers, said.get("invite", "lasting", lasting.key)}));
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
    kept.until = std::make_shared<Hint>(std::string{});
    kept.example = std::make_shared<Hint>(std::string{});

    kept.persons = std::make_shared<Digits>(fields_wide, 1);
    kept.files = std::make_shared<Digits>(fields_wide, std::nullopt);
    kept.data = std::make_shared<Digits>(fields_wide, std::nullopt);
    kept.speed = std::make_shared<Digits>(fields_wide, std::nullopt);

    kept.status = std::make_shared<HintStatus>();

    for (const Kinded& one : kinds) kept.media.push_back(ticked(said, "invite", one.key, one.usual));

    kept.friendship = ticked(said, "invite", "friendship", false);

    const auto label = [&said](const char* key) { return std::make_shared<talcite::ui::Span>(said.get("invite", key)); };
    const auto blank = [] { return std::make_shared<talcite::ui::Blank>(); };
    const auto lined = [](std::vector<std::shared_ptr<talcite::ui::Node>> these) {
        const auto made = std::make_shared<talcite::ui::Row>(1);

        for (std::shared_ptr<talcite::ui::Node>& one : these) made->children().add(std::move(one));

        return made;
    };

    // The kinds in two rows of a grid, three and two, so that their columns line up and the window
    // stays inside 80 columns in the languages with long words.
    const auto kinded = std::make_shared<talcite::ui::Grid>(2);

    kinded->children().add({ranked({kept.media[0], kept.media[1], kept.media[2]}), ranked({kept.media[3], kept.media[4]})});

    // The limits follow under a line with a caption: an empty field is no limit.
    const auto rows = std::make_shared<talcite::ui::Grid>(1);

    rows->children().add({ranked({label("what"), std::make_shared<talcite::ui::Span>(cells::items(kept.scope))}),
                          ranked({label("name"), kept.name}),
                          ranked({blank(), std::make_shared<Hint>(said.get("invite", "name_hint"))}),
                          ranked({label("kinds_label"), kinded}),
                          ranked({spanning(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}))}),
                          ranked({spanning(std::make_shared<talcite::ui::Line>(said.get("invite", "limits")))}),
                          ranked({label("valid_label"), lined({kept.valid, kept.until})}),
                          ranked({label("persons"), kept.persons}),
                          ranked({label("files"), lined({kept.files, std::make_shared<talcite::ui::Blank>(talcite::ui::Size{2, 1}),
                                                         label("data"), kept.data, label("gb")})}),
                          ranked({label("speed"), lined({kept.speed, label("kbs")})}),
                          ranked({spanning(std::make_shared<talcite::ui::Blank>(talcite::ui::Size{0, 1}))}),
                          ranked({spanning(kept.friendship)}),
                          ranked({label("alphabet_label"), lined({kept.alphabet, kept.example})})});

    body()->children().add(padded(rows, 1));

    keep(helpful(*this, "sharing"));

    Acted buttons = acted(*this, keyed(said, "invite", "share"), keyed(said, "dialog", "cancel"), kept.status);

    keep(std::move(buttons.heard));

    keep(buttons.act->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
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

    // Every change sums the invitation up again: a key or a paste in a field, a list, a switch.
    keep(on<talcite::ui::KeyEvent>([this](talcite::ui::KeyEvent&) {
        kept_->stirred();

        return false;
    }));

    keep(on<talcite::ui::PasteEvent>([this](talcite::ui::PasteEvent&) {
        kept_->stirred();

        return false;
    }));

    for (const std::shared_ptr<talcite::ui::Tick>& one : kept.media)
        keep(one->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            kept_->stirred();

            return false;
        }));

    for (const std::shared_ptr<talcite::ui::Select>& one : {kept.valid, kept.alphabet})
        keep(one->on<talcite::ui::PickEvent>([this](talcite::ui::PickEvent&) {
            kept_->stirred();

            return false;
        }));

    kept.stirred();
}

InviteDialog::~InviteDialog() = default;

// The request the user confirmed with OK, or nothing when the window was cancelled.
std::optional<share::Proposal> InviteDialog::proposal() const { return kept_->made; }

}
