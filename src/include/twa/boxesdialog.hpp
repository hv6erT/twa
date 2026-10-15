#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/form.hpp"
#include "twa/box.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

struct FriendBox {
    share::Box box;
    std::string friend_name;
};

class BoxesDialog : public Hooked<talcite::ui::Form> {
public:
    struct Answer {
        enum class Act : std::uint8_t { offer, accept, sync, close };

        Act act = Act::offer;
        std::string id;
    };

    explicit BoxesDialog(std::vector<FriendBox> boxes, std::optional<std::string> cursor = {});

    ~BoxesDialog() override;

    void refreshed(std::vector<FriendBox> boxes);

    [[nodiscard]] std::optional<Answer> answer() const;

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

[[nodiscard]] std::vector<share::Box> boxes_of(const talcite::json::Value* list);

}
