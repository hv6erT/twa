#pragma once

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/http.hpp"
#include "tal/json.hpp"
#include "tal/port.hpp"
#include "tal/secrets.hpp"
#include "tal/task.hpp"

#include "albums.hpp"
#include "comiceditions.hpp"
#include "editions.hpp"
#include "evidence.hpp"
#include "hearing.hpp"
#include "web.hpp"

namespace twa {

struct Query {
    Form form = Form::film;
    std::string title{};
    std::optional<int> year{};

    friend bool operator==(const Query&, const Query&) = default;
};

struct Details {
    Candidate film{};
    std::vector<std::string> directors{};
    std::vector<std::string> genres{};
    std::string plot{};
    std::vector<Identity> known{};

    friend bool operator==(const Details&, const Details&) = default;
};

struct CollectionPart {
    std::string id{};
    std::string title{};
    std::optional<std::chrono::sys_days> released{};
    double rating = 0.0;
    std::uint32_t votes = 0;

    friend bool operator==(const CollectionPart&, const CollectionPart&) = default;
};

struct FilmCollection {
    std::string id{};
    std::string name{};
    std::vector<CollectionPart> parts{};

    friend bool operator==(const FilmCollection&, const FilmCollection&) = default;
};

struct StudioAlbum {
    std::string id{};
    std::string title{};
    std::optional<int> year{};
    double rating = 0.0;
    std::uint32_t votes = 0;
    std::uint32_t releases = 0;

    friend bool operator==(const StudioAlbum&, const StudioAlbum&) = default;
};

struct Collected {
    std::string film{};
    std::string collection{};

    friend bool operator==(const Collected&, const Collected&) = default;
};

struct Telecast {
    int season = 0;
    int number = 0;
    std::string title{};
    std::optional<std::chrono::minutes> runtime{};
    std::optional<std::chrono::sys_days> aired{};

    friend bool operator==(const Telecast&, const Telecast&) = default;
};

struct Poster {
    std::string small{};
    std::string large{};
    std::string language{};
    int wide = 0;
    int high = 0;

    friend bool operator==(const Poster&, const Poster&) = default;
};

class Pacer {
public:
    Pacer(std::size_t most, std::size_t per, std::chrono::milliseconds window);

    Pacer(const Pacer&) = delete;
    Pacer& operator=(const Pacer&) = delete;

    [[nodiscard]] tal::Task<void> turn();

    [[nodiscard]] bool take();

    void finish();

    void hold(std::chrono::milliseconds much);

private:
    std::size_t most_;
    std::size_t per_;
    std::chrono::milliseconds window_;
    std::size_t going_ = 0;
    std::vector<std::chrono::steady_clock::time_point> started_;
    std::chrono::steady_clock::time_point held_until_{};
    std::vector<tal::Pending<void>> waiting_;
};

enum class Offering { details, telecasts, posters, backdrops, releases, editions, covers, hearing, collections, people, discographies, books, comics };

enum class Subject { films, music, books, comics };

class Source {
public:
    virtual ~Source() = default;

    [[nodiscard]] virtual std::string_view id() const = 0;

    [[nodiscard]] virtual Subject subject() const { return Subject::films; }

    [[nodiscard]] virtual tal::Task<std::vector<Candidate>> sought(Query asked) = 0;

    [[nodiscard]] virtual tal::Task<std::vector<Candidate>> identified(Form form, Identity known);

    [[nodiscard]] virtual bool knows(std::string_view kind) const;

    [[nodiscard]] virtual bool offers(Offering what) const;

    [[nodiscard]] virtual tal::Task<std::vector<Details>> described(Form form, Identity known);

    [[nodiscard]] virtual tal::Task<std::vector<Telecast>> telecasts(Identity known);

    [[nodiscard]] virtual tal::Task<std::vector<Poster>> posters(Form form, Identity known);

    [[nodiscard]] virtual tal::Task<std::vector<Poster>> backdrops(Form form, Identity known);

    [[nodiscard]] virtual tal::Task<std::vector<AlbumRelease>> releases(AlbumAsked asked);

    [[nodiscard]] virtual tal::Task<std::optional<AlbumRelease>> released(std::string id);

    [[nodiscard]] virtual tal::Task<std::vector<AlbumRelease>> editions(std::string group);

    [[nodiscard]] virtual tal::Task<std::vector<Poster>> covers(Identity known);

    [[nodiscard]] virtual tal::Task<Collected> collected(Identity known);

    [[nodiscard]] virtual tal::Task<std::optional<FilmCollection>> collection(std::string id);

    [[nodiscard]] virtual tal::Task<std::string> person_named(Identity person);

    [[nodiscard]] virtual tal::Task<std::vector<StudioAlbum>> discography(std::string artist);

    [[nodiscard]] virtual tal::Task<std::vector<Heard>> heard(Fingerprint print);

    [[nodiscard]] virtual tal::Task<std::vector<BookEdition>> books(BookAsked asked);

    [[nodiscard]] virtual tal::Task<std::vector<ComicEdition>> comics(std::string series);

protected:
    [[nodiscard]] tal::Task<tal::json::Value> answered(Web& web, Pacer& pace, tal::net::Request one) const;
};

class TmdbSource : public Source {
public:
    explicit TmdbSource(tal::Port<Web> web = {}, tal::Port<tal::Secrets> secrets = {});

    [[nodiscard]] std::string_view id() const override { return "tmdb"; }

    [[nodiscard]] bool offers(Offering what) const override;

    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query asked) override;

    [[nodiscard]] tal::Task<std::vector<Candidate>> identified(Form form, Identity known) override;

    [[nodiscard]] bool knows(std::string_view kind) const override;

    [[nodiscard]] tal::Task<std::vector<Details>> described(Form form, Identity known) override;

