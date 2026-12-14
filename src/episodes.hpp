#pragma once

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "inquiry.hpp"
#include "library.hpp"
#include "shelving.hpp"
#include "sources.hpp"

namespace twa {

class Intake;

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

struct PairingChanged : tal::Event {};

class EpisodesPairing {
public:
    struct Pair {
        std::optional<int> number{};
        bool on = true;

        friend bool operator==(const Pair&, const Pair&) = default;
    };

    EpisodesPairing(std::shared_ptr<Intake> intake, std::size_t item, Recognized series);

    EpisodesPairing(const EpisodesPairing&) = delete;
    EpisodesPairing& operator=(const EpisodesPairing&) = delete;

    [[nodiscard]] const Recognized& series() const { return series_; }

    [[nodiscard]] const std::string& source() const { return source_; }

    [[nodiscard]] bool asking() const { return asking_; }

    [[nodiscard]] bool listed() const { return !telecasts_.empty(); }

    [[nodiscard]] const std::vector<EpisodeFile>& files() const { return files_; }

    [[nodiscard]] const std::vector<Pair>& pairs() const { return pairs_; }

    [[nodiscard]] const std::vector<Telecast>& telecasts() const { return telecasts_; }

    [[nodiscard]] const Aired& present() const { return present_; }

    [[nodiscard]] int season() const { return season_; }

    [[nodiscard]] std::optional<std::size_t> place_of(std::size_t item) const;

    [[nodiscard]] const Telecast* listed_of(std::size_t file) const;

    [[nodiscard]] std::optional<Telecast> episode(std::size_t file) const;

    [[nodiscard]] bool doubled(std::size_t file) const;

    [[nodiscard]] std::vector<std::pair<int, int>> given() const;

    [[nodiscard]] std::vector<std::pair<int, int>> twice() const;

    [[nodiscard]] std::vector<std::pair<int, int>> unfiled() const;

    void step(std::size_t file, int by);

    void number(std::size_t file, int value);

    void number_from(std::size_t from);

    void toggle(std::size_t file);

    void turn(int by);

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    [[nodiscard]] tal::Task<void> ask_sources();

    [[nodiscard]] std::vector<int> aired_in(int season) const;

    void pair_anew();

    void apply();

    std::weak_ptr<Intake> intake_;
    Recognized series_;
    std::string source_;
    Server server_ = Server::jellyfin;
    std::vector<EpisodeFile> files_;
    std::vector<Pair> pairs_;
    std::vector<std::optional<Telecast>> given_;
    std::vector<Telecast> telecasts_;
    Aired present_;
    int season_ = 1;
    bool asking_ = true;
    tal::Bell bell_;
    tal::Scope asks_;
};

}
