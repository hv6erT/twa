#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/enabledmixin.hpp"
#include "talcite/event.hpp"
#include "talcite/field.hpp"
#include "talcite/form.hpp"
#include "talcite/list.hpp"
#include "talcite/node.hpp"
#include "talcite/view.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

class Chooser : public talcite::ui::EnabledMixin<talcite::ui::Node> {
public:
    Chooser();

    [[nodiscard]] const std::vector<std::string>& names() const { return names_; }

    void names(std::vector<std::string> given);

    [[nodiscard]] std::string shown(int room) const;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

    [[nodiscard]] int capacity() const override;

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

    bool handle(talcite::ui::KeyEvent& what) override;

    bool handle(talcite::ui::ClickEvent& what) override;

private:
    std::vector<std::string> names_;
};

struct Pick {
    std::string value;
    std::string label;
    bool on = false;
};

class Picker : public Hooked<talcite::ui::Form> {
public:
    Picker(std::string title, std::vector<Pick> picks, bool open);

    [[nodiscard]] const std::vector<Pick>& picks() const { return picks_; }

    [[nodiscard]] const std::optional<std::vector<std::string>>& chosen() const { return chosen_; }

    void toggled(std::size_t at);

    void moved(int by);

    void added(const std::string& text);

protected:
    bool handle(talcite::ui::KeyEvent& what) override;

private:
    [[nodiscard]] bool listing() const;

    void shown(std::size_t at);

    std::vector<Pick> picks_;
    std::shared_ptr<talcite::ui::List> list_;
    std::shared_ptr<talcite::ui::Field> adding_;
    std::optional<std::vector<std::string>> chosen_;
};

[[nodiscard]] std::shared_ptr<Picker> picked_over(talcite::ui::Node& near, std::string title, std::vector<Pick> picks, bool open);

}