    [[nodiscard]] tal::Task<std::vector<Telecast>> telecasts(Identity known) override;

    [[nodiscard]] tal::Task<std::vector<Poster>> posters(Form form, Identity known) override;

    [[nodiscard]] tal::Task<std::vector<Poster>> backdrops(Form form, Identity known) override;

    [[nodiscard]] tal::Task<Collected> collected(Identity known) override;

    [[nodiscard]] tal::Task<std::optional<FilmCollection>> collection(std::string id) override;

    [[nodiscard]] tal::Task<std::string> person_named(Identity person) override;

    [[nodiscard]] static tal::net::Request checking(std::string_view key);

private:
    [[nodiscard]] tal::net::Request request(std::string_view key, std::string target) const;

    [[nodiscard]] tal::Task<std::string> numbered(std::string key, Form form, Identity known);

    [[nodiscard]] static Candidate found_in(const tal::json::Value& one, Form form);

    [[nodiscard]] tal::Task<Candidate> detailed(std::string key, Candidate one);

    [[nodiscard]] tal::Task<std::vector<Poster>> imaged(Form form, Identity known, std::string_view kind, std::string_view small, std::string_view large);

    tal::Port<Web> web_;
    tal::Port<tal::Secrets> secrets_;
    Pacer pace_;
};

class WikidataSource : public Source {
public:
    explicit WikidataSource(tal::Port<Web> web = {});

    [[nodiscard]] std::string_view id() const override { return "wikidata"; }

    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query asked) override;

    [[nodiscard]] tal::Task<std::vector<Candidate>> identified(Form form, Identity known) override;

    [[nodiscard]] bool knows(std::string_view kind) const override;

private:
    [[nodiscard]] tal::Task<std::vector<Candidate>> entities(std::vector<std::string> ids, Form form);

    tal::Port<Web> web_;
    Pacer pace_;
};

class TvmazeSource : public Source {
public:
    explicit TvmazeSource(tal::Port<Web> web = {});

    [[nodiscard]] std::string_view id() const override { return "tvmaze"; }

    [[nodiscard]] bool offers(Offering what) const override;

    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query asked) override;

    [[nodiscard]] tal::Task<std::vector<Candidate>> identified(Form form, Identity known) override;

    [[nodiscard]] bool knows(std::string_view kind) const override;

    [[nodiscard]] tal::Task<std::vector<Telecast>> telecasts(Identity known) override;

private:
    tal::Port<Web> web_;
    Pacer pace_;
};

class AnilistSource : public Source {
public:
    explicit AnilistSource(tal::Port<Web> web = {});

    [[nodiscard]] std::string_view id() const override { return "anilist"; }

    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query asked) override;

    [[nodiscard]] tal::Task<std::vector<Candidate>> identified(Form form, Identity known) override;

    [[nodiscard]] bool knows(std::string_view kind) const override;

private:
    tal::Port<Web> web_;
    Pacer pace_;
};

class MusicBrainzSource : public Source {
public:
    explicit MusicBrainzSource(tal::Port<Web> web = {});

    [[nodiscard]] std::string_view id() const override { return "musicbrainz"; }

    [[nodiscard]] bool offers(Offering what) const override;

    [[nodiscard]] Subject subject() const override { return Subject::music; }

    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query asked) override;

    [[nodiscard]] tal::Task<std::vector<AlbumRelease>> editions(std::string group) override;

    [[nodiscard]] tal::Task<std::vector<StudioAlbum>> discography(std::string artist) override;

    [[nodiscard]] tal::Task<std::vector<AlbumRelease>> releases(AlbumAsked asked) override;

    [[nodiscard]] tal::Task<std::optional<AlbumRelease>> released(std::string id) override;

    [[nodiscard]] static std::string searched(const AlbumAsked& asked);

private:
    tal::Port<Web> web_;
    Pacer pace_;
};

class CoverArtSource : public Source {
public:
    explicit CoverArtSource(tal::Port<Web> web = {});

    [[nodiscard]] std::string_view id() const override { return "coverart"; }

    [[nodiscard]] bool offers(Offering what) const override;

    [[nodiscard]] Subject subject() const override { return Subject::music; }

    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query asked) override;

    [[nodiscard]] tal::Task<std::vector<Poster>> covers(Identity known) override;

private:
    tal::Port<Web> web_;
    Pacer pace_;
};

class AcoustidSource : public Source {
public:
    explicit AcoustidSource(tal::Port<Web> web = {}, tal::Port<tal::Secrets> secrets = {});

    [[nodiscard]] std::string_view id() const override { return "acoustid"; }

    [[nodiscard]] bool offers(Offering what) const override;

    [[nodiscard]] Subject subject() const override { return Subject::music; }

    [[nodiscard]] tal::Task<std::vector<Candidate>> sought(Query asked) override;

    [[nodiscard]] tal::Task<std::vector<Heard>> heard(Fingerprint print) override;

    [[nodiscard]] static tal::net::Request checking(std::string_view key);

    [[nodiscard]] static std::optional<bool> accepted(const tal::net::Response& answer);

private:
    [[nodiscard]] static tal::net::Request lookup(std::string_view key, const Fingerprint& print);

    tal::Port<Web> web_;
    tal::Port<tal::Secrets> secrets_;
    Pacer pace_;
};

[[nodiscard]] std::string query_encoded(std::string_view text);

[[nodiscard]] tal::net::Request request_to(std::string address, std::string method = "GET");

[[nodiscard]] std::vector<int> years_in(const std::vector<std::string>& dates);

[[nodiscard]] std::optional<std::chrono::sys_days> day_read(std::string_view text);

[[nodiscard]] std::string day_written(std::chrono::sys_days day);

}
