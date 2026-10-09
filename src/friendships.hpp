#pragma once

#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "talcite/json.hpp"
#include "talcite/loop.hpp"
#include "twa/codecs.hpp"
#include "twa/daemon.hpp"
#include "twa/friend.hpp"

#include "circle.hpp"

namespace twa::share {

// To, czego znajomi potrzebują od demona: zapis stanu, zdarzenie do rozmówców, znak tego komputera
// i jego adresy.
class Herald {
public:
    virtual ~Herald() = default;

    Herald(const Herald&) = delete;
    Herald& operator=(const Herald&) = delete;
    Herald(Herald&&) = delete;
    Herald& operator=(Herald&&) = delete;

    virtual void stored() = 0;

    virtual void told(const talcite::json::Value& event) = 0;

    [[nodiscard]] virtual const std::string& person() const = 0;

    [[nodiscard]] virtual Bearings bearings() = 0;

    // Znajomość się skończyła (u nas albo u niego): to, co od niej zależy, znika razem z nią.
    virtual void parted(const std::string& kin) = 0;

protected:
    Herald() = default;
};

// Odpowiedź na pytanie twa: wynik albo kod odmowy.
using Handled = std::pair<std::optional<talcite::json::Value>, std::string>;

// **Znajomi demona** (S2c): wykaz z zapisem, pytania twa o znajomych i rozmowy ze znajomymi z naszej
// strony (`Circle`). Serwer sięga tu przez demona — po znajomego, który przyszedł, i z nowym
// znajomym z prośby na zaproszeniu.
class Friendships : public Kith {
public:
    Friendships(Herald& herald, std::optional<Taking> how, codecs::Json json, Pace pace, talcite::Loop& loop);

    void recalled(std::vector<Friend> all);

    [[nodiscard]] const std::vector<Friend>& all() const { return friends_; }

    [[nodiscard]] std::optional<Handled> handled(const std::string& ask, const talcite::json::Value& asked);

    [[nodiscard]] Friend* kin(const std::string& id) override;

    [[nodiscard]] const std::string& person() const override { return herald_.person(); }

    [[nodiscard]] Bearings bearings() override { return herald_.bearings(); }

    void friended() override;

    void befriended(Friend made);

    void unfriended(const std::string& id);

    [[nodiscard]] bool busy() const;

    // Rozmowa ze zgodzonym znajomym na prośbę twa — albo nic, gdy takiego znajomego nie ma.
    [[nodiscard]] std::optional<talcite::Promise<std::vector<Shared>>> surveyed(const std::string& kin, std::string box);

    [[nodiscard]] std::optional<talcite::Promise<void>> told(const std::string& kin, talcite::json::Object head);

    [[nodiscard]] std::set<std::string> labels() const;

    void synced();

    void close();

private:
    [[nodiscard]] talcite::json::Value listing() const;

    [[nodiscard]] const Friend* kin_of(const std::string& id) const;

    Herald& herald_;
    std::vector<Friend> friends_;
    std::optional<Circle> circle_;
};

[[nodiscard]] talcite::json::Value shown(const Friend& one);

}
