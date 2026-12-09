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
#include "seeking.hpp"
#include "shelving.hpp"

namespace twa {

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

}
