#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/archive.hpp"
#include "tal/clock.hpp"
#include "tal/desktop.hpp"
#include "tal/elevation.hpp"
#include "tal/fs.hpp"
#include "tal/meta.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/progress.hpp"
#include "tal/task.hpp"

#include "bookpackage.hpp"
#include "boxed.hpp"
#include "checks.hpp"
#include "comicbinding.hpp"
#include "foldercomparison.hpp"
#include "photos.hpp"

namespace twa {

enum class Stage { waiting, counting, running, asking, paused, done, failed, cancelled };

enum class Answer { replace, both, merge, skip, retry, erase, abort, elevate };

struct Refusal {
    std::string said;
    bool liftable = false;
};

[[nodiscard]] tal::Task<Refusal> judged_refusal(tal::Port<tal::fs::Files> files, bool lifting, tal::Kind kind, std::string said, tal::Path where);

struct Question {
    enum class Concern { clash, trouble, trashless, readonly };

    Concern concern = Concern::trouble;
    tal::fs::Entry source;
    std::optional<tal::fs::Entry> target;
    std::string trouble;
    std::vector<Answer> offered;
};

struct Alteration {
    std::optional<tal::fs::Attributes> attributes;
    std::optional<std::chrono::system_clock::time_point> modified;
    std::optional<std::uint16_t> rights;
    Boxed<PhotoMeta> photo{};
    Boxed<tal::meta::Edit> tags{};
    std::optional<std::vector<tal::meta::Change>> fields{};
    Boxed<tal::meta::Revision> revision{};
    std::optional<std::optional<std::string>> content{};
    Boxed<BookPackage> package{};
    Boxed<ComicBinding> comic{};

    friend bool operator==(const Alteration&, const Alteration&) = default;
};

[[nodiscard]] tal::fs::Changing changing_of(const Alteration& one);

[[nodiscard]] bool changes_entry(const Alteration& one);

class Operations;

struct TidyLog;

struct Rewrite {
    tal::Path archive;
    std::vector<tal::archive::Change> changes{};
    std::vector<tal::fs::Entry> added{};
    tal::Path into{};
    bool moving = false;
    std::vector<tal::fs::Entry> taken{};
    tal::Path out{};
    std::vector<tal::fs::Entry> touched{};
    bool keep_old = true;
};

struct RenameStep {
    tal::Path from;
    tal::Path to;
    std::size_t ring = 0;

    friend bool operator==(const RenameStep&, const RenameStep&) = default;
};

struct Occupied {
    tal::Path where;
    Stage stage = Stage::waiting;

    friend bool operator==(const Occupied&, const Occupied&) = default;
};

class Fetching {
public:
    virtual ~Fetching() = default;

    [[nodiscard]] virtual std::string name() const = 0;

    [[nodiscard]] virtual std::string origin() const = 0;

    [[nodiscard]] virtual std::vector<std::string> steps() const = 0;

    [[nodiscard]] virtual std::vector<std::uint64_t> sizes() const = 0;

    [[nodiscard]] virtual bool cut(std::size_t step) const = 0;

    [[nodiscard]] virtual tal::Task<void> step(std::size_t at, std::shared_ptr<tal::Progress> progress, std::shared_ptr<tal::Pause> pause) = 0;
};

class Reading {
public:
    virtual ~Reading() = default;

    [[nodiscard]] virtual std::string name() const = 0;

    [[nodiscard]] virtual std::string origin() const = 0;

    [[nodiscard]] virtual std::string step() const = 0;

    [[nodiscard]] virtual std::size_t done() const = 0;

    [[nodiscard]] virtual std::size_t total() const = 0;

    [[nodiscard]] virtual std::string summary() const = 0;

    [[nodiscard]] virtual tal::Task<void> read() = 0;

    virtual void hold() = 0;

    virtual void go_on() = 0;

    virtual void stop() = 0;
};

class Operation : public std::enable_shared_from_this<Operation> {
public:
    enum class Kind { copy, move, trash, erase, undo, redo, alter, check, finish, take_back, fetch, review, restore, archive, pack, rename, sync };

    enum class Deed { copied, moved, trashed, erased, made, altered, restored, created, linked, shortcut, bound };

    struct Trace {
        Deed deed = Deed::copied;
        tal::Path from;
        tal::Path to;
        tal::Path kept;
        Alteration before;
        Alteration after;

