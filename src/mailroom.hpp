#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/promise.hpp"
#include "twa/event.hpp"
#include "twa/mailbox.hpp"
#include "twa/panels.hpp"

namespace twa::ui {

// **Skrzynki na ekranie** (S2b): kiedy przejrzeć, kogo zapytać i co pokazać. Klasa ekranu jak
// `Batch` — zagnieżdżona, bo prowadzi okna ekranu i jego wrzucenie do biblioteki (L8).
class Panels::Mailroom {
public:
    // Powód przejrzenia, od najsłabszego: odświeżenie panelu liczy tylko, co czeka; wejście
    // i zapis przez twa pytają według trybu; reszta po trybie *sama* pyta o to, czego tryb nie
    // przeniósł; wymuszenie pyta zawsze, także w trybie *ręcznie* i po „Nie teraz".
    enum class Why : std::uint8_t { refresh, arrival, written, rest, forced };

    explicit Mailroom(Panels& panels);

    void looked(const std::filesystem::path& where, Why why);

    void open_list();

private:
    [[nodiscard]] mail::Post post() const;

    [[nodiscard]] talcite::Promise<mail::Post> posted(const mail::Mailbox& box) const;

    [[nodiscard]] std::optional<mail::Mailbox> named(const std::string& name) const;

    void queued(const std::string& name, Why why, bool first = false);

    void next();

    void finished();

    void handled(mail::Post post, mail::Survey survey, Why why);

    void marked(const mail::Mailbox& box, std::size_t much);

    void ask(mail::Post post, mail::Survey survey);

    void ask_drop(mail::Survey survey);

    void deliver(mail::Post post, mail::Survey survey, std::vector<mail::Choice> choices, bool quiet);

    void edit(mail::Mailbox box, bool known);

    void carried(const CarriedEvent& what);

    Panels& panels_;
    std::deque<std::pair<std::string, Why>> queue_;
    bool busy_ = false;
    std::map<std::string, std::size_t> waiting_;
    std::map<std::string, std::vector<mail::Difference>> declined_;
    std::optional<mail::Survey> dropping_;
};

}
