#pragma once

#include <memory>

#include "tal/clipboard.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/share.hpp"
#include "tal/task.hpp"

#include "console.hpp"
#include "folderreach.hpp"
#include "journal.hpp"
#include "screenpart.hpp"

namespace twa {

class ShareLogins : public ScreenPart {
public:
    ShareLogins(Workspace& workspace, std::shared_ptr<Journal> journal, tal::Port<tal::Processes> processes, tal::Port<tal::Clipboard> clipboard);

    void forgetting(const tal::fs::Share& share);

    void ask_login(const LoginAsked& asked);

    void show_places();

private:
    void log_in_by_gio(const LoginAsked& asked);

    [[nodiscard]] tal::Task<void> reach_after_gio(std::weak_ptr<ConsoleCard> console, std::weak_ptr<FolderReach> reach, std::weak_ptr<Card> card, tal::fs::Share share);

    std::shared_ptr<Journal> journal_;
    tal::Port<tal::Processes> processes_;
    tal::Port<tal::Clipboard> clipboard_;
};

}
