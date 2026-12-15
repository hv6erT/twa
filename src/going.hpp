#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/action.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/model.hpp"
#include "tal/port.hpp"
#include "tal/share.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"
#include "tal/window.hpp"

namespace twa {

struct Completion {
    std::string text;
    std::string note;
};

struct GoChosen : tal::Event {
    explicit GoChosen(std::string typed) : text(std::move(typed)) {}

    std::string text;
};

[[nodiscard]] std::optional<tal::fs::Share> share_of(const std::string& typed);

class GoForm : public tal::Form {
public:
    GoForm(tal::Port<tal::fs::Files> files, std::string start, bool adding);

    [[nodiscard]] tal::Field& field() const { return *field_; }

    [[nodiscard]] const std::vector<Completion>& suggestions() const { return suggestions_; }

    [[nodiscard]] tal::Table& list() const { return *list_; }

    [[nodiscard]] bool adding() const { return adding_; }

    void refuse(std::string why);

    void focus_first();

private:
    class Rows;

    void take_typed();

    void complete();

    [[nodiscard]] tal::Task<void> suggest(std::string typed, std::uint64_t generation);

    tal::Port<tal::fs::Files> files_;
    bool adding_;
    std::vector<Completion> suggestions_;
    std::shared_ptr<Rows> rows_;
    tal::Field* field_ = nullptr;
    tal::Table* list_ = nullptr;
    tal::Label* note_ = nullptr;
    tal::Label* trouble_ = nullptr;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> cancel_;
    std::uint64_t generation_ = 0;
    tal::Scope works_;
    tal::Hook standing_;
    tal::Hooks heard_;
};

}
