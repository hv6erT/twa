#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/clock.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/task.hpp"

#include "comics.hpp"
#include "gate.hpp"
#include "inquiry.hpp"
#include "library.hpp"
#include "memoryplaces.hpp"
#include "music.hpp"
#include "prints.hpp"
#include "nfo.hpp"
#include "decisions.hpp"
#include "playlists.hpp"

namespace twa {

enum class Standing { waiting, placed, moving, deciding, unknown };

inline constexpr std::array<Standing, 4> tallied{Standing::placed, Standing::moving, Standing::deciding, Standing::unknown};

struct TrackTwin {
    std::string title{};
    std::string better{};
    std::string worse{};
    bool lossless = false;

    friend bool operator==(const TrackTwin&, const TrackTwin&) = default;
};

struct AlbumOrder {
    std::vector<std::pair<int, int>> missing{};
    std::vector<std::pair<int, int>> repeated{};
    std::vector<TrackTwin> twins{};
    int discs = 1;
    std::size_t absent = 0;

    [[nodiscard]] bool uneven() const { return !missing.empty() || !repeated.empty(); }

    friend bool operator==(const AlbumOrder&, const AlbumOrder&) = default;
};

struct BookTags {
    std::string title{};
    std::string author{};
    std::string artist{};
    std::string narrator{};
    std::string reader{};
    std::string series{};
    std::string volume{};
    std::optional<int> year{};
    bool numbered = true;
    bool package = false;
    bool sealed = false;
    std::size_t files = 1;

    friend bool operator==(const BookTags&, const BookTags&) = default;
};

struct ShelvedBook {
    std::string series{};
    std::string volume{};
    std::string narrator{};
    std::string folder{};
    std::string stem{};
    bool described = false;
    bool torn = false;
    std::vector<BookTags> tags{};

    friend bool operator==(const ShelvedBook&, const ShelvedBook&) = default;
};

struct ShelvedVolume {
    Comic comic{};
    std::string from{};
    std::string to{};
    std::string format{};
    std::size_t pages = 0;
    bool broken = false;
    bool guessed = false;
    bool manga = false;
    bool sealed = false;
    bool scans = false;
    bool cbz = false;
    std::uint64_t size = 0;
    std::optional<ComicTold> told{};

    friend bool operator==(const ShelvedVolume&, const ShelvedVolume&) = default;
};

struct ShelvedComics {
    std::vector<ShelvedVolume> all{};
    std::vector<std::pair<std::string, std::string>> rest{};
    std::size_t scans = 0;

    friend bool operator==(const ShelvedComics&, const ShelvedComics&) = default;
};

struct Recognized {
    Standing standing = Standing::waiting;
    Named name{};
    std::string now{};
    std::string target{};
    std::string length{};
    std::size_t episodes = 0;
    std::vector<int> seasons{};
    std::optional<std::chrono::minutes> runtime{};
    std::optional<std::chrono::seconds> duration{};
    std::optional<int> described_year{};
    bool edition = false;
    std::vector<Identity> known{};
    std::optional<Consulted> consulted{};
    std::vector<std::pair<std::string, std::string>> inside{};
    std::size_t albums = 0;
    std::string artist{};
    std::string format{};
    std::string printed{};
    std::string twin{};
    std::string picture{};
    std::string misdescribed{};
    AlbumOrder order{};
    std::optional<ShelvedBook> book{};
    std::optional<ShelvedComics> comics{};

    [[nodiscard]] bool askable() const;

    [[nodiscard]] Clues clues() const;

    [[nodiscard]] Form form() const { return episodes > 0 || name.serial() ? Form::series : Form::film; }

    friend bool operator==(const Recognized&, const Recognized&) = default;
};

[[nodiscard]] bool described_fits(const Recognized& one, std::string_view text, int now);

struct SeriesFolder {
    std::string name{};
    std::optional<int> began{};
    bool clean = false;
    bool asked = false;
};

using SeriesFolders = std::map<std::string, std::vector<SeriesFolder>>;

struct Recognizing : tal::Event {};

struct Reads {
    int local = 4;
    int network = 8;

