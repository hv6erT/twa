#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/column.hpp"
#include "talcite/table.hpp"
#include "twa/layout.hpp"

namespace twa::ui {

struct Record {
    std::string id;
    talcite::ui::TableRow row;
};

class Records : public talcite::ui::Column {
public:
    Records(std::vector<talcite::ui::TableColumn> columns, std::size_t lines);

    void listed(std::vector<Record> given);

    void seek(std::string_view id);

    void which(std::size_t at);

    [[nodiscard]] std::optional<std::size_t> which() const;

    void line(std::size_t at, const std::string& text);

private:
    std::vector<talcite::ui::TableColumn> columns_;
    std::shared_ptr<talcite::ui::Table> table_;
    std::shared_ptr<std::vector<talcite::ui::TableRow>> rows_ = std::make_shared<std::vector<talcite::ui::TableRow>>();
    std::vector<std::string> ids_;
    std::vector<std::shared_ptr<HintStatus>> lines_;
};

}
