#include "card.hpp"

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <utility>

namespace twa {

namespace {

// The number of the last id given out: ids are "v1", "v2" and so on, unique in a run of twa and,
// as ids read from a layout move it on, unique among the cards of that layout too.
std::uint64_t last = 0;

}

// A card with an id of its own.
Card::Card() : id_("v" + std::to_string(++last)) {}

// The card goes with its handlers.
Card::~Card() = default;

// The sign before the title of a card of the program in the strip of its pane: ◆, unless the kind
// has one of its own.
std::string Card::sign() const { return "◆"; }

// Gives the card the id `given` (a layout's, read back); ids given out later come after it.
void Card::set_id(std::string given) {
    if (given.size() > 1 && given[0] == 'v' && given.find_first_not_of("0123456789", 1) == std::string::npos && given.size() < 19)
        last = std::max<std::uint64_t>(last, std::stoull(given.substr(1)));

    id_ = std::move(given);
}

// Tells `one` to the card's handlers: its views, the bar of cards, the cards that follow it.
void Card::tell(tal::Event& one) const { bell_.ring(one); }

// What the card may go on with after `met` stopped a writing of its own at `about` on `files`: the
// files of the helper with the rights of an administrator, once the person agreed in a window
// titled `title` (`RightsAsked`), or why there are none.
tal::Task<Lending> Card::ask_rights(std::string title, tal::Port<tal::fs::Files> files, tal::Trouble met, tal::Path about) const {
    const std::string plain = met.what();
    RightsAsked asking{std::move(title), std::move(files), std::move(met), std::move(about)};

    tell(asking);

    if (!asking.taken()) co_return Lending{std::nullopt, plain};

    tal::Task<Lending> answered = asking.lending.task();

    co_return co_await std::move(answered);
}

// Tells `Retitled`: the title changed, and the bar and the panes showing the card take the new one.
void Card::tell_retitled() const {
    Retitled made;

    tell(made);
}

// The start of the card's record in a layout: its kind and id.
tal::json::Value Card::recorded() const {
    tal::json::Value made = tal::json::Value::object();

    made.put("kind", kind());
    made.put("id", id_);

    return made;
}

// Takes the id of `record`, a card's record in a layout, when it has one.
void Card::take_id(const tal::json::Value& record) {
    if (record.kind() != tal::json::Kind::object) return;

    if (const tal::json::Value* given = record.find("id"); given != nullptr && given->kind() == tal::json::Kind::string && !given->string().empty())
        set_id(given->string());
}

// Shows in the title the number of the pane that shows the card this one points at (`pointed`),
// none when no pane shows it; the bar and the panes take the new title.
void Card::set_arrow(std::optional<std::size_t> pane) {
    if (pane == arrow_) return;

    arrow_ = pane;
    tell_retitled();
}

// `base` with an arrow to the pane of the card pointed at, as in "Preview → 1"; `base` alone when
// no pane shows it.
std::string Card::arrowed(std::string base) const { return arrow_ ? base + " → " + std::to_string(*arrow_) : base; }

}
