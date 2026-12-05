#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "tal/action.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"
#include "tal/window.hpp"

#include "card.hpp"
#include "incoming.hpp"
#include "itemforms.hpp"
#include "library.hpp"
#include "operations.hpp"
#include "shelving.hpp"
#include "stepping.hpp"
#include "vetting.hpp"
#include "view.hpp"

namespace twa {

[[nodiscard]] std::vector<TidyStep> planned(const tal::Path& root, const tal::Path& where, bool foldered, const Recognized& known);

[[nodiscard]] std::vector<std::size_t> ranked(const Consulted& said);

[[nodiscard]] std::string evidence_said(const Clues& clues, const Candidate& candidate, const Weighing& weighing);

[[nodiscard]] std::optional<Recognized> retitled(const tal::Path& root, const Library& library, const tal::Path& where, bool foldered, Recognized known, const std::string& given, int now);

struct TitleGiven : tal::Event {
    explicit TitleGiven(std::string typed) : text(std::move(typed)) {}

    std::string text;
};

class TitleForm : public tal::Form {
public:
    explicit TitleForm(std::string name, std::string typed = {}, bool returning = false);

    [[nodiscard]] tal::Field& field() const { return *field_; }

    [[nodiscard]] const std::string& name() const { return name_; }

    void refused(std::string why);

    void focused();

private:
    std::string name_;
    tal::Field* field_ = nullptr;
    tal::Label* note_ = nullptr;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> cancel_;
    tal::Hook standing_;
    tal::Hooks heard_;
};

}
