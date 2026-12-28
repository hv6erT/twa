#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/share.hpp"
#include "tal/task.hpp"
#include "tal/trouble.hpp"

#include "card.hpp"
#include "computer.hpp"

namespace twa {

enum class Login { twa, system };

struct Reaching {
    enum class Stage { none, asking, connecting, failed, offline };

    Stage stage = Stage::none;
    std::string address{};
    tal::fs::Share share{};
    tal::Kind kind = tal::Kind::other;
    std::string why{};
};

[[nodiscard]] std::string trouble_of(const Reaching& failed);

struct LoginAnswered : tal::Event {
    explicit LoginAnswered(std::string why = {}) : refused(std::move(why)) {}

    std::string refused;
};

struct LoginWanted : tal::Event {
    LoginWanted(tal::fs::Share wanted, bool system_one) : share(std::move(wanted)), system(system_one) {}

    tal::fs::Share share;
    bool system;
};

struct ReachBegun : tal::Event {};

struct Reached : tal::Event {
    explicit Reached(tal::Path into) : path(std::move(into)) {}

    tal::Path path;
};

class FolderReach;

struct LoginAsked : tal::Event {
    LoginAsked(std::weak_ptr<FolderReach> by, std::weak_ptr<Card> from, tal::fs::Share wanted, bool system_one)
        : reach(std::move(by)), card(std::move(from)), share(std::move(wanted)), system(system_one) {}

    std::weak_ptr<FolderReach> reach;
    std::weak_ptr<Card> card;
    tal::fs::Share share;
    bool system;
};

class FolderReach {
public:
    explicit FolderReach(tal::Port<tal::fs::Files> files);

    FolderReach(const FolderReach&) = delete;
    FolderReach& operator=(const FolderReach&) = delete;

    [[nodiscard]] const Reaching& reaching() const { return reaching_; }

    void set_reaching(Reaching now) { reaching_ = std::move(now); }

    void leave();

    [[nodiscard]] Login login() const { return login_; }

    void set_login(Login how) { login_ = how; }

    void set_places(std::shared_ptr<Places> kept) { kept_ = std::move(kept); }

    [[nodiscard]] const std::shared_ptr<Places>& places() const { return kept_; }

    void reach(tal::fs::Share one);

    void relogin();

    void log_in(std::string user, std::string password, bool remember);

    void give_up();

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    void ask_login(bool again);

    [[nodiscard]] tal::Task<void> join(tal::fs::Share one, bool again, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> connect(tal::fs::Share one, std::string user, std::string password, bool remember, std::uint64_t generation);

    void tell_restated() const;

    tal::Port<tal::fs::Files> files_;
    Reaching reaching_;
    Login login_ = Login::twa;
    std::shared_ptr<Places> kept_;
    std::uint64_t generation_ = 0;
    tal::Bell bell_;
    tal::Scope reaches_;
};

}
