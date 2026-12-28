#include "bin.hpp"

#include <cstdint>
#include <string>

#include "tal/text.hpp"

#include "carried.hpp"
#include "folderrows.hpp"
#include "panewords.hpp"
#include "said.hpp"

namespace twa {

// The bin of twa, in the foot of the screen for folder entries and cards, or, `taking` the items of
// a review, in the foot of its window for those. Entries dropped on it are told on as
// `EntriesThrown`, a card as `CloseAsked`, an item of a review as `ReviewedThrown`.
Bin::Bin(Takes taking) : tal::workspace::Bin(pane_words()), takes_(taking) {}

// "To the trash" for entries, "Close the card" for a card, "Into the library's trash" for an item
// of a review; the words by the pointer say how large the entries are, or the item, when that is
// known.
std::optional<tal::workspace::Throwing> Bin::throwing(const tal::Carried& load) const {
    if (takes_ == Takes::reviewed) {
        const auto* item = dynamic_cast<const ReviewedCarried*>(&load);

        if (item == nullptr) return std::nullopt;

        return tal::workspace::Throwing{said::review::bin(), item->bytes > 0 ? said::drag::sized(said::review::to_bin(), tal::text::size(item->bytes)) : said::review::to_bin()};
    }

    const auto* carried = dynamic_cast<const EntriesCarried*>(&load);

    if (carried == nullptr) return tal::workspace::Bin::throwing(load);

    if (carried->entries.empty()) return std::nullopt;

    std::uint64_t bytes = 0;

    for (const tal::fs::Entry& one : carried->entries)
        if (!keep_folder_cards(one)) bytes += one.size;

    return tal::workspace::Throwing{said::bin::trash(), said::drag::sized(said::drag::trash(), tal::text::size(bytes))};
}

// Tells what was dropped here.
void Bin::throw_away(const tal::Carried& load) {
    if (const auto* item = dynamic_cast<const ReviewedCarried*>(&load)) {
        ReviewedThrown thrown{item->item};

        notify(thrown);
    } else if (const auto* carried = dynamic_cast<const EntriesCarried*>(&load)) {
        EntriesThrown thrown{carried->files, carried->entries};

        notify(thrown);
    } else {
        tal::workspace::Bin::throw_away(load);
    }
}

}
