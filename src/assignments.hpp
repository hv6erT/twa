#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "talcite/button.hpp"
#include "talcite/column.hpp"
#include "talcite/row.hpp"
#include "talcite/span.hpp"
#include "twa/programs.hpp"
#include "twa/setting.hpp"

namespace twa::ui {

class Assignments : public Knob {
public:
    explicit Assignments(const Settings& settings);

    void apply(Settings& into) const override;

    void revert(const Settings& from) override;

    [[nodiscard]] std::string hint() const override;

    [[nodiscard]] const std::vector<Program>& draft() const { return draft_; }

    void chosen(Program one);

private:
    struct Line {
        std::shared_ptr<talcite::ui::Row> row;
        std::shared_ptr<talcite::ui::Span> extension;
        std::shared_ptr<talcite::ui::Span> program;
        std::shared_ptr<talcite::ui::Button> change;
        std::shared_ptr<talcite::ui::Button> remove;
    };

    void refreshed();

    void removed(std::size_t at);

    void adding(const std::string& typed, bool wrong);

    std::vector<Program> draft_;
    std::vector<Line> lines_;
    std::shared_ptr<talcite::ui::Column> rows_;
    std::shared_ptr<talcite::ui::Span> none_;
    std::shared_ptr<talcite::ui::Row> adds_;
    std::shared_ptr<talcite::ui::Button> add_;
    int extensions_wide_ = 0;
    int programs_wide_ = 0;
};

}
