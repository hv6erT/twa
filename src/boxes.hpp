#pragma once

#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "talcite/json.hpp"
#include "talcite/loop.hpp"
#include "talcite/promise.hpp"
#include "twa/box.hpp"

#include "friendships.hpp"

namespace twa::share {

// Odpowiedź od razu albo później — gdy trzeba najpierw zapytać znajomego.
using Reply = std::variant<Handled, talcite::Promise<Handled>>;

// **Skrzynki ze znajomymi w demonie** (S2d): wykaz z zapisem, pytania twa o skrzynki i to, co
// przychodzi od znajomych przez serwer (propozycja, zgoda, zamknięcie, wiadomość o nowym).
// Rozmowy ze znajomym prowadzi `Circle` przez znajomych (`Friendships`), a pobieranie — `Fetcher`.
class Boxes {
public:
    Boxes(Herald& herald, Friendships& friends, talcite::Loop& loop);

    void recalled(std::vector<Box> all);

    [[nodiscard]] const std::vector<Box>& all() const { return boxes_; }

    [[nodiscard]] std::optional<Reply> handled(const std::string& ask, const talcite::json::Value& asked);

    [[nodiscard]] Box* box(const std::string& id);

    void proposed(Box made);

    void boxed();

    void unboxed(const std::string& id);

    // Znajomy zniknął: jego skrzynki znikają razem z nim.
    void forgotten(const std::string& kin);

private:
    [[nodiscard]] talcite::json::Value listing() const;

    [[nodiscard]] Reply told(const std::string& kin, talcite::json::Object head, talcite::json::Value reply);

    Herald& herald_;
    Friendships& friends_;
    talcite::Loop& loop_;
    std::vector<Box> boxes_;
};

}