        friend bool operator==(const Trace&, const Trace&) = default;
    };

    Operation(Operations& queue, Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> sources, std::optional<tal::Path> target);

    ~Operation();

    Operation(Operations& queue, Kind kind, tal::Port<tal::fs::Files> files, std::vector<Trace> steps, std::string label);

    Operation(Operations& queue, Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Binned> binned, std::optional<tal::Path> target);

    struct Placing {
        tal::fs::Entry source;
        tal::Path to;
        Boxed<ComicBinding> binding{};
    };

    struct Shelving {
        std::vector<Trace> before{};
        std::vector<Placing> placings{};
        std::vector<Trace> after{};
        std::vector<tal::Path> emptied{};
        std::string library{};
        tal::Path root{};
        bool tidying = false;
        std::size_t items = 0;
        std::string thrown{};
    };

    Operation(Operations& queue, Kind kind, tal::Port<tal::fs::Files> files, Shelving shelving);

    Operation(Operations& queue, Kind kind, tal::Port<tal::fs::Files> files, tal::Path root, std::shared_ptr<TidyLog> log);

    Operation(Operations& queue, tal::Port<tal::fs::Files> files, std::shared_ptr<Fetching> fetching, tal::Path folder);

    Operation(Operations& queue, std::shared_ptr<Reading> reading);

    Operation(Operations& queue, tal::Port<tal::fs::Files> files, Rewrite rewrite);

    Operation(Operations& queue, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> sources, std::vector<std::string> names, tal::Path target, tal::archive::Format format,
              std::optional<tal::archive::Lock> lock);

    Operation(Operations& queue, tal::Port<tal::fs::Files> files, std::vector<SyncStep> steps, const tal::Path& here, tal::Path there);

    Operation(const Operation&) = delete;
    Operation& operator=(const Operation&) = delete;

    [[nodiscard]] Kind kind() const { return kind_; }

    [[nodiscard]] Stage stage() const { return stage_; }

    [[nodiscard]] bool finished() const;

    [[nodiscard]] const std::vector<tal::fs::Entry>& sources() const { return sources_; }

    [[nodiscard]] const std::optional<tal::Path>& target() const { return target_; }

    [[nodiscard]] std::string named(std::size_t at) const;

    [[nodiscard]] bool binned() const { return !origins_.empty(); }

    [[nodiscard]] bool unpacking() const;

    [[nodiscard]] const std::optional<Rewrite>& rewrite() const { return rewrite_; }

    [[nodiscard]] std::optional<tal::archive::Format> packing() const { return format_; }

    [[nodiscard]] std::uint64_t bytes() const;

    [[nodiscard]] std::uint64_t size() const { return size_; }

    [[nodiscard]] std::size_t done() const { return reading_ != nullptr ? reading_->done() : done_; }

    [[nodiscard]] std::size_t total() const;

    [[nodiscard]] bool replaying() const { return kind_ == Kind::undo || kind_ == Kind::redo || kind_ == Kind::alter || kind_ == Kind::rename; }

    [[nodiscard]] const std::vector<Trace>& steps() const { return steps_; }

    [[nodiscard]] const std::vector<std::size_t>& replayed() const { return replayed_; }

    [[nodiscard]] const std::string& label() const { return label_; }

    [[nodiscard]] bool shelving() const { return shelving_; }

    [[nodiscard]] bool tidying() const { return tidying_; }

    [[nodiscard]] std::size_t items() const { return items_; }

    [[nodiscard]] const std::string& thrown() const { return thrown_; }

    [[nodiscard]] bool handed_over() const { return handed_over_; }

    [[nodiscard]] const std::string& handed() const { return handed_; }

    [[nodiscard]] bool finishing() const { return kind_ == Kind::finish || kind_ == Kind::take_back; }

    [[nodiscard]] const tal::Path& root() const { return root_; }

    [[nodiscard]] const Fetching* fetching() const { return fetching_.get(); }

    [[nodiscard]] const std::shared_ptr<Reading>& reading() const { return reading_; }

    [[nodiscard]] std::string current() const { return reading_ != nullptr ? reading_->step() : current_; }

    [[nodiscard]] const std::vector<std::string>& troubles() const { return troubles_; }

