#include "arrangement.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "tal/layouts.hpp"
#include "tal/trouble.hpp"

#include "album.hpp"
#include "bookcard.hpp"
#include "comiccard.hpp"
#include "folder.hpp"
#include "historycard.hpp"
#include "journal.hpp"
#include "info.hpp"
#include "preview.hpp"
#include "properties.hpp"
#include "queue.hpp"
#include "tree.hpp"

namespace twa {

namespace {

// The member `name` of the object `one`, of the kind `kind`; none when it is missing, and a
// member of another kind throws `Trouble` of kind `malformed`.
const tal::json::Value* member(const tal::json::Value& one, std::string_view name, tal::json::Kind kind) {
    const tal::json::Value* found = one.find(name);

    if (found != nullptr && found->kind() != kind) throw tal::Trouble{tal::Kind::malformed, "The layout: \"" + std::string{name} + "\" of the wrong kind."};

    return found;
}

}

// A card out of its record in a layout, by its kind (the card of the options showing `options`; the
// Info there was, "info", as the card of properties that took its place). A record that is not an
// object, or of a kind twa does not know, throws `Trouble` of kind `malformed`, as the card's own
// reading does.
std::shared_ptr<Card> card_of(const tal::json::Value& record, tal::Port<tal::fs::Files> files, const std::shared_ptr<Options>& options) {
    if (record.kind() != tal::json::Kind::object) throw tal::Trouble{tal::Kind::malformed, "The layout: a card that is not an object."};

    const tal::json::Value* kind = member(record, "kind", tal::json::Kind::string);

    if (kind == nullptr) throw tal::Trouble{tal::Kind::malformed, "The layout: a card without a kind."};

    if (kind->string() == "folder") return FolderCard::restored(std::move(files), record);

    if (kind->string() == "preview") return PreviewCard::restored(std::move(files), record);

    if (kind->string() == "properties" || kind->string() == "info") return PropertiesCard::restored(std::move(files), record);

    if (kind->string() == "album") return AlbumCard::restored(std::move(files), record);

    if (kind->string() == "book") return BookCard::restored(std::move(files), record);

    if (kind->string() == "comic") return ComicCard::restored(std::move(files), record);

    if (kind->string() == "history") return HistoryCard::restored(std::move(files), record);

    if (kind->string() == "queue") return QueueCard::restored(record);

    if (kind->string() == "journal") return JournalCard::restored(record);

    if (kind->string() == "options") return OptionsCard::restored(options, record);

    if (kind->string() == "tree") return TreeCard::restored(std::move(files), options->favourites(), options->listing().hidden, record);

    throw tal::Trouble{tal::Kind::malformed, "The layout: a card of the unknown kind \"" + kind->string() + "\"."};
}

namespace {

// The number `one` as a count: a non-negative integer, else none.
std::optional<std::size_t> counted(const tal::json::Value& one) {
    if (one.kind() != tal::json::Kind::integer || one.integer() < 0) return std::nullopt;

    return static_cast<std::size_t>(one.integer());
}

// The number past those of the ids ("v7") of `cards`, records in a layout.
std::uint64_t past_ids(const tal::json::Value& cards) {
    std::uint64_t made = 1;

    for (std::size_t at = 0; at < cards.size(); ++at) {
        const tal::json::Value& card = cards.at(at);
        const tal::json::Value* id = card.kind() == tal::json::Kind::object ? card.find("id") : nullptr;

        if (id == nullptr || id->kind() != tal::json::Kind::string) continue;

        const std::string_view given = id->string();

        if (given.size() < 2 || given.size() >= 19 || given[0] != 'v') continue;

        std::uint64_t number = 0;
        const auto [end, trouble] = std::from_chars(given.data() + 1, given.data() + given.size(), number);

        if (trouble == std::errc{} && end == given.data() + given.size()) made = std::max(made, number + 1);
    }

    return made;
}

// Whether `card`, a record in a layout, has an id.
bool identified(const tal::json::Value& card) {
    const tal::json::Value* id = card.find("id");

    return id != nullptr && id->kind() == tal::json::Kind::string && !id->string().empty();
}

// A pane of the layouts of today showing the card numbered `shown` of `cards`.
tal::json::Value pane_of(tal::json::Value cards, std::int64_t shown) {
    tal::json::Value made = tal::json::Value::object();

    made.put("cards", std::move(cards));
    made.put("shown", shown);

    return made;
}

// The panes of the part `record` of a layout of the old kind (a tree of panes with tabs, before
// cards) added to `into` as panes of today: a pane's tabs in order and the one shown, a split's
// children one after another. The axis of the first split goes to `axis` ("across" or "down").
// Anything else, a pane without tabs among it, throws `Trouble` of kind `malformed`.
void gather_panes(const tal::json::Value& record, tal::json::Value& into, std::string& axis) {
    if (record.kind() != tal::json::Kind::object) throw tal::Trouble{tal::Kind::malformed, "The layout: a part that is not an object."};

    if (const tal::json::Value* pane = member(record, "pane", tal::json::Kind::object)) {
        const tal::json::Value* tabs = member(*pane, "tabs", tal::json::Kind::array);

        if (tabs == nullptr || tabs->size() == 0) throw tal::Trouble{tal::Kind::malformed, "The layout: a pane without tabs."};

        const tal::json::Value* which = member(*pane, "shown", tal::json::Kind::integer);

        into.push(pane_of(*tabs, which != nullptr ? which->integer() : 0));

        return;
    }

    const tal::json::Value* split = member(record, "split", tal::json::Kind::object);

    if (split == nullptr) throw tal::Trouble{tal::Kind::malformed, "The layout: a part that is neither a pane nor a split."};

    const tal::json::Value* direction = member(*split, "axis", tal::json::Kind::string);
    const tal::json::Value* children = member(*split, "children", tal::json::Kind::array);

    if (direction == nullptr || (direction->string() != "across" && direction->string() != "down")) throw tal::Trouble{tal::Kind::malformed, "The layout: a split without its axis."};

    if (children == nullptr || children->size() < 2) throw tal::Trouble{tal::Kind::malformed, "The layout: a split of fewer than two parts."};

    if (axis.empty()) axis = direction->string();

    for (std::size_t at = 0; at < children->size(); ++at) gather_panes(children->at(at), into, axis);
}

// A layout of the old kind, whose tree of panes is `root`, as one of today: it takes the layout of
// as many panes (side by side or one over another as its first split went; past four, the grid of
// four, whose last pane takes the cards of those beyond it).
tal::json::Value flattened(tal::json::Value record, const tal::json::Value& root) {
    tal::json::Value panes = tal::json::Value::array();
    std::string axis;

    gather_panes(root, panes, axis);

    std::string layout = "grid4";

    switch (panes.size()) {
        case 1: layout = "one"; break;
        case 2: layout = axis == "down" ? "rows2" : "cols2"; break;
        case 3: layout = axis == "down" ? "top1" : "left1"; break;
        default: break;
    }

    record.put("layout", layout);
    record.put("panes", std::move(panes));
    record.put("parts", tal::json::Value::array());

    return record;
}

// A layout of the time all panes shared one bar of cards (`cards`, the records in the order of the
// bar, and `panes`, the place on the bar of the card each pane showed) as one of today: each card
// goes to the first pane that showed it, in the order of the bar; a pane that showed a card an
// earlier pane showed too gets a card of its own out of that card's record; a pane past those given
// shows a card no pane showed, or else the first; the cards no pane showed go to the active pane.
// Such a second card, and one without an id, gets here an id past all of theirs: the cards are read
// pane after pane, so one given while they are read might be that of a card still to be read.
tal::json::Value parted(tal::json::Value record, const tal::json::Value& cards) {
    const std::size_t many = cards.size();

    if (many == 0) throw tal::Trouble{tal::Kind::malformed, "The layout: no cards."};

    const tal::json::Value* layout = member(record, "layout", tal::json::Kind::string);
    const tal::workspace::Layout* found = layout != nullptr ? tal::workspace::layout_of(layout->string()) : nullptr;

    if (found == nullptr) throw tal::Trouble{tal::Kind::malformed, "The layout: no layout twa knows."};

    const std::size_t need = tal::workspace::panes_of(found->shape);
    std::vector<std::size_t> showed;

    if (const tal::json::Value* panes = member(record, "panes", tal::json::Kind::array))
        for (std::size_t at = 0; at < panes->size(); ++at) {
            const std::optional<std::size_t> one = counted(panes->at(at));

            if (!one || *one >= many) throw tal::Trouble{tal::Kind::malformed, "The layout: a pane showing no card."};

            showed.push_back(*one);
        }

    const tal::json::Value* active = member(record, "active", tal::json::Kind::integer);
    const std::size_t rest = std::min(active != nullptr && active->integer() > 0 ? static_cast<std::size_t>(active->integer()) : 1, need) - 1;
    std::vector<std::optional<std::size_t>> owner(many);
    std::vector<std::vector<std::size_t>> held(need);
    std::vector<std::size_t> showing(need);
    std::vector<bool> again(need, false);

    for (std::size_t pane = 0; pane < need; ++pane) {
        std::size_t shown = 0;

        if (pane < showed.size()) {
            shown = showed[pane];
        } else {
            const auto free = std::find(owner.begin(), owner.end(), std::nullopt);

            shown = free != owner.end() ? static_cast<std::size_t>(free - owner.begin()) : 0;
        }

        showing[pane] = shown;
        again[pane] = owner[shown].has_value();

        if (again[pane]) held[pane].push_back(shown);
        else owner[shown] = pane;
    }

    for (std::size_t at = 0; at < many; ++at) held[owner[at].value_or(rest)].push_back(at);

    tal::json::Value made = tal::json::Value::array();
    std::uint64_t next = past_ids(cards);

    for (std::size_t pane = 0; pane < need; ++pane) {
        std::vector<std::size_t>& own = held[pane];
        tal::json::Value records = tal::json::Value::array();

        std::stable_sort(own.begin(), own.end());

        const auto shown = static_cast<std::int64_t>(std::find(own.begin(), own.end(), showing[pane]) - own.begin());

        for (const std::size_t at : own) {
            tal::json::Value one = cards.at(at);

            const bool second = again[pane] && at == showing[pane];

            if (one.kind() == tal::json::Kind::object && (second || !identified(one))) one.put("id", "v" + std::to_string(next++));

            records.push(std::move(one));
        }

        made.push(pane_of(std::move(records), shown));
    }

    record.put("panes", std::move(made));

    return record;
}

// The cards of twa out of their records (`card_of`).
class SavedCards : public tal::workspace::CardSource {
public:
    SavedCards(tal::Port<tal::fs::Files> files, std::shared_ptr<Options> options) : files_(std::move(files)), options_(std::move(options)) {}

