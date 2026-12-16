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
// foot of the screen while folder entries or a card are carried (`show_drop`): across the whole
// row, the sign "✕" (the glyph "bin.sign") and what a drop does, in the middle. It takes them in
// the state `drag` while they are over it, saying how many entries go to the trash and how large
// they are, or which card closes. Entries dropped on it are told on as `EntriesThrown`, a card as
// `CloseAsked`.
Bin::Bin() {
    set_classes({"bin"});

    hooks_.add(on<tal::DragOver>([this](tal::DragOver& what) {
        if (throwable(what.carried.get())) what.accept(*this);
    }));

    hooks_.add(on<tal::Dropped>([this](tal::Dropped& what) {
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

// Whether `load` may be thrown here: folder entries, or a card that still lives.
bool Bin::throwable(const tal::Carried* load) {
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

// What a drop does: for entries, "To the trash: drop here", or over it how many and how large (the
// sizes of the files; folders count none); for a card, "Close the card: drop here", or over it
// which. Nothing while nothing is carried.
std::string Bin::words() const {
    const std::shared_ptr<tal::Carried> load = load_.lock();
    const bool over = states().has(tal::State::drag);

    if (const auto* entries = dynamic_cast<const EntriesCarried*>(load.get())) {
        if (!over) return said::bin::trash();

        std::uint64_t bytes = 0;

        for (const tal::fs::Entry& one : entries->entries)
            if (!keep_folder_cards(one)) bytes += one.size;

        return said::bin::trashing(entries->entries.size(), std::to_string(entries->entries.size()), tal::text::size(bytes));
    }

    const auto* card = dynamic_cast<const CardCarried*>(load.get());

    if (card == nullptr) return {};

    const std::shared_ptr<Card> held = card->card.lock();

    return over && held != nullptr ? said::bin::closing(held->title()) : said::bin::close();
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
