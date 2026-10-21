#pragma once

#include <memory>

#include "talcite/dialog.hpp"
#include "talcite/event.hpp"
#include "twa/hooked.hpp"
#include "twa/treeview.hpp"

namespace twa::ui {

class TreeDialog : public Hooked<talcite::ui::Dialog> {
public:
    explicit TreeDialog(std::shared_ptr<TreeView> view);

    [[nodiscard]] const std::shared_ptr<TreeView>& view() const { return view_; }

protected:
    [[nodiscard]] talcite::ui::Area seat(talcite::ui::Size given) const override;

    bool handle(talcite::ui::KeyEvent& what) override;

private:
    std::shared_ptr<TreeView> view_;
};

}
