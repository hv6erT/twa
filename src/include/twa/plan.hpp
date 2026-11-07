#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/picture.hpp"
#include "talcite/promise.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/history.hpp"
#include "twa/match.hpp"
#include "twa/shelf.hpp"
#include "twa/source.hpp"

namespace twa::shelf {

enum class Standing : std::uint8_t { tidy, certain, doubtful, unknown, clashing };

enum class Doubt : std::uint8_t { parts_many, parts_mixed, tags_mixed, tags_unlike, altered, expired, season_guessed, strays };

enum class Staying : std::uint8_t { changed, taken };

enum class Rivalry : std::uint8_t { version, replace };

enum class Twinned : std::uint8_t { kept, replacing };

enum class Verdict : std::uint8_t { tidy, certain, proposed, guessed, choosing, copy, version, doubted, unknown, clashing };

struct Shelving;

struct Findings;

struct Part {
    std::filesystem::path from;
    Identity identity;
    std::vector<Card> described{};
    std::optional<int> counted{};
    bool guessed = false;
    std::optional<int> piece{};
    bool told = false;
    bool framed = false;

    friend bool operator==(const Part&, const Part&) = default;
};

struct Contest {
    std::filesystem::path incoming;
    std::filesystem::path present;
    std::filesystem::path at;
    std::optional<int> disc{};
    std::optional<int> number{};
    std::filesystem::path suggested{};

    friend bool operator==(const Contest&, const Contest&) = default;
};

struct Ruling {
    enum class Way : std::uint8_t { replace, both, skip, trash };

    std::filesystem::path incoming;
    Way way = Way::skip;
    std::string named{};
    std::string displaced{};

    friend bool operator==(const Ruling&, const Ruling&) = default;
};

struct Fill {
    Wrote nfo;
    std::map<std::string, std::vector<Trait>> replaced{};
    std::optional<int> season{};

    friend bool operator==(const Fill&, const Fill&) = default;
};

struct Poster {
    std::filesystem::path at;
    std::optional<int> season{};
    std::optional<std::filesystem::path> superseded{};

    friend bool operator==(const Poster&, const Poster&) = default;
};

struct Lacking {
    Identity identity;
    std::vector<Fill> nfos{};
    std::vector<Poster> posters{};

    friend bool operator==(const Lacking&, const Lacking&) = default;
};

struct Posted {
    std::filesystem::path at;
    std::optional<int> season{};
    std::string address{};

    friend bool operator==(const Posted&, const Posted&) = default;
};

struct Coming {
    std::filesystem::path item;
    std::filesystem::path file;

    friend bool operator==(const Coming&, const Coming&) = default;
};

struct Stranded {
    std::filesystem::path origin;
    std::filesystem::path home;
    Amiss why = Amiss::gone;

    friend bool operator==(const Stranded&, const Stranded&) = default;
};

struct Placement {
    std::filesystem::path from;
    std::optional<Recognition> recognition;
    std::filesystem::path to;
    std::vector<Step> steps;
    std::vector<Part> parts;
    std::vector<std::filesystem::path> along;
    std::vector<Doubt> doubts;
    Standing standing = Standing::unknown;
    std::vector<Ranked> candidates;
    std::optional<std::size_t> chosen;
    bool confirmed = false;
    std::optional<Card> described;
    bool pictured = false;
    std::optional<std::filesystem::path> rival{};
    std::optional<Coming> coming{};
    Rivalry rivalry = Rivalry::version;
    std::string versioned{};
    std::string displaced{};
    std::filesystem::path suggested{};
    std::vector<Contest> contests{};
    std::vector<Ruling> rulings{};
    bool present = false;
    bool as_is = false;
    bool brought = false;
    std::filesystem::path content{};
    std::optional<std::filesystem::path> twin{};
    std::filesystem::path container{};
    std::shared_ptr<const Shelving> shelving{};
    std::shared_ptr<const Findings> findings{};
    std::optional<std::string> print{};
    std::optional<Approval> approval{};
    std::vector<Collection> collections{};
    std::optional<Lacking> lacking{};
    std::vector<std::string> sourced{};
    std::vector<Posted> posted{};
    std::filesystem::path context{};
    std::shared_ptr<const Placement> otherwise{};
    std::vector<Stranded> stranded{};
    std::optional<Staying> staying{};
};

struct Clash {
    std::filesystem::path at;
    std::vector<std::filesystem::path> from;
};

struct Hitch {
    std::string source;
    SourceTrouble::Why why;
    std::string said;
    talcite::net::TlsTrouble::Why secure = talcite::net::TlsTrouble::Why::other;
    std::string host{};
    std::optional<int> status{};

