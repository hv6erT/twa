#include "reviewreading.hpp"

#include <algorithm>
#include <utility>

#include "said.hpp"

namespace twa {

namespace {

// The name of the library at `root`: its folder's name, or the whole path of a root.
std::string named(const tal::Path& root) { return root.name().empty() ? root.text() : std::string{root.name()}; }

}

// What the review `intake` with its `suggestions` does now, as its window says it, or nothing once
// all is read: the recognition, with the item weighed now of how many once they are known, or,
// with none waiting, the comparing with what is there or the folders gone through, each of how
// many; then, the recognition over, the sources asked of collections, creators or discographies,
// the counting of the suggestions or the listening to the albums, each with the one under way of
// how many.
std::optional<ReviewStep> review_step(const Intake& intake, const Suggestions* suggestions) {
    if (intake.recognizing()) {
        std::size_t waiting = 0;
        const std::size_t all = intake.items().size();

        for (std::size_t at = 0; at < all; ++at) waiting += intake.waiting(at) ? 1U : 0U;

        if (waiting > 0 && all > 0) return ReviewStep{ReviewPhase::recognizing, all - waiting + 1, all};

        if (intake.weighing()) return ReviewStep{ReviewPhase::weighing, std::min(intake.weighed() + 1, intake.to_weigh()), intake.to_weigh()};

        if (intake.surveying() && intake.folders_known() > 0) return ReviewStep{ReviewPhase::surveying, intake.folders_seen(), intake.folders_known()};

        return ReviewStep{ReviewPhase::recognizing, 0, 0};
    }

    if (suggestions == nullptr) return std::nullopt;

    if (suggestions->inquiring() != Inquiring::none) {
        const ReviewPhase phase = suggestions->inquiring() == Inquiring::collections ? ReviewPhase::collecting
                                  : suggestions->inquiring() == Inquiring::creators  ? ReviewPhase::crediting
                                                                                      : ReviewPhase::discographing;

        return ReviewStep{phase, std::min(suggestions->inquired() + 1, suggestions->to_inquire()), suggestions->to_inquire()};
    }

    if (suggestions->counting()) return ReviewStep{ReviewPhase::suggesting, std::min(suggestions->done() + 1, suggestions->total()), suggestions->total()};

    if (suggestions->listening()) return ReviewStep{ReviewPhase::listening, std::min(suggestions->heard() + 1, suggestions->to_hear()), suggestions->to_hear()};

    return std::nullopt;
}

// What the review of memories `intake` does now, or nothing once they are gathered: the memories
// read of those found.
std::optional<ReviewStep> review_step(const MemoryIntake& intake) {
    if (!intake.gathering()) return std::nullopt;

    return ReviewStep{ReviewPhase::gathering, intake.read(), intake.found()};
}

// What the phase `one` is, as the list of tasks says it.
std::string phase_said(ReviewPhase one) {
    switch (one) {
        case ReviewPhase::recognizing: return said::review::phases::recognizing();
        case ReviewPhase::weighing: return said::review::phases::weighing();
        case ReviewPhase::surveying: return said::review::phases::surveying();
        case ReviewPhase::suggesting: return said::review::phases::suggesting();
        case ReviewPhase::listening: return said::review::phases::listening();
        case ReviewPhase::collecting: return said::review::phases::collecting();
        case ReviewPhase::crediting: return said::review::phases::crediting();
        case ReviewPhase::discographing: return said::review::phases::discographing();
        case ReviewPhase::gathering: return said::review::phases::gathering();
    }

    return {};
}

// The reading of the review `intake` with its `suggestions`, which it holds till it is stopped.
IntakeReading::IntakeReading(std::shared_ptr<Intake> intake, std::shared_ptr<Suggestions> suggestions)
    : intake_(std::move(intake)), suggestions_(std::move(suggestions)), root_(intake_->root()) {}

// The library reviewed, by its name.
std::string IntakeReading::name() const { return named(root_); }

// Where the library lies.
std::string IntakeReading::origin() const { return root_.text(); }

// What the review does now (`review_step`).
std::optional<ReviewStep> IntakeReading::now() const { return intake_ != nullptr ? review_step(*intake_, suggestions_.get()) : std::nullopt; }

// What the review does now, said; nothing once all is read.
std::string IntakeReading::step() const {
    const std::optional<ReviewStep> one = now();

    return one ? phase_said(one->phase) : std::string{};
}

// The one under way of what it does now.
std::size_t IntakeReading::done() const {
    const std::optional<ReviewStep> one = now();

    return one ? one->done : 0;
}

// How many there are of what it does now.
std::size_t IntakeReading::total() const {
    const std::optional<ReviewStep> one = now();

    return one ? one->total : 0;
}

// What the review found: the items out of the rules and the suggestions; nothing once it let go.
std::string IntakeReading::summary() const {
    if (intake_ == nullptr) return {};

    const std::size_t suggested = suggestions_ != nullptr ? suggestions_->all().size() : 0;
    const std::string fix = said::operations::review_fix(std::to_string(intake_->deviating()));

    return suggested == 0 ? fix : fix + " · " + said::operations::review_suggested(suggested, std::to_string(suggested));
}

// Reads till all is read: at once when nothing is at work, else once the review or its suggestions
// tell they are done (`listen`).
tal::Task<void> IntakeReading::read() {
    if (!now()) co_return;

    tal::Pending<void> ending;

    ending_ = ending;
    hooks_.add(intake_->on<IntakeChanged>([this](IntakeChanged&) { listen(); }));

    if (suggestions_ != nullptr) hooks_.add(suggestions_->on<SuggestionsChanged>([this](SuggestionsChanged&) { listen(); }));

    co_await ending.task();
}

// The review or its suggestions told something: the reading ends once nothing is at work.
void IntakeReading::listen() {
    if (!ending_ || now()) return;

    tal::Pending<void> ending = *ending_;

    ending_.reset();
    ending.settle();
}

// Rests: the review and its suggestions wait at its gate.
void IntakeReading::hold() {
    if (intake_ != nullptr) intake_->gate()->close();
}

// Goes on from where it rested.
void IntakeReading::go_on() {
    if (intake_ != nullptr) intake_->gate()->open();
}

// Stops: what was read is let go (its work ends with it).
void IntakeReading::stop() {
    hooks_ = tal::Hooks{};
    ending_.reset();
    suggestions_.reset();
    intake_.reset();
}

// The reading of the review of memories `intake`, which it holds till it is stopped.
MemoryReading::MemoryReading(std::shared_ptr<MemoryIntake> intake) : intake_(std::move(intake)), root_(intake_->root()) {}

// The library reviewed, by its name.
std::string MemoryReading::name() const { return named(root_); }

// Where the library lies.
std::string MemoryReading::origin() const { return root_.text(); }

// What the review does now (`review_step`).
std::optional<ReviewStep> MemoryReading::now() const { return intake_ != nullptr ? review_step(*intake_) : std::nullopt; }

// What the review does now, said; nothing once all is read.
std::string MemoryReading::step() const {
    const std::optional<ReviewStep> one = now();

    return one ? phase_said(one->phase) : std::string{};
}

// The memories read so far.
std::size_t MemoryReading::done() const {
    const std::optional<ReviewStep> one = now();

    return one ? one->done : 0;
}

// The memories found.
std::size_t MemoryReading::total() const {
    const std::optional<ReviewStep> one = now();

    return one ? one->total : 0;
}

// What the review found: the days out of their place; nothing once it let go.
std::string MemoryReading::summary() const { return intake_ != nullptr ? said::operations::review_fix(std::to_string(intake_->chosen())) : std::string{}; }

// Reads till the memories are gathered: at once when they are, else once the review tells so
// (`listen`).
tal::Task<void> MemoryReading::read() {
    if (!now()) co_return;

    tal::Pending<void> ending;

    ending_ = ending;
    hooks_.add(intake_->on<IntakeChanged>([this](IntakeChanged&) { listen(); }));

    co_await ending.task();
}

// The review told something: the reading ends once the memories are gathered.
void MemoryReading::listen() {
    if (!ending_ || now()) return;

    tal::Pending<void> ending = *ending_;

    ending_.reset();
    ending.settle();
}

// Rests: the review waits at its gate.
void MemoryReading::hold() {
    if (intake_ != nullptr) intake_->gate()->close();
}

// Goes on from where it rested.
void MemoryReading::go_on() {
    if (intake_ != nullptr) intake_->gate()->open();
}

// Stops: what was read is let go (its work ends with it).
void MemoryReading::stop() {
    hooks_ = tal::Hooks{};
    ending_.reset();
    intake_.reset();
}

}