    // The card of `record`.
    [[nodiscard]] std::shared_ptr<Card> restored(const tal::json::Value& record) override { return card_of(record, files_, options_); }

private:
    tal::Port<tal::fs::Files> files_;
    std::shared_ptr<Options> options_;
};

}

// The decks of the panes out of a saved layout (`tal::workspace::arranged`), its cards those of
// twa, the card of the options showing `options`. A layout of the time all panes shared one bar of
// cards (`cards` and the places in `panes`) reads as `parted` says, and one of the old kind (a tree
// of panes with tabs under "root") as `flattened` does. Anything else throws `Trouble` of kind
// `malformed`.
Arrangement arranged(const tal::json::Value& record, tal::Port<tal::fs::Files> files, const std::shared_ptr<Options>& options) {
    SavedCards source{std::move(files), options};

    if (record.kind() == tal::json::Kind::object) {
        if (const tal::json::Value* root = member(record, "root", tal::json::Kind::object)) return tal::workspace::arranged(flattened(record, *root), source);

        if (const tal::json::Value* cards = member(record, "cards", tal::json::Kind::array)) return tal::workspace::arranged(parted(record, *cards), source);
    }

    return tal::workspace::arranged(record, source);
}

// Keeps only the folder cards of `made`, each pane's shown card staying shown when it is one; a
// pane left with none shows `home` of `files`, sorted by `sorting`.
void keep_folder_cards(Arrangement& made, tal::Port<tal::fs::Files> files, const tal::Path& home, Sorting sorting) {
    for (Deck& deck : made.decks) {
        const Card* shown = deck.shown < deck.cards.size() ? deck.cards[deck.shown].get() : nullptr;

        std::erase_if(deck.cards, [](const std::shared_ptr<Card>& one) { return dynamic_cast<const FolderCard*>(one.get()) == nullptr; });

        if (deck.cards.empty()) deck.cards.push_back(std::make_shared<FolderCard>(files, home, sorting));

        const auto at = std::find_if(deck.cards.begin(), deck.cards.end(), [shown](const std::shared_ptr<Card>& one) { return one.get() == shown; });

        deck.shown = at == deck.cards.end() ? 0 : static_cast<std::size_t>(at - deck.cards.begin());
    }
}

}
