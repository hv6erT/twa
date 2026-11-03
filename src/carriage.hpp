#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "talcite/promise.hpp"
#include "talcite/timer.hpp"
#include "twa/history.hpp"
#include "twa/outcomedialog.hpp"
#include "twa/plan.hpp"
#include "twa/reviewdialog.hpp"
#include "batch.hpp"

namespace twa::ui {

class Panels::Carriage : public Panels::Job, public std::enable_shared_from_this<Panels::Carriage> {
public:
    Carriage(Panels& panels, shelf::Plan plan, std::size_t undecided, std::shared_ptr<ReviewDialog> host,
             std::vector<std::filesystem::path> these);

    void begin(std::shared_ptr<Meter> meter) override;

    void aborted() override;

    [[nodiscard]] const std::vector<std::filesystem::path>& entries() const override { return these_; }

    void withdrawn(const std::filesystem::path& one) override;

    void released() override;

    [[nodiscard]] std::filesystem::path library() const override { return plan_.library.root; }

    [[nodiscard]] bool taking() const override;

    [[nodiscard]] bool bringing() const override;

    [[nodiscard]] std::string described() const override;

private:
    [[nodiscard]] bool readying() const;

    [[nodiscard]] std::size_t unfilled() const;

    [[nodiscard]] std::string titled() const;

    void carrying();

    void ended(const std::optional<shelf::Entry>& entry);

    [[nodiscard]] std::string reported(const std::optional<shelf::Entry>& entry) const;

    [[nodiscard]] Dropping dropping(const std::optional<shelf::Entry>& entry) const;

    void revisited();

    void told(const std::string& text, bool failing);

    void done_with();

    void landed();

    Panels& panels_;
    shelf::Plan plan_;
    std::size_t undecided_ = 0;
    std::shared_ptr<ReviewDialog> host_;
    std::vector<std::filesystem::path> these_;
    std::shared_ptr<shelf::Tally> tally_ = std::make_shared<shelf::Tally>();
    std::shared_ptr<std::atomic<bool>> prepared_ = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<shelf::Plan> ready_ = std::make_shared<shelf::Plan>();
    bool waiting_ = true;
    bool underway_ = false;
    talcite::ui::Timer landing_;
    std::set<std::size_t> landed_;
};

class Panels::Return : public Panels::Job, public std::enable_shared_from_this<Panels::Return> {
public:
    Return(Panels& panels, shelf::History history, std::vector<shelf::Entry> later, std::uint64_t number,
           std::chrono::days keep);

    void begin(std::shared_ptr<Meter> meter) override;

    void aborted() override;

    [[nodiscard]] const std::vector<std::filesystem::path>& entries() const override { return none_; }

    void withdrawn(const std::filesystem::path&) override {}

    void released() override {}

    [[nodiscard]] std::filesystem::path library() const override;

    [[nodiscard]] std::string described() const override;

private:
    struct Walk;

    [[nodiscard]] static talcite::Promise<void> walked(std::shared_ptr<Walk> walk);

    void ended();

    Panels& panels_;
    std::shared_ptr<Walk> walk_;
    std::uint64_t number_ = 0;
    std::vector<std::filesystem::path> none_;
};

class Panels::Revert : public Panels::Job, public std::enable_shared_from_this<Panels::Revert> {
public:
    Revert(Panels& panels, shelf::History history, std::vector<Reverting> chosen, std::weak_ptr<OutcomeDialog> window,
           std::chrono::days keep);

    void begin(std::shared_ptr<Meter> meter) override;

    void aborted() override;

    [[nodiscard]] const std::vector<std::filesystem::path>& entries() const override { return none_; }

    void withdrawn(const std::filesystem::path&) override {}

    void released() override {}

    [[nodiscard]] std::filesystem::path library() const override;

    [[nodiscard]] std::string described() const override;

private:
    struct Walk;

    [[nodiscard]] static talcite::Promise<void> walked(std::shared_ptr<Walk> walk);

    void ended();

    Panels& panels_;
    std::shared_ptr<Walk> walk_;
    std::vector<std::filesystem::path> none_;
};

void refreshed(Panels& panels, const std::filesystem::path& root);

[[nodiscard]] bool worth(const shelf::Plan& plan);

[[nodiscard]] talcite::Promise<std::optional<shelf::Plan>> reversal(const shelf::History& history, const shelf::Entry& one);

}
