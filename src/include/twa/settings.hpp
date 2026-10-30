#pragma once

#include <filesystem>

#include "talcite/promise.hpp"
#include "twa/store.hpp"

namespace twa {

class Settings : public Store {
public:
    Settings();

    explicit Settings(std::filesystem::path where);

    ~Settings();

    [[nodiscard]] talcite::Promise<void> read();

    [[nodiscard]] bool damaged() const;

    [[nodiscard]] talcite::Promise<void> repair();

    [[nodiscard]] talcite::Promise<void> restore();

    [[nodiscard]] talcite::Promise<void> write() const;

    [[nodiscard]] const std::filesystem::path& where() const;

private:
    bool damaged_ = false;
};

[[nodiscard]] bool revised(Store& settings);

}
