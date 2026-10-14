#include "imdb/base.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <ios>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "kit/kit.hpp"
#include "talcite/address.hpp"
#include "talcite/http.hpp"
#include "talcite/promise.hpp"
#include "talcite/tls.hpp"
#include "twa/match.hpp"

// Building the local IMDb base from the data sets IMDb offers for personal, non-commercial use
// (https://datasets.imdbws.com): each program downloads them for itself, on demand, and keeps only
// what it needs to recognize films and series. Three files, each downloaded, read and deleted
// before the next, so the disk never holds more than one of them:
//
//     title.basics.tsv.gz   every title: films and series go in, an episode's title is kept for
//                           its episode, everything else (shorts, games, adult titles) is skipped
//     title.episode.tsv.gz  which series an episode belongs to, with its season and number
//     title.akas.tsv.gz     titles in the regions; only the region of the program's language is
//                           kept, and without a region in the language the file is not downloaded
//
// The files are sorted by IMDb's id, not by what a lookup wants, and they hold millions of lines,
// so they are read as a stream (the gzip is unpacked through the `UnpackProvider` seam, piece by
// piece), and the lines go into working files, one of `buckets` per kind. Each bucket is then
// small enough to sort in memory on its own, and becomes a file of the base (base.cpp). Joining an
// episode with its title goes by buckets too: the title of an episode waits in the bucket of the
// episode's id, the episode is written to the bucket of its series.
//
// The work runs on one pool thread and blocks it, as copying does; every downloaded piece and every
// unpacked megabyte asks whether the work is still wanted, so cancelling stops it within a moment. Whatever it
// leaves behind (the folder being built) is removed by the caller.
namespace twa::sources::imdb {

namespace {

using shelf::Stocking;

constexpr std::string_view host = "datasets.imdbws.com";

// How many bytes of a packed file are read at once.
constexpr std::size_t gulp = 1024 * 1024;

// The share of the writing step, in units: four passes over all buckets (titles, keys, joining the
// episodes, sorting them).
constexpr std::size_t passes = 4;

// How many times a data set is asked for before its download counts as failed.
constexpr int download_attempts = 4;

// The title IMDb gives an episode it knows no title for ("Episode #1.2"), which says nothing.
constexpr std::string_view placeholder = "Episode #";

// Stops the work when nobody wants it any more (its promise was given up).
void heard() {
    if (const talcite::Stop* stop = talcite::Stop::current(); stop != nullptr && stop->stopped()) throw talcite::Cancelled{};
}

// A field of an IMDb file as text: "\N" means nothing.
std::string_view text_of(std::string_view field) { return field == "\\N" ? std::string_view{} : field; }

// Whether a kind of title is a film for the base: a film, also one made for television or video.
bool filmed(std::string_view kind) { return kind == "movie" || kind == "tvMovie" || kind == "video"; }

// Whether a kind of title is a series for the base: a series or a miniseries.
bool serial(std::string_view kind) { return kind == "tvSeries" || kind == "tvMiniSeries"; }

// Whether a failed download is worth another try: a connection that broke, timed out or was cut in
// the middle of the answer (which talcite tells as a malformed one). A cancellation, an answer
// refused for its redirection, size or security, a certificate refused, and a file the disk cannot
// keep would only fail again, after hundreds of megabytes.
bool passing(const std::exception_ptr& why) {
    try {
        std::rethrow_exception(why);
    } catch (const talcite::net::HttpTrouble& trouble) {
        return trouble.why() == talcite::net::HttpTrouble::Why::malformed;
    } catch (const talcite::net::TlsTrouble&) {
        return false;
    } catch (const talcite::net::Trouble&) {
        return true;
    } catch (const talcite::Overdue&) {
        return true;
    } catch (...) {
        return false;
    }
}

// Waits the given time on the pool, stopping at once when the build is given up.
void rested(std::chrono::milliseconds much) {
    const auto until = std::chrono::steady_clock::now() + much;

    while (std::chrono::steady_clock::now() < until) {
        heard();

        std::this_thread::sleep_for(std::chrono::milliseconds{200});
    }
}

// Downloads one data set into the working folder, its progress watched for the screen. The sets
// are large (the titles alone some hundreds of megabytes), so a broken connection or a server busy
// for a moment (429, 5xx) is tried again, after one, two and four seconds; any other answer but
// 200 is a refusal with the status, and so is the last try. Other failures go at once (`passing`).
void downloaded(shelf::Fetcher& fetcher, std::string_view name, const std::filesystem::path& into, Stocking& progress,
                std::size_t part, std::size_t parts) {
    for (int attempt = 1;; ++attempt) {
        progress.stepped(Stocking::Step::fetching, part, parts);

        const talcite::SharedPromise<talcite::net::Response> download =
            fetcher.save(kit::requested(host, "/" + std::string{name}), into).share();

        progress.watched(download);

        std::optional<talcite::net::Response> got;

        try {
            got = download.get();
        } catch (...) {
            progress.watched({});

            const std::exception_ptr why = std::current_exception();

            if (attempt == download_attempts || !passing(why)) std::rethrow_exception(why);
        }

        progress.watched({});

        if (got && got->status == 200) return;

        const bool passing = !got || got->status == 429 || got->status >= 500;

        if (got && (!passing || attempt == download_attempts)) throw kit::answered("IMDb", got->status);

        rested(std::chrono::milliseconds{1000 << (attempt - 1)});
    }
}

// Unpacks a downloaded gzip file and hands every line but the first (the header) to `each`; the
// share of the step follows the packed bytes read. A file that ends before its gzip stream does is
// a refusal: a cut-off line must not pass for a whole one.
template <typename Each>
void unpacked(talcite::UnpackProvider& unpack, const std::filesystem::path& file, Stocking& progress, Each each) {
    std::ifstream in{file, std::ios::binary};

    if (!in) throw kit::broken("A downloaded IMDb file could not be opened.");

    in.seekg(0, std::ios::end);

    const auto size = static_cast<double>(in.tellg());

    in.seekg(0);

    const std::unique_ptr<talcite::Unpacking> stream = unpack.started(talcite::Packing::gzip);

    std::vector<char> block(gulp);
    std::string rest;
    double read = 0;
    bool headed = false;

    for (;;) {
        heard();

        in.read(block.data(), static_cast<std::streamsize>(block.size()));

        const auto got = static_cast<std::size_t>(in.gcount());

        if (got == 0) break;

        read += static_cast<double>(got);

        const talcite::Bytes out = stream->fed(std::as_bytes(std::span<const char>{block.data(), got}));

        rest.append(reinterpret_cast<const char*>(out.data()), out.size());

        std::size_t from = 0;

        for (std::size_t end = rest.find('\n'); end != std::string::npos; end = rest.find('\n', from)) {
            if (headed) each(std::string_view{rest}.substr(from, end - from));

            headed = true;
            from = end + 1;
        }

        rest.erase(0, from);

        progress.shared(size > 0 ? read / size : 0);
    }

    if (!stream->ended()) throw kit::broken("A downloaded IMDb file is cut short.");

    if (!rest.empty() && headed) each(std::string_view{rest});
}

// Reads every line of a working file.
template <typename Each>
void each_line(const std::filesystem::path& file, Each each) {
    std::ifstream in{file, std::ios::binary};

    if (!in) throw kit::broken("A working file of the IMDb base could not be read.");

    for (std::string line; std::getline(in, line);) each(line);
}

// Writes the sorted lines into a file of the base, creating its folder; a failed write is a refusal.
void written(const std::filesystem::path& file, const std::vector<std::string>& lines) {
    std::filesystem::create_directories(file.parent_path());

    std::ofstream out{file, std::ios::binary | std::ios::trunc};

    for (const std::string& one : lines) {
        out.write(one.data(), static_cast<std::streamsize>(one.size()));
        out.put('\n');
    }

    out.close();

    if (!out) throw kit::broken("A file of the IMDb base could not be written; the disk may be full.");
}

// Removes a working file that has been used up.
void spent(const std::filesystem::path& file) {
    std::error_code ignored;

    std::filesystem::remove(file, ignored);
}

// The working files and what reading the data sets has learned so far.
struct Gathered {
    Spread titles;
    Spread keys;
    Spread named;
    Spread episodes;
    Spread locals;
    std::vector<std::uint32_t> kept{};
    std::vector<std::uint32_t> series{};

