#include "carried.hpp"

#include <algorithm>
#include <string_view>

#include "folder.hpp"
#include "intakeform.hpp"
#include "said.hpp"

namespace twa {

// The name of a single entry, else how many entries.
std::string EntriesCarried::what() const {
    if (entries.size() == 1) return std::string{entries.front().where.name()};

    return twa::said::folder::summary(entries.size(), std::to_string(entries.size()));
}

// Whether the entries may go into `folder`: it is not the folder they lie in, nor one of them or
// inside one.
bool EntriesCarried::fit(const tal::Path& folder) const {
    return std::none_of(entries.begin(), entries.end(), [&folder](const tal::fs::Entry& one) { return one.where.parent().same(folder) || folder.within(one.where); });
}

// Entries taken into `folder`, as the words by the pointer say it: its own name, the whole path for
// a root, or "Trash" for the system's trash, into which they are thrown away.
Welcome welcome_into(const tal::Path& folder) {
    if (folder == trash_place()) return Welcome{said::folder::trash(), Aiming::remove};

    const std::string_view name = folder.name();

    return Welcome{name.empty() ? folder.text() : std::string{name}, Aiming::target};
}

// Tells the card the entries were carried from that the carrying ended, however it landed.
void EntriesCarried::land(bool taken) {
    (void)taken;

    if (const std::shared_ptr<FolderCard> card = from.lock()) card->tell_landed();
}

// The item by its name in the window of the review.
std::string ReviewedCarried::what() const { return name; }

// Tells the window of the review the item was carried from that the carrying ended, however it
// landed (`IntakeForm::tell_landed`).
void ReviewedCarried::land(bool taken) {
    (void)taken;

    if (const std::shared_ptr<IntakeForm> form = by.lock()) form->tell_landed();
}

}
