#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>

#include "tal/event.hpp"
#include "tal/task.hpp"

#include "intake.hpp"
#include "memoryintake.hpp"
#include "operations.hpp"
#include "suggestions.hpp"

namespace twa {

enum class ReviewPhase { recognizing, weighing, surveying, suggesting, listening, collecting, crediting, discographing, gathering };

struct ReviewStep {
    ReviewPhase phase = ReviewPhase::recognizing;
    std::size_t done = 0;
    std::size_t total = 0;

    friend bool operator==(const ReviewStep&, const ReviewStep&) = default;
};

[[nodiscard]] std::optional<ReviewStep> review_step(const Intake& intake, const Suggestions* suggestions);

[[nodiscard]] std::optional<ReviewStep> review_step(const MemoryIntake& intake);

[[nodiscard]] std::string phase_said(ReviewPhase one);

class IntakeReading : public Reading {
public:
    IntakeReading(std::shared_ptr<Intake> intake, std::shared_ptr<Suggestions> suggestions);

    [[nodiscard]] std::string name() const override;

    [[nodiscard]] std::string origin() const override;

    [[nodiscard]] std::string step() const override;

    [[nodiscard]] std::size_t done() const override;

    [[nodiscard]] std::size_t total() const override;

    [[nodiscard]] std::string summary() const override;

    [[nodiscard]] tal::Task<void> read() override;

    void hold() override;

    void go_on() override;

    void stop() override;

    [[nodiscard]] const std::shared_ptr<Intake>& intake() const { return intake_; }

    [[nodiscard]] const std::shared_ptr<Suggestions>& suggestions() const { return suggestions_; }

private:
    [[nodiscard]] std::optional<ReviewStep> now() const;

    void listen();

    std::shared_ptr<Intake> intake_;
    std::shared_ptr<Suggestions> suggestions_;
    tal::Path root_;
    std::optional<tal::Pending<void>> ending_;
    tal::Hooks hooks_;
};

class MemoryReading : public Reading {
public:
    explicit MemoryReading(std::shared_ptr<MemoryIntake> intake);

    [[nodiscard]] std::string name() const override;

    [[nodiscard]] std::string origin() const override;

    [[nodiscard]] std::string step() const override;

    [[nodiscard]] std::size_t done() const override;

    [[nodiscard]] std::size_t total() const override;

    [[nodiscard]] std::string summary() const override;

    [[nodiscard]] tal::Task<void> read() override;

    void hold() override;

    void go_on() override;

    void stop() override;

    [[nodiscard]] const std::shared_ptr<MemoryIntake>& intake() const { return intake_; }

private:
    [[nodiscard]] std::optional<ReviewStep> now() const;

    void listen();

    std::shared_ptr<MemoryIntake> intake_;
    tal::Path root_;
    std::optional<tal::Pending<void>> ending_;
    tal::Hooks hooks_;
};

}
