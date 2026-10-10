#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/form.hpp"
#include "talcite/fs.hpp"
#include "talcite/promise.hpp"
#include "twa/panels.hpp"

namespace twa::ui {

struct Meter {
    std::optional<talcite::Promise<void>> now;
    std::size_t at = 0;
    std::size_t many = 0;
    std::string name;
};

class Panels::Batch : public std::enable_shared_from_this<Panels::Batch> {
public:
    enum class Action : std::uint8_t { copy, move, erase };


    [[nodiscard]] static const char* key(Action one);

    static void start(Panels& panels, Action action, std::vector<std::filesystem::path> these,
                      std::filesystem::path to, std::shared_ptr<Panel> from = {});

    Batch(Panels& panels, Action action, std::vector<std::filesystem::path> these, std::filesystem::path to,
          std::shared_ptr<Panel> from = {});

private:
    enum class Told : std::uint8_t { ask, always, never };

    struct Looked {
        talcite::fs::Entry mine;
        talcite::fs::Entry theirs;
        bool same = false;
    };

    void opened();

    void aborted();

    void step();

    void act(std::filesystem::path from, std::filesystem::path to, talcite::fs::Conflict how);

    void clashed(const Looked& looked);

    void troubled(const std::filesystem::path& where, const std::string& why);

    void finish();

    Panels& panels_;
    std::shared_ptr<Panel> panel_;
    Action action_;
    std::vector<std::filesystem::path> these_;
    std::filesystem::path from_;
    std::filesystem::path to_;
    bool into_ = false;
    bool once_ = false;
    std::size_t at_ = 0;
    Told clash_ = Told::ask;
    Told failing_ = Told::ask;
    std::shared_ptr<Meter> meter_ = std::make_shared<Meter>();
    std::weak_ptr<talcite::ui::Form> window_;
    bool over_ = false;
};

}
