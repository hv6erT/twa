#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/json.hpp"
#include "talcite/promise.hpp"
#include "twa/box.hpp"
#include "twa/boxesdialog.hpp"
#include "twa/link.hpp"
#include "twa/mailbox.hpp"
#include "twa/panels.hpp"

namespace twa::ui {

// **Skrzynki ze znajomymi na ekranie** (S2d): wykaz i propozycje, przegląd skrzynki, która płynie do
// nas, pobranie wybranego przez demona i wrzutka z poczekalni. Klasa ekranu jak `Mailroom`; z demonem
// rozmawia przez `Shareroom`.
class Panels::Postroom {
public:
    explicit Postroom(Panels& panels);

    void open_list(std::optional<std::string> cursor = {});

    // Panel wszedł do katalogu albo twa coś do niego zapisało: skrzynka, która płynie do nas,
    // przegląda się; ta, która płynie od nas, daje znać znajomemu.
    void looked(const std::filesystem::path& where, bool written);

    void heard(const talcite::json::Value& event);

private:
    struct Pending {
        std::string fetch;
        mail::Post post;
        mail::Survey survey;
        std::vector<mail::Choice> choices;
    };

    [[nodiscard]] talcite::Promise<share::Answer> asked(std::string ask, talcite::json::Object with = {});

    [[nodiscard]] mail::Post post() const;

    [[nodiscard]] std::vector<FriendBox> shown() const;

    [[nodiscard]] mail::Mailbox mailbox(const share::Box& one) const;

    void known(std::vector<share::Box> boxes);

    void done(BoxesDialog::Answer answer);

    void offer();

    void accept(const std::string& id);

    void close(const std::string& id);

    void sync(const std::string& id, bool forced);

    void compared(share::Box box, const talcite::json::Value& forest, bool forced);

    void chosen(mail::Post post, mail::Survey survey, std::vector<mail::Choice> choices);

    void deliver(Pending pending);

    void swept_deliver(Pending pending, std::vector<std::filesystem::path> files);

    void delivering(Pending pending);

    void finished();

    void troubled(const std::string& why);

    Panels& panels_;
    std::vector<share::Box> boxes_;
    std::map<std::string, std::string> names_;
    bool listed_ = false;
    bool busy_ = false;
    std::optional<Pending> pending_;
    std::weak_ptr<BoxesDialog> open_;
};

}
