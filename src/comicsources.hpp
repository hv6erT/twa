#pragma once

#include <chrono>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/clock.hpp"
#include "tal/http.hpp"
#include "tal/json.hpp"
#include "tal/port.hpp"
#include "tal/secrets.hpp"
#include "tal/task.hpp"

#include "comiceditions.hpp"
#include "sources.hpp"
#include "web.hpp"

namespace twa {

inline constexpr std::string_view comicvine_secret = "twa: Comic Vine";

class NationalComicsSource : public Source {
public:
    explicit NationalComicsSource(tal::Port<Web> web = {});

    [[nodiscard]] std::string_view id() const override { return "bn-comics"; }

    [[nodiscard]] bool offers(Offering what) const override { return what == Offering::comics; }

    [[nodiscard]] Subject subject() const override { return Subject::comics; }

    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query asked) override;

    [[nodiscard]] tal::Task<std::vector<ComicEdition>> comics(std::string series) override;

private:
    [[nodiscard]] tal::Task<std::vector<tal::json::Value>> records(std::string catalogue, std::string series);

    tal::Port<Web> web_;
    Pacer pace_;
};

class AnilistMangaSource : public Source {
public:
    explicit AnilistMangaSource(tal::Port<Web> web = {});

    [[nodiscard]] std::string_view id() const override { return "anilist-manga"; }

    [[nodiscard]] bool offers(Offering what) const override { return what == Offering::comics; }

    [[nodiscard]] Subject subject() const override { return Subject::comics; }

    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query asked) override;

    [[nodiscard]] tal::Task<std::vector<ComicEdition>> comics(std::string series) override;

private:
    tal::Port<Web> web_;
    Pacer pace_;
};

class ComicVineSource : public Source {
public:
    explicit ComicVineSource(tal::Port<Web> web = {}, tal::Port<tal::Secrets> secrets = {});

    [[nodiscard]] std::string_view id() const override { return "comicvine"; }

    [[nodiscard]] bool offers(Offering what) const override { return what == Offering::comics; }

    [[nodiscard]] Subject subject() const override { return Subject::comics; }

    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query asked) override;

    [[nodiscard]] tal::Task<std::vector<ComicEdition>> comics(std::string series) override;

    [[nodiscard]] static tal::net::Request checking(std::string_view key);

    [[nodiscard]] static std::optional<bool> accepted(const tal::net::Response& answer);

private:
    [[nodiscard]] tal::Task<tal::json::Value> asked_of(std::string address, bool searching);

    tal::Port<Web> web_;
    tal::Port<tal::Secrets> secrets_;
    Pacer pace_;
    std::deque<std::chrono::steady_clock::time_point> searches_;
    std::deque<std::chrono::steady_clock::time_point> issues_;
};

}
