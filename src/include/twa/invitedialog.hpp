#pragma once

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include "talcite/form.hpp"
#include "twa/hooked.hpp"
#include "twa/invitation.hpp"

namespace twa::ui {

class InviteDialog : public Hooked<talcite::ui::Form> {
public:
    InviteDialog(std::vector<std::filesystem::path> scope, std::chrono::sys_seconds now);

    ~InviteDialog() override;

    [[nodiscard]] std::optional<share::Proposal> proposal() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
