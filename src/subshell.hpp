#pragma once

#include <deque>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/child.hpp"
#include "talcite/event.hpp"
#include "talcite/modal.hpp"
#include "talcite/promise.hpp"
#include "talcite/terminal.hpp"
#include "twa/hooked.hpp"
#include "twa/panels.hpp"
#include "dock.hpp"
#include "shells.hpp"

namespace twa::ui {

class Panels::Subshell {
public:
    explicit Subshell(Panels& panels);

    ~Subshell();

    Subshell(const Subshell&) = delete;
    Subshell& operator=(const Subshell&) = delete;
    Subshell(Subshell&&) = delete;
    Subshell& operator=(Subshell&&) = delete;

    [[nodiscard]] const std::shared_ptr<Dock>& dock() const { return dock_; }

    void open(std::filesystem::path where);

    [[nodiscard]] bool here() const;

    [[nodiscard]] bool busy() const;

    [[nodiscard]] bool holds() const;

    [[nodiscard]] bool whole() const;

    [[nodiscard]] std::optional<std::filesystem::path> folder() const;

    void run(std::string line, std::filesystem::path where);

    void launch(talcite::Command what);

    void toggle();

    void lend();

    void followed();

    void tuned();

    [[nodiscard]] bool foreseen(const talcite::ui::KeyEvent& what);

    void framed();

    [[nodiscard]] talcite::Promise<void> parted();

private:
    struct Input {
        std::string line;
        std::filesystem::path folder;
        std::optional<talcite::Command> command;

        [[nodiscard]] bool step() const { return line.empty() && !command; }
    };

    void started(Shell made);

    void ended(const talcite::Exit& exit);

    void marked(const talcite::ui::ShellMark& mark);

    void moved(const std::string& folder);

    void switched(bool alternate);

    void sent(Input one);

    void pump();

    void aim(std::filesystem::path where);

    void lent();

    void widen(bool automatic);

    void narrow();

    void settled();

    void pressed(talcite::ui::Key key);

    [[nodiscard]] bool pane() const;

    [[nodiscard]] bool integrated() const;

    [[nodiscard]] bool following() const;

    [[nodiscard]] bool ours(const talcite::ui::Event& what) const;

    [[nodiscard]] bool caught(Act act, talcite::ui::Key key, bool first) const;

    Panels& panels_;
    std::shared_ptr<Dock> dock_;
    std::shared_ptr<talcite::ui::Modal> whole_;
    std::shared_ptr<talcite::ui::Terminal> terminal_;
    std::optional<Shell> shell_;
    std::optional<talcite::Promise<void>> preparing_;
    std::vector<talcite::Promise<void>> aims_;
    std::vector<talcite::Promise<void>> dismissals_;
    std::deque<Input> inbox_;
    std::deque<std::filesystem::path> expected_;
    std::filesystem::path folder_;
    std::filesystem::path aimed_;
    bool fallback_ = false;
    bool steering_ = false;
    bool stepped_ = false;
    bool prompting_ = false;
    bool ready_ = false;
    bool lent_ = false;
    bool ran_ = false;
    bool automatic_ = false;
    bool owed_ = false;
    Hooks heard_;
    std::shared_ptr<int> life_ = std::make_shared<int>(0);
};

}
