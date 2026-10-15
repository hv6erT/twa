#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include "talcite/form.hpp"
#include "twa/history.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

class HistoryDialog : public Hooked<talcite::ui::Form> {
public:
    HistoryDialog(std::vector<shelf::Entry> entries, std::filesystem::path root);

    ~HistoryDialog() override;

    [[nodiscard]] std::optional<std::uint64_t> reverting() const;

    [[nodiscard]] std::optional<std::uint64_t> returning() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
