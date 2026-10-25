#pragma once

#include <memory>

#include "talcite/modals.hpp"
#include "twa/draft.hpp"
#include "twa/finddialog.hpp"

namespace twa::ui {

class Finder {
public:
    explicit Finder(std::shared_ptr<talcite::ui::Modals> modals);

    void search(const std::shared_ptr<Draft>& draft, FindDialog::Mode mode);

    void repeat(const std::shared_ptr<Draft>& draft);

    void jump(const std::shared_ptr<Draft>& draft);

private:
    bool found(Draft& draft, const Sought& how);

    std::shared_ptr<talcite::ui::Modals> modals_;
    Sought sought_;
};

}
