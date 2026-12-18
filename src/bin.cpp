#include "bin.hpp"

#include <algorithm>
#include <cstdint>

#include "tal/surface.hpp"
#include "tal/text.hpp"

#include "carried.hpp"
#include "folderrows.hpp"
#include "said.hpp"

namespace twa {

// The place to throw away what is carried, in the class "bin" ("bin card" for a card), shown in the
// foot of the screen while folder entries or a card are carried (`show_drop`), or, `taking` the
// items of a review, in the foot of its window while one of them is: across the whole row, the
// sign "✕" (the glyph "bin.sign") and what a drop does, in the middle. It takes them in the state
// `drag` while they are over it, the words by the pointer saying where they go (the trash, with
// how large the entries are, the card closing, or the library's trash, with how large the item is
// when that is known) in the tone of taking away. Entries dropped on it are told on as
// `EntriesThrown`, a card as `CloseAsked`, an item of a review as `ReviewedThrown`.
Bin::Bin(Takes taking) : takes_(taking) {
    set_classes({"bin"});

    hooks_.add(on<tal::DragOver>([this](tal::DragOver& what) {
        if (!throwable(what.carried.get())) return;

        what.accept(*this);

        if (auto* item = dynamic_cast<ReviewedCarried*>(what.carried.get())) {
            item->set_aim(item->bytes > 0 ? said::drag::sized(said::review::to_bin(), tal::text::size(item->bytes)) : said::review::to_bin(), Aiming::remove);
        } else if (auto* entries = dynamic_cast<EntriesCarried*>(what.carried.get())) {
            std::uint64_t bytes = 0;

            for (const tal::fs::Entry& one : entries->entries)
                if (!keep_folder_cards(one)) bytes += one.size;

            entries->set_aim(said::drag::sized(said::drag::trash(), tal::text::size(bytes)), Aiming::remove);
        } else if (auto* card = dynamic_cast<CardCarried*>(what.carried.get())) {
            card->set_aim(said::drag::closing(), Aiming::remove);
        }
    }));

    hooks_.add(on<tal::Dropped>([this](tal::Dropped& what) {
        if (const auto* item = dynamic_cast<const ReviewedCarried*>(what.carried.get()); item != nullptr && takes_ == Takes::reviewed) {
            ReviewedThrown thrown{item->item};

            notify(thrown);

            return;
        }

        if (const auto* entries = dynamic_cast<const EntriesCarried*>(what.carried.get()); entries != nullptr && !entries->entries.empty()) {
            EntriesThrown thrown{entries->files, entries->entries};

            notify(thrown);

            return;
        }

        const auto* load = dynamic_cast<const CardCarried*>(what.carried.get());

        if (const std::shared_ptr<Card> card = load != nullptr ? load->card.lock() : nullptr) {
            CloseAsked asked{*card};

            notify(asked);
        }
    }));
}

// Whether `load` may be thrown here: folder entries, or a card that still lives; for the items of a
// review, one of them.
bool Bin::throwable(const tal::Carried* load) const {
    if (takes_ == Takes::reviewed) return dynamic_cast<const ReviewedCarried*>(load) != nullptr;

    if (const auto* entries = dynamic_cast<const EntriesCarried*>(load)) return !entries->entries.empty();

    const auto* card = dynamic_cast<const CardCarried*>(load);

    return card != nullptr && !card->card.expired();
}

// Shows what a drop of `load` here does (in the class "card" for a card), or nothing for none.
void Bin::show_drop(const std::shared_ptr<tal::Carried>& load) {
    load_ = load;

    std::vector<std::string> made{"bin"};

    if (dynamic_cast<const CardCarried*>(load.get()) != nullptr) made.emplace_back("card");

    set_classes(made);
    repaint();
}

// What a drop does: "To the trash" for entries, "Close the card" for a card, "Into the library's
// trash" for an item of a review; the words by the pointer say how much or which. Nothing while
// nothing is carried.
std::string Bin::words() const {
    const std::shared_ptr<tal::Carried> load = load_.lock();

    if (dynamic_cast<const ReviewedCarried*>(load.get()) != nullptr) return said::review::bin();

    if (dynamic_cast<const EntriesCarried*>(load.get()) != nullptr) return said::bin::trash();

    return dynamic_cast<const CardCarried*>(load.get()) != nullptr ? said::bin::close() : std::string{};
}

// A row.
tal::Size Bin::measure(tal::Limits room) const { return tal::Size{room.least.wide, 1}; }

// The row's look across, and the sign and the words in the middle.
void Bin::paint(tal::Canvas& onto) const {
    onto.fill(tal::Area{{0, 0}, onto.size()}, look());

    const std::string said = std::string{glyph("bin.sign")} + " " + words();
    const int wide = tal::text::width(said, rendering());

    (void)onto.put({std::max((onto.size().wide - wide) / 2, 0), 0}, said, look());
}

}
