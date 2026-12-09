#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "tal/action.hpp"
#include "tal/bytes.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/image.hpp"
#include "tal/model.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"
#include "tal/window.hpp"

#include "albums.hpp"
#include "inquiry.hpp"
#include "library.hpp"
#include "links.hpp"
#include "shelving.hpp"

namespace twa {

enum class Seeking { films, series, all };

[[nodiscard]] Consulted chosen_of(Consulted said, std::size_t candidate);

[[nodiscard]] std::string fit_said(double certainty);

[[nodiscard]] std::vector<std::size_t> ordered(const Consulted& said);

struct Identified : tal::Event {
    Identified(Recognized made, bool onward) : known(std::move(made)), next(onward) {}

    Recognized known;
    bool next;
};

struct ManualAsked : tal::Event {
    explicit ManualAsked(std::string given = {}) : typed(std::move(given)) {}

    std::string typed;
};

struct AlbumIdentified : tal::Event {
    AlbumIdentified(AlbumRelease chosen, bool onward) : release(std::move(chosen)), next(onward) {}

    AlbumRelease release;
    bool next;
};

class AlbumSearchForm : public tal::Form {
public:
    AlbumSearchForm(std::string name, AlbumClues clues, std::shared_ptr<Inquiry> inquiry);

    [[nodiscard]] const std::string& name() const { return name_; }

    [[nodiscard]] tal::Field& artist() const { return *artist_; }

    [[nodiscard]] tal::Field& album() const { return *album_; }

    [[nodiscard]] tal::Table& results() const { return *results_; }

    [[nodiscard]] const std::vector<AlbumRelease>& found() const { return found_; }

    [[nodiscard]] const AlbumJudged& judged() const { return judged_; }

    [[nodiscard]] const std::vector<std::size_t>& order() const { return order_; }

    [[nodiscard]] bool searching() const { return searching_; }

    [[nodiscard]] const tal::Label& about() const { return *about_; }

    void search();

    void search_for(std::string typed);

    void choose(bool next);

    void refused(std::string why);

    [[nodiscard]] const tal::Label& said() const { return *empty_; }

    void focused();

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

private:
    class Rows;

    [[nodiscard]] AlbumClues clues_now() const;

    void typed();

    [[nodiscard]] tal::Task<void> paused();

    [[nodiscard]] tal::Task<void> sought();

    void shown();

    void pointed();

    void answered(bool empty);

    std::string name_;
    AlbumClues clues_;
    std::shared_ptr<Inquiry> inquiry_;
    std::string linked_;
    std::vector<AlbumRelease> found_;
    AlbumJudged judged_;
    std::vector<std::size_t> order_;
    bool searching_ = false;
    bool wanted_ = false;
    bool typed_ = false;
    bool filling_ = false;
    std::size_t searches_made_ = 0;
    std::shared_ptr<Rows> rows_;
    tal::Field* artist_ = nullptr;
    tal::Field* album_ = nullptr;
    tal::Label* sources_ = nullptr;
    tal::Table* results_ = nullptr;
    tal::Label* about_ = nullptr;
    tal::Label* empty_ = nullptr;
    tal::Row* ways_ = nullptr;
    std::shared_ptr<tal::Action> pick_;
    std::shared_ptr<tal::Action> pick_next_;
    std::shared_ptr<tal::Action> manual_;
    std::shared_ptr<tal::Action> cancel_;
    std::shared_ptr<tal::Action> again_;
    std::shared_ptr<tal::Action> leave_;
    std::shared_ptr<tal::Action> back_;
    std::vector<std::shared_ptr<tal::Node>> retired_;
    tal::Hook standing_;
    tal::Hooks heard_;
    tal::Scope pauses_;
    tal::Scope searches_;
};

class SearchForm : public tal::Form {
public:
    enum class Heard { waiting, asking, answered, silent };

    struct Line {
        std::size_t candidate = 0;
        std::optional<int> season{};
        std::optional<std::size_t> episode{};
        bool note = false;
    };

    SearchForm(std::string name, Recognized known, Server server, std::shared_ptr<Inquiry> inquiry, bool renaming = true);

    [[nodiscard]] const std::string& name() const { return name_; }

    [[nodiscard]] tal::Field& title() const { return *title_; }

    [[nodiscard]] tal::Field& year() const { return *year_; }

    [[nodiscard]] tal::Table& results() const { return *results_; }

    [[nodiscard]] const Consulted& found() const { return found_; }

    [[nodiscard]] const std::vector<std::size_t>& order() const { return order_; }

    [[nodiscard]] const std::vector<Line>& lines() const { return lines_; }

    [[nodiscard]] Seeking seeking() const { return seeking_; }

    [[nodiscard]] bool searching() const { return searching_; }

    [[nodiscard]] std::size_t searches() const { return searches_made_; }

    [[nodiscard]] const std::vector<Heard>& heard() const { return heard_from_; }

    [[nodiscard]] const tal::Label& clues() const { return *clues_; }

    [[nodiscard]] const tal::Label& sources() const { return *sources_; }

    [[nodiscard]] const std::vector<tal::Label*>& chips() const { return chips_; }

