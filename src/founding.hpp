#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/layout.hpp"
#include "tal/meta.hpp"
#include "tal/model.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"

#include "bookshelf.hpp"
#include "card.hpp"
#include "library.hpp"
#include "view.hpp"

namespace twa {

struct LibraryChosen : tal::Event {
    explicit LibraryChosen(Library given) : library(given) {}

    Library library;
};

struct LessonsForgotten : tal::Event {};

class LibraryChoices : public tal::Column {
public:
    LibraryChoices();

    void show(const Library& library, std::string holding_why, std::string server_why);

    [[nodiscard]] const Library& library() const { return library_; }

    [[nodiscard]] tal::Table& list() const { return *list_; }

    void point_at_kind();

    void show_lessons(std::size_t kept, std::size_t removed);

private:
    enum class Pick {
        films,
        music,
        audiobooks,
        ebooks,
        comics,
        memories,
        jellyfin,
        plex,
        kodi,
        audiobookshelf,
        kavita,
        komga,
        nfo,
        by_days,
        by_months,
        by_events,
        in_place,
        dated_names,
        write_dates,
        certain,
        retag,
        convert,
        report_misplaced,
        report_missing,
        report_narrow,
        report_junk,
        report_albums,
        report_lossless,
        report_broken,
        choose_off,
        choose70,
        choose80,
        choose90,
        titling_latin,
        titling_own,
        titling_original,
        trash7,
        trash30,
        trash90,
        trash_never,
        forget
    };

    [[nodiscard]] static int threshold_of(Pick one);

    struct Line {
        std::optional<Pick> pick;
        std::string text;
        std::string hint;
        bool radio = false;
        bool sub = false;
    };

    class Rows;

    void choose(std::size_t row);

    void withdraw_question();

    [[nodiscard]] bool picked(Pick one) const;

    Library library_;
    std::string holding_why_;
    std::string server_why_;
    std::vector<Line> lines_;
    std::shared_ptr<Rows> rows_;
    tal::Table* list_ = nullptr;
    std::string glyphs_;
    std::optional<std::pair<std::size_t, std::size_t>> lessons_;
    bool forgetting_ = false;
    tal::Hooks hooks_;
};

class FoundingCard : public Card {
public:
    FoundingCard(tal::Port<tal::fs::Files> files, tal::Path root);

    ~FoundingCard() override;

    [[nodiscard]] std::string kind() const override { return "library-new"; }

    [[nodiscard]] std::string title() const override;

    [[nodiscard]] bool programmed() const override { return true; }

    [[nodiscard]] bool lasting() const override { return false; }

    [[nodiscard]] bool busy() const override { return founding_; }

    [[nodiscard]] tal::json::Value saved() const override { return recorded(); }

    [[nodiscard]] std::shared_ptr<View> viewed() override;

    [[nodiscard]] const tal::Path& root() const { return root_; }

    [[nodiscard]] const Shelf& shelf() const { return shelf_; }

    [[nodiscard]] const Census& census() const { return census_; }

    [[nodiscard]] bool counting() const { return counting_; }

    [[nodiscard]] bool looking() const { return counting_ || ((of_books(library_.holding) || library_.holding == Holding::comics) && books_of_ != library_.holding); }

    [[nodiscard]] bool chosen() const { return chosen_; }

    [[nodiscard]] const Library& library() const { return library_; }

    void set_library(Library given);

    [[nodiscard]] std::vector<std::pair<std::string, std::string>> examples() const;

    [[nodiscard]] const std::string& trouble() const { return trouble_; }

    void found_as_chosen();

    void cancel();

private:
    [[nodiscard]] tal::Task<void> look_at_root();

    [[nodiscard]] tal::Task<void> count();

    [[nodiscard]] tal::Task<void> read_books();

    [[nodiscard]] tal::Task<void> read_comics();

    void look_for_books();

    [[nodiscard]] bool long_recordings() const;

    [[nodiscard]] tal::Task<void> carry_out_founding();

    [[nodiscard]] tal::Task<void> found_on(tal::Port<tal::fs::Files> files);

    void tell_restated();

    tal::Port<tal::fs::Files> files_;
    tal::Path root_;
    Shelf shelf_;
    Census census_;
    std::vector<std::pair<tal::Path, tal::meta::Description>> described_;
    std::vector<BookFound> books_;
    std::vector<std::pair<std::string, std::string>> strips_;
    std::optional<Holding> books_of_;
    Library library_;
    bool chosen_ = false;
    bool counting_ = true;
    bool founding_ = false;
    std::string trouble_;
    bool set_aside_ = false;
    tal::Scope reads_;
    tal::Scope works_;
};

class FoundingView : public View {
public:
    explicit FoundingView(std::shared_ptr<FoundingCard> card);

    void focus_in() override;

    [[nodiscard]] LibraryChoices& choices() const { return *choices_; }

    [[nodiscard]] tal::Button& found() const { return *found_; }

    [[nodiscard]] tal::Button& cancel() const { return *cancel_; }

private:
    [[nodiscard]] FoundingCard& founding_card() const;

    void show();

    tal::Label* heading_ = nullptr;
    tal::Label* note_ = nullptr;
    LibraryChoices* choices_ = nullptr;
    tal::Label* examples_heading_ = nullptr;
    tal::Column* examples_ = nullptr;
    tal::Label* hint_ = nullptr;
    tal::Button* found_ = nullptr;
    tal::Button* cancel_ = nullptr;
    bool pointed_ = false;
    tal::Hooks hooks_;
};

}