    friend bool operator==(const Hitch&, const Hitch&) = default;
};

struct Plan {
    Library library;
    std::vector<Placement> placements;
    std::vector<Clash> clashes;
    std::vector<Hitch> hitches;
    Cause cause = Cause::tidy;
    std::optional<std::uint64_t> reverts;
    std::filesystem::path into;
    bool moving = false;
    codecs::Readers readers{};
    std::set<std::filesystem::path> apart{};
    std::optional<std::filesystem::path> checked{};
    std::filesystem::path scope{};
    bool panel = false;
};

struct Tally {
    struct Weight {
        std::uint64_t bytes = 0;
        std::uint64_t steps = 0;
    };

    struct Ending {
        bool stepped = false;
        std::optional<Amiss> missed{};
        std::string detail{};
    };

    std::atomic<std::size_t> done{0};
    std::atomic<std::size_t> whole{0};
    std::atomic<bool> halted{false};

    void weighed(Weight all);

    void stepping(Weight behind, Weight now);

    [[nodiscard]] talcite::Promise<void> watched(talcite::Promise<void> now);

    void unwatched();

    void halt();

    [[nodiscard]] talcite::Promise<void> abortable(talcite::Promise<void> work);

    [[nodiscard]] double share() const;

    [[nodiscard]] std::optional<std::pair<std::uint64_t, std::uint64_t>> borne() const;

    [[nodiscard]] talcite::Promise<void> quiet() const;

    void ended(std::size_t placement, Ending how);

    void unended();

    [[nodiscard]] std::map<std::size_t, Ending> endings() const;

private:
    mutable std::mutex guard_;
    talcite::SharedPromise<void> now_;
    std::optional<Weight> all_;
    Weight behind_;
    Weight running_;
    std::optional<talcite::Settle<void>> stopping_;
    talcite::SharedPromise<void> working_;
    struct Halting;

