#include "carried.hpp"

#include "folder.hpp"
#include "said.hpp"

namespace twa {

// Tells whoever carried the card that the carrying ended, however it landed.
void CardCarried::landed(bool taken) {
    (void)taken;

    if (ending) ending();
}

// The card's title, by the pointer; nothing once the card is gone.
std::string CardCarried::said() const {
    const std::shared_ptr<Card> held = card.lock();

    return held != nullptr ? held->title() : std::string{};
}

// By the pointer: the name of a single entry, else how many entries.
std::string EntriesCarried::said() const {
    if (entries.size() == 1) return std::string{entries.front().where.name()};

    return twa::said::folder::summary(entries.size(), std::to_string(entries.size()));
}

// Tells the card the entries were carried from that the carrying ended, however it landed.
void EntriesCarried::landed(bool taken) {
    (void)taken;

    if (const std::shared_ptr<FolderCard> card = from.lock()) card->landed();
}

}