    explicit Gathered(const std::filesystem::path& work)
        : titles(work, "T"), keys(work, "K"), named(work, "P"), episodes(work, "E"), locals(work, "L") {}

    // A key for the title under which the work is known, in the bucket of its hash; a title without
    // letters or digits gives no key.
    void keyed(std::string_view title, std::uint32_t id) {
        const std::string key = shelf::plained(title);

        if (!key.empty()) keys.put(hashed(key), key + '\t' + padded(id));
    }

    // Whether the id belongs to a film or a series in the base.
    [[nodiscard]] bool known(std::uint32_t id) const { return std::binary_search(kept.begin(), kept.end(), id); }
};

// A line of title.basics: a film or a series becomes a title with keys for its titles; an episode
// leaves its title (unless it is IMDb's placeholder) for the joining.
void based(Gathered& into, std::string_view line) {
    const std::vector<std::string_view> parts = fields(line);

    if (parts.size() != 9 || parts[4] == "1") return;

    const std::optional<std::uint32_t> id = numbered(parts[0]);

    if (!id) return;

    const std::string_view kind = parts[1];

    if (kind == "tvEpisode") {
        std::string_view title = text_of(parts[2]);

        if (title.starts_with(placeholder)) title = {};

        into.named.put(*id % buckets, padded(*id) + '\t' + std::string{title});

        return;
    }

    if (!filmed(kind) && !serial(kind)) return;

    Title made;

    made.id = *id;
    made.kind = std::string{kind};
    made.year = whole(parts[5]);
    made.end = serial(kind) ? whole(parts[6]) : std::nullopt;
    made.runtime = whole(parts[7]);
    made.primary = std::string{text_of(parts[2])};
    made.original = std::string{text_of(parts[3])};

    for (std::string_view rest = text_of(parts[8]); !rest.empty();) {
        const std::size_t comma = rest.find(',');

        if (const std::string_view one = rest.substr(0, comma); !one.empty()) made.genres.emplace_back(one);

        rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
    }

    if (made.primary.empty()) made.primary = made.original;

    if (made.primary.empty()) return;

    into.titles.put(*id % buckets, lined(made));
    into.keyed(made.primary, *id);

    if (made.original != made.primary) into.keyed(made.original, *id);

    into.kept.push_back(*id);

    if (serial(kind)) into.series.push_back(*id);
}

// A line of title.episode: an episode of a series in the base, with its season and number, waits
// in the bucket of its own id for its title.
void episodic(Gathered& into, std::string_view line) {
    const std::vector<std::string_view> parts = fields(line);

    if (parts.size() != 4) return;

    const std::optional<std::uint32_t> id = numbered(parts[0]);
    const std::optional<std::uint32_t> parent = numbered(parts[1]);
    const std::optional<int> season = whole(parts[2]);
    const std::optional<int> number = whole(parts[3]);

    if (!id || !parent || !season || !number) return;

    if (!std::binary_search(into.series.begin(), into.series.end(), *parent)) return;

    into.episodes.put(*id % buckets, padded(*id) + '\t' + padded(*parent) + '\t' + std::to_string(*season) + '\t' +
                                         std::to_string(*number));
}

// How good a regional title is as the local title of a work, the lower the better: the one IMDb
// shows in the region, then an ordinary one, then one for a medium (DVD, television), then one
// with remarks ("informal title"). A working or festival title is no local title at all.
std::optional<int> ranked(std::string_view types, std::string_view attributes) {
    if (types.find("working") != std::string_view::npos || types.find("festival") != std::string_view::npos)
        return std::nullopt;

    int made = types.find("imdbDisplay") != std::string_view::npos ? 0 : types == "\\N" ? 1 : 2;

    if (attributes != "\\N") made += 3;

    return made;
}

// A line of title.akas: a title of a work in the base in the chosen region becomes a key, and a
// candidate for the work's local title, with its rank.
void regioned(Gathered& into, std::string_view line, std::string_view region) {
    const std::vector<std::string_view> parts = fields(line);

    if (parts.size() != 8 || parts[3] != region) return;

    const std::optional<std::uint32_t> id = numbered(parts[0]);
    const std::string_view title = text_of(parts[2]);

    if (!id || title.empty() || !into.known(*id)) return;

    const std::optional<int> rank = ranked(parts[5], parts[6]);

    if (!rank) return;

    into.locals.put(*id % buckets, padded(*id) + '\t' + std::to_string(*rank) + '\t' + std::string{title});
    into.keyed(title, *id);
}

// The titles of one bucket with their local titles (the best ranked one; the first on a tie),
// sorted; returns how many there are.
std::size_t titles_of(const Gathered& from, const std::filesystem::path& next, std::size_t which) {
    std::unordered_map<std::uint32_t, std::pair<int, std::string>> local;

    each_line(from.locals.path(which), [&local](std::string_view line) {
        const std::vector<std::string_view> parts = fields(line);
        const std::optional<std::uint32_t> id = parts.size() == 3 ? unpadded(parts[0]) : std::nullopt;
        const std::optional<int> rank = parts.size() == 3 ? whole(parts[1]) : std::nullopt;

        if (!id || !rank) return;

        const auto at = local.find(*id);

        if (at == local.end()) local.emplace(*id, std::pair{*rank, std::string{parts[2]}});
        else if (*rank < at->second.first) at->second = {*rank, std::string{parts[2]}};
    });

    std::vector<std::string> lines;

    each_line(from.titles.path(which), [&local, &lines](std::string_view line) {
        std::optional<Title> one = titled(line);

        if (!one) return;

        if (const auto at = local.find(one->id); at != local.end() && at->second.second != one->primary)
            one->local = at->second.second;

        lines.push_back(lined(*one));
    });

    std::sort(lines.begin(), lines.end());

    written(bucket(next, "titles", which), lines);

    spent(from.titles.path(which));
    spent(from.locals.path(which));

    return lines.size();
}

// The keys of one bucket, sorted, each pair of a key and an id once.
void keys_of(const Gathered& from, const std::filesystem::path& next, std::size_t which) {
    std::vector<std::string> lines;

    each_line(from.keys.path(which), [&lines](std::string_view line) { lines.emplace_back(line); });

    std::sort(lines.begin(), lines.end());

    lines.erase(std::unique(lines.begin(), lines.end()), lines.end());

    written(bucket(next, "keys", which), lines);

    spent(from.keys.path(which));
}

// The episodes of one bucket of episode ids joined with their titles and written to the bucket of
// their series.
void joined(const Gathered& from, Spread& into, std::size_t which) {
    std::unordered_map<std::uint32_t, std::string> titles;

    each_line(from.named.path(which), [&titles](std::string_view line) {
        const std::size_t tab = line.find('\t');
        const std::optional<std::uint32_t> id = tab == std::string_view::npos ? std::nullopt : unpadded(line.substr(0, tab));

        if (id && tab + 1 < line.size()) titles.emplace(*id, std::string{line.substr(tab + 1)});
    });

    each_line(from.episodes.path(which), [&titles, &into](std::string_view line) {
        const std::vector<std::string_view> parts = fields(line);

        if (parts.size() != 4) return;

        const std::optional<std::uint32_t> id = unpadded(parts[0]);
        const std::optional<std::uint32_t> parent = unpadded(parts[1]);
        const std::optional<int> season = whole(parts[2]);
        const std::optional<int> number = whole(parts[3]);

        if (!id || !parent || !season || !number) return;

        Episode one{*parent, *season, *number, *id, {}};

        if (const auto at = titles.find(one.id); at != titles.end()) one.title = at->second;

        into.put(one.parent % buckets, lined(one));
    });

    spent(from.named.path(which));
    spent(from.episodes.path(which));
}

// The episodes of one bucket of series, sorted by series, season and number; returns how many.
std::size_t episodes_of(const Spread& from, const std::filesystem::path& next, std::size_t which) {
    std::vector<std::string> lines;

    each_line(from.path(which), [&lines](std::string_view line) { lines.emplace_back(line); });

    std::sort(lines.begin(), lines.end());

    written(bucket(next, "episodes", which), lines);

    spent(from.path(which));

    return lines.size();
}

}

// Builds a whole base in `next` (an empty folder) from the three data sets, keeping the local titles
// of `region` (none when it is empty), and returns its state; the state file is written by the
// caller, last, so a folder without it is never a base. Throws on any failure and on cancellation.
State built(shelf::Fetcher& fetcher, talcite::UnpackProvider& unpack, const std::filesystem::path& next,
            const std::string& region, Stocking& progress) {
    const std::filesystem::path work = next / "work";

    std::filesystem::create_directories(work);

    const std::size_t parts = region.empty() ? 2 : 3;

    Gathered gathered{work};

    // Reads one data set: downloads it, unpacks it line by line and deletes it.
    const auto read = [&](std::string_view name, std::size_t part, auto each) {
        const std::filesystem::path file = work / std::filesystem::path{std::string{name}};

        downloaded(fetcher, name, file, progress, part, parts);

        progress.stepped(Stocking::Step::reading, part, parts);

        unpacked(unpack, file, progress, each);

        spent(file);
    };

    read("title.basics.tsv.gz", 1, [&gathered](std::string_view line) { based(gathered, line); });

    std::sort(gathered.kept.begin(), gathered.kept.end());
    std::sort(gathered.series.begin(), gathered.series.end());

    read("title.episode.tsv.gz", 2, [&gathered](std::string_view line) { episodic(gathered, line); });

    if (!region.empty())
        read("title.akas.tsv.gz", 3, [&gathered, &region](std::string_view line) { regioned(gathered, line, region); });

    gathered.titles.close();
    gathered.keys.close();
    gathered.named.close();
    gathered.episodes.close();
    gathered.locals.close();

    progress.stepped(Stocking::Step::writing, 0, 0);

    const auto done = [&progress](std::size_t pass, std::size_t which) {
        heard();

        progress.shared(static_cast<double>(pass * buckets + which) / static_cast<double>(passes * buckets));
    };

    State made;

    for (std::size_t which = 0; which < buckets; ++which) {
        done(0, which);

        made.titles += titles_of(gathered, next, which);
    }

    for (std::size_t which = 0; which < buckets; ++which) {
        done(1, which);

        keys_of(gathered, next, which);
    }

    Spread series{work, "O"};

    for (std::size_t which = 0; which < buckets; ++which) {
        done(2, which);

        joined(gathered, series, which);
    }

    series.close();

    for (std::size_t which = 0; which < buckets; ++which) {
        done(3, which);

        made.episodes += episodes_of(series, next, which);
    }

    std::error_code ignored;

    std::filesystem::remove_all(work, ignored);

    made.made = std::chrono::time_point_cast<std::chrono::seconds>(std::chrono::system_clock::now());
    made.region = region;

    return made;
}

}
