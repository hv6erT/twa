#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <string>

#include "talcite/form.hpp"
#include "talcite/picture.hpp"
#include "talcite/seam.hpp"
#include "twa/hooked.hpp"
#include "twa/plan.hpp"

namespace twa::ui {

[[nodiscard]] std::string reported(const shelf::Plan& plan);

class PlanDialog : public Hooked<talcite::ui::Form> {
public:
    explicit PlanDialog(shelf::Plan plan, std::optional<shelf::Search> search = {},
                        talcite::Seam<talcite::ImageProvider> images = {});

    ~PlanDialog() override;

    [[nodiscard]] std::optional<shelf::Plan> chosen() const;

    [[nodiscard]] const shelf::Plan& plan() const;

    void stays();

    void founded();

    void matching(std::shared_ptr<shelf::Tally> tally);

    void matched(shelf::Plan plan);

    void running(std::shared_ptr<shelf::Tally> tally, std::shared_ptr<const std::atomic<bool>> over);

    void finished(std::string said);

    void keep_in_phase(talcite::ui::Hook one);

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
