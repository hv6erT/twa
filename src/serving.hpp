#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "talcite/address.hpp"
#include "talcite/loop.hpp"
#include "talcite/promise.hpp"
#include "twa/codecs.hpp"
#include "twa/box.hpp"
#include "twa/daemon.hpp"
#include "twa/friend.hpp"
#include "twa/invitation.hpp"
#include "twa/shelf.hpp"
#include "twa/visit.hpp"
#include "twa/wire.hpp"

namespace twa::share {

// Plik lasu po stronie udostępniającego: to, co widzi biorący, i to, gdzie plik naprawdę leży.
struct Placed {
    Shared shared;
    std::filesystem::path where;
};

[[nodiscard]] talcite::Promise<std::vector<Placed>> forested(std::vector<std::filesystem::path> scope,
                                                             std::vector<shelf::Media> media);

// Dostęp serwera do zaproszeń demona — zawsze z wątku pętli i nigdy na zapas: wskazanie żyje do
// końca bieżącego kroku, bo lista zaproszeń zmienia się między krokami.
class Keeper {
public:
    virtual ~Keeper() = default;

    Keeper(const Keeper&) = delete;
    Keeper& operator=(const Keeper&) = delete;
    Keeper(Keeper&&) = delete;
    Keeper& operator=(Keeper&&) = delete;

    [[nodiscard]] virtual Invitation* labelled(const std::string& label) = 0;

    [[nodiscard]] virtual Invitation* identified(const std::string& id) = 0;

    virtual void touched() = 0;

    // Znajomi: znany po znaku, nowy z prośby w rozmowie na zaproszeniu, zmieniony (adresy, ostatnia
    // rozmowa) i taki, który sam zakończył znajomość.
    [[nodiscard]] virtual Friend* kin(const std::string& id) = 0;

    virtual void befriended(Friend made) = 0;

    virtual void friended() = 0;

    virtual void unfriended(const std::string& id) = 0;

    // Port serwera i adresy tego komputera do podania znajomemu.
    [[nodiscard]] virtual Bearings bearings() = 0;

    // Skrzynki ze znajomymi: znana po znaku, nowa propozycja od znajomego i zmiana (zgoda,
    // zamknięcie, wiadomość o nowych plikach) — każda zmiana to zapis i zdarzenie.
    [[nodiscard]] virtual Box* box(const std::string& id) = 0;

    virtual void suggested(Box made) = 0;

    virtual void boxed() = 0;

    virtual void unboxed(const std::string& id) = 0;

protected:
    Keeper() = default;
};

class Server {
public:
    struct Held;

    Server(Keeper& keeper, Serving how, codecs::Json json, talcite::Loop& loop);

    [[nodiscard]] const talcite::net::Address& mine() const;

    [[nodiscard]] std::size_t visiting() const;

    void close();

private:
    std::shared_ptr<Held> held_;
};

}
