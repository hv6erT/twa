#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include "talcite/gauge.hpp"
#include "talcite/span.hpp"
#include "twa/plan.hpp"

namespace twa::ui {

class Tallied : public talcite::ui::Gauge {
public:
    Tallied(int wide, std::shared_ptr<shelf::Tally> tally);

    [[nodiscard]] std::optional<std::chrono::milliseconds> due() const override;

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

private:
    std::shared_ptr<shelf::Tally> tally_;
};

class Counted : public talcite::ui::Span {
public:
    Counted(std::shared_ptr<shelf::Tally> tally, const char* key, std::shared_ptr<const std::atomic<bool>> over = {},
            std::string after = {}, const char* section = "plan");

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

private:
    [[nodiscard]] std::string said() const;

    std::shared_ptr<shelf::Tally> tally_;
    const char* key_;
    const char* section_;
    std::shared_ptr<const std::atomic<bool>> over_;
    std::string after_;
};

}
