#pragma once

#include <atomic>
#include <memory>
#include <string>

#include "talcite/gauge.hpp"
#include "talcite/span.hpp"
#include "talcite/timer.hpp"
#include "twa/plan.hpp"

namespace twa::ui {

class Tallied : public talcite::ui::Gauge {
public:
    Tallied(int wide, std::shared_ptr<shelf::Tally> tally);

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

private:
    std::shared_ptr<shelf::Tally> tally_;
    talcite::ui::Timer beat_;
};

class Counted : public talcite::ui::Span {
public:
    Counted(std::shared_ptr<shelf::Tally> tally, const char* key, std::shared_ptr<const std::atomic<bool>> over = {},
            std::string after = {}, const char* section = "plan");

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

private:
    [[nodiscard]] std::string said(std::size_t done) const;

    std::shared_ptr<shelf::Tally> tally_;
    const char* key_;
    const char* section_;
    std::shared_ptr<const std::atomic<bool>> over_;
    std::string after_;
    talcite::ui::Timer beat_;
};

[[nodiscard]] std::string dotted(const std::string& caption, int phase);

class CaptionedBar : public talcite::ui::Node {
public:
    CaptionedBar(std::shared_ptr<Counted> caption, std::shared_ptr<shelf::Tally> tally);

    [[nodiscard]] int capacity() const override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

private:
    [[nodiscard]] bool beside(int wide) const;

    std::shared_ptr<Counted> caption_;
    std::shared_ptr<Tallied> bar_;
};

}
