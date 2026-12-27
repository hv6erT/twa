#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/bytes.hpp"
#include "tal/clock.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "decisions.hpp"
#include "gate.hpp"
#include "incoming.hpp"
#include "library.hpp"
#include "books.hpp"
#include "comiceditions.hpp"
#include "booktags.hpp"
#include "editions.hpp"
#include "inquiry.hpp"
#include "operations.hpp"
#include "shelving.hpp"
#include "sources.hpp"
#include "vetting.hpp"

namespace twa {

struct ShelveAsked : tal::Event {
    ShelveAsked(Operation::Kind how, tal::Port<tal::fs::Files> through, Operation::Shelving made, std::size_t many, bool lifted = false)
        : kind(how), files(std::move(through)), shelving(std::move(made)), items(many), agreed(lifted) {}

    Operation::Kind kind;
    tal::Port<tal::fs::Files> files;
    Operation::Shelving shelving;
    std::size_t items;
    bool agreed;
};

struct ThrowOutAsked : tal::Event {
    ThrowOutAsked(tal::Port<tal::fs::Files> through, Operation::Shelving made) : files(std::move(through)), shelving(std::move(made)) {}

    tal::Port<tal::fs::Files> files;
    Operation::Shelving shelving;
};

struct ThrowOutFailed : tal::Event {
    explicit ThrowOutFailed(std::string said) : why(std::move(said)) {}

    std::string why;
};

struct IntakeChanged : tal::Event {};

struct IntakeStopped : tal::Event {
    explicit IntakeStopped(std::string said) : why(std::move(said)) {}

    std::string why;
};

struct IntakeDismissed : tal::Event {};

enum class Bound { coming, clash, deciding, out, fine };

enum class Kept { none, blocked, kind, junk, loose };

enum class Flaw { misplaced, misdescribed, missing, narrow, junk, nested, uneven, broken, twin, cut, twice, tags };

inline constexpr std::string_view lacking_narrator = "narrator";

inline constexpr int narrow_picture = 600;

struct Redescribed {
    std::string field{};
    std::string was{};
    std::string now{};

    friend bool operator==(const Redescribed&, const Redescribed&) = default;
};

struct Furnished {
    std::vector<Furnishing> adds{};
    std::string why{};
    int narrow = 0;
    std::vector<std::string> lacking{};
    std::vector<Redescribed> redescribed{};
    std::size_t release_tracks = 0;
    std::optional<AlbumRelease> release{};
    std::optional<Decision> decided{};
};

struct AlbumInquired {
    AlbumClues clues{};
    std::vector<tal::fs::Entry> rest{};
    std::vector<AlbumRelease> releases{};
    AlbumJudged judged{};
    std::optional<std::size_t> release{};
    std::optional<AlbumRelease> wanted{};
    std::string disc{};
    bool done = false;
    std::string why{};
};

struct BookInquired {
    BookClues clues{};
    BooksHeard heard{};
    BookJudged judged{};
    std::optional<std::size_t> edition{};
    std::optional<BookEdition> wanted{};
    bool behind = false;
    bool done = false;
};

struct ComicInquired {
    ComicClues clues{};
    ComicsHeard heard{};
    ComicsJudged judged{};
    std::optional<std::size_t> edition{};
    std::optional<ComicEdition> wanted{};
    bool done = false;
    bool chosen = false;
};

struct ComicDescribing {
    std::map<std::string, std::vector<ComicChange>> says{};
    std::size_t bare = 0;
    std::size_t sealed = 0;

