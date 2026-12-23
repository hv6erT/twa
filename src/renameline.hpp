#pragma once

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/action.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/layout.hpp"
#include "tal/window.hpp"

#include "folder.hpp"
#include "renaming.hpp"

namespace twa {

class RenameLine : public tal::Column {
public:
    RenameLine(std::shared_ptr<FolderCard> card, int width);

    enum class Entry { find, replacement, start, step, digits };

    [[nodiscard]] tal::Field& mask() const { return *mask_; }

    [[nodiscard]] tal::Field* field(Entry one) const { return fields_[static_cast<std::size_t>(one)]; }

    [[nodiscard]] tal::Select* casing(bool extension) const { return casings_[extension ? 1 : 0]; }

    [[nodiscard]] const std::string& summed() const { return *summed_->text; }

    [[nodiscard]] bool typing() const;

    void show();

private:
    void add_rules();

    void drop_rules();

    tal::Field& add_field(tal::Row& row, Entry one, std::string said, tal::Share share);

    void add_casing(tal::Row& row, bool extension);

    void take_rules();

    void take_key(tal::KeyEvent& what);

    void step_focus(bool back);

    void drop_list(std::optional<std::size_t> group = std::nullopt);

    std::shared_ptr<FolderCard> card_;
    int width_;
    tal::Field* mask_ = nullptr;
    tal::Label* summed_ = nullptr;
    FilterSwitch* more_ = nullptr;
    tal::Column* rules_ = nullptr;
    std::array<tal::Field*, 5> fields_{};
    std::array<tal::Select*, 2> casings_{};
    FilterSwitch* pattern_ = nullptr;
    FilterSwitch* cased_ = nullptr;
    std::shared_ptr<tal::Action> giving_;
    std::shared_ptr<tal::Node> gone_;
    bool focusing_ = true;
    tal::Hooks hooks_;
    tal::Hooks rules_hooks_;
    tal::Hooks list_hooks_;
    tal::Hooks spent_hooks_;
};

void drop_above(tal::Node& from, std::shared_ptr<tal::Window> list, int rows);

}
