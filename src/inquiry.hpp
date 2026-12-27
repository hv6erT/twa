#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/clock.hpp"
#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "comiceditions.hpp"
#include "evidence.hpp"
#include "editions.hpp"
#include "sources.hpp"

namespace twa {

struct Reply {
    std::vector<Candidate> candidates{};
    std::string asked{};
    tal::json::Value value{};

    friend bool operator==(const Reply&, const Reply&) = default;
};

[[nodiscard]] std::string asked_key(const Query& asked);

[[nodiscard]] std::string asked_key(Form form, const Identity& known);

[[nodiscard]] tal::Path replies_file(const tal::Path& root, std::string_view source);

[[nodiscard]] tal::json::Value candidate_saved(const Candidate& one);

[[nodiscard]] std::optional<Candidate> candidate_read(const tal::json::Value& record);

[[nodiscard]] tal::json::Value details_saved(const Details& one);

[[nodiscard]] tal::json::Value release_saved(const AlbumRelease& one);

[[nodiscard]] std::optional<AlbumRelease> release_read(const tal::json::Value& record);

[[nodiscard]] std::optional<Details> details_read(const tal::json::Value& record);

class Replies {
public:
    Replies(tal::Port<tal::fs::Files> files, tal::Path root, std::string source);

    Replies(const Replies&) = delete;
    Replies& operator=(const Replies&) = delete;

    [[nodiscard]] const std::string& source() const { return source_; }

    [[nodiscard]] std::size_t size() const { return held_.size(); }

    [[nodiscard]] bool changed() const { return changed_; }

    [[nodiscard]] tal::Task<void> read();

    [[nodiscard]] const Reply* of(const std::string& key) const;

    void keep(const std::string& key, Reply given);

    [[nodiscard]] tal::Task<void> write();

private:
    tal::Port<tal::fs::Files> files_;
    tal::Path root_;
    std::string source_;
    std::map<std::string, Reply> held_;
    bool changed_ = false;
};

struct Consulted {
    std::vector<Candidate> candidates{};
    Judged judged{};
    std::vector<std::string> answered{};
    std::vector<std::string> silent{};
    bool identified = false;

    [[nodiscard]] const Candidate* best() const;

    friend bool operator==(const Consulted&, const Consulted&) = default;
};

[[nodiscard]] bool same_film(const Candidate& one, const Candidate& other);

[[nodiscard]] Candidate merged(Candidate one, const Candidate& other);

struct BooksHeard {
    std::vector<BookEdition> editions{};
    std::vector<std::pair<std::string, std::size_t>> answered{};
    std::vector<std::string> silent{};
    std::string why{};

    friend bool operator==(const BooksHeard&, const BooksHeard&) = default;
};

struct ComicsHeard {
    std::vector<ComicEdition> editions{};
    std::vector<std::pair<std::string, std::size_t>> answered{};
    std::vector<std::string> silent{};
    std::string why{};

    friend bool operator==(const ComicsHeard&, const ComicsHeard&) = default;
};

class Inquiry {
public:
    Inquiry(tal::Port<tal::fs::Files> files, tal::Path root, std::vector<std::shared_ptr<Source>> sources, tal::Port<tal::Clock> clock = {});

    Inquiry(const Inquiry&) = delete;
    Inquiry& operator=(const Inquiry&) = delete;

    [[nodiscard]] const std::vector<std::shared_ptr<Source>>& sources() const { return sources_; }

    [[nodiscard]] std::size_t asked(std::string_view source) const;

    [[nodiscard]] tal::Task<Consulted> consulted(Clues clues, Form form, std::vector<Identity> known, bool again);

    [[nodiscard]] tal::Task<std::vector<Candidate>> heard(std::size_t source, Clues clues, Form form, bool again);

    [[nodiscard]] tal::Task<std::vector<Candidate>> identified(std::size_t source, Form form, Identity number, bool again);

    void join(Consulted& made, std::size_t source, const std::vector<Candidate>& found, const Clues& clues) const;

    [[nodiscard]] tal::Task<std::optional<Details>> details(Form form, std::vector<Identity> known);

    [[nodiscard]] tal::Task<std::vector<Telecast>> telecasts(std::vector<Identity> known, std::optional<std::chrono::days> fresh = std::nullopt);

    [[nodiscard]] tal::Task<std::vector<Poster>> posters(Form form, std::vector<Identity> known);

    [[nodiscard]] tal::Task<std::vector<Poster>> backdrops(Form form, std::vector<Identity> known);

    [[nodiscard]] tal::Task<std::vector<AlbumRelease>> releases(AlbumAsked asked);

    [[nodiscard]] tal::Task<std::vector<AlbumRelease>> editions(std::string group, std::chrono::days fresh);

    [[nodiscard]] tal::Task<std::vector<Poster>> covers(std::vector<Identity> known);

    [[nodiscard]] tal::Task<Collected> collected(std::vector<Identity> known, std::chrono::days fresh);

    [[nodiscard]] tal::Task<std::optional<FilmCollection>> collection(std::string id, std::chrono::days fresh);

    [[nodiscard]] tal::Task<std::string> person_named(Identity person, std::chrono::days fresh);

    [[nodiscard]] tal::Task<std::vector<StudioAlbum>> discography(std::string artist, std::chrono::days fresh);

    [[nodiscard]] tal::Task<BooksHeard> books(BookAsked asked);

    [[nodiscard]] tal::Task<ComicsHeard> comics(std::string series);

    [[nodiscard]] tal::Task<void> keep();

private:
    enum class Asking { details, telecasts, posters, backdrops, covers };

    [[nodiscard]] tal::Task<std::vector<Poster>> pictures(Form form, std::vector<Identity> known, Asking what);

    [[nodiscard]] tal::Task<void> open_kept();

    [[nodiscard]] bool askable(std::size_t at, Offering what, std::optional<tal::Trouble>& failed) const;

    void note_failure(std::size_t at, const tal::Trouble& why, std::optional<tal::Trouble>& failed);

    [[nodiscard]] tal::Task<std::vector<Candidate>> answer_of(std::size_t source, std::string key, Form form, std::optional<Query> query, std::optional<Identity> known, bool again);

    [[nodiscard]] tal::Task<std::optional<tal::json::Value>> valued(std::size_t source, std::string key, Asking what, Form form, Identity known,
                                                                    std::optional<std::chrono::days> fresh = std::nullopt);

    [[nodiscard]] std::string today() const;

    tal::Port<tal::fs::Files> files_;
    tal::Path root_;
    std::vector<std::shared_ptr<Source>> sources_;
    tal::Port<tal::Clock> clock_;
    int now_;
    std::vector<std::unique_ptr<Replies>> replies_;
    std::vector<std::size_t> asked_;
    std::vector<std::optional<tal::Trouble>> refused_;
    bool opened_ = false;
    bool opening_ = false;
    std::vector<tal::Pending<void>> openers_;
    bool keeping_ = false;
    bool kept_again_ = false;
};

}
