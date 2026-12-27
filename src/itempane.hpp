#pragma once

#include <array>
#include <cstddef>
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
#include "tal/layout.hpp"
#include "tal/task.hpp"
#include "tal/views.hpp"

#include "books.hpp"
#include "chips.hpp"
#include "intake.hpp"
#include "itemforms.hpp"
#include "viewport.hpp"

namespace twa {

class WorkSeeking;
class EpisodesPairing;
class EpisodesSection;
class DoublesSection;
class SeekSection;
class ResultsSection;
class DetailSection;
class AlbumSeeking;
class AlbumSeekSection;
class ReleasesSection;
struct ChangeSaid;
class BookSeeking;
class BookSeekSection;
class ComicSeeking;
class ComicSeekSection;
class SeriesSection;
class EditionsSection;
class TracksSection;
class ManualSection;
struct Suggestion;

enum class Mark;

[[nodiscard]] std::string titled_of(const Named& name);

[[nodiscard]] std::string named_of(const Intake::Item& one, bool detailed);

[[nodiscard]] char32_t review_letter(std::size_t place);

class Section : public tal::Column {
public:
    Section();

    [[nodiscard]] const std::vector<std::string>& lines() const { return lines_; }

    void clear();

    tal::Label& start_section(const std::string& name);

    tal::Label& line(std::string text, std::string kind = {});

    void keep_words(std::string text);

private:
    std::vector<std::string> lines_;
    std::vector<std::shared_ptr<tal::Node>> retired_;
    tal::Hook arranged_;
};

class FilesSection : public Section {
public:
    void show(const Intake& intake, std::size_t item);

    void show_pairing(const Intake& intake, const EpisodesPairing& pairing);

private:
    void list_folders(const Intake::Item& one, int widest);
};

struct HeadFact {
    std::string word;
    std::string text;
    bool missing = false;
};

class PaneHead : public tal::Row {
public:
    PaneHead();

    [[nodiscard]] HeadPicture& picture() const { return *picture_; }

    [[nodiscard]] const std::string& title() const { return *title_->text; }

    [[nodiscard]] std::vector<std::string> chips() const { return chips_->texts(); }

    [[nodiscard]] const std::string& whence() const { return *whence_->text; }

    [[nodiscard]] const std::string& whither() const { return *whither_->text; }

    void show(const std::string& title, const std::vector<SheetChip>& chips, const std::string& whence, const std::string& whither, const std::vector<HeadFact>& facts = {});

private:
    struct Fact {
        std::shared_ptr<tal::Row> row;
        tal::Label* word = nullptr;
        tal::Label* text = nullptr;
    };

    HeadPicture* picture_ = nullptr;
    tal::Column* words_ = nullptr;
    tal::Label* title_ = nullptr;
    ChipFlow* chips_ = nullptr;
    tal::Label* whence_ = nullptr;
    tal::Label* whither_ = nullptr;
    tal::Label* whence_word_ = nullptr;
    tal::Label* whither_word_ = nullptr;
    std::vector<Fact> facts_;
    int wide_ = 0;
};

class PaneBar : public tal::Column {
public:
    PaneBar();

    [[nodiscard]] bool raised() const { return raised_; }

    [[nodiscard]] const std::string& title() const { return *title_->text; }

    void raise(bool on);

    void show(const std::string& title, const std::vector<SheetChip>& chips);

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

private:
    tal::Label* title_ = nullptr;
    ChipFlow* chips_ = nullptr;
    bool raised_ = false;
};

class PaneScroll : public tal::Scroll {
public:
    explicit PaneScroll(Viewport& view);

protected:
    void paint(tal::Canvas& onto) const override;

private:
    const Viewport* view_;
};

struct PaneScrolled : tal::Event {};

struct PaneFocused : tal::Event {};

struct PaneRestated : tal::Event {};

struct PaneLeft : tal::Event {};

struct WorkChosen : tal::Event {
    WorkChosen(Recognized made, bool onward) : known(std::move(made)), next(onward) {}

    Recognized known;
    bool next;
};

struct NameGiven : tal::Event {
    explicit NameGiven(std::string typed) : text(std::move(typed)) {}

