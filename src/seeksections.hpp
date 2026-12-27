#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/views.hpp"

#include "episodes.hpp"
#include "itempane.hpp"
#include "seeking.hpp"

namespace twa {

struct ResultPicked : tal::Event {
    ResultPicked(std::size_t which, bool onward) : candidate(which), next(onward) {}

    std::size_t candidate;
    bool next;
};

class SeekSection : public Section {
public:
    SeekSection();

    [[nodiscard]] tal::Field& title() const { return *title_; }

    [[nodiscard]] tal::Field& year() const { return *year_; }

    [[nodiscard]] const std::vector<tal::Label*>& chips() const { return chips_; }

    [[nodiscard]] const tal::Label& clues() const { return *clues_; }

    [[nodiscard]] const tal::Label& sources() const { return *sources_; }

    void bind(WorkSeeking* seeking);

    void show();

private:
    void show_clue();

    void show_sources();

    WorkSeeking* seeking_ = nullptr;
    bool filling_ = false;
    tal::Field* title_ = nullptr;
    tal::Field* year_ = nullptr;
    std::vector<tal::Label*> chips_;
    tal::Label* clues_ = nullptr;
    tal::Label* sources_ = nullptr;
    tal::Hooks heard_;
};

class ResultList : public Section {
public:
    class Rows;

    explicit ResultList(const std::string& name);

    [[nodiscard]] tal::Table& results() const { return *results_; }

    [[nodiscard]] const tal::Label& note() const { return *note_; }

    [[nodiscard]] std::optional<std::size_t> candidate() const;

    [[nodiscard]] std::size_t place() const { return *results_->current; }

protected:
    void show_found(const std::vector<std::size_t>* order);

    void lay_out(std::vector<tal::Heading> columns, std::vector<std::vector<tal::Entry>> rows);

    void set_note(std::string text, std::string kind);

private:
    const std::vector<std::size_t>* order_ = nullptr;
    std::shared_ptr<Rows> rows_;
    tal::Table* results_ = nullptr;
    tal::Label* note_ = nullptr;
    std::shared_ptr<tal::Node> note_held_;
    tal::Hooks heard_;
};

class ResultsSection : public ResultList {
public:
    ResultsSection();

    void bind(WorkSeeking* seeking);

    void show(const std::optional<Identity>& chosen);

private:
    WorkSeeking* seeking_ = nullptr;
};

class ReleasesSection : public ResultList {
public:
    ReleasesSection();

    void bind(AlbumSeeking* seeking);

    void show(const std::optional<Identity>& chosen, bool asking);

    void say_refused(std::string why);

private:
    AlbumSeeking* seeking_ = nullptr;
    std::string refusal_;
};

class AlbumSeekSection : public Section {
public:
    AlbumSeekSection();

    [[nodiscard]] tal::Field& artist() const { return *artist_; }

    [[nodiscard]] tal::Field& album() const { return *album_; }

    [[nodiscard]] const tal::Label& sources() const { return *sources_; }

    void bind(AlbumSeeking* seeking);

    void show();

private:
    AlbumSeeking* seeking_ = nullptr;
    bool filling_ = false;
    tal::Field* artist_ = nullptr;
    tal::Field* album_ = nullptr;
    tal::Label* sources_ = nullptr;
    tal::Hooks heard_;
};

class EditionsSection : public ResultList {
public:
    EditionsSection();

    void bind(BookSeeking* seeking);

    void show(const std::optional<Identity>& chosen, bool asking);

private:
    BookSeeking* seeking_ = nullptr;
};

class BookSeekSection : public Section {
public:
    BookSeekSection();

    [[nodiscard]] tal::Field& author() const { return *author_; }

    [[nodiscard]] tal::Field& title() const { return *title_; }

    [[nodiscard]] tal::Field& narrator() const { return *narrator_; }

    [[nodiscard]] const tal::Label& sources() const { return *sources_; }

    [[nodiscard]] std::vector<tal::Field*> fields() const;

    void bind(BookSeeking* seeking);

    void show();

private:
    void take_fields();

    BookSeeking* seeking_ = nullptr;
    bool filling_ = false;
    tal::Row* asking_ = nullptr;
    std::shared_ptr<tal::Row> read_by_;
    tal::Field* author_ = nullptr;
    tal::Field* title_ = nullptr;
    tal::Field* narrator_ = nullptr;
    tal::Label* sources_ = nullptr;
    tal::Hooks heard_;
};

class SeriesSection : public ResultList {
public:
    SeriesSection();

    void bind(ComicSeeking* seeking);

    void show(const std::optional<Identity>& chosen, bool asking);

private:
    ComicSeeking* seeking_ = nullptr;
};

class ComicSeekSection : public Section {
public:
    ComicSeekSection();

