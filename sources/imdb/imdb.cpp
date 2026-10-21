#include "imdb/imdb.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "imdb/base.hpp"
#include "kit/kit.hpp"
#include "talcite/promise.hpp"
#include "twa/match.hpp"

// The IMDb source: films and series from a local base built from IMDb's data sets (build.cpp), not
// from a service. IMDb has no free API, but it offers its data sets for personal, non-commercial
// use, and each copy of twa downloads them for itself, on demand from the options window; nothing
// is shared or passed on. Until the base exists the source finds nothing and says nothing, so it
// may stand on the list of sources from the start.
//
// A search is a lookup of the title's key (`plained`, the form our scoring compares) among the keys
// of every title a work is known under: its primary title, its original title, and its titles in
// the region of the program's language. Downloaded films are often named with two titles, the
// original and the translated one; when the whole name finds nothing, every split of its words
// into a beginning and an end is looked up as well. The candidates are scored by the core like
// those of any other source.
//
// The base is replaced whole: a new one is built beside the old one, which serves until the new one
// is complete, and the swap waits for the lookups in progress (a lock shared by lookups and taken
// alone by the swap), so no lookup ever reads half of each. IMDb has no posters in its data sets.
//
// Information courtesy of IMDb (https://www.imdb.com). Used with permission. The attribution
// stands in the About window and in help.
namespace twa::sources::imdb {

namespace {

using shelf::Candidate;
using shelf::Card;
using shelf::SourceTrouble;
using shelf::Tongue;

// How many candidates a search gives at most, and how many works one key may bring in.
constexpr std::size_t most_found = 20;
constexpr std::size_t most_keyed = 200;

// How many episodes one season may have; more is a broken base.
constexpr std::size_t most_episodes = 2000;

// The most episodes of one series counted for the counts of its seasons: a daily soap runs to
// thousands of them, and every line read is only a number added.
constexpr std::size_t most_counted = 100000;

// The free space a build needs beside an existing base: the largest data set, the working files and
// the new base at once.
constexpr std::uintmax_t room = std::uintmax_t{2} * 1024 * 1024 * 1024;

// An already settled promise.
template <typename Value>
talcite::Promise<Value> ready(Value given) {
    return talcite::ready(Value(std::move(given)));
}

// Whether an IMDb kind of title is a series.
bool serial(std::string_view kind) { return kind == "tvSeries" || kind == "tvMiniSeries"; }

// How far down a kind goes among candidates of equal standing: a film before a television film, a
// television film before a video; a series before a miniseries.
int lower(std::string_view kind) {
    if (kind == "tvMovie" || kind == "tvMiniSeries") return 1;
    if (kind == "video") return 2;

    return 0;
}

// Whether the title is of the kind sought.
bool suited(const Title& one, shelf::Kind kind) { return serial(one.kind) ? kind == shelf::Kind::series : kind == shelf::Kind::movie; }

// The card of a title. The title shown is the local one when the base holds the titles of the
// region of the language asked for, otherwise the primary one; the original title stays beside
// it. A series that has ended has its range of years.
Card carded(const Title& one, const std::string& region, const Tongue& tongue) {
    Card made;

    made.identity.kind = serial(one.kind) ? shelf::Kind::series : shelf::Kind::movie;
    made.identity.title = !one.local.empty() && !region.empty() && regional(tongue.language) == region ? one.local : one.primary;
    made.identity.years.from = one.year;

    if (serial(one.kind) && one.year && one.end && *one.end >= *one.year) made.identity.years.to = one.end;

    made.description.set(shelf::Trait::original, one.original.empty() ? one.primary : one.original);

    if (one.runtime && *one.runtime > 0) made.description.set(shelf::Trait::runtime, std::chrono::minutes{*one.runtime});

    if (!one.genres.empty()) made.description.set(shelf::Trait::genre, one.genres);

    made.description.set(shelf::Trait::ids, std::map<std::string, std::string>{{"imdb", named(one.id)}});

    return made;
}

// The keys to look a title up under after the whole of it: for a title of several words, each split
// of them into a beginning and an end, the longest first, since a longer key says more about the
// title and a search stops once it has enough works.
std::vector<std::string> splits(const std::string& key) {
    std::vector<std::string> made;

    for (std::size_t space = key.find(' '); space != std::string::npos; space = key.find(' ', space + 1)) {
        made.push_back(key.substr(0, space));
        made.push_back(key.substr(space + 1));
    }

    std::sort(made.begin(), made.end());

    made.erase(std::unique(made.begin(), made.end()), made.end());

    std::stable_sort(made.begin(), made.end(),
                     [](const std::string& left, const std::string& right) { return left.size() > right.size(); });

    return made;
}

class Imdb : public shelf::Source, public std::enable_shared_from_this<Imdb> {
public:
    // A source over the base in `folder`, which downloads through the fetcher and unpacks through
    // the unpacking seam when it is built.
    Imdb(talcite::Seam<shelf::Fetcher> fetcher, talcite::Seam<talcite::UnpackProvider> unpack, std::filesystem::path folder)
        : fetcher_(std::move(fetcher)), unpack_(std::move(unpack)), folder_(std::move(folder)) {}