    [[nodiscard]] const tal::Label& heading() const { return *heading_; }

    [[nodiscard]] const tal::Label& facts() const { return *facts_; }

    [[nodiscard]] const tal::Label& about() const { return *about_; }

    [[nodiscard]] const tal::Label& more() const { return *more_; }

    [[nodiscard]] const tal::Label& evidence() const { return *evidence_; }

    [[nodiscard]] const tal::Label& target() const { return *target_; }

    [[nodiscard]] const tal::Label& turning() const { return *turning_; }

    [[nodiscard]] const std::string& keys() const { return keys_; }

    [[nodiscard]] bool empty() const { return empty_shown_; }

    [[nodiscard]] const tal::Label* unnumbered() const { return unnumbered_; }

    void unnumbered(std::size_t many);

    void seek(Seeking how);

    void search();

    void search_for(std::string typed);

    [[nodiscard]] const std::optional<Link>& link() const { return link_; }

    void choose(bool next);

    void open(std::size_t row, bool on);

    void marked(std::size_t row, int x);

    void focused();

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

private:
    class Rows;

    [[nodiscard]] Clues clues_now() const;

    [[nodiscard]] Recognized chosen(std::size_t candidate, const Telecast* episode = nullptr) const;

    void laid();

    [[nodiscard]] tal::Task<void> telecasts_asked(std::size_t candidate);

    void typed();

    [[nodiscard]] tal::Task<void> paused();

    [[nodiscard]] tal::Task<void> sought();

    [[nodiscard]] tal::Task<Consulted> asked(Clues clues, Seeking how);

    [[nodiscard]] tal::Task<Consulted> linked_asked(Link link, Seeking how);

    [[nodiscard]] tal::Task<std::vector<Candidate>> number_asked(std::size_t at, twa::Form form, Identity number, Consulted& made);

    [[nodiscard]] std::pair<std::optional<int>, std::optional<int>> episode_wanted() const;

    void shown();

    void clued();

    void sourced();

    void pointed();

    void detailed();

    [[nodiscard]] tal::Task<void> details_paused();

    [[nodiscard]] tal::Task<void> details_asked(std::size_t candidate);

    [[nodiscard]] tal::Task<void> thumbnail_fetched(std::string address);

    void answered(bool empty);

    void told();

    void retired(tal::Node& holder);

    std::string name_;
    Recognized known_;
    Server server_;
    tal::Label* unnumbered_ = nullptr;
    bool renaming_ = true;
    std::shared_ptr<Inquiry> inquiry_;
    Consulted found_;
    std::vector<std::size_t> order_;
    std::vector<Line> lines_;
    std::map<std::size_t, std::optional<std::vector<Telecast>>> telecasts_;
    std::set<std::size_t> opened_;
    std::set<std::pair<std::size_t, int>> seasons_;
    Seeking seeking_ = Seeking::films;
    bool searching_ = false;
    bool wanted_ = false;
    bool typed_ = false;
    bool filling_ = false;
    bool unrecognized_ = false;
    std::optional<Link> link_;
    bool link_named_ = false;
    std::vector<std::string> unknown_to_;
    std::string file_said_;
    bool empty_shown_ = false;
    std::size_t searches_made_ = 0;
    std::vector<Heard> heard_from_;
    std::vector<std::size_t> counted_;
    std::map<std::size_t, std::optional<Details>> details_;
    std::optional<std::size_t> detailing_;
    std::map<std::string, tal::Bytes> thumbnails_;
    std::string showing_;
    std::string keys_;
    std::shared_ptr<Rows> rows_;
    tal::Field* title_ = nullptr;
    tal::Field* year_ = nullptr;
    std::vector<tal::Label*> chips_;
    tal::Label* clues_ = nullptr;
    tal::Label* sources_ = nullptr;
    tal::Column* middle_ = nullptr;
    std::shared_ptr<tal::Node> sides_;
    std::shared_ptr<tal::Node> nothing_;
    tal::Table* results_ = nullptr;
    tal::Image* picture_ = nullptr;
    tal::Label* heading_ = nullptr;
    tal::Label* facts_ = nullptr;
    tal::Label* about_ = nullptr;
    tal::Label* more_ = nullptr;
    tal::Label* evidence_ = nullptr;
    tal::Label* target_ = nullptr;
    tal::Label* turning_ = nullptr;
    tal::Row* foot_ = nullptr;
    std::shared_ptr<tal::Action> pick_;
    std::shared_ptr<tal::Action> pick_next_;
    std::shared_ptr<tal::Action> manual_;
    std::shared_ptr<tal::Action> cancel_;
    std::shared_ptr<tal::Action> again_;
    std::shared_ptr<tal::Action> leave_;
    std::vector<std::shared_ptr<tal::Node>> retired_;
    tal::Hook standing_;
    tal::Hooks heard_;
    tal::Scope pauses_;
    tal::Scope searches_;
    tal::Scope details_pauses_;
    tal::Scope details_asks_;
    tal::Scope fetches_;
    tal::Scope telecasts_asks_;
};

}