    friend bool operator==(const ComicDescribing&, const ComicDescribing&) = default;
};

[[nodiscard]] bool recognizable_in(const tal::fs::Entry& one, Holding holding);

[[nodiscard]] std::optional<int> alone_at(std::vector<double> shares, int threshold);

[[nodiscard]] tal::Task<std::optional<int>> picture_wide(tal::Port<tal::fs::Files> files, tal::Path where);

[[nodiscard]] std::string compared_said(const Clash& clash);

[[nodiscard]] std::string settling_said(Settling how, bool series);

[[nodiscard]] std::string merits_said(const std::vector<Merit>& merits);

class Intake {
public:
    struct Item {
        std::string name{};
        tal::fs::Entry entry{};
        bool foldered = false;
        Recognized found{};
        Recognized known{};
        std::optional<Clash> clash{};
        bool chosen = false;
        bool manual = false;
        bool undecided = false;
        Kept kept = Kept::none;
        Vetted vetted{};
        std::optional<Release> release{};
        std::vector<Sifted> files{};
        Nested nested{};
        std::optional<std::size_t> picked{};
        std::vector<Furnishing> adds{};
        std::string unfurnished{};
        std::vector<Flaw> flaws{};
        int narrowest = 0;
        std::vector<std::string> lacking{};
        std::vector<Redescribed> redescribed{};
        std::optional<AlbumInquired> album{};
        std::optional<BookInquired> book{};
        std::optional<ComicInquired> comic{};
        ComicDescribing describing{};
        std::optional<std::chrono::seconds> whole{};
        std::string same_at{};
        Settling twinning = Settling::discard;
        std::size_t release_tracks = 0;
        std::optional<int> alone{};
        std::optional<AlbumRelease> tagging{};
        std::optional<Decision> decided{};
        bool remembered = false;
        bool toggled = false;
        bool removed = false;
        bool thrown = false;
        bool joined = false;
        std::vector<std::string> doubled{};
        std::optional<bool> chosen_before{};
        std::vector<tal::Path> leaving{};
        bool container = false;
        bool examined = false;
        bool touched = false;
        bool automatic = false;
        std::uint64_t turn = 0;
    };

    Intake(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Operation::Kind kind, tal::Path from, std::vector<tal::fs::Entry> entries, Vetting rules, Furnish furnish,
           std::shared_ptr<Recognition> recognition, std::vector<std::shared_ptr<Source>> item_sources = {}, tal::Port<tal::Clock> clock = {});

    Intake(tal::Port<tal::fs::Files> files, tal::Path root, Library library, Vetting rules, Furnish furnish, std::vector<std::shared_ptr<Source>> films,
           std::vector<std::shared_ptr<Source>> item_sources = {}, tal::Port<tal::Clock> clock = {});

    Intake(const Intake&) = delete;
    Intake& operator=(const Intake&) = delete;

    [[nodiscard]] const tal::Port<tal::fs::Files>& files() const { return files_; }

    [[nodiscard]] const tal::Path& root() const { return root_; }

    [[nodiscard]] const Library& library() const { return library_; }

    [[nodiscard]] Operation::Kind kind() const { return kind_; }

    [[nodiscard]] const tal::Path& from() const { return from_; }

    [[nodiscard]] const std::vector<Item>& items() const { return items_; }

    [[nodiscard]] bool reviewing() const { return reviewing_; }

    [[nodiscard]] const Reports& reports() const { return reports_; }

    [[nodiscard]] bool surveying() const { return surveying_; }

    [[nodiscard]] std::size_t folders_seen() const { return folders_seen_; }

    [[nodiscard]] std::size_t folders_known() const { return folders_known_; }

    [[nodiscard]] bool weighing() const { return examining_ > 0; }

    [[nodiscard]] std::size_t weighed() const { return weighed_; }

    [[nodiscard]] std::size_t to_weigh() const { return to_weigh_; }

    [[nodiscard]] std::size_t reviewed() const;

    [[nodiscard]] std::size_t deviating() const;

    [[nodiscard]] std::size_t trashed() const;

    [[nodiscard]] const std::shared_ptr<Recognition>& recognition() const { return recognition_; }

    [[nodiscard]] const std::shared_ptr<Gate>& gate() const { return gate_; }

    [[nodiscard]] Bound bound(std::size_t item) const;

    [[nodiscard]] bool recognizing() const;

    [[nodiscard]] bool checking() const { return checking_ > 0; }

    [[nodiscard]] bool waiting(std::size_t item) const;

    [[nodiscard]] bool running() const { return running_; }

    [[nodiscard]] std::size_t chosen() const;

    [[nodiscard]] std::size_t junk() const;

    [[nodiscard]] std::size_t blocked() const;

    [[nodiscard]] bool discarding(const Item& one) const;

    [[nodiscard]] std::vector<std::string> tracks_aside(const Item& one) const;

    [[nodiscard]] BookChanges tags_changed(const Item& one) const;


    [[nodiscard]] std::uint64_t kept_bytes() const;

    [[nodiscard]] std::size_t discarded() const;

    [[nodiscard]] std::size_t left() const;

    [[nodiscard]] std::size_t added() const;

    [[nodiscard]] std::vector<std::size_t> offered(std::size_t item) const;

    [[nodiscard]] std::vector<std::size_t> unnumbered(std::size_t item) const;

