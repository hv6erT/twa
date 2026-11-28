#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/image.hpp"
#include "tal/json.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"

#include "card.hpp"
#include "view.hpp"

namespace twa {

enum class Licence { twa, tal };

struct LicenceAsked : tal::Event {
    explicit LicenceAsked(Licence which) : licence(which) {}

    Licence licence;
};

[[nodiscard]] std::string_view licence_text(Licence which);

[[nodiscard]] std::string system_named();

class AboutCard : public Card {
public:
    struct Line {
        std::string text;
        std::string note{};
        bool heading = false;
        std::optional<Licence> licence{};
        bool copied = false;
    };

    AboutCard(tal::Port<tal::Clipboard> clipboard, tal::Path settings);

    [[nodiscard]] std::string kind() const override { return "about"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return true; }

    [[nodiscard]] bool lasting() const override { return false; }

    [[nodiscard]] tal::json::Value saved() const override { return recorded(); }

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] const std::vector<Line>& lines() const { return lines_; }

    [[nodiscard]] std::string copy_text() const;

    void picked(std::size_t row);

    void copy();

    [[nodiscard]] std::optional<bool> copied() const { return copied_; }

private:
    [[nodiscard]] tal::Task<void> copying(std::string text);

    tal::Port<tal::Clipboard> clipboard_;
    std::vector<Line> lines_;
    std::optional<bool> copied_;
    tal::Scope works_;
};

class AboutView : public View {
public:
    explicit AboutView(std::shared_ptr<AboutCard> card);

    void focus_in() override;

    [[nodiscard]] tal::Table& table() const { return *table_; }

    [[nodiscard]] tal::Image& logo() const { return *logo_; }

private:
    class Rows;

    [[nodiscard]] AboutCard& about_card() const;

    void shown();

    std::shared_ptr<Rows> rows_;
    tal::Table* table_ = nullptr;
    tal::Image* logo_ = nullptr;
    tal::Label* hint_ = nullptr;
    tal::Hooks hooks_;
};

class LicenceCard : public Card {
public:
    explicit LicenceCard(Licence which);

    [[nodiscard]] std::string kind() const override { return "licence"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return true; }

    [[nodiscard]] bool lasting() const override { return false; }

    [[nodiscard]] tal::json::Value saved() const override { return recorded(); }

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] Licence licence() const { return licence_; }

private:
    Licence licence_;
};

class LicenceView : public View {
public:
    explicit LicenceView(std::shared_ptr<LicenceCard> card);

    void focus_in() override;

    [[nodiscard]] tal::Table& table() const { return *table_; }

private:
    class Lines;

    tal::Table* table_ = nullptr;
};

}
