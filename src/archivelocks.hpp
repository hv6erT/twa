#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/archive.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "folder.hpp"
#include "forms.hpp"
#include "screenpart.hpp"

namespace twa {

struct Clearance {
    bool cleared = true;
    tal::fs::Archives::Key key;
};

class ArchiveLocks : public ScreenPart {
public:
    explicit ArchiveLocks(Workspace& workspace);

    [[nodiscard]] tal::Task<Clearance> unlock_chosen(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> chosen);

    [[nodiscard]] tal::Task<Clearance> unlock_whole(tal::Port<tal::fs::Files> files, tal::Path archive);

    void unlock_for_card(const PasswordAsked& asked);

    void ask_lock(const LockAsked& asked);

private:
    [[nodiscard]] tal::Task<Clearance> unlock_locked(std::shared_ptr<tal::fs::Archives> overlay, std::vector<tal::fs::Entry> chosen);

    [[nodiscard]] tal::Task<void> unlock(tal::Port<tal::fs::Files> files, tal::Path archive, tal::Pending<std::optional<tal::fs::Archives::Key>> outcome);

    [[nodiscard]] tal::Task<std::optional<tal::fs::Archives::Key>> ask_password(std::shared_ptr<tal::fs::Archives> overlay, tal::Path archive);

    [[nodiscard]] tal::Task<void> try_password(std::shared_ptr<tal::fs::Archives> overlay, tal::Path archive, std::string password, std::weak_ptr<PasswordForm> form,
                                               tal::Pending<std::optional<tal::fs::Archives::Key>> pending);

    void hand_key(const tal::fs::Archives::Key& key, const tal::Path& archive);
};

}
