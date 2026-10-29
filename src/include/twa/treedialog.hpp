#pragma once

#include <filesystem>
#include <memory>
#include <optional>

#include "talcite/dialog.hpp"
#include "talcite/event.hpp"
#include "twa/hooked.hpp"
#include "twa/treeview.hpp"

namespace twa::ui {

class TreeDialog : public Hooked<talcite::ui::Dialog> {
public:
    explicit TreeDialog(std::shared_ptr<TreeView> view);

    TreeDialog(std::shared_ptr<TreeView> view, std::filesystem::path rest);

    [[nodiscard]] const std::shared_ptr<TreeView>& view() const { return view_; }

    [[nodiscard]] bool choosing() const { return choosing_; }

    [[nodiscard]] const std::optional<std::filesystem::path>& chosen() const { return chosen_; }

protected:
    [[nodiscard]] talcite::ui::Area seat(talcite::ui::Size given) const override;

    bool handle(talcite::ui::KeyEvent& what) override;

private:
    void choose(std::filesystem::path folder);

    std::shared_ptr<TreeView> view_;
    std::optional<std::filesystem::path> chosen_;
    bool choosing_ = false;
};

}
