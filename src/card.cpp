#include "card.hpp"

#include <utility>

namespace twa {

// What the card may go on with after `met` stopped a writing of its own at `about` on `files`: the
// files of the helper with the rights of an administrator, once the person agreed in a window
// titled `title` (`RightsAsked`), or why there are none.
tal::Task<Lending> LendingCard::ask_rights(std::string title, tal::Port<tal::fs::Files> files, tal::Trouble met, tal::Path about) const {
    const std::string plain = met.what();
    RightsAsked asking{std::move(title), std::move(files), std::move(met), std::move(about)};

    tell(asking);

    if (!asking.taken()) co_return Lending{std::nullopt, plain};

    tal::Task<Lending> answered = asking.lending.task();

    co_return co_await std::move(answered);
}

}