    friend bool operator==(const Reads&, const Reads&) = default;
};

class Seen;

[[nodiscard]] std::string_view standing_sign(Standing one);

[[nodiscard]] bool snapshot(std::string_view name);

[[nodiscard]] std::string runtime_of(std::string_view nfo);

[[nodiscard]] std::optional<std::chrono::minutes> minutes_of(std::string_view nfo);

[[nodiscard]] std::optional<int> year_of(std::string_view nfo, int now);

[[nodiscard]] std::string clock_of(std::chrono::seconds length);

[[nodiscard]] std::string ruled_title(const Candidate& best, Titling titling);

[[nodiscard]] Recognized settled(Recognized one, Consulted said, Server server, Titling titling);

[[nodiscard]] Recognized nfo_spelled(Recognized one, std::string_view text, Server server, Titling titling);

[[nodiscard]] bool same_series(const Recognized& one, const Recognized& other);

[[nodiscard]] std::vector<std::optional<std::size_t>> series_twins(const std::vector<Recognized>& all);

[[nodiscard]] std::optional<std::size_t> series_home(const Recognized& coming, const std::vector<Recognized>& there);

[[nodiscard]] tal::Task<std::vector<Recognized>> series_there(tal::Port<tal::fs::Files> files, tal::Path root, std::string title, int now);

[[nodiscard]] Recognized twin_joined(Recognized one, const Recognized& joined, Server server);

[[nodiscard]] Recognized episode_named(const Recognized& series, Recognized file, const Telecast& episode, Server server);

struct AlbumRead {
    std::vector<Track> tracks{};
    AlbumListing listing{};
    std::vector<tal::fs::Entry> rest{};
    std::vector<tal::fs::Entry> folders{};
};

[[nodiscard]] tal::Task<AlbumRead> album_read(tal::Port<tal::fs::Files> files, tal::Path folder, int now);

[[nodiscard]] tal::Task<std::vector<Track>> album_tracks(tal::Port<tal::fs::Files> files, tal::Path folder, int now);

[[nodiscard]] Recognized album_named(const tal::Path& root, const tal::Path& folder, std::vector<Track> tracks, const std::vector<tal::fs::Entry>& rest, int now);

inline constexpr std::string_view twin_sign = "⧉";

class Recognition {
public:
    Recognition(tal::Port<tal::fs::Files> files, tal::Path root, Library library, tal::Port<tal::Clock> clock = {});

    Recognition(const Recognition&) = delete;
    Recognition& operator=(const Recognition&) = delete;

    [[nodiscard]] const tal::Path& root() const { return root_; }

    [[nodiscard]] const Library& library() const { return library_; }

    [[nodiscard]] const Prints* prints() const { return prints_.get(); }

    [[nodiscard]] const std::map<std::string, std::string>& authors() const { return authors_; }

    [[nodiscard]] const std::shared_ptr<SeriesFolders>& series() const { return series_; }

    [[nodiscard]] const tal::Path& folder() const { return folder_; }

    [[nodiscard]] const std::map<std::string, Recognized>& all() const { return results_; }

    void start(const tal::Path& folder, const std::vector<tal::fs::Entry>& entries, bool again = false);

    void set_reads(Reads how) { reads_ = how; }

    void set_gate(std::shared_ptr<Gate> one) { gate_ = std::move(one); }

    void set_checks_beneath(bool on) { checks_beneath_ = on; }

    [[nodiscard]] const Reads& reads() const { return reads_; }

    void hold_sources(bool held);

    void stop();

    [[nodiscard]] const Recognized* of(std::string_view name) const;

    [[nodiscard]] std::size_t counted(Standing one) const;

    [[nodiscard]] std::size_t done() const;

    [[nodiscard]] std::size_t total() const { return results_.size(); }

    [[nodiscard]] bool running() const { return running_; }

    [[nodiscard]] bool asking() const { return asking_; }

