#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/form.hpp"
#include "twa/hooked.hpp"
#include "twa/invitation.hpp"

namespace twa::ui {

struct Accepted {
    share::Code code;
    std::string reaches;
    std::filesystem::path library;
    bool befriend = false;
};

class AcceptDialog : public Hooked<talcite::ui::Form> {
public:
    explicit AcceptDialog(std::vector<std::filesystem::path> libraries);

    ~AcceptDialog() override;

    [[nodiscard]] std::optional<Accepted> accepted() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
