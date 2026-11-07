#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "talcite/archive.hpp"
#include "talcite/fs.hpp"
#include "talcite/gauge.hpp"
#include "talcite/node.hpp"
#include "talcite/promise.hpp"
#include "talcite/span.hpp"
#include "talcite/timer.hpp"
#include "twa/clashdialog.hpp"
#include "twa/codecs.hpp"
#include "twa/panels.hpp"
#include "deeds.hpp"

namespace twa::ui {

enum class Operation : std::uint8_t { copy, move, erase };

struct Meter;

struct Weight {
    std::uintmax_t bytes = 0;
    std::uintmax_t steps = 1;
};

[[nodiscard]] std::vector<Weight> summed(const std::vector<Weight>& each);

class Panels::Job {
public:
    Job() = default;

    Job(const Job&) = delete;
    Job& operator=(const Job&) = delete;

    virtual ~Job();

    virtual void begin(std::shared_ptr<Meter> meter) = 0;

    virtual void aborted() = 0;

    [[nodiscard]] virtual const std::vector<std::filesystem::path>& entries() const;

    virtual void withdrawn(const std::filesystem::path& one);

    virtual void released();

    [[nodiscard]] virtual std::filesystem::path library() const = 0;

    [[nodiscard]] virtual bool taking() const;

    [[nodiscard]] virtual bool bringing() const;

    [[nodiscard]] virtual std::string described() const = 0;

    virtual void closing();

    void rested(bool on);

    void unpaced();

protected:
    [[nodiscard]] talcite::Promise<void> paced(talcite::Promise<void> work);

private:
    std::optional<talcite::SharedPromise<void>> running_;
    talcite::Pause pause_;
    bool resting_ = false;
};

class Panels::Batch : public Panels::Job, public std::enable_shared_from_this<Panels::Batch> {
public:
    [[nodiscard]] static const char* key(Operation one);

    static void start(Panels& panels, Operation action, std::vector<std::filesystem::path> these,
                      std::filesystem::path to);

    static void unpack(Panels& panels, talcite::archive::Archive archive, std::filesystem::path place,
                       std::vector<std::filesystem::path> these, std::filesystem::path to);

    Batch(Panels& panels, Operation action, std::vector<std::filesystem::path> these, std::filesystem::path to,
          talcite::archive::Archive archive = {}, std::filesystem::path place = {});

    void begin(std::shared_ptr<Meter> meter) override;

    void aborted() override;

    [[nodiscard]] const std::vector<std::filesystem::path>& entries() const override { return these_; }

    void withdrawn(const std::filesystem::path& one) override;

    void released() override;

    [[nodiscard]] std::filesystem::path library() const override { return {}; }

    [[nodiscard]] bool taking() const override;

    [[nodiscard]] std::string described() const override;

    void closing() override;

private:
    enum class Told : std::uint8_t { ask, always };

    struct Task {
        std::filesystem::path from;
        std::filesystem::path to;
        std::size_t top = 0;
        bool sweep = false;
        bool inner = false;
    };

    struct Facing;

    [[nodiscard]] static talcite::Promise<Facing> looked_at(Task task, codecs::Meta meta, talcite::archive::Archive archive,
                                                            std::filesystem::path place);

    [[nodiscard]] const char* word() const;

    void told_refused();

    void weigh();

    void resummed();

    void settled();

    void aimed(bool into);

    void step();

    void faced(const Task& task, const Facing& facing);

    void merged(const Task& task, const std::vector<std::filesystem::path>& inside);

    void decided(const Task& task, const Facing& facing);

    void asked(const Task& task, const Facing& facing);

    void answered(const Task& task, const ClashDialog::Answer& answer);

    void kept(const Task& task, const std::string& incoming, const std::string& present);

    void act(std::filesystem::path from, std::filesystem::path to, talcite::fs::Conflict how);

    void troubled(const std::filesystem::path& where, const std::string& why);

    void finish();