    [[nodiscard]] std::optional<std::size_t> twin(std::size_t item) const;

    void toggle(std::size_t item);

    void remove(std::size_t item, bool on);

    [[nodiscard]] bool throwable(std::size_t item) const;

    void set_occupied(std::vector<Occupied> taken);

    void throw_out(std::size_t item, std::string named);

    void mark_doubles(std::size_t item, const std::vector<std::string>& places, bool on);

    [[nodiscard]] std::size_t removed() const;

    void settle(std::size_t item, Settling how);

    void pick(std::size_t item, std::size_t place);

    [[nodiscard]] bool name(std::size_t item, const std::string& given, bool by_hand = true);

    void identify(std::size_t item, Recognized made);

    void restore(std::size_t item);


    [[nodiscard]] std::string choose_release(std::size_t item, AlbumRelease release);

    [[nodiscard]] bool choose_edition(std::size_t item, BookEdition edition);

    [[nodiscard]] bool choose_series(std::size_t item, ComicEdition edition);

    [[nodiscard]] std::shared_ptr<Inquiry> item_inquiry();

    [[nodiscard]] std::optional<std::size_t> next_open(std::size_t after) const;

    void run();

    void dismiss();

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    void take_recognized();

    void join_twins();

    void add_items(const std::vector<tal::fs::Entry>& entries);

    [[nodiscard]] tal::Task<void> survey();

    [[nodiscard]] tal::Task<void> await_recognition();

    void take_comics();

    [[nodiscard]] tal::Task<void> gather_comics();

    void note_comic_decision(const Item& one);

    [[nodiscard]] bool asks_comic(const Item& one) const;

    void describe(std::size_t item);

    void ask_comic(std::size_t item);

    [[nodiscard]] tal::Task<void> inquire_comics();

    void take_series(std::size_t item, ComicInquired made);

    bool apply_series(std::size_t item, std::size_t edition, bool chosen);

    [[nodiscard]] tal::Task<std::optional<tal::Path>> container_of(std::size_t item) const;

    void note_flaws(std::size_t item);

    void examine(std::size_t item, bool clashing = true);

    [[nodiscard]] tal::Task<void> look_over(std::size_t item, std::uint64_t turn);

    [[nodiscard]] tal::Task<void> weigh(std::size_t item, std::uint64_t turn, bool clashing);

    [[nodiscard]] tal::Task<void> furnish(std::size_t item, std::uint64_t turn);

    enum class Picturing { posters, backdrops, covers };

    [[nodiscard]] tal::Task<std::vector<Poster>> pictures(std::shared_ptr<Inquiry> inquiry, Picturing what, twa::Form form, std::vector<Identity> known, std::string& why);

    [[nodiscard]] tal::Task<std::optional<tal::Bytes>> drawn(std::vector<Poster> found, std::string& why);

    struct FilmWanted {
        tal::Path folder;
        tal::Path target;
        bool in_place = false;
        bool misdescribed = false;
        bool replacing = false;
        const Sifted* own = nullptr;
        std::optional<int> wide;
        bool narrow = false;
        bool poster = false;
        bool fanart = false;
        bool description = false;
        std::vector<std::string> lacking;
    };

    [[nodiscard]] tal::Task<std::optional<FilmWanted>> film_wanted(const Item& one) const;

    [[nodiscard]] tal::Task<std::optional<Identity>> film_identity(const Item& one, std::shared_ptr<Inquiry> inquiry, std::string& why) const;

    [[nodiscard]] tal::Task<std::optional<Details>> film_details(std::shared_ptr<Inquiry> inquiry, twa::Form form, Identity number, std::string& why);

    [[nodiscard]] tal::Task<void> add_film_pictures(const Item& one, const FilmWanted& wanted, std::shared_ptr<Inquiry> inquiry, const Identity& number, Furnished& made);

    [[nodiscard]] tal::Task<void> add_film_description(const Item& one, const FilmWanted& wanted, std::shared_ptr<Inquiry> inquiry, const Identity& number, Furnished& made);

    [[nodiscard]] tal::Task<void> find_film_adds(Item one, Furnished& made);

    [[nodiscard]] tal::Task<void> find_album_adds(Item one, Furnished& made);

    [[nodiscard]] tal::Task<void> inquire_album(std::size_t item);

    [[nodiscard]] tal::Task<void> add_described(const std::vector<tal::fs::Entry>& rest, AlbumClues& clues, AlbumAsked& asked);

