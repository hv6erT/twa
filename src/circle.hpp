#pragma once

#include <memory>
#include <string>
#include <vector>

#include "talcite/json.hpp"
#include "talcite/loop.hpp"
#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/daemon.hpp"
#include "twa/friend.hpp"
#include "twa/visit.hpp"

namespace twa::share {

// Dostęp rozmów ze znajomymi do znajomych demona — z wątku pętli; wskazanie żyje do końca kroku.
class Kith {
public:
    virtual ~Kith() = default;

    Kith(const Kith&) = delete;
    Kith& operator=(const Kith&) = delete;
    Kith(Kith&&) = delete;
    Kith& operator=(Kith&&) = delete;

    [[nodiscard]] virtual Friend* kin(const std::string& id) = 0;

    [[nodiscard]] virtual const std::string& person() const = 0;

    [[nodiscard]] virtual Bearings bearings() = 0;

    // Znajomy się zmienił: zapis i zdarzenie.
    virtual void friended() = 0;

protected:
    Kith() = default;
};

// Rozmowy ze znajomymi z naszej strony: prośba o znajomość na kodzie zaproszenia, zawołanie znajomego
// (`ping` — gdzie jest, czy wciąż nas zna) i pożegnanie przy usunięciu. Jedna rozmowa naraz.
class Circle {
public:
    struct Held;

    Circle(Kith& kith, Taking how, codecs::Json json, Pace pace, talcite::Loop& loop);

    void synced(const std::vector<Friend>& all);

    void called(const std::string& id);

    void farewell(Friend gone);

    // Rozmowy na prośbę twa o skrzynki znajomego — obok kolejki, każda swoim połączeniem: las
    // skrzynki u znajomego i wiadomość o niej (propozycja, zgoda, zamknięcie, „mam coś nowego").
    [[nodiscard]] talcite::Promise<std::vector<Shared>> surveyed(Friend known, std::string box);

    [[nodiscard]] talcite::Promise<void> told(Friend known, talcite::json::Object head);

    [[nodiscard]] bool working() const;

    void close();

private:
    std::shared_ptr<Held> held_;
};

}
