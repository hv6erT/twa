#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/loop.hpp"
#include "twa/codecs.hpp"
#include "twa/daemon.hpp"
#include "twa/fetch.hpp"
#include "twa/friend.hpp"

namespace twa::share {

class Holder {
public:
    virtual ~Holder() = default;

    Holder(const Holder&) = delete;
    Holder& operator=(const Holder&) = delete;
    Holder(Holder&&) = delete;
    Holder& operator=(Holder&&) = delete;

    [[nodiscard]] virtual Fetch* fetch(const std::string& id) = 0;

    [[nodiscard]] virtual const std::string& person() const = 0;

    [[nodiscard]] virtual Friend* kin(const std::string& id) = 0;

    virtual void touched(bool lasting) = 0;

protected:
    Holder() = default;
};

class Fetcher {
public:
    struct Held;

    Fetcher(Holder& holder, Taking how, codecs::Json json, Pace pace, talcite::Loop& loop);

    void synced(const std::vector<Fetch>& all);

    [[nodiscard]] std::optional<std::string> running() const;

    void hurried(const std::string& id);

    void sieved(Sieve sieve);

    void close();

private:
    std::shared_ptr<Held> held_;
};

}
