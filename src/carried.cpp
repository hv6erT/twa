#include "carried.hpp"

#include "folder.hpp"

namespace twa {

// Tells whoever carried the card that the carrying ended, however it landed.
void CardCarried::landed(bool taken) {
    (void)taken;

    if (ending) ending();
}

// Tells the card the entries were carried from that the carrying ended, however it landed.
void EntriesCarried::landed(bool taken) {
    (void)taken;

    if (const std::shared_ptr<FolderCard> card = from.lock()) card->landed();
}

}
