#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "talcite/fs.hpp"
#include "talcite/gauge.hpp"
#include "talcite/node.hpp"
#include "talcite/promise.hpp"
#include "talcite/span.hpp"
#include "twa/panels.hpp"

namespace twa::ui {

enum class Operation : std::uint8_t { copy, move, erase };

struct Meter;

class Panels::Batch : public std::enable_shared_from_this<Panels::Batch> {
public:
    using Action = Operation;

    [[nodiscard]] static const char* key(Action one);

    static void start(Panels& panels, Action action, std::vector<std::filesystem::path> these,
                      std::filesystem::path to, std::shared_ptr<Panel> from = {});

    Batch(Panels& panels, Action action, std::vector<std::filesystem::path> these, std::filesystem::path to,
          std::shared_ptr<Panel> from = {});

    void begin(std::shared_ptr<Meter> meter);

    void aborted();

private:
    enum class Told : std::uint8_t { ask, always, never };

    struct Looked {
        talcite::fs::Entry mine;
        talcite::fs::Entry theirs;
        bool same = false;
    };

    void weigh();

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
    std::shared_ptr<Meter> meter_;
    std::optional<talcite::Promise<void>> weighing_;
    bool over_ = false;
};

struct Weight {
    std::uintmax_t bytes = 0;
    std::uintmax_t steps = 1;
};

struct Meter {
    std::optional<Operation> doing;
    std::optional<talcite::Promise<void>> now;
    std::size_t at = 0;
    std::size_t many = 0;
    std::vector<Weight> weights;
    std::size_t waiting = 0;
};

class Panels::Queue {
public:
    explicit Queue(Panels& panels);

    void add(std::shared_ptr<Batch> one);

    void ended();

    void halt();

    [[nodiscard]] bool busy() const { return running_ != nullptr; }

    [[nodiscard]] std::size_t waiting() const { return waiting_.size(); }

    [[nodiscard]] const std::shared_ptr<Meter>& meter() const { return meter_; }

private:
    void next();

    Panels& panels_;
    std::shared_ptr<Batch> running_;
    std::deque<std::shared_ptr<Batch>> waiting_;
    std::shared_ptr<Meter> meter_ = std::make_shared<Meter>();
};

class Underway : public talcite::ui::Node {
public:
    explicit Underway(std::shared_ptr<const Meter> meter);

    [[nodiscard]] int capacity() const override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

    [[nodiscard]] std::optional<std::chrono::milliseconds> due() const override;

protected:
    talcite::View paint(talcite::ui::Size given, talcite::ui::Area seen) override;

private:
    [[nodiscard]] std::string said() const;

    std::shared_ptr<const Meter> meter_;
    std::shared_ptr<talcite::ui::Span> text_;
    std::shared_ptr<talcite::ui::Gauge> bar_;
};

}
