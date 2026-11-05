#pragma once

#include <cstdint>
#include <optional>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "talcite/clipboard.hpp"
#include "talcite/form.hpp"
#include "talcite/seam.hpp"
#include "twa/hooked.hpp"
#include "twa/invitation.hpp"

namespace twa::ui {

struct Invited {
    std::string key;
    std::vector<std::filesystem::path> scope;
    share::Limits limits;
};

struct Reach {
    std::vector<std::string> near;
    std::vector<std::string> far;
    bool known = false;
    bool shared = false;
    bool door = false;
    std::optional<std::uint16_t> taken{};
    std::optional<std::uint16_t> fixed{};
};

class KeyDialog : public Hooked<talcite::ui::Form> {
public:
    KeyDialog(Invited invited, Reach reach, talcite::Seam<talcite::Clipboard> clipboard);

    ~KeyDialog() override;

    [[nodiscard]] std::string message() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
