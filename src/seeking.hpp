#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/event.hpp"
#include "tal/task.hpp"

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

struct SeekingChanged : tal::Event {
    enum class Part { asking, results, details };

    explicit SeekingChanged(Part what) : part(what) {}

    Part part;
};

class WorkSeeking {
public:
    enum class Heard { waiting, asking, answered, silent };

    WorkSeeking(Recognized known, Server server, Titling titling, std::shared_ptr<Inquiry> inquiry);

    WorkSeeking(const WorkSeeking&) = delete;
    WorkSeeking& operator=(const WorkSeeking&) = delete;

    [[nodiscard]] const Recognized& known() const { return known_; }

    [[nodiscard]] const std::shared_ptr<Inquiry>& inquiry() const { return inquiry_; }

    [[nodiscard]] const std::string& title() const { return title_; }

    [[nodiscard]] const std::string& year() const { return year_; }

    [[nodiscard]] Seeking seeking() const { return seeking_; }

    [[nodiscard]] bool searching() const { return searching_; }

    [[nodiscard]] std::size_t searches() const { return searches_made_; }

    [[nodiscard]] bool answered() const { return searches_made_ > 0 || known_.consulted.has_value(); }

    [[nodiscard]] const std::vector<Heard>& heard() const { return heard_from_; }

    [[nodiscard]] const std::vector<std::size_t>& counted() const { return counted_; }

    [[nodiscard]] const Consulted& found() const { return found_; }

    [[nodiscard]] const std::vector<std::size_t>& order() const { return order_; }

    [[nodiscard]] const std::optional<Link>& link() const { return link_; }

    [[nodiscard]] bool by_link() const { return link_ && !link_named_; }

    [[nodiscard]] bool link_named() const { return link_named_; }

    [[nodiscard]] bool unrecognized() const { return unrecognized_; }

    [[nodiscard]] const std::vector<std::string>& unknown_to() const { return unknown_to_; }

    [[nodiscard]] std::string file_said() const;

    [[nodiscard]] const std::optional<Details>* details(std::size_t candidate) const;

    [[nodiscard]] bool detailing() const { return detailing_.has_value(); }

    [[nodiscard]] Clues clues() const;

    [[nodiscard]] Recognized chosen(std::size_t candidate) const;

    [[nodiscard]] std::string evidence(std::size_t candidate) const;

    void take_typed(std::string title, std::string year);

    void search();

    void search_for(std::string typed);

    void seek(Seeking how);

    void point(std::optional<std::size_t> candidate);

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    [[nodiscard]] tal::Task<void> search_after_rest();

    [[nodiscard]] tal::Task<void> ask_sources();

    [[nodiscard]] tal::Task<Consulted> consult(Clues clues, Seeking how);

    [[nodiscard]] tal::Task<Consulted> ask_by_link(Link link, Seeking how);

    [[nodiscard]] tal::Task<std::vector<Candidate>> ask_by_number(std::size_t at, twa::Form form, Identity number, Consulted& made);

    [[nodiscard]] tal::Task<void> ask_details_later();

    [[nodiscard]] tal::Task<void> ask_details(std::size_t candidate);

    void tell_part(SeekingChanged::Part part);

    Recognized known_;
    Server server_;
    Titling titling_;
    std::shared_ptr<Inquiry> inquiry_;
    std::string title_;
    std::string year_;
    Seeking seeking_ = Seeking::films;
    Consulted found_;
    std::vector<std::size_t> order_;
    std::vector<Heard> heard_from_;
    std::vector<std::size_t> counted_;
    std::optional<Link> link_;
    bool link_named_ = false;
    bool unrecognized_ = false;
    std::vector<std::string> unknown_to_;
    bool searching_ = false;
    bool wanted_ = false;
    std::size_t searches_made_ = 0;
    std::map<std::size_t, std::optional<Details>> details_;
    std::optional<std::size_t> pointed_;
    std::optional<std::size_t> detailing_;
    tal::Bell bell_;
    tal::Scope pauses_;
    tal::Scope searches_;
    tal::Scope details_pauses_;
    tal::Scope details_asks_;
};

class AlbumSeeking {
public:
    AlbumSeeking(AlbumClues clues, std::shared_ptr<Inquiry> inquiry, std::optional<std::vector<AlbumRelease>> found);

    AlbumSeeking(const AlbumSeeking&) = delete;
    AlbumSeeking& operator=(const AlbumSeeking&) = delete;

    [[nodiscard]] const std::string& artist() const { return artist_; }

    [[nodiscard]] const std::string& album() const { return album_; }

    [[nodiscard]] bool searching() const { return searching_; }

    [[nodiscard]] std::size_t searches() const { return searches_made_; }