    [[nodiscard]] tal::Field& series() const { return *series_; }

    [[nodiscard]] tal::Field& began() const { return *began_; }

    [[nodiscard]] const tal::Label& sources() const { return *sources_; }

    void bind(ComicSeeking* seeking);

    void show();

private:
    void take_fields();

    ComicSeeking* seeking_ = nullptr;
    bool filling_ = false;
    tal::Field* series_ = nullptr;
    tal::Field* began_ = nullptr;
    tal::Label* sources_ = nullptr;
    tal::Hooks heard_;
};

class TracksSection : public Section {
public:
    TracksSection();

    [[nodiscard]] const tal::Table& tracks() const { return *tracks_; }

    [[nodiscard]] std::string named() const { return *named_->text; }

    void show(const AlbumSeeking& seeking, std::optional<std::size_t> release, std::size_t place);

    [[nodiscard]] const std::string& evidence() const { return evidence_; }

private:
    std::shared_ptr<ResultList::Rows> rows_;
    tal::Label* named_ = nullptr;
    tal::Table* tracks_ = nullptr;
    tal::Label* evidenced_ = nullptr;
    std::string evidence_;
};

class ManualSection : public Section {
public:
    ManualSection();

    [[nodiscard]] tal::Field& field() const { return asked_.empty() ? *field_ : *asked_.front(); }

    [[nodiscard]] std::vector<tal::Field*> fields() const;

    [[nodiscard]] tal::Field* after(const tal::Node& one, bool back) const;

    [[nodiscard]] bool of_book() const { return shape_ == Shape::book; }

    [[nodiscard]] bool parted() const { return shape_ != Shape::name; }

    [[nodiscard]] const tal::Label& note() const { return *note_; }

    [[nodiscard]] std::string typed() const;

    void show(std::string typed, bool music);

    void show_book(const Book& one);

    void show_comic(const Comic& one, bool several);

    void say_refused(std::string why);

private:
    enum class Shape { name, book, comic, comics };

    [[nodiscard]] std::vector<std::shared_ptr<tal::Row>> rows_of(Shape shape) const;

    void turn_to(Shape shape);

    bool music_ = false;
    Shape shape_ = Shape::name;
    std::shared_ptr<tal::Row> asking_;
    std::vector<tal::Field*> asked_;
    std::vector<std::shared_ptr<tal::Row>> comic_rows_;
    std::vector<tal::Field*> comic_fields_;
    std::vector<std::shared_ptr<tal::Row>> book_rows_;
    std::vector<tal::Field*> book_fields_;
    tal::Label* named_ = nullptr;
    tal::Field* field_ = nullptr;
    tal::Label* note_ = nullptr;
};

class DetailSection : public Section {
public:
    void show(const WorkSeeking& seeking, std::optional<std::size_t> candidate, std::size_t place);

    [[nodiscard]] const std::string& facts() const { return facts_; }

    [[nodiscard]] const std::string& about() const { return about_; }

    [[nodiscard]] const std::string& evidence() const { return evidence_; }

private:
    std::string facts_;
    std::string about_;
    std::string evidence_;
};

struct DoubledRow {
    std::string place{};
    std::string track{};
    std::string there{};
    std::string q{};
    std::string size{};

    friend bool operator==(const DoubledRow&, const DoubledRow&) = default;
};

class DoublesSection : public Section {
public:
    DoublesSection();

    [[nodiscard]] tal::Table& tracks() const;

    void bind(std::shared_ptr<Intake> intake, std::optional<std::size_t> item, std::vector<DoubledRow> rows);

private:
    class Rows;

    std::shared_ptr<Rows> rows_;
    tal::Table* tracks_ = nullptr;
    std::shared_ptr<Intake> intake_;
    std::optional<std::size_t> item_;
    std::vector<DoubledRow> listed_;
    tal::Hooks heard_;
};

class EpisodesSection : public Section {
public:
    EpisodesSection();

    [[nodiscard]] tal::Table& files() const;

    [[nodiscard]] const tal::Label& season() const { return *season_; }

    [[nodiscard]] const tal::Label& summary() const { return *summary_; }

    [[nodiscard]] std::string named() const { return *named_->text; }

    void bind(EpisodesPairing* pairing);

    void show();

private:
    class Rows;
    class Files;

    void take_digit(int digit);

    EpisodesPairing* pairing_ = nullptr;
    std::shared_ptr<Rows> rows_;
    tal::Label* named_ = nullptr;
    tal::Label* season_ = nullptr;
    Files* files_ = nullptr;
    tal::Label* summary_ = nullptr;
    tal::Hooks heard_;
};

}
