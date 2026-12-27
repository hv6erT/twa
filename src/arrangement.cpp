#include "arrangement.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/trouble.hpp"

#include "album.hpp"
#include "bookcard.hpp"
#include "comiccard.hpp"
#include "folder.hpp"
#include "historycard.hpp"
#include "journal.hpp"
#include "layouts.hpp"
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

// The cards of the part `record` of a layout of the old kind (a tree of panes with tabs, before
// cards) added to `into` as decks: a pane's tabs in order and the one shown (one past the last
// shows the last), a split's children one after another. The axis of the first split goes to `axis`
// ("across" or "down"). Anything else, a pane without tabs among it, throws `Trouble` of kind
// `malformed`.
void gather_decks(const tal::json::Value& record, tal::Port<tal::fs::Files> files, const std::shared_ptr<Options>& options, Arrangement& into, std::string& axis) {
    if (record.kind() != tal::json::Kind::object) throw tal::Trouble{tal::Kind::malformed, "The layout: a part that is not an object."};

    if (const tal::json::Value* pane = member(record, "pane", tal::json::Kind::object)) {
        const tal::json::Value* tabs = member(*pane, "tabs", tal::json::Kind::array);

        if (tabs == nullptr || tabs->size() == 0) throw tal::Trouble{tal::Kind::malformed, "The layout: a pane without tabs."};

        Deck deck;

        for (std::size_t at = 0; at < tabs->size(); ++at) deck.cards.push_back(card_of(tabs->at(at), files, options));

        if (const tal::json::Value* which = member(*pane, "shown", tal::json::Kind::integer); which != nullptr && which->integer() > 0)
            deck.shown = std::min(static_cast<std::size_t>(which->integer()), tabs->size() - 1);

        into.decks.push_back(std::move(deck));

        return;
    }

    const tal::json::Value* split = member(record, "split", tal::json::Kind::object);

    if (split == nullptr) throw tal::Trouble{tal::Kind::malformed, "The layout: a part that is neither a pane nor a split."};

    const tal::json::Value* direction = member(*split, "axis", tal::json::Kind::string);
    const tal::json::Value* children = member(*split, "children", tal::json::Kind::array);

    if (direction == nullptr || (direction->string() != "across" && direction->string() != "down")) throw tal::Trouble{tal::Kind::malformed, "The layout: a split without its axis."};

    if (children == nullptr || children->size() < 2) throw tal::Trouble{tal::Kind::malformed, "The layout: a split of fewer than two parts."};

    if (axis.empty()) axis = direction->string();

    for (std::size_t at = 0; at < children->size(); ++at) gather_decks(children->at(at), files, options, into, axis);
}

// The decks past the `need`th joined to it, after its own cards.
void join_decks(std::vector<Deck>& decks, std::size_t need) {
    if (decks.size() <= need) return;

    Deck& last = decks[need - 1];

    for (std::size_t at = need; at < decks.size(); ++at)
        for (std::shared_ptr<Card>& one : decks[at].cards) last.cards.push_back(std::move(one));

    decks.resize(need);
}

// The parts of the splits out of `parts`: numbers, one that is not positive (or not a number)
// counting as one, JSON having no infinities.
std::vector<double> parted(const tal::json::Value* parts) {
    std::vector<double> made;

    if (parts == nullptr) return made;

    for (std::size_t at = 0; at < parts->size(); ++at) {
        const tal::json::Value& given = parts->at(at);
        const double part = given.kind() == tal::json::Kind::number || given.kind() == tal::json::Kind::integer ? given.number() : 1;

        made.push_back(part > 0 ? part : 1);
    }

    return made;
}

// The decks out of a layout of the time all panes shared one bar of cards (`cards`, the records in
// the order of the bar, and `panes`, the place on the bar of the card each pane showed), for `need`
// panes, the one numbered `active` (from 1) being active: each card goes to the first pane that
// showed it, in the order of the bar; a pane that showed a card an earlier pane showed too gets a
// card of its own read again from that card's record (under a new id); a pane past those given
// shows a card no pane showed, or else the first; the cards no pane showed go to the active pane.
std::vector<Deck> shared(const tal::json::Value& cards, const std::vector<std::size_t>& panes, std::size_t need, std::size_t active, tal::Port<tal::fs::Files> files, const std::shared_ptr<Options>& options) {
    const std::size_t many = cards.size();
    std::vector<std::shared_ptr<Card>> read;
    std::vector<std::optional<std::size_t>> owner(many);
    std::vector<std::vector<std::pair<std::size_t, std::shared_ptr<Card>>>> held(need);
    std::vector<const Card*> showing(need, nullptr);

    for (std::size_t at = 0; at < many; ++at) read.push_back(card_of(cards.at(at), files, options));

    for (std::size_t pane = 0; pane < need; ++pane) {
        std::size_t shown = 0;

        if (pane < panes.size()) {
            shown = panes[pane];
        } else {
            const auto free = std::find(owner.begin(), owner.end(), std::nullopt);

            shown = free != owner.end() ? static_cast<std::size_t>(free - owner.begin()) : 0;
        }

        if (!owner[shown]) {
            owner[shown] = pane;
            showing[pane] = read[shown].get();

            continue;
        }

        tal::json::Value again = cards.at(shown);

        again.put("id", std::string{});

        std::shared_ptr<Card> twin = card_of(again, files, options);

        showing[pane] = twin.get();
        held[pane].emplace_back(shown, std::move(twin));
    }

    for (std::size_t at = 0; at < many; ++at) held[owner[at].value_or(std::min(active, need) - 1)].emplace_back(at, read[at]);

    std::vector<Deck> made;

    for (std::size_t pane = 0; pane < need; ++pane) {
        std::stable_sort(held[pane].begin(), held[pane].end(), [](const auto& one, const auto& two) { return one.first < two.first; });

        Deck deck;

        for (auto& [at, one] : held[pane]) {
            if (one.get() == showing[pane]) deck.shown = deck.cards.size();

            deck.cards.push_back(std::move(one));
        }

        made.push_back(std::move(deck));
    }

    return made;
}

}

