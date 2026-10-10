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

    virtual void friended() = 0;

protected:
    Kith() = default;
};

class Circle {
public:
    struct Held;

    Circle(Kith& kith, Taking how, codecs::Json json, Pace pace, talcite::Loop& loop);

    void synced(const std::vector<Friend>& all);

    void called(const std::string& id);

    void farewell(Friend gone);

    [[nodiscard]] talcite::Promise<std::vector<Shared>> surveyed(Friend known, std::string box);

    [[nodiscard]] talcite::Promise<void> told(Friend known, talcite::json::Object head);

    [[nodiscard]] bool working() const;

    void close();

private:
    std::shared_ptr<Held> held_;
};

}
