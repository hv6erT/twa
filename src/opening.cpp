#include "opening.hpp"

#include <utility>

#include "folder.hpp"
#include "preview.hpp"

namespace twa {

// The card that opens `entry` through `files`: a folder (or a link to one) in a folder card in the
// order `sorting`, any other entry in a preview of it.
std::shared_ptr<Card> card_for(tal::Port<tal::fs::Files> files, const tal::fs::Entry& entry, Sorting sorting) {
    if (entry.type == tal::fs::Type::folder || (entry.type == tal::fs::Type::link && entry.reach == tal::fs::Type::folder))
        return std::make_shared<FolderCard>(std::move(files), entry.where, sorting);

    return std::make_shared<PreviewCard>(std::move(files), entry);
}

}