    std::shared_ptr<Halting> halting_;
    std::map<std::size_t, Ending> endings_;
};

struct Search {
    std::vector<talcite::Seam<Source>> sources;
    std::vector<talcite::Seam<Source>> unlisted{};
    Tongue tongue;
    std::size_t most = 8;
    bool offline = false;
    codecs::Meta meta{};
};

struct Judgment {
    std::filesystem::path from;
    Verdict verdict = Verdict::unknown;
    std::optional<Identity> identity;
    std::size_t candidates = 0;
    std::filesystem::path to;
    bool moves = false;
    std::string source{};
    std::optional<Confidence> confidence{};
    std::vector<Evidence> evidence{};
    std::optional<Doubt> doubt{};
    std::filesystem::path twin{};
};

[[nodiscard]] talcite::Promise<Plan> planned(Library on, codecs::Readers readers);

[[nodiscard]] talcite::Promise<Plan> planned(Library on, codecs::Readers readers, std::set<std::filesystem::path> apart);

[[nodiscard]] talcite::Promise<Plan> reckoned(Library on, codecs::Readers readers, Search search, codecs::Json json);

struct Reckoning;

[[nodiscard]] std::shared_ptr<Reckoning> reckoning();

[[nodiscard]] talcite::Promise<Plan> reckoned(Library on, codecs::Readers readers, Search search, codecs::Json json,
                                              std::shared_ptr<Reckoning> kept);

void forget(Reckoning& kept, const std::filesystem::path& item);

[[nodiscard]] Verdict verdict(const Placement& one);

[[nodiscard]] bool disputed(const Placement& one);

[[nodiscard]] const Ruling* ruling_of(const Placement& one, const Contest& contest);

[[nodiscard]] const Candidate* candidate_of(const Placement& one);

[[nodiscard]] Candidate* candidate_of(Placement& one);

[[nodiscard]] std::vector<Judgment> judged(const Plan& plan);

[[nodiscard]] bool meets(const std::filesystem::path& one, const std::filesystem::path& other);

[[nodiscard]] Plan narrowed(Plan plan);

[[nodiscard]] std::size_t certain(const Plan& plan);

[[nodiscard]] std::size_t undecided(const Plan& plan);

[[nodiscard]] std::optional<Confidence> confidence(const Placement& one);

[[nodiscard]] Hitch hitch_of(std::string source, const std::exception& why);

void hindered(Plan& plan, std::string source, const std::exception& why);

[[nodiscard]] talcite::Promise<Plan> dropped(Library on, std::vector<std::filesystem::path> these,
                                             std::filesystem::path into, bool moving, codecs::Readers readers,
                                             std::set<std::filesystem::path> apart = {});

[[nodiscard]] talcite::Promise<Plan> matched(Plan plan, Search search, codecs::Json codec,
                                             std::shared_ptr<Tally> tally = {});

[[nodiscard]] talcite::Promise<Plan> chosen(Plan plan, std::size_t placement, std::optional<std::size_t> candidate);

[[nodiscard]] talcite::Promise<Plan> rivaled(Plan plan, std::size_t placement, Rivalry how, std::string versioned = {},
                                             std::string displaced = {});

struct Change {
    std::size_t item = 0;
    std::vector<Ranked> candidates;
    std::optional<std::size_t> chosen;
    bool confirmed = false;
    std::optional<Approval> approval;
    std::optional<Rivalry> rivalry;
    std::string versioned{};
    std::string displaced{};
    std::vector<Ruling> rulings{};
    bool brought = false;
    std::optional<Twinned> twinned{};
};

[[nodiscard]] talcite::Promise<Plan> ruled(Plan plan, std::size_t placement, std::vector<Ruling> rulings);

[[nodiscard]] talcite::Promise<Plan> drawn(Plan plan, std::vector<Change> changes, Search search, codecs::Json codec);

[[nodiscard]] talcite::Promise<Plan> drawn(std::shared_ptr<const Plan> plan, std::vector<Change> changes, Search search,
                                           codecs::Json codec);

[[nodiscard]] bool approved(const Placement& one);

[[nodiscard]] talcite::Promise<Plan> with_approvals(Plan plan, codecs::Json codec, bool keeping);

[[nodiscard]] talcite::Promise<Plan> unframed(Plan plan, Search search, codecs::Json codec);

[[nodiscard]] talcite::Promise<std::vector<Ranked>> sought(Search search, Identity wanted);

[[nodiscard]] talcite::Promise<Candidate> detailed(Search search, Candidate one);

[[nodiscard]] talcite::Promise<std::optional<Candidate>> identified(Search search, Identity known, std::map<std::string, std::string> ids);

[[nodiscard]] const talcite::Seam<Source>* source_named(const Search& search, std::string_view id, bool pointed);

[[nodiscard]] bool linkish(std::string_view text);

[[nodiscard]] talcite::Promise<std::optional<std::vector<Ranked>>> followed(Search search, std::string address, Kind wanted);

[[nodiscard]] std::vector<Ranked> joined(std::vector<Ranked> had, std::vector<Ranked> found, const Search& search);

struct Origin {
    std::string source;
    std::string address;

    friend bool operator==(const Origin&, const Origin&) = default;
};

[[nodiscard]] std::vector<Origin> origins(const Search& search, const Candidate& one);

struct Lacks {
    bool pictures = true;
    bool asking = true;
    std::chrono::days recheck{30};
};

[[nodiscard]] talcite::Promise<Plan> lacked(Plan plan, Lacks wanted, codecs::Json codec);

struct Rechecks {
    bool all = false;
    bool pictures = true;
    std::chrono::days period{30};
    std::size_t most = 25;
    std::filesystem::path within{};
};

[[nodiscard]] talcite::Promise<Plan> rechecked(Plan plan, Search search, Rechecks how, codecs::Json codec);

[[nodiscard]] talcite::Promise<Plan> readied(Plan plan, Search search, talcite::Seam<talcite::ImageProvider> images,
                                             std::shared_ptr<Tally> tally = {});

[[nodiscard]] talcite::Promise<std::optional<Entry>> carried(History history, Plan plan,
                                                             std::shared_ptr<Tally> tally = {}, codecs::Xml codec = {},
                                                             std::chrono::days keep = std::chrono::days{0});

[[nodiscard]] talcite::Promise<Plan> reversed(History history, Entry entry);

[[nodiscard]] talcite::Promise<Plan> unwound(History history, Entry entry);

[[nodiscard]] talcite::Promise<Plan> restored(History history, std::vector<std::filesystem::path> picked);

struct Shortage {
    std::uintmax_t needed = 0;
    std::uintmax_t free = 0;
    std::uintmax_t kept = 0;
};

[[nodiscard]] talcite::Promise<std::optional<Shortage>> roomed(Plan plan, std::uintmax_t kept);

}