    [[nodiscard]] const std::vector<tal::Path>& skipped() const { return skipped_; }

    [[nodiscard]] const std::vector<Trace>& traces() const { return traces_; }

    [[nodiscard]] const std::optional<Question>& question() const { return question_; }

    [[nodiscard]] const std::vector<std::string>& claims() const { return claims_; }

    [[nodiscard]] const std::vector<std::pair<tal::fs::Entry, Checked>>& checks() const { return checks_; }

    [[nodiscard]] bool pausable() const;

    [[nodiscard]] bool resuming() const { return resuming_; }

    [[nodiscard]] bool started() const;

    [[nodiscard]] bool closing() const;

    [[nodiscard]] std::optional<double> rate() const;

    [[nodiscard]] std::optional<std::chrono::seconds> remaining() const;

    [[nodiscard]] std::vector<tal::Path> places(bool writing) const;

    [[nodiscard]] std::vector<tal::Path> occupied() const;

    [[nodiscard]] tal::Path destination() const;

    void answer(Answer chosen, bool always = false);

    void hold(tal::fs::Archives::Key key);

    void answer_all(Question::Concern concern, Answer chosen);

    void settle_clashes(Answer chosen);

    void cancel();

    void pause();

    void resume();

    void hand_over();

private:
    friend class Operations;

    struct Halted {
        bool failing = false;
    };

    class Lent;

    enum class Passage { go, again, skipped };

    struct Aside {
        bool binned = false;
        bool lifted = false;
        bool skipped = false;
    };

    void start();

    void go_on();

    void drop();

    void sample(std::chrono::steady_clock::time_point now);

    tal::Task<void> rest();

    tal::Task<void> synchronize(std::size_t at);

    [[nodiscard]] tal::Task<std::string> changed_since(SyncStep step) const;

    tal::Task<void> claim_volumes();

    tal::Task<void> work();

    tal::Task<void> take_step(std::size_t step);

    void follow_placing(std::size_t at, std::size_t traced);

    [[nodiscard]] std::size_t log_place(std::size_t step) const { return step < ahead_ ? step : step + sources_.size(); }

    tal::Task<void> log_step(std::size_t step, bool doing);

    tal::Task<void> count_bytes();

    tal::Task<void> make_target();

    tal::Task<void> place(tal::fs::Entry source, tal::Path folder);

    tal::Task<void> place_as(tal::fs::Entry source, tal::Path to, std::optional<std::size_t> logged = std::nullopt);

    tal::Task<void> remove_emptied();

    tal::Task<void> finish_log();

    tal::Task<Passage> clear_way(std::size_t at);

    void skip_from(std::size_t at);

    tal::Task<void> give_name(std::size_t at);

    tal::Task<void> close_ring(std::size_t at);

    void pass_over(const tal::Path& one, std::string why);

    [[nodiscard]] bool barred(std::size_t at) const;

    tal::Task<void> take_back_log();

    tal::Task<void> merge(tal::fs::Entry source, tal::Path folder);

    [[nodiscard]] bool furnishing(const tal::fs::Entry& one) const;

    [[nodiscard]] const ComicBinding* binding_of(const tal::fs::Entry& one) const;

    tal::Task<void> carry(const tal::fs::Entry& source, const tal::Path& to, tal::fs::Conflict how, bool lift);

    tal::Task<void> unpack_planned();

    tal::Task<void> rewrite_archive();

    tal::Task<std::vector<tal::archive::Change>> plan_additions(const tal::archive::Archive& archive);

    tal::Task<bool> keep_refused(const tal::archive::Archive& archive, const std::vector<tal::archive::Change>& changes);

    tal::Task<void> put_in_place(tal::Path made, tal::Path place, bool keep_old, bool lift);

    void forget_lock();

    tal::Task<void> pack_archive();

    [[nodiscard]] tal::Path origin_of(const tal::Path& kept) const;

    [[nodiscard]] tal::fs::Entry shown(const tal::fs::Entry& source) const;

    tal::Task<void> throw_away(std::size_t at, bool trash);

    tal::Task<Aside> throw_aside(tal::fs::Entry target);

    tal::Task<void> displace(tal::fs::Entry target);

    tal::Task<bool> allow_readonly(tal::fs::Entry one, Answer doing, std::size_t inside);

