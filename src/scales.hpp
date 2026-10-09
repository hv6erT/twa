#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

#include "talcite/promise.hpp"
#include "twa/panel.hpp"
#include "twa/panels.hpp"

namespace twa::ui {

class Panels::Scales : public std::enable_shared_from_this<Panels::Scales> {
public:
    static constexpr std::size_t most = 4;

    Scales(const std::shared_ptr<Panel>& panel, std::vector<std::filesystem::path> folders);

    ~Scales();

    Scales(const Scales&) = delete;
    Scales& operator=(const Scales&) = delete;
    Scales(Scales&&) = delete;
    Scales& operator=(Scales&&) = delete;

    void start();

private:
    struct Pan {
        talcite::Promise<void> promise;
        std::shared_ptr<bool> done;
    };

    void freed();

    std::weak_ptr<Panel> panel_;
    std::vector<std::filesystem::path> folders_;
    std::size_t next_ = 0;
    std::size_t busy_ = 0;
    std::vector<Pan> pans_;
};

}