// The decks of the panes out of a saved layout (what `Workspace::saved` gives): the name of a
// layout twa knows, pane after pane its cards' records (none for an empty pane) and the place of
// the card it shows (one past the last shows the last), the number of the active pane, and the
// parts of the splits (numbers; one that is not positive counts as one, JSON having no infinities).
// Panes past the layout's join their cards to its last pane; fewer panes than it has are wrong. A
// layout of the time all panes shared one bar of cards (`cards` and the places in `panes`) reads as
// `shared` says, and one of the old kind (a tree of panes with tabs under "root") too: each pane's
// tabs become its cards, and it takes the layout of as many panes (side by side or one over another
// as its first split went; past four, the grid of four, the last pane taking the cards of those
// beyond it). The card of the options shows `options`. A version above `layout_version` marks the
// arrangement as one a newer twa saved (`newer`). Anything else throws `Trouble` of kind
// `malformed`.
Arrangement arranged(const tal::json::Value& record, tal::Port<tal::fs::Files> files, const std::shared_ptr<Options>& options) {
    if (record.kind() != tal::json::Kind::object) throw tal::Trouble{tal::Kind::malformed, "The layout: not an object."};

    Arrangement made;

    if (const tal::json::Value* version = member(record, "version", tal::json::Kind::integer); version != nullptr && version->integer() > layout_version) made.newer = true;

    if (const tal::json::Value* active = member(record, "active", tal::json::Kind::integer); active != nullptr && active->integer() > 0)
        made.active = static_cast<std::size_t>(active->integer());

    if (const tal::json::Value* root = member(record, "root", tal::json::Kind::object)) {
        std::string axis;

        gather_decks(*root, files, options, made, axis);

        switch (made.decks.size()) {
            case 1: made.layout = "one"; break;
            case 2: made.layout = axis == "down" ? "rows2" : "cols2"; break;
            case 3: made.layout = axis == "down" ? "top1" : "left1"; break;
            default: made.layout = "grid4"; break;
        }

        join_decks(made.decks, 4);

        return made;
    }

    const tal::json::Value* layout = member(record, "layout", tal::json::Kind::string);
    const Layout* found = layout != nullptr ? layout_of(layout->string()) : nullptr;

    if (found == nullptr) throw tal::Trouble{tal::Kind::malformed, "The layout: no layout twa knows."};

    const std::size_t need = panes_of(found->shape);
    const tal::json::Value* panes = member(record, "panes", tal::json::Kind::array);

    made.layout = found->id;
    made.parts = parted(member(record, "parts", tal::json::Kind::array));

    if (const tal::json::Value* cards = member(record, "cards", tal::json::Kind::array)) {
        if (cards->size() == 0) throw tal::Trouble{tal::Kind::malformed, "The layout: no cards."};

        std::vector<std::size_t> shown;

        if (panes != nullptr)
            for (std::size_t at = 0; at < panes->size(); ++at) {
                const std::optional<std::size_t> one = counted(panes->at(at));

                if (!one || *one >= cards->size()) throw tal::Trouble{tal::Kind::malformed, "The layout: a pane showing no card."};

                shown.push_back(*one);
            }

        made.decks = shared(*cards, shown, need, made.active, std::move(files), options);

        return made;
    }

    if (panes == nullptr || panes->size() < need) throw tal::Trouble{tal::Kind::malformed, "The layout: fewer panes than its layout has."};

    for (std::size_t at = 0; at < panes->size(); ++at) {
        const tal::json::Value& pane = panes->at(at);

        if (pane.kind() != tal::json::Kind::object) throw tal::Trouble{tal::Kind::malformed, "The layout: a pane that is not an object."};

        const tal::json::Value* cards = member(pane, "cards", tal::json::Kind::array);

        if (cards == nullptr) throw tal::Trouble{tal::Kind::malformed, "The layout: a pane without cards."};

        Deck deck;

        for (std::size_t one = 0; one < cards->size(); ++one) deck.cards.push_back(card_of(cards->at(one), files, options));

        if (const tal::json::Value* which = member(pane, "shown", tal::json::Kind::integer); which != nullptr && which->integer() > 0 && cards->size() > 0)
            deck.shown = std::min(static_cast<std::size_t>(which->integer()), cards->size() - 1);

        made.decks.push_back(std::move(deck));
    }

    join_decks(made.decks, need);

    return made;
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
