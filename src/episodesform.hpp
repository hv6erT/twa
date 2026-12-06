#pragma once

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "tal/action.hpp"
#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/geometry.hpp"
#include "tal/views.hpp"
#include "tal/window.hpp"

#include "sources.hpp"

namespace twa {

struct EpisodeFile {
    std::size_t item = 0;
    std::string name{};
    std::optional<std::chrono::seconds> length{};
    std::optional<int> season{};
    std::optional<int> episode{};
};

using Aired = std::set<std::pair<int, int>>;

[[nodiscard]] std::vector<int> seasons_of(const std::vector<Telecast>& telecasts);

[[nodiscard]] int first_season(const std::vector<EpisodeFile>& files, const std::vector<Telecast>& telecasts, const Aired& present);

[[nodiscard]] std::vector<std::optional<std::size_t>> paired(const std::vector<EpisodeFile>& files, const std::vector<Telecast>& telecasts, int season, const Aired& present);

[[nodiscard]] std::string episode_code(int season, int number);

[[nodiscard]] std::string runs_said(std::vector<std::pair<int, int>> episodes);

struct EpisodesAssigned : tal::Event {
    explicit EpisodesAssigned(std::vector<std::pair<std::size_t, Telecast>> given) : pairs(std::move(given)) {}

    std::vector<std::pair<std::size_t, Telecast>> pairs;
};

class EpisodesForm : public tal::Form {
public:
    EpisodesForm(const std::string& series, const std::string& source, std::vector<EpisodeFile> files, std::vector<Telecast> telecasts, Aired present);

    [[nodiscard]] tal::Table& list() const { return *list_; }

    [[nodiscard]] int season() const { return season_; }

    [[nodiscard]] const std::vector<std::optional<std::size_t>>& pairs() const { return pairs_; }

    [[nodiscard]] const std::vector<bool>& switched() const { return on_; }

    [[nodiscard]] const std::vector<Telecast>& telecasts() const { return telecasts_; }

    [[nodiscard]] const tal::Action& go() const { return *go_; }

    [[nodiscard]] std::string summary() const { return *summary_->text; }

    [[nodiscard]] std::string seasoning() const { return *season_line_->text; }

    [[nodiscard]] bool doubled(std::size_t file) const;

    void step(int by);

    void shift(int by);

    void toggle();

    void turn(int by);

    void assign();

    void focused();

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

private:
    class Rows;

    [[nodiscard]] std::vector<std::size_t> aired_in(int season) const;

    void told();

    void keyed();

    std::vector<EpisodeFile> files_;
    std::vector<Telecast> telecasts_;
    Aired present_;
    int season_ = 1;
    std::vector<std::optional<std::size_t>> pairs_;
    std::vector<bool> on_;
    std::shared_ptr<Rows> rows_;
    tal::Label* season_line_ = nullptr;
    tal::Table* list_ = nullptr;
    tal::Label* summary_ = nullptr;
    tal::Label* rest_ = nullptr;
    std::shared_ptr<tal::Action> go_;
    std::shared_ptr<tal::Action> cancel_;
    std::string keys_;
    tal::Hook standing_;
    tal::Hooks heard_;
};

}
