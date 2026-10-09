#pragma once

#include <memory>
#include <optional>
#include <string>

#include "talcite/form.hpp"
#include "talcite/picture.hpp"
#include "talcite/seam.hpp"
#include "twa/plan.hpp"

namespace twa::ui {

[[nodiscard]] std::string reported(const shelf::Plan& plan);

class PlanDialog : public talcite::ui::Form {
public:
    explicit PlanDialog(shelf::Plan plan, std::optional<shelf::Search> search = {},
                        talcite::Seam<talcite::ImageProvider> images = {});

    ~PlanDialog() override;

    [[nodiscard]] std::optional<shelf::Plan> chosen() const;

    [[nodiscard]] const shelf::Plan& plan() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
