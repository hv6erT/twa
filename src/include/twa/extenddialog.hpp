#pragma once

#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include "talcite/form.hpp"
#include "twa/hooked.hpp"

namespace twa::ui {

class ExtendDialog : public Hooked<talcite::ui::Form> {
public:
    ExtendDialog(const std::string& name, std::optional<std::chrono::sys_seconds> until, std::chrono::sys_seconds now);

    ~ExtendDialog() override;

    [[nodiscard]] std::optional<std::optional<std::chrono::sys_seconds>> until() const;

    void ready();

private:
    struct Held;

    std::unique_ptr<Held> kept_;
};

}
