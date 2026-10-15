#pragma once

#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "twa/hooked.hpp"
#include "twa/setting.hpp"
#include "twa/shelf.hpp"

namespace twa::ui {

class ShelfEvent : public talcite::ui::Event {
public:
    explicit ShelfEvent(std::filesystem::path root) : root_(std::move(root)) {}

    [[nodiscard]] const std::filesystem::path& root() const { return root_; }

private:
    std::filesystem::path root_;
};

class Shelves : public Knob {
public:
    explicit Shelves(const Settings& from);

    void apply(Settings& into) const override;

    void revert(const Settings& from) override;

private:
    void listed();

    std::vector<shelf::Library> draft_;
    std::shared_ptr<talcite::ui::Column> rows_;
    Hooks row_hooks_;
};

}