    // The name shown to the user.
    [[nodiscard]] std::string_view name() const override { return "IMDb"; }

    // The key of the source in the settings and among a card's identifiers.
    [[nodiscard]] std::string_view id() const override { return "imdb"; }

    // The title's page on IMDb, or empty when the card has no IMDb id.
    [[nodiscard]] std::string address(const Card& one) const override {
        const std::string* id = kit::known_as(one, "imdb");

        if (id == nullptr || !numbered(*id)) return {};

        return "https://www.imdb.com/title/" + named(*numbered(*id)) + "/";
    }

    // Films and series.
    [[nodiscard]] bool suits(shelf::Kind kind) const override { return kind == shelf::Kind::movie || kind == shelf::Kind::series; }

    // Looks the title up among the keys: the whole title, and only when it finds nothing, its
    // splits. The works found are ordered by how close their year is to the one sought, then by
    // kind; the scoring that follows is the core's.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> seek(shelf::Identity wanted, Tongue tongue) override {
        if (!suits(wanted.kind) || wanted.title.empty()) return ready(std::vector<Candidate>{});

        const auto self = shared_from_this();

        return talcite::run(talcite::io(), [self, wanted = std::move(wanted), tongue]() -> std::vector<Candidate> {
            const std::shared_lock<std::shared_mutex> held{self->guard_};

            const std::filesystem::path base = self->base();
            const std::optional<State> state = stated(base);

            if (!state) {
                return std::vector<Candidate>{};
            }

            const std::string key = shelf::plained(wanted.title);

            std::vector<std::uint32_t> ids = keyed(base, key);

            if (ids.empty())
                for (const std::string& part : splits(key)) {
                    if (ids.size() >= most_keyed) break;

                    const std::vector<std::uint32_t> more = keyed(base, part);

                    ids.insert(ids.end(), more.begin(), more.end());

                    std::sort(ids.begin(), ids.end());

                    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
                }

            std::sort(ids.begin(), ids.end());

            ids.erase(std::unique(ids.begin(), ids.end()), ids.end());

            std::vector<Title> found;

            for (Title& title : read(base, ids))
                if (suited(title, wanted.kind)) found.push_back(std::move(title));

            const auto far = [&wanted](const Title& one) {
                if (!wanted.years.from) return 0;

                return one.year ? std::abs(*one.year - *wanted.years.from) : 1000;
            };

            std::stable_sort(found.begin(), found.end(), [&far](const Title& left, const Title& right) {
                return std::pair{far(left), lower(left.kind)} < std::pair{far(right), lower(right.kind)};
            });

            if (found.size() > most_found) found.resize(most_found);

            std::vector<Candidate> made;

            for (const Title& one : found)
                made.push_back(Candidate{.card = carded(one, state->region, tongue), .source = "imdb", .id = named(one.id)});

            return made;
        });
    }

    // The work under its IMDb id, when the item already carries one.
    [[nodiscard]] talcite::Promise<std::vector<Candidate>> identified(std::map<std::string, std::string> ids, Tongue tongue) override {
        const auto at = ids.find("imdb");
        const std::optional<std::uint32_t> number = at == ids.end() ? std::nullopt : numbered(at->second);

        if (!number) return ready(std::vector<Candidate>{});

        const auto self = shared_from_this();

        return talcite::run(talcite::io(), [self, number = *number, tongue]() -> std::vector<Candidate> {
            const std::shared_lock<std::shared_mutex> held{self->guard_};

            const std::filesystem::path base = self->base();
            const std::optional<State> state = stated(base);
            const std::optional<Title> title = state ? read(base, number) : std::nullopt;

            std::vector<Candidate> made;

            if (title) made.push_back(Candidate{.card = carded(*title, state->region, tongue), .source = "imdb", .id = named(title->id)});

            return made;
        });
    }