    [[nodiscard]] tal::Task<std::vector<tal::fs::Entry>> readonly_within(tal::Path folder) const;

    tal::Task<void> clear_readonly(const tal::fs::Entry& one);

    [[nodiscard]] tal::Task<Refusal> refusal_of(tal::Kind kind, std::string said, tal::Path where) const;

    [[nodiscard]] tal::Task<bool> lift_or_fail(tal::Path concerned, tal::Kind kind, std::string said, tal::Path where);

    [[nodiscard]] tal::Task<Answer> settle_refusal(tal::fs::Entry concerned, Refusal refusal, std::vector<Answer> offered);

    tal::Task<void> replay(std::size_t at);

    tal::Task<void> undo_step(Trace& step, bool& erasing);

    tal::Task<void> redo_step(Trace& step);

    tal::Task<void> check(std::size_t at);

    tal::Task<void> fetch(std::size_t at);

    tal::Task<void> fetch_step(std::size_t at, tal::Pending<bool> outcome);

    tal::Task<Answer> ask(Question one);

    tal::Task<Answer> settle_question(Question one);

    [[nodiscard]] tal::Task<tal::Path> vacant(tal::Path taken) const;

    [[nodiscard]] std::optional<Answer> remembered(const Question& one) const;

    void remember(const Question& one, Answer chosen);

    void end(Stage how);

    void tell_changed();

    void tell_step();

    Operations* queue_;
    Kind kind_;
    tal::Port<tal::fs::Files> files_;
    std::optional<tal::Port<tal::fs::Files>> lifted_;
    tal::Port<tal::fs::Files> backed_;
    bool lifting_ = false;
    std::vector<tal::fs::Entry> sources_;
    std::optional<tal::Path> target_;
    std::vector<tal::Path> aims_;
    std::map<std::string, ComicBinding> bindings_;
    std::vector<tal::Path> origins_;
    std::vector<tal::Path> emptied_;

    struct Unpack {
        tal::archive::Pick pick;
        tal::fs::Conflict how = tal::fs::Conflict::fail;
        bool lift = false;
        Trace trace;
    };

    bool planning_ = false;
    std::vector<Unpack> unpacks_;
    std::optional<Rewrite> rewrite_;
    std::optional<tal::archive::Format> format_;
    std::vector<std::string> packed_names_;
    std::optional<tal::archive::Lock> lock_;
    std::vector<std::size_t> rings_;
    std::vector<SyncStep> syncs_;
    tal::Path synced_;
    bool uncopied_ = false;
    std::chrono::steady_clock::time_point told_at_{};
    bool shelving_ = false;
    bool tidying_ = false;
    std::size_t items_ = 0;
    std::string thrown_;
    bool handed_over_ = false;
    std::string handed_;
    tal::Path root_;
    std::shared_ptr<TidyLog> log_;
    Stage stage_ = Stage::waiting;
    std::vector<std::string> claims_;
    std::vector<tal::Path> claimed_at_;
    bool claimed_ = false;
    std::shared_ptr<tal::Pause> pause_ = std::make_shared<tal::Pause>();
    std::optional<tal::Pending<void>> resting_;
    Stage paused_from_ = Stage::waiting;
    bool resuming_ = false;
    std::deque<std::pair<std::chrono::steady_clock::time_point, std::uint64_t>> samples_;
    std::vector<std::uint64_t> sizes_;
    std::uint64_t size_ = 0;
    std::uint64_t banked_ = 0;
    std::uint64_t partial_ = 0;
    std::shared_ptr<tal::Progress> progress_;
    std::size_t done_ = 0;
    std::string current_;
    std::vector<std::string> troubles_;
    std::vector<tal::Path> skipped_;
    std::vector<Trace> traces_;
    std::vector<Trace> steps_;
    std::size_t ahead_ = 0;
    std::vector<std::size_t> replayed_;
    std::string label_;
    std::optional<Question> question_;
    std::vector<tal::fs::Archives::Key> keys_;
    std::optional<tal::Pending<Answer>> answering_;
    std::vector<std::pair<int, Answer>> always_;
    std::vector<bool> sounds_;
    std::vector<std::pair<tal::fs::Entry, Checked>> checks_;
    std::shared_ptr<Fetching> fetching_;
    std::shared_ptr<Reading> reading_;
    std::optional<tal::Pending<bool>> cutting_;
    tal::Scope scope_;
    tal::Scope fetch_scope_;
};

class Operations : public tal::Model {
public:
    explicit Operations(tal::Port<tal::Clock> clock = {});

