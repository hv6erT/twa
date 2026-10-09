#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/child.hpp"
#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "twa/friendsdialog.hpp"
#include "twa/invitationsdialog.hpp"
#include "twa/link.hpp"
#include "twa/panels.hpp"
#include "twa/receiveddialog.hpp"
#include "twa/sieve.hpp"

namespace twa::ui {

// **Udostępnianie na ekranie** (S1c): okna udostępniania i rozmowa z demonem twad. Klasa ekranu
// jak `Mailroom` — zagnieżdżona, bo prowadzi okna ekranu i wrzucenie pobranego do biblioteki (L8).
class Panels::Shareroom {
public:
    explicit Shareroom(Panels& panels);

    void at(std::filesystem::path runtime, std::optional<talcite::Command> daemon);

    void open_share();

    void open_invitations(std::optional<std::string> cursor = {});

    void open_received(std::optional<std::string> cursor = {});

    void open_friends(std::optional<std::string> cursor = {});

    void autostart(bool on);

    void sieved(share::Sieve sieve);

    [[nodiscard]] talcite::Promise<share::Answer> asked(std::string ask, talcite::json::Object with = {});

private:
    [[nodiscard]] talcite::Promise<share::Link> linked();

    void listened();

    void heard(const talcite::json::Value& event);

    void shown_code(const std::string& code);

    void invitations_done(InvitationsDialog::Answer answer);

    void received_done(ReceivedDialog::Answer answer);

    void accept();

    void friends_done(FriendsDialog::Answer answer);

    void befriend();

    void invite_friend();

    void renamed(const std::string& id);

    void removed(const std::string& id);

    void tended(talcite::Promise<share::Answer> asking, std::optional<std::string> reopen);

    void place(const std::string& id);

    void guarded(shelf::Library library, std::vector<std::filesystem::path> these);

    void swept_drop(shelf::Library library, std::vector<std::filesystem::path> these);

    void troubled(const std::string& why);

    Panels& panels_;
    std::optional<std::filesystem::path> runtime_;
    std::optional<talcite::Command> daemon_;
    bool placed_ = false;
    std::optional<share::Link> link_;
    std::optional<talcite::Promise<void>> listening_;
    std::weak_ptr<InvitationsDialog> invitations_;
    std::weak_ptr<ReceivedDialog> received_;
    std::weak_ptr<FriendsDialog> friends_;
    std::vector<Acquainted> known_;
};

[[nodiscard]] std::vector<share::Invitation> invitations_of(const talcite::json::Value* list);

[[nodiscard]] std::vector<Received> received_of(const talcite::json::Value* list);

}
