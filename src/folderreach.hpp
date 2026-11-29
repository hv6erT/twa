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

namespace twa {

class Places {
public:
    [[nodiscard]] const std::vector<tal::fs::Share>& all() const { return kept_; }

    bool add(tal::fs::Share one);

    bool remove(const tal::fs::Share& one);

    [[nodiscard]] bool holds(const tal::fs::Share& one) const;

    [[nodiscard]] tal::json::Value saved() const;

    void read(const tal::json::Value& record);

private:
    std::vector<tal::fs::Share> kept_;
};

struct Place {
    enum class Kind { heading, share, server, adding };

    Kind kind = Kind::heading;
    std::string text;
    tal::fs::Share share{};
    bool connected = false;
};

enum class Login { twa, system };

struct Reaching {
    enum class Stage { none, asking, connecting, failed, offline };

    Stage stage = Stage::none;
    std::string address{};
    tal::fs::Share share{};
    tal::Kind kind = tal::Kind::other;
    std::string why{};
};

struct LoginAnswered : tal::Event {
    explicit LoginAnswered(std::string why = {}) : refused(std::move(why)) {}

    std::string refused;
};

struct LoginWanted : tal::Event {
    LoginWanted(tal::fs::Share wanted, bool system_one) : share(std::move(wanted)), system(system_one) {}

    tal::fs::Share share;
    bool system;
};

struct Reached : tal::Event {
    explicit Reached(tal::Path into) : path(std::move(into)) {}

    tal::Path path;
};

class FolderReach {
public:
    explicit FolderReach(tal::Port<tal::fs::Files> files);

    FolderReach(const FolderReach&) = delete;
    FolderReach& operator=(const FolderReach&) = delete;

    [[nodiscard]] const Reaching& reaching() const { return reaching_; }

    void stand(Reaching now) { reaching_ = std::move(now); }

    void left();

    [[nodiscard]] Login login() const { return login_; }

    void login(Login how) { login_ = how; }

    void places(std::shared_ptr<Places> kept) { kept_ = std::move(kept); }

    [[nodiscard]] std::vector<Place> networked(const std::vector<tal::fs::Connection>& connections) const;

    void reach(tal::fs::Share one);

    void relogin();

    void log_in(std::string user, std::string password, bool remember);

    void unreached();

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    void asked_login(bool again);

    [[nodiscard]] tal::Task<void> joined(tal::fs::Share one, bool again, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> logging_in(tal::fs::Share one, std::string user, std::string password, bool remember, std::uint64_t generation);

    void restated() const;

    tal::Port<tal::fs::Files> files_;
    Reaching reaching_;
    Login login_ = Login::twa;
    std::shared_ptr<Places> kept_;
    std::uint64_t generation_ = 0;
    tal::Bell bell_;
    tal::Scope reaches_;
};

}