    std::string text;
};

struct ReleaseChosen : tal::Event {
    ReleaseChosen(AlbumRelease chosen, bool onward) : release(std::move(chosen)), next(onward) {}

    AlbumRelease release;
    bool next;
};

struct SeriesChosen : tal::Event {
    SeriesChosen(ComicEdition chosen, bool onward) : edition(std::move(chosen)), next(onward) {}

    ComicEdition edition;
    bool next;
};

struct EditionChosen : tal::Event {
    EditionChosen(BookEdition chosen, bool onward) : edition(std::move(chosen)), next(onward) {}

    BookEdition edition;
    bool next;
};

class ItemPane : public tal::Row {
public:
    using Settles = std::vector<std::pair<Settling, std::shared_ptr<tal::Action>>>;

    using Marks = std::vector<std::pair<Mark, std::shared_ptr<tal::Action>>>;

    enum class Part { other, seek, results, episodes, doubles, manual };

    explicit ItemPane(std::shared_ptr<Intake> intake);

    ~ItemPane() override;

    ItemPane(const ItemPane&) = delete;
    ItemPane& operator=(const ItemPane&) = delete;

    [[nodiscard]] const std::string& heading() const { return heading_; }

    [[nodiscard]] const PaneHead& head() const { return *head_; }

    [[nodiscard]] const PaneBar& bar() const { return *bar_; }

    [[nodiscard]] const Viewport& view() const { return *view_; }

    [[nodiscard]] const std::vector<std::string>& detail() const { return detail_; }

    [[nodiscard]] const Settles& settles() const { return settles_; }

    [[nodiscard]] const Marks& marks() const { return marks_; }

    [[nodiscard]] bool picking() const { return picking_; }

    [[nodiscard]] WorkSeeking* seeking() const { return seeking_; }

    [[nodiscard]] const SeekSection& seek() const { return *seek_; }

    [[nodiscard]] const ResultsSection& results() const { return *results_; }

    [[nodiscard]] const DetailSection& result() const { return *result_; }

    [[nodiscard]] EpisodesPairing* pairing() const { return pairing_; }

    [[nodiscard]] const EpisodesSection& episodes() const { return *episodes_; }

    [[nodiscard]] AlbumSeeking* album() const { return album_; }

    [[nodiscard]] const AlbumSeekSection& album_seek() const { return *album_seek_; }

    [[nodiscard]] const ReleasesSection& releases() const { return *releases_; }

    [[nodiscard]] BookSeeking* book() const { return book_; }

    [[nodiscard]] const BookSeekSection& book_seek() const { return *book_seek_; }

    [[nodiscard]] ComicSeeking* comic() const { return comic_; }

    [[nodiscard]] const ComicSeekSection& comic_seek() const { return *comic_seek_; }

    [[nodiscard]] const SeriesSection& series() const { return *series_; }

    [[nodiscard]] const EditionsSection& editions() const { return *editions_; }

    [[nodiscard]] const TracksSection& tracks() const { return *tracks_; }

    [[nodiscard]] const ManualSection& manual() const { return *manual_; }

    [[nodiscard]] bool naming() const;

    [[nodiscard]] Part focused() const;

    [[nodiscard]] bool scrolls() const { return view_->extent() > view_->window(); }

    void show(std::optional<std::size_t> item);

    void show_suggestion(const Suggestion& one);

    void show_group(const std::string& name, std::size_t count);

    bool focus_doubles();

    void page(int pages);

    bool focus_search();

    void seek_typed(std::string typed);

    bool tab(bool back);

    void pair_episodes(Recognized series);

    bool pick(std::size_t place);

    void say_refused(std::string why);

    void ask_name(std::string typed);

    void ask_book(const Book& known);

    void ask_comic(const Comic& known, bool several);

    bool return_to_search();

    void name_refused(std::string why);

private:

    void open_naming();

    void show_clash(const Intake::Item& one, const std::vector<Settling>& offered);

    void show_assessment(const Suggestion& one);

    void show_suggestion_body(const Suggestion& one);

    void show_marks(const Suggestion& one);

    void show_gaps(const Suggestion& one);