    Panels& panels_;
    Operation action_;
    talcite::archive::Archive archive_;
    std::filesystem::path place_;
    std::vector<talcite::archive::Member> refused_;
    std::vector<std::filesystem::path> these_;
    std::filesystem::path from_;
    std::filesystem::path to_;
    bool plural_ = false;
    bool into_ = false;
    std::deque<Task> tasks_;
    Task current_;
    ClashDialog::Answer::Rest rest_ = ClashDialog::Answer::Rest::ask;
    std::optional<ClashDialog::Answer::Way> repeated_;
    bool identical_ = true;
    std::size_t twins_ = 0;
    Told failing_ = Told::ask;
    std::shared_ptr<Meter> meter_;
    std::optional<talcite::Promise<void>> weighing_;
    std::vector<Weight> weights_;
    std::vector<std::size_t> origin_;
    std::size_t begun_ = 0;
    std::optional<std::size_t> settling_;
    std::shared_ptr<shelf::Logbook> logbook_;
    bool whole_ = false;
    bool closing_ = false;
    bool over_ = false;
};

struct Meter {
    std::optional<Operation> doing;
    std::shared_ptr<const shelf::Tally> tally;
    std::shared_ptr<const std::atomic<bool>> prepared;
    const char* word = nullptr;
    const char* preparing = nullptr;
    std::optional<talcite::Promise<void>> now;
    bool inner = false;
    std::size_t at = 0;
    std::size_t many = 0;
    std::vector<Weight> sums;
    std::size_t waiting = 0;
    bool resting = false;
    std::chrono::steady_clock::time_point since;

    [[nodiscard]] bool running() const { return doing.has_value() || tally != nullptr; }

    void cleared();
};

class Panels::Queue {
public:
    explicit Queue(Panels& panels);

    void add(std::shared_ptr<Job> one);

    void ended();

    void halt();

    void closing();

    void cancel();

    void withdrawn(const std::filesystem::path& one);

    [[nodiscard]] bool busy() const { return running_ != nullptr; }

    [[nodiscard]] std::uint64_t finished() const { return finished_; }

    [[nodiscard]] std::size_t waiting() const { return waiting_.size(); }

    [[nodiscard]] bool holds(const std::filesystem::path& where) const;

    [[nodiscard]] bool brings(const std::filesystem::path& root) const;

    [[nodiscard]] std::set<std::filesystem::path> taken() const;

    [[nodiscard]] std::set<std::filesystem::path> brought() const;

    [[nodiscard]] const std::shared_ptr<Meter>& meter() const { return meter_; }

    [[nodiscard]] std::string doing() const;

    [[nodiscard]] std::vector<std::string> unfinished() const;

    void rested(bool on);

    ~Queue();

    Queue(const Queue&) = delete;
    Queue& operator=(const Queue&) = delete;

private:
    void next();

    void dropped();

    Panels& panels_;
    bool resting_ = false;
    bool closing_ = false;
    std::uint64_t finished_ = 0;
    std::shared_ptr<Job> running_;
    std::deque<std::shared_ptr<Job>> waiting_;
    std::shared_ptr<Meter> meter_ = std::make_shared<Meter>();
};

class Underway : public talcite::ui::Node {
public:
    explicit Underway(std::shared_ptr<const Meter> meter);

    [[nodiscard]] int capacity() const override;

    [[nodiscard]] talcite::ui::Size wants(talcite::ui::Size room) const override;

protected:
    void layout(talcite::ui::Size given) override;

    void paint(talcite::Canvas& onto) const override;

    using talcite::ui::Node::handle;

    bool handle(talcite::ui::ClickEvent& what) override;

private:
    [[nodiscard]] std::string said(bool weighed) const;

    [[nodiscard]] std::string cancelled() const;

    void beating();

    std::shared_ptr<const Meter> meter_;
    std::shared_ptr<talcite::ui::Span> text_;
    std::shared_ptr<talcite::ui::Gauge> bar_;
    std::shared_ptr<talcite::ui::Span> cancel_;
    talcite::ui::Timer beat_;
};

}
