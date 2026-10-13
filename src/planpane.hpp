#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>

#include "talcite/event.hpp"
#include "talcite/picture.hpp"
#include "talcite/row.hpp"
#include "talcite/seam.hpp"
#include "twa/plan.hpp"

#include "planrows.hpp"

namespace twa::ui {

class DetailedEvent : public talcite::ui::Event {};

class PlanPane : public talcite::ui::Row {
public:
    PlanPane(std::optional<shelf::Search> search, talcite::Seam<talcite::ImageProvider> images);

    ~PlanPane() override;

    void pictorial(bool given);

    [[nodiscard]] int rows() const;

    [[nodiscard]] const std::map<std::string, shelf::Candidate>& details() const;

    void told(const Looks& looks, const std::optional<twa::ui::Line>& line, bool widening);

    void said(std::string text);

private:
    struct Kept;

    [[nodiscard]] bool roomy() const;

    void outlined_now(const shelf::Candidate* one, bool choice, bool widening);

    void pictured_now(const shelf::Candidate* one, bool choice);

    std::unique_ptr<Kept> kept_;
};

}