    ~Operations() override;

    std::shared_ptr<Operation> add(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> sources, std::optional<tal::Path> target = std::nullopt);

    std::shared_ptr<Operation> rewrite(tal::Port<tal::fs::Files> files, Rewrite rewrite);

    std::shared_ptr<Operation> pack(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> sources, tal::Path target, tal::archive::Format format, std::vector<std::string> names = {},
                                    std::optional<tal::archive::Lock> lock = std::nullopt);

    std::shared_ptr<Operation> add(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<tal::fs::Binned> binned, std::optional<tal::Path> target = std::nullopt);

    std::shared_ptr<Operation> shelve(Operation::Kind kind, tal::Port<tal::fs::Files> files, Operation::Shelving shelving);

    std::shared_ptr<Operation> finish(Operation::Kind kind, tal::Port<tal::fs::Files> files, tal::Path root, std::shared_ptr<TidyLog> log);

    std::shared_ptr<Operation> replay(Operation::Kind kind, tal::Port<tal::fs::Files> files, std::vector<Operation::Trace> steps, std::string label);

    std::shared_ptr<Operation> rename(tal::Port<tal::fs::Files> files, std::vector<RenameStep> steps, std::size_t many, std::string where);

    std::shared_ptr<Operation> synchronize(tal::Port<tal::fs::Files> files, std::vector<SyncStep> steps, const tal::Path& here, tal::Path there);

    std::shared_ptr<Operation> check(tal::Port<tal::fs::Files> files, std::vector<tal::fs::Entry> sources, std::vector<bool> sounds);

    std::shared_ptr<Operation> fetch(tal::Port<tal::fs::Files> files, std::shared_ptr<Fetching> fetching, tal::Path folder);

    std::shared_ptr<Operation> review(std::shared_ptr<Reading> reading);

    [[nodiscard]] const std::vector<std::shared_ptr<Operation>>& all() const { return held_; }

    [[nodiscard]] bool busy() const;

    void clear_finished();

    void forget(const Operation& one);

    void stop_all();

    void pause_all();

    void resume_all();

    [[nodiscard]] std::vector<std::shared_ptr<Operation>> waiting() const;

    [[nodiscard]] std::shared_ptr<Operation> depended(const Operation& one, std::size_t place) const;

    bool reorder(const Operation& one, std::size_t place);

    [[nodiscard]] std::optional<tal::Path> awaited(const Operation& one) const;

    [[nodiscard]] std::vector<Occupied> occupied() const;

    [[nodiscard]] bool occupies(const tal::Path& one) const;

    [[nodiscard]] bool encloses(const tal::Path& one) const;

    void set_desktop(tal::Port<tal::Desktop> one) { desktop_ = std::move(one); }

    [[nodiscard]] const tal::Port<tal::Desktop>& desktop() const { return desktop_; }

    void set_elevation(tal::Port<tal::fs::Elevation> one) { elevation_ = std::move(one); }

    [[nodiscard]] const tal::Port<tal::fs::Elevation>& elevation() const { return elevation_; }

    [[nodiscard]] std::size_t rows() const override;

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override;

private:
    friend class Operation;

    void dispatch();

    void tell_changed(const Operation& one);

    tal::Task<void> show_progress();

    std::vector<std::shared_ptr<Operation>> held_;
    tal::Port<tal::Clock> clock_;
    tal::Port<tal::Desktop> desktop_;
    tal::Port<tal::fs::Elevation> elevation_;
    bool beating_ = false;
    tal::Scope scope_;
};

[[nodiscard]] std::string described(const Operation& one);

[[nodiscard]] std::string progressed(const Operation& one);

[[nodiscard]] std::string staged(Stage one);

[[nodiscard]] std::string_view stage_name(Stage stage);

[[nodiscard]] std::string reasoned(const Operation& one, const Operations& queue);

[[nodiscard]] std::string questioned(const Operation& one);

[[nodiscard]] double fraction(const Operation& one);

[[nodiscard]] std::string ended_said(const Operation& one);

}
