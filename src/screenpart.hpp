#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/window.hpp"

#include "folder.hpp"
#include "operations.hpp"
#include "tree.hpp"
#include "workspace.hpp"

namespace twa {

struct WindowWanted : tal::Event {
    explicit WindowWanted(std::shared_ptr<tal::Window> one) : window(std::move(one)) {}

    std::shared_ptr<tal::Window> window;
    bool opened = false;
};

struct ArrivalAsked : tal::Event {
    ArrivalAsked(Operation::Kind how, tal::Port<tal::fs::Files> on, std::vector<tal::fs::Entry> which, tal::Path into)
        : kind(how), files(std::move(on)), entries(std::move(which)), to(std::move(into)) {}

    Operation::Kind kind;
    tal::Port<tal::fs::Files> files;
    std::vector<tal::fs::Entry> entries;
    tal::Path to;
};

[[nodiscard]] std::string shown_name(const tal::Path& one);

class ScreenPart {
public:
    explicit ScreenPart(Workspace& workspace) : workspace_(workspace) {}

    ScreenPart(const ScreenPart&) = delete;
    ScreenPart& operator=(const ScreenPart&) = delete;

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

protected:
    ~ScreenPart() = default;

    bool open_window(std::shared_ptr<tal::Window> window) const;

    void tell(tal::Event& one) const { bell_.ring(one); }

    [[nodiscard]] FolderCard* folder_card() const;

    [[nodiscard]] TreeCard* tree_card() const;

    Workspace& workspace_;
    tal::Hooks hooks_;
    tal::Scope works_;

private:
    tal::Bell bell_;
};

}
