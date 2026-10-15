#pragma once

#include <memory>
#include <optional>
#include <string>

#include "talcite/form.hpp"
#include "twa/hooked.hpp"
#include "twa/invitation.hpp"

namespace twa::ui {

struct Asked {
    share::Code code;
    std::string reaches;
    std::string name;
};

class BefriendDialog : public Hooked<talcite::ui::Form> {
public:
    BefriendDialog();

    ~BefriendDialog() override;

    [[nodiscard]] std::optional<Asked> asked() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
