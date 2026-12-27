#pragma once

#include <chrono>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/action.hpp"
#include "tal/bytes.hpp"
#include "tal/controls.hpp"
#include "tal/document.hpp"
#include "tal/event.hpp"
#include "tal/geometry.hpp"
#include "tal/key.hpp"
#include "tal/layout.hpp"
#include "tal/path.hpp"
#include "tal/model.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"
#include "tal/window.hpp"

#include "alternate.hpp"
#include "bin.hpp"
#include "intake.hpp"
#include "suggestions.hpp"
#include "itempane.hpp"

namespace twa {

struct MissingCopied : tal::Event {
    explicit MissingCopied(std::string said) : text(std::move(said)) {}

    std::string text;
};

struct CrewWanted : tal::Event {};

struct PlaceShown : tal::Event {
    explicit PlaceShown(tal::Path at) : where(std::move(at)) {}

    tal::Path where;
};

struct RowClicked : tal::Event {
    RowClicked(std::size_t at, int column) : row(at), x(column) {}

    std::size_t row;
    int x;
};

class GroupedTable : public tal::Table {
public:
    using tal::Table::Table;

protected:
    void click_row(std::size_t row, int x) override;
};

[[nodiscard]] std::string bound_sign(const Intake& intake, std::size_t item, std::string_view frame);

[[nodiscard]] std::string missing_listed(const std::vector<Suggestion>& suggestions);

class IntakeForm : public tal::Form {
public:
    struct Line {
        enum class Kind { group, item, suggestion, mark };

        Kind kind = Kind::group;
        std::size_t at = 0;
        std::string group{};

        friend bool operator==(const Line&, const Line&) = default;
    };

    explicit IntakeForm(std::shared_ptr<Intake> intake, std::shared_ptr<Suggestions> suggestions = nullptr);

    [[nodiscard]] const std::shared_ptr<Intake>& intake() const { return intake_; }

    [[nodiscard]] const std::shared_ptr<Suggestions>& suggestions() const { return suggestions_; }

    [[nodiscard]] const std::vector<Line>& lines() const { return lines_; }

    [[nodiscard]] const Line* line() const;

    [[nodiscard]] const Suggestion* suggestion() const;

    [[nodiscard]] const std::vector<std::string>& folded() const { return folded_; }

    void fold(const std::string& group);

    [[nodiscard]] tal::Table& list() const { return *list_; }

    [[nodiscard]] std::size_t showings() const { return showings_; }

    [[nodiscard]] const std::vector<std::optional<std::size_t>>& rows() const { return items_of_; }

    [[nodiscard]] std::optional<std::size_t> item() const;

    [[nodiscard]] const ItemPane& pane() const { return *pane_; }

    [[nodiscard]] const std::string& heading() const { return pane_->heading(); }

    [[nodiscard]] const HeadPicture& picture() const { return pane_->head().picture(); }

    [[nodiscard]] const std::vector<std::string>& detail() const { return pane_->detail(); }

    [[nodiscard]] std::string summary() const { return *summary_->text; }

    [[nodiscard]] std::string busy() const { return *busy_->text; }

    [[nodiscard]] std::string keys() const { return *keys_->text; }

    [[nodiscard]] const tal::Action& go() const { return *go_; }

    void point(std::size_t item);

    void seek_typed(std::size_t item, std::string typed);

    void focus_first();

    void tell_landed();

    [[nodiscard]] std::optional<std::size_t> lifted() const { return lifted_; }

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

private:
    class Rows;

    struct Hold {
        tal::Spot at;
        std::optional<std::size_t> item;
    };

    struct ListDrawn {
        std::vector<std::vector<tal::Entry>> rows;
        std::vector<Line> lines;
        std::vector<std::optional<std::size_t>> items;
    };

    void show();

    bool add_group_heading(ListDrawn& into, const std::string& group, const std::string& named, std::size_t count);

    void list_bound(ListDrawn& into, Bound group);

    void list_suggestions(ListDrawn& into);

    void keep_cursor(const std::optional<Line>& was, const std::string& was_key);

    void tell_totals();

    void show_changes();

    [[nodiscard]] bool working() const;

    [[nodiscard]] tal::Task<void> show_later(std::chrono::steady_clock::duration wait);

    [[nodiscard]] std::optional<std::size_t> heading_of(std::size_t row) const;

    [[nodiscard]] bool take_folding_key(const tal::Key& key);

    void show_details();

    void keep_spinning();

    bool turn_spinners();

    void step(std::size_t row);

    void show_keys();

    void start_search(std::size_t item);

    void name_chosen(Recognized made, bool next);

    void name_by_release(const AlbumRelease& release, bool next);

    void name_by_edition(const BookEdition& edition, bool next);

    void name_by_series(const ComicEdition& edition, bool next);

    void move_onward(std::size_t item);

    void name_by_hand(const std::string& text);

    [[nodiscard]] std::string name_offered(std::size_t item) const;

    void ask_name(std::size_t item);

    [[nodiscard]] bool take_suggestion_key(const tal::Key& key);

    void throw_out(std::size_t item);

    void stand_at(std::size_t row);

    void lift(std::size_t item);

    bool mark_suggestion(Mark how);

    [[nodiscard]] tal::Task<void> carry_out();

    [[nodiscard]] tal::Task<void> keep_folds(std::vector<std::string> folded);

    std::shared_ptr<Intake> intake_;
    std::shared_ptr<Suggestions> suggestions_;
    std::shared_ptr<Rows> rows_;
    std::vector<Line> lines_;
    std::vector<std::string> folded_;
    std::map<std::string, std::pair<std::string, std::size_t>> headings_;
    std::vector<std::optional<std::size_t>> items_of_;
    std::size_t last_row_ = 0;
    tal::Label* from_ = nullptr;
    tal::Label* busy_ = nullptr;
    GroupedTable* list_ = nullptr;
    ItemPane* pane_ = nullptr;
    tal::Label* summary_ = nullptr;
    Alternate* foot_ = nullptr;
    tal::Row* sums_ = nullptr;
    Bin* bin_ = nullptr;
    std::optional<Hold> pressed_;
    std::optional<std::size_t> lifted_;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> cancel_;
    std::shared_ptr<tal::Action> manual_;
    tal::Label* keys_ = nullptr;
    tal::Hook standing_focus_;
    tal::Hook changed_;
    tal::Hook suggested_;
    bool going_ = false;
    tal::Hooks heard_;
    std::chrono::steady_clock::time_point last_shown_{};
    std::chrono::steady_clock::duration rebuilt_{};
    bool due_ = false;
    std::size_t showings_ = 0;
    tal::Scope works_;
    tal::Timer spinner_;
};

}
