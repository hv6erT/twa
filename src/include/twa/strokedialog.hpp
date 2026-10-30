#pragma once

#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include "talcite/form.hpp"
#include "twa/gesture.hpp"
#include "twa/hooked.hpp"
#include "twa/shortcuts.hpp"

namespace twa::ui {

inline constexpr std::chrono::milliseconds stroke_pause{1500};

template <typename Action>
class StrokeDialog : public Hooked<talcite::ui::Form> {
public:
    struct Answer {
        std::optional<Chord> chord;
        std::optional<Gesture> gesture;
        bool replacing = false;
    };

    StrokeDialog(Action act, Keys<Action> keys);

    ~StrokeDialog() override;

    [[nodiscard]] std::optional<Answer> answer() const;

    [[nodiscard]] std::string recorded() const;

    void begin();

private:
    struct Held;

    void caught();

    std::unique_ptr<Held> kept_;
};

}