    [[nodiscard]] bool answered() const { return answered_; }

    [[nodiscard]] const std::vector<AlbumRelease>& found() const { return found_; }

    [[nodiscard]] const AlbumJudged& judged() const { return judged_; }

    [[nodiscard]] const std::vector<std::size_t>& order() const { return order_; }

    [[nodiscard]] const std::string& linked() const { return linked_; }

    [[nodiscard]] AlbumClues clues() const;

    void take_typed(std::string artist, std::string album);

    void search();

    void search_for(std::string typed);

    void take_tracks(std::vector<Track> tracks);

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    [[nodiscard]] tal::Task<void> search_after_rest();

    [[nodiscard]] tal::Task<void> ask_sources();

    void hold(std::vector<AlbumRelease> releases);

    void tell_part(SeekingChanged::Part part);

    AlbumClues clues_;
    std::shared_ptr<Inquiry> inquiry_;
    std::string artist_;
    std::string album_;
    std::vector<AlbumRelease> found_;
    AlbumJudged judged_;
    std::vector<std::size_t> order_;
    std::string linked_;
    bool searching_ = false;
    bool wanted_ = false;
    bool answered_ = false;
    std::size_t searches_made_ = 0;
    tal::Bell bell_;
    tal::Scope pauses_;
    tal::Scope searches_;
};

class BookSeeking {
public:
    BookSeeking(BookClues clues, std::shared_ptr<Inquiry> inquiry, std::optional<BooksHeard> heard);

    BookSeeking(const BookSeeking&) = delete;
    BookSeeking& operator=(const BookSeeking&) = delete;

    [[nodiscard]] const BookClues& clues() const { return clues_; }

    [[nodiscard]] bool searching() const { return searching_; }

    [[nodiscard]] std::size_t searches() const { return searches_made_; }

    [[nodiscard]] bool answered() const { return answered_; }

    [[nodiscard]] const BooksHeard& heard() const { return heard_; }

    [[nodiscard]] const std::vector<BookEdition>& found() const { return heard_.editions; }

    [[nodiscard]] const BookJudged& judged() const { return judged_; }

    [[nodiscard]] const std::vector<std::size_t>& order() const { return order_; }

    void take_typed(std::string author, std::string title, std::string narrator);

    void search();

    void search_for(std::string typed);

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    [[nodiscard]] tal::Task<void> search_after_rest();

    [[nodiscard]] tal::Task<void> ask_sources();

    void weigh();

    void tell_part(SeekingChanged::Part part);

    BookClues clues_;
    std::shared_ptr<Inquiry> inquiry_;
    BooksHeard heard_;
    BookJudged judged_;
    std::vector<std::size_t> order_;
    bool searching_ = false;
    bool wanted_ = false;
    bool answered_ = false;
    std::size_t searches_made_ = 0;
    tal::Bell bell_;
    tal::Scope pauses_;
    tal::Scope searches_;
};

class ComicSeeking {
public:
    ComicSeeking(ComicClues clues, std::shared_ptr<Inquiry> inquiry, std::optional<ComicsHeard> heard);

    ComicSeeking(const ComicSeeking&) = delete;
    ComicSeeking& operator=(const ComicSeeking&) = delete;

    [[nodiscard]] const ComicClues& clues() const { return clues_; }

    [[nodiscard]] const std::shared_ptr<Inquiry>& inquiry() const { return inquiry_; }

    [[nodiscard]] bool searching() const { return searching_; }

    [[nodiscard]] std::size_t searches() const { return searches_made_; }

    [[nodiscard]] bool answered() const { return answered_; }

    [[nodiscard]] const ComicsHeard& heard() const { return heard_; }

    [[nodiscard]] const std::vector<ComicEdition>& found() const { return heard_.editions; }

    [[nodiscard]] const ComicsJudged& judged() const { return judged_; }

    [[nodiscard]] const std::vector<std::size_t>& order() const { return order_; }

    void take_typed(std::string series, std::optional<int> began);

    void search();

    void search_for(std::string typed);

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    [[nodiscard]] tal::Task<void> search_after_rest();

    [[nodiscard]] tal::Task<void> ask_sources();

    void weigh();

    void tell_part(SeekingChanged::Part part);

    ComicClues clues_;
    std::shared_ptr<Inquiry> inquiry_;
    ComicsHeard heard_;
    ComicsJudged judged_;
    std::vector<std::size_t> order_;
    bool searching_ = false;
    bool wanted_ = false;
    bool answered_ = false;
    std::size_t searches_made_ = 0;
    tal::Bell bell_;
    tal::Scope pauses_;
    tal::Scope searches_;
};

}
