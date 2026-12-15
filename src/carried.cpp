#include "carried.hpp"

#include "folder.hpp"
#include "pane.hpp"
#include "said.hpp"

namespace twa {

// Tells the pane that lifted the card that the carrying ended, however it landed (`Pane::tell_landed`).
void CardCarried::landed(bool taken) {
    (void)taken;

    if (const std::shared_ptr<Pane> held = by.lock()) held->tell_landed();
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

    if (const std::shared_ptr<FolderCard> card = from.lock()) card->tell_landed();
}

}
