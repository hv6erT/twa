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

struct Placed {
    Shared shared;
    std::filesystem::path where;
};

[[nodiscard]] talcite::Promise<std::vector<Placed>> forested(std::vector<std::filesystem::path> scope,
                                                             std::vector<shelf::Media> media);

class Keeper {
public:
    virtual ~Keeper() = default;

    Keeper(const Keeper&) = delete;
    Keeper& operator=(const Keeper&) = delete;
    Keeper(Keeper&&) = delete;
    Keeper& operator=(Keeper&&) = delete;

    [[nodiscard]] virtual Invitation* labelled(const std::string& label) = 0;

    [[nodiscard]] virtual Invitation* identified(const std::string& id) = 0;

    virtual void invitation_touched(bool lasting) = 0;

    [[nodiscard]] virtual Friend* kin(const std::string& id) = 0;

    virtual void befriended(Friend made) = 0;

    virtual void friended() = 0;

    virtual void unfriended(const std::string& id) = 0;

    [[nodiscard]] virtual Bearings bearings() = 0;

    [[nodiscard]] virtual Box* box(const std::string& id) = 0;

    [[nodiscard]] virtual std::size_t boxes_of(const std::string& kin) = 0;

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

    [[nodiscard]] std::vector<std::string> troubles();

    void limited(std::uint64_t bytes);

    void close();

private:
    std::shared_ptr<Held> held_;
};

}
