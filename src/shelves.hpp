#pragma once

#include <filesystem>
#include <cstddef>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "talcite/column.hpp"
#include "talcite/event.hpp"
#include "talcite/list.hpp"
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
    [[nodiscard]] std::optional<std::size_t> current() const;

    void edited();

    void listed();

    std::vector<shelf::Library> draft_;
    std::shared_ptr<talcite::ui::Column> rows_;
    std::shared_ptr<talcite::ui::List> table_;
    Hooks row_hooks_;
};

}