    // The candidate with its card read again from the base; a candidate the base no longer holds
    // (it was remembered before a refresh) keeps the card it came with. The base has no posters.
    [[nodiscard]] talcite::Promise<Candidate> detail(Candidate one, Tongue tongue) override {
        const auto self = shared_from_this();

        return talcite::run(talcite::io(), [self, one = std::move(one), tongue]() mutable -> Candidate {
            const std::shared_lock<std::shared_mutex> held{self->guard_};

            const std::filesystem::path base = self->base();
            const std::optional<State> state = stated(base);
            const std::optional<std::uint32_t> number = numbered(one.id);
            const std::optional<Title> title = state && number ? read(base, *number) : std::nullopt;

            if (title) one.card = carded(*title, state->region, tongue);

            return one;
        });
    }

    // The episodes of a season of the series, in the order of their numbers. IMDb knows episodes
    // only in their original language, so an episode's title is also its original title; an
    // episode IMDb knows no title for has only its number. IMDb's data sets have no posters.
    [[nodiscard]] talcite::Promise<shelf::Episodes> episodes(Candidate show, int season, Tongue) override {
        const std::optional<std::uint32_t> parent = numbered(show.id);

        if (!parent || season < 0) return ready(shelf::Episodes{});

        shelf::Identity numbered_season;

        numbered_season.kind = shelf::Kind::season;
        numbered_season.number = season;
        numbered_season.parent = std::make_shared<const shelf::Identity>(show.card.identity);

        const auto self = shared_from_this();

        return talcite::run(talcite::io(), [self, parent = *parent, season, numbered_season]() -> shelf::Episodes {
            const std::shared_lock<std::shared_mutex> held{self->guard_};

            const std::filesystem::path base = self->base();

            shelf::Episodes made;

            if (!stated(base)) {
                return made;
            }

            for (const std::string& line : sought(bucket(base, "episodes", parent % buckets), seasoned(parent, season), most_episodes)) {
                const std::optional<Episode> one = episoded(line);

                if (!one || one->number < 1) continue;

                Card card;

                card.identity.kind = shelf::Kind::episode;
                card.identity.number = one->number;
                card.identity.parent = std::make_shared<const shelf::Identity>(numbered_season);

                if (!one->title.empty()) {
                    card.identity.title = one->title;
                    card.description.set(shelf::Trait::original, one->title);
                }

                card.description.set(shelf::Trait::ids, std::map<std::string, std::string>{{"imdb", named(one->id)}});

                made.cards.push_back(std::move(card));
            }

            return made;
        });
    }

    // How many episodes each season of the series has, counted in the base's lines of its episodes
    // (all of them begin with the series' number); an episode without a season or a number, and
    // season zero, are not counted. A base not built yet knows none.
    [[nodiscard]] talcite::Promise<std::map<int, int>> seasons(Candidate show) override {
        const std::optional<std::uint32_t> parent = numbered(show.id);

        if (!parent) return ready(std::map<int, int>{});

        const auto self = shared_from_this();

        return talcite::run(talcite::io(), [self, parent = *parent]() -> std::map<int, int> {
            const std::shared_lock<std::shared_mutex> held{self->guard_};

            const std::filesystem::path base = self->base();

            std::map<int, int> made;

            if (!stated(base)) return made;

            for (const std::string& line : sought(bucket(base, "episodes", parent % buckets), padded(parent) + '\t', most_counted))
                if (const std::optional<Episode> one = episoded(line); one && one->season > 0 && one->number > 0) ++made[one->season];

            return made;
        });
    }

    // IMDb's data sets have no images.
    [[nodiscard]] talcite::Promise<talcite::Bytes> poster(Candidate) override {
        return talcite::failed<talcite::Bytes>(std::make_exception_ptr(kit::broken("IMDb gives no posters.")));
    }

    // The source keeps a local base.
    [[nodiscard]] bool stocks() const override { return true; }

    // The state of the base: when it was made, how many films and series it holds, and the region of
    // its local titles.
    [[nodiscard]] talcite::Promise<shelf::Stock> stock() override {
        const auto self = shared_from_this();

        return talcite::run(talcite::io(), [self]() -> shelf::Stock {
            const std::shared_lock<std::shared_mutex> held{self->guard_};

            const std::optional<State> state = stated(self->base());

            return state ? shelf::Stock{state->made, state->titles, state->region} : shelf::Stock{};
        });
    }

