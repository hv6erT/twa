#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "tal/action.hpp"
#include "tal/archive.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/window.hpp"

#include "segments.hpp"

namespace twa {

struct LockGiven : tal::Event {
    explicit LockGiven(tal::archive::Lock given) : lock(std::move(given)) {}

    tal::archive::Lock lock;
};

class LockForm : public tal::Form {
public:
    LockForm(std::string archive, std::string held, std::vector<tal::archive::Encryption> ways, bool hides_names);

    [[nodiscard]] Segments& way() const { return *way_; }

    [[nodiscard]] tal::Tick* hiding() const { return hiding_; }

    [[nodiscard]] tal::Field& password() const { return *password_; }

    [[nodiscard]] tal::Field& again() const { return *again_; }

    void focus_first();

private:
    void weigh();

    void say_way();

    void give();

    std::vector<tal::archive::Encryption> ways_;
    Segments* way_ = nullptr;
    tal::Label* way_note_ = nullptr;
    tal::Tick* hiding_ = nullptr;
    tal::Field* password_ = nullptr;
    tal::Field* again_ = nullptr;
    tal::Label* note_ = nullptr;
    std::shared_ptr<tal::Action> hide_;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> show_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Hook standing_;
    tal::Hooks heard_;
};

}