    [[nodiscard]] std::size_t to_ask() const { return to_ask_; }

    [[nodiscard]] std::size_t asked() const { return asked_; }

    [[nodiscard]] bool silent() const;

    [[nodiscard]] const std::shared_ptr<Inquiry>& inquiry() const { return inquiry_; }

    void consult(std::vector<std::shared_ptr<Source>> sources);

    void ask_again();

    template <typename E>
    [[nodiscard]] tal::Hook on(tal::Fn<E> what) {
        return bell_.on<E>(std::move(what));
    }

private:
    struct Batch;

    struct Questions;

    [[nodiscard]] tal::Task<void> recognize(std::vector<tal::fs::Entry> waiting, std::uint64_t generation, bool again);

    [[nodiscard]] tal::Task<void> read_batch(std::shared_ptr<Batch> batch, std::uint64_t generation);

    [[nodiscard]] tal::Task<void> finish(std::uint64_t generation);

    void put(const std::string& name, Recognized made);

    void number_runs();

    [[nodiscard]] tal::Task<std::optional<Recognized>> recalled(tal::fs::Entry one) const;

    [[nodiscard]] tal::Task<Recognized> examined(tal::fs::Entry one, std::vector<tal::fs::Entry>& folders);

    [[nodiscard]] tal::Task<Recognized> foldered(tal::Path folder, std::vector<tal::fs::Entry>& folders);

    [[nodiscard]] tal::Task<Recognized> sounded(tal::fs::Entry one, std::vector<tal::fs::Entry>& folders) const;

    [[nodiscard]] tal::Task<Recognized> booked(tal::fs::Entry one, std::vector<tal::fs::Entry>& folders) const;

    [[nodiscard]] tal::Task<Recognized> strung(tal::fs::Entry one, std::vector<tal::fs::Entry>& folders) const;

    [[nodiscard]] tal::Task<Recognized> remembered(tal::fs::Entry one);

    [[nodiscard]] tal::Task<Recognized> memory_recognized(tal::Path file);

    void claim(const Recognized& one);

    void rename_decided(Recognized& one, const tal::Path& where) const;

    [[nodiscard]] tal::Task<std::optional<std::uint64_t>> reprinted(tal::fs::Entry one, Recognized& made, std::optional<std::uint64_t> inner) const;

    [[nodiscard]] tal::Task<void> describe(Recognized& one, tal::Path video, std::vector<tal::Path> parts);

    [[nodiscard]] tal::Task<void> consult_sources(std::uint64_t generation, bool again);

    [[nodiscard]] tal::Task<void> ask_some(std::shared_ptr<Questions> questions, std::uint64_t generation, bool again);

    void begin_asking(bool again);

    void keep_replies();

    void tell_recognizing();

    tal::Port<tal::fs::Files> files_;
    tal::Path root_;
    Library library_;
    tal::Port<tal::Clock> clock_;
    int now_;
    std::vector<std::shared_ptr<Source>> sources_;
    std::shared_ptr<Inquiry> inquiry_;
    std::shared_ptr<Prints> prints_;
    std::shared_ptr<Seen> seen_;
    std::map<std::string, std::string> authors_;
    std::shared_ptr<SeriesFolders> series_;
    Decisions decisions_;
    Reads reads_;
    std::shared_ptr<Gate> gate_ = std::make_shared<Gate>();
    std::map<std::string, std::pair<std::uint64_t, std::chrono::system_clock::time_point>> stamps_;
    bool asking_ = false;
    bool sources_held_ = false;
    bool checks_beneath_ = false;
    std::size_t to_ask_ = 0;
    std::size_t asked_ = 0;
    tal::Path folder_;
    std::map<std::string, Recognized> results_;
    MemoryPlaces places_;
    bool running_ = false;
    std::size_t runs_ = 0;
    std::set<std::string> pending_;
    std::uint64_t generation_ = 0;
    tal::Bell bell_;
    tal::Scope works_;
    tal::Scope saving_;
};

}