    [[nodiscard]] tal::Task<void> add_disc(AlbumInquired& made, AlbumAsked& asked, std::shared_ptr<Inquiry> inquiry);

    [[nodiscard]] tal::Task<void> add_heard(AlbumInquired& made, AlbumAsked& asked);

    void take_album(std::size_t item, AlbumInquired made);

    [[nodiscard]] tal::Task<std::string> disc_read(std::vector<tal::fs::Entry> rest, std::optional<std::chrono::milliseconds> length) const;

    bool apply_release(std::size_t item, std::size_t release);

    enum class Asks { none, behind, now };

    [[nodiscard]] Asks asks_book(const Item& one) const;

    [[nodiscard]] tal::Task<void> inquire_book(std::size_t item);

    void take_book(std::size_t item, BookInquired made);

    bool apply_edition(std::size_t item, std::size_t edition, bool exact);

    void note_same_books();

    [[nodiscard]] tal::Task<std::optional<tal::Path>> covering_file(Item one) const;

    [[nodiscard]] tal::Task<std::optional<tal::Bytes>> cover_known(Item one, int wide);

    [[nodiscard]] BookDescription book_description(const Item& one, const std::optional<BookDescription>& there) const;

    [[nodiscard]] tal::Task<void> find_book_adds(Item one, Furnished& made);

    void note_book_decision(const Item& one);

    void keep_decision(const std::string& key, const Decision& one);

    [[nodiscard]] tal::Task<void> shelve(std::vector<Arrival> arrivals, std::size_t many);

    [[nodiscard]] tal::Task<void> shelve_thrown(std::size_t item, std::string named);

    [[nodiscard]] bool occupied(const tal::Path& one) const;

    [[nodiscard]] std::optional<std::uint64_t> decision_measure(const Item& one) const;

    [[nodiscard]] std::optional<std::string> decision_key_of(const Item& one) const;

    [[nodiscard]] std::optional<std::string> decision_key_there(const Item& one) const;

    void note_decisions();

    [[nodiscard]] tal::Task<void> keep_decisions();

    [[nodiscard]] tal::Task<void> finish_dismissal();

    void recall(std::size_t item);

    [[nodiscard]] tal::Task<void> recall_decisions();

    [[nodiscard]] bool current(std::size_t item, std::uint64_t turn) const;

    void untwin();

    [[nodiscard]] const std::string& folded_target(std::size_t item) const;

    void tell_changed();

    tal::Port<tal::fs::Files> files_;
    tal::Path root_;
    std::map<std::string, std::vector<std::size_t>> targets_;
    mutable std::vector<std::pair<std::string, std::string>> folded_targets_;
    Library library_;
    Operation::Kind kind_;
    tal::Path from_;
    Vetting rules_;
    std::shared_ptr<SieveMemory> sieve_ = std::make_shared<SieveMemory>();
    Furnish furnish_;
    Reports reports_{};
    bool reviewing_ = false;
    bool surveying_ = false;
    bool gathered_ = false;
    std::optional<tal::Pending<void>> waiting_{};
    std::shared_ptr<Gate> gate_ = std::make_shared<Gate>();
    std::shared_ptr<Recognition> recognition_;
    std::vector<std::shared_ptr<Source>> item_sources_;
    std::shared_ptr<Inquiry> item_inquiry_;
    std::size_t books_heard_ = 0;
    std::deque<std::size_t> comics_asked_;
    bool asking_comics_ = false;
    std::map<std::string, std::pair<std::vector<Poster>, std::string>> pictured_;
    std::map<std::string, std::pair<std::optional<tal::Bytes>, std::string>> drawn_;
    std::map<std::string, std::pair<std::optional<Details>, std::string>> described_;
    std::map<std::string, std::pair<std::optional<AlbumRelease>, std::string>> released_;
    Decisions decisions_{};
    bool decisions_read_ = false;
    bool decisions_changed_ = false;
    tal::Port<tal::Clock> clock_;
    std::vector<Item> items_;
    std::size_t examining_ = 0;
    std::size_t weighed_ = 0;
    std::size_t to_weigh_ = 0;
    std::size_t folders_seen_ = 0;
    std::size_t folders_known_ = 0;
    std::size_t inquiring_ = 0;
    std::size_t checking_ = 0;
    std::uint64_t turns_ = 0;
    bool running_ = false;
    tal::Bell bell_;
    tal::Hook heard_;
    std::vector<Occupied> occupied_;
    tal::Scope works_;
};

}
