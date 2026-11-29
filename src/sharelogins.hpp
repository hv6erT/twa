#pragma once

#include <memory>

#include "tal/clipboard.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/share.hpp"
#include "tal/task.hpp"

#include "console.hpp"
#include "journal.hpp"
#include "screenpart.hpp"

namespace twa {

class ShareLogins : public ScreenPart {
public:
    ShareLogins(Workspace& workspace, std::shared_ptr<Journal> journal, tal::Port<tal::Processes> processes, tal::Port<tal::Clipboard> clipboard);

    void forgetting(const tal::fs::Share& share);

    void logging_in(FolderCard& card, const tal::fs::Share& share, bool system);

    void placed_anew();

private:
    void gio_login(FolderCard& card, const tal::fs::Share& share);

    [[nodiscard]] tal::Task<void> gio_ended(std::weak_ptr<ConsoleCard> console, std::weak_ptr<FolderCard> asking, tal::fs::Share share);

    std::shared_ptr<Journal> journal_;
    tal::Port<tal::Processes> processes_;
    tal::Port<tal::Clipboard> clipboard_;
};

}
