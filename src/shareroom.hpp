#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/child.hpp"
#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "twa/link.hpp"
#include "twa/panels.hpp"
#include "twa/sharing.hpp"
#include "twa/sharingdialog.hpp"
#include "twa/sieve.hpp"

namespace twa::ui {

class Panels::Shareroom {
public:
    explicit Shareroom(Panels& panels);

    void at(std::filesystem::path runtime, std::optional<talcite::Command> daemon);

    void open_share();

    void accept();

    void open_sharing(SharingDialog::Page page = SharingDialog::Page::invitations);

    void autostart(bool on);

    void sieved(share::Sieve sieve);

    void limited(std::uint64_t bytes);

    [[nodiscard]] talcite::Promise<share::Answer> asked(std::string ask, talcite::json::Object with = {});

private:
    [[nodiscard]] talcite::Promise<share::Link> linked();

    void listened();

    void heard(const talcite::json::Value& event);

    [[nodiscard]] talcite::Promise<Seen> gathered();

    void refreshed();

    void settled(talcite::Promise<share::Answer> asking, std::string told);

    void shown_key(const talcite::json::Value& reply);

    void invitation_done(InvitationsPage::Answer answer);

    void fetch_done(ReceivedPage::Answer answer);

    void friend_done(FriendsPage::Answer answer);

    void accepting(std::vector<std::filesystem::path> roots);

    void befriend();

    void invite_friend();

    void place(const std::string& id);

    void guarded(shelf::Library library, std::vector<std::filesystem::path> these);

    void swept_drop(shelf::Library library, std::vector<std::filesystem::path> these);

    void troubled(const std::string& why);

    Panels& panels_;
    std::optional<std::filesystem::path> runtime_;
    std::optional<talcite::Command> daemon_;
    bool placed_ = false;
    std::optional<share::Link> link_;
    std::optional<talcite::SharedPromise<share::Link>> linking_;
    std::optional<talcite::Promise<void>> listening_;
    std::weak_ptr<SharingDialog> sharing_;
    std::optional<SharingDialog::Page> opening_;
    Seen seen_;
};

[[nodiscard]] std::vector<share::Invitation> invitations_of(const talcite::json::Value* list);

[[nodiscard]] std::vector<share::Glance> received_of(const talcite::json::Value* list);

}
