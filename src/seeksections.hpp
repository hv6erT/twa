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

    void shown();

private:
    void clued();

    void sourced();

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
    void ordered(const std::vector<std::size_t>* order);

    void laid(std::vector<tal::Heading> columns, std::vector<std::vector<tal::Entry>> rows);

    void noted(std::string text, std::string kind);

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

    void shown(const std::optional<Identity>& chosen);

private:
    WorkSeeking* seeking_ = nullptr;
};

class ReleasesSection : public ResultList {
public:
    ReleasesSection();

    void bind(AlbumSeeking* seeking);

    void shown(const std::optional<Identity>& chosen, bool asking);

    void refused(std::string why);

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

    void shown();

private:
    AlbumSeeking* seeking_ = nullptr;
    bool filling_ = false;
    tal::Field* artist_ = nullptr;
    tal::Field* album_ = nullptr;
    tal::Label* sources_ = nullptr;
    tal::Hooks heard_;
};

class TracksSection : public Section {
public:
    TracksSection();

    [[nodiscard]] const tal::Table& tracks() const { return *tracks_; }

    [[nodiscard]] std::string named() const { return *named_->text; }

    void shown(const AlbumSeeking& seeking, std::optional<std::size_t> release, std::size_t place);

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

    [[nodiscard]] tal::Field& field() const { return *field_; }

    [[nodiscard]] const tal::Label& note() const { return *note_; }

    void shown(std::string typed, bool music);

    void refused(std::string why);

private:
    bool music_ = false;
    tal::Label* named_ = nullptr;
    tal::Field* field_ = nullptr;
    tal::Label* note_ = nullptr;
};

class DetailSection : public Section {
public:
    void shown(const WorkSeeking& seeking, std::optional<std::size_t> candidate, std::size_t place);

    [[nodiscard]] const std::string& facts() const { return facts_; }

    [[nodiscard]] const std::string& about() const { return about_; }

    [[nodiscard]] const std::string& evidence() const { return evidence_; }

private:
    std::string facts_;
    std::string about_;
    std::string evidence_;
};

class EpisodesSection : public Section {
public:
    EpisodesSection();

    [[nodiscard]] tal::Table& files() const { return *files_; }

    [[nodiscard]] const tal::Label& season() const { return *season_; }

    [[nodiscard]] const tal::Label& summary() const { return *summary_; }

    [[nodiscard]] std::string named() const { return *named_->text; }

    void bind(EpisodesPairing* pairing);

    void shown();

private:
    class Rows;

    void typed(int digit);

    EpisodesPairing* pairing_ = nullptr;
    std::shared_ptr<Rows> rows_;
    tal::Label* named_ = nullptr;
    tal::Label* season_ = nullptr;
    tal::Table* files_ = nullptr;
    tal::Label* summary_ = nullptr;
    std::optional<std::size_t> typing_;
    tal::Hooks heard_;
};

}
