#pragma once

#include <filesystem>

#include "talcite/promise.hpp"
#include "twa/store.hpp"

namespace twa {

class Session : public Store {
public:
    Session();

    explicit Session(std::filesystem::path where);

    ~Session();

    [[nodiscard]] talcite::Promise<void> read();

    [[nodiscard]] talcite::Promise<void> write() const;

    [[nodiscard]] const std::filesystem::path& where() const;
};

}
