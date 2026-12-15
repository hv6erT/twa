#pragma once

#include <memory>
#include <optional>
#include <string>

#include "tal/clipboard.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/json.hpp"
#include "tal/layout.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/process.hpp"
#include "tal/terminal.hpp"

#include "card.hpp"
#include "view.hpp"

namespace twa {

class ConsoleCard : public Card {
public:
    ConsoleCard(tal::Command command, std::string name, tal::Port<tal::Processes> processes = {}, tal::Port<tal::Clipboard> clipboard = {}, bool shell = false);

    ~ConsoleCard() override;

    [[nodiscard]] std::string kind() const override { return "console"; }

    [[nodiscard]] std::string title() const override { return name_; }

    [[nodiscard]] bool programmed() const override { return false; }

    [[nodiscard]] tal::json::Value saved() const override;

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] bool lasting() const override { return false; }

    [[nodiscard]] bool busy() const override;

    void run();

    void run_again();

    void close();

    [[nodiscard]] bool shell() const { return shell_; }

    [[nodiscard]] const std::shared_ptr<tal::Terminal>& terminal() const { return terminal_; }

    [[nodiscard]] const std::optional<tal::Exit>& exit() const { return exit_; }

private:
    void take_terminal();

    tal::Command command_;
    std::string name_;
    tal::Port<tal::Processes> processes_;
    tal::Port<tal::Clipboard> clipboard_;
    bool shell_ = false;
    std::shared_ptr<tal::Terminal> terminal_;
    std::optional<tal::Exit> exit_;
    tal::Hook finished_;
};

[[nodiscard]] std::string described(const tal::Exit& exit, bool shell = false);

[[nodiscard]] tal::Path system_shell();

class ConsoleView : public View {
public:
    explicit ConsoleView(std::shared_ptr<ConsoleCard> card);

    [[nodiscard]] ConsoleCard& console() const;

    void focus_in() override;

    [[nodiscard]] tal::Label* status() const { return status_; }

private:
    void show_state();

    void answer_key(tal::KeyEvent& what);

    tal::Column* column_ = nullptr;
    tal::Label* status_ = nullptr;
    bool focusing_ = false;
    tal::Hook placed_;
    tal::Hooks hooks_;
};

}