    void show_track_rows(const std::vector<ListedTrack>& rows, const std::vector<Track>& local, bool discs);

    void show_collection(const Suggestion& one);

    void show_addition(const Suggestion& one);

    void show_crew_wanted();

    void show_discography(const Suggestion& one);

    void show_sound(const Suggestion& one);

    void show_spectrum(const Suggestion& one);

    void show_other_description(const Intake::Item& one);

    void show_adds(const Intake::Item& one);

    void show_tags(const Intake::Item& one);

    void show_describing(const Intake::Item& one);

    void list_changes(const std::vector<ChangeSaid>& rows);

    void show_picture(const Intake::Item& one);

    [[nodiscard]] tal::Task<void> fetch_picture(std::string key, bool disk);

    [[nodiscard]] tal::Task<void> read_album_tracks(tal::Path folder);

    void lay_out_anew();

    void tell_restated();

    void focus_soon(tal::Node& one);

    void seek_item(const Intake::Item* one);

    void seek_album(const Intake::Item* one);

    void seek_book(const Intake::Item* one);

    void seek_comic(const Intake::Item* one);

    [[nodiscard]] std::shared_ptr<tal::Node> seek_section() const;

    void show_release_tracks();

    void refocus_search();

    void show_episodes_pairing();

    void show_files();

    void show_details();

    [[nodiscard]] std::optional<Identity> chosen() const;

    [[nodiscard]] std::optional<Identity> chosen_release() const;

    [[nodiscard]] std::optional<Identity> chosen_edition() const;

    [[nodiscard]] std::optional<Identity> chosen_series() const;

    std::shared_ptr<Intake> intake_;
    std::map<std::string, std::unique_ptr<WorkSeeking>> seekings_;
    WorkSeeking* seeking_ = nullptr;
    std::vector<std::unique_ptr<EpisodesPairing>> pairings_;
    EpisodesPairing* pairing_ = nullptr;
    std::map<std::string, std::unique_ptr<AlbumSeeking>> albums_;
    AlbumSeeking* album_ = nullptr;
    bool album_asking_ = false;
    std::map<std::string, std::unique_ptr<BookSeeking>> books_;
    std::map<std::string, std::unique_ptr<ComicSeeking>> comics_;
    BookSeeking* book_ = nullptr;
    bool book_asking_ = false;
    ComicSeeking* comic_ = nullptr;
    bool comic_asking_ = false;
    std::optional<std::size_t> item_;
    bool picking_ = false;
    bool linked_ = false;
    std::array<std::size_t, 3> seen_{};
    std::string heading_;
    std::vector<std::string> detail_;
    std::string picture_key_;
    std::map<std::string, tal::Bytes> pictures_;
    std::set<std::string> fetching_;
    PaneBar* bar_ = nullptr;
    Viewport* view_ = nullptr;
    PaneHead* head_ = nullptr;
    Section* sections_ = nullptr;
    FilesSection* files_ = nullptr;
    Section* adds_ = nullptr;
    tal::Column* content_ = nullptr;
    std::shared_ptr<SeekSection> seek_;
    std::shared_ptr<ResultsSection> results_;
    std::shared_ptr<DetailSection> result_;
    std::shared_ptr<EpisodesSection> episodes_;
    std::shared_ptr<DoublesSection> doubles_;
    bool doubles_held_ = false;
    std::shared_ptr<AlbumSeekSection> album_seek_;
    std::shared_ptr<ReleasesSection> releases_;
    std::shared_ptr<BookSeekSection> book_seek_;
    std::shared_ptr<EditionsSection> editions_;
    std::shared_ptr<ComicSeekSection> comic_seek_;
    std::shared_ptr<SeriesSection> series_;
    std::shared_ptr<TracksSection> tracks_;
    std::shared_ptr<ManualSection> manual_;
    Settles settles_;
    Marks marks_;
    tal::Hook seeking_heard_;
    tal::Hook pairing_heard_;
    tal::Hook album_heard_;
    tal::Hook book_heard_;
    tal::Hook comic_heard_;
    tal::Hook focusing_;
    tal::Hooks heard_;
    tal::Scope fetches_;
};

}