    // Builds the base anew for the region of the language, beside the old one, and swaps them once
    // the new one is whole. Only one build runs at a time, and a build that fails or is cancelled
    // leaves the old base as it was and nothing of its own.
    [[nodiscard]] talcite::Promise<shelf::Stock> restocked(Tongue tongue, std::shared_ptr<shelf::Stocking> progress) override {
        const auto self = shared_from_this();

        return talcite::run(talcite::io(), [self, tongue, progress]() -> shelf::Stock {
            if (self->building_.exchange(true))
                throw SourceTrouble{SourceTrouble::Why::refused, "The IMDb base is already being built."};

            const std::filesystem::path next = self->folder_ / "next";

            std::error_code ignored;

            try {
                std::filesystem::create_directories(self->folder_);
                std::filesystem::remove_all(next, ignored);

                if (const std::filesystem::space_info space = std::filesystem::space(self->folder_); space.available < room)
                    throw SourceTrouble{SourceTrouble::Why::refused, "The IMDb base needs about 2 GB of free disk space."};

                std::filesystem::create_directories(next);

                const State made = built(self->fetcher_.provider(), self->unpack_.provider(), next, regional(tongue.language), *progress);

                state(next, made);

                self->swapped(next);

                self->building_.store(false);

                return shelf::Stock{made.made, made.titles, made.region};
            } catch (...) {
                std::filesystem::remove_all(next, ignored);

                self->building_.store(false);

                throw;
            }
        });
    }

private:
    // The folder of the base in use.
    [[nodiscard]] std::filesystem::path base() const { return folder_ / "base"; }

    // Puts the finished base in place of the old one, once no lookup is reading: the old one steps
    // aside, the new one takes its name, and the old one goes. When the new one cannot take the name,
    // the old one comes back.
    void swapped(const std::filesystem::path& next) {
        const std::unique_lock<std::shared_mutex> held{guard_};

        const std::filesystem::path old = folder_ / "old";
        const std::filesystem::path current = base();

        std::error_code ignored;

        std::filesystem::remove_all(old, ignored);

        const bool had = std::filesystem::exists(current);

        if (had) std::filesystem::rename(current, old);

        std::error_code why;

        std::filesystem::rename(next, current, why);

        if (why) {
            if (had) std::filesystem::rename(old, current, ignored);

            throw kit::broken("The new IMDb base could not be put in place.");
        }

        std::filesystem::remove_all(old, ignored);
    }

    // The ids of the works known under the key.
    [[nodiscard]] static std::vector<std::uint32_t> keyed(const std::filesystem::path& base, const std::string& key) {
        std::vector<std::uint32_t> made;

        if (key.empty()) return made;

        const std::string prefix = key + '\t';

        for (const std::string& line : sought(bucket(base, "keys", hashed(key)), prefix, most_keyed))
            if (const std::optional<std::uint32_t> id = unpadded(std::string_view{line}.substr(prefix.size()))) made.push_back(*id);

        return made;
    }

    // The title under the id, or nothing.
    [[nodiscard]] static std::optional<Title> read(const std::filesystem::path& base, std::uint32_t id) {
        const std::vector<std::string> lines = sought(bucket(base, "titles", id % buckets), padded(id) + '\t', 1);

        return lines.empty() ? std::nullopt : titled(lines.front());
    }

    // The titles under the ids that have one, in the order of the ids: each bucket file opened once
    // for all the ids it holds.
    [[nodiscard]] static std::vector<Title> read(const std::filesystem::path& base, const std::vector<std::uint32_t>& ids) {
        std::vector<std::optional<Title>> placed(ids.size());
        std::vector<std::vector<std::size_t>> by(buckets);

        for (std::size_t at = 0; at < ids.size(); ++at) by[ids[at] % buckets].push_back(at);

        for (std::size_t which = 0; which < buckets; ++which) {
            if (by[which].empty()) continue;

            std::vector<std::string> prefixes;

            for (const std::size_t at : by[which]) prefixes.push_back(padded(ids[at]) + '\t');

            const std::vector<std::vector<std::string>> lines = sought(bucket(base, "titles", which), prefixes, 1);

            for (std::size_t one = 0; one < by[which].size(); ++one)
                if (!lines[one].empty()) placed[by[which][one]] = titled(lines[one].front());
        }

        std::vector<Title> made;

        for (std::optional<Title>& one : placed)
            if (one) made.push_back(std::move(*one));

        return made;
    }

    talcite::Seam<shelf::Fetcher> fetcher_;
    talcite::Seam<talcite::UnpackProvider> unpack_;
    std::filesystem::path folder_;

    std::shared_mutex guard_;
    std::atomic<bool> building_{false};
};

}

// Makes the IMDb source over the base in `folder`.
std::shared_ptr<shelf::Source> source(talcite::Seam<shelf::Fetcher> fetcher, talcite::Seam<talcite::UnpackProvider> unpack,
                                      std::filesystem::path folder) {
    return std::make_shared<Imdb>(std::move(fetcher), std::move(unpack), std::move(folder));
}

}
