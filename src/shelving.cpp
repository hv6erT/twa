#include "shelving.hpp"

#include <algorithm>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "said.hpp"

namespace twa {

namespace {

// Whether `one` is a folder or a link to one.
bool folder_like(const tal::fs::Entry& one) { return one.type == tal::fs::Type::folder || (one.type == tal::fs::Type::link && one.reach == tal::fs::Type::folder); }

// Whether `one` is recognized at all: a folder, or a film, but not the folders of twa itself.
bool recognizable(const tal::fs::Entry& one) {
    const std::string_view name = one.where.name();

    if (name == den || name == aside) return false;

    return folder_like(one) || video(name);
}

// The film or the episode `name` that lies at `now` under the root, where the layout of `server`
// puts it: in place, to be moved, or to be decided where its name says no year; unknown where it
// is a snapshot of a camera or says no title.
Recognized standing_of(Named name, std::string now, const tal::Path& file, Server server) {
    Recognized made;

    made.now = std::move(now);

    if (snapshot(file.name()) || name.title.empty()) {
        made.standing = Standing::unknown;

        return made;
    }

    made.target = placed(name, server, file.extension());
    made.standing = made.now == made.target ? Standing::placed : name.year ? Standing::moving : Standing::deciding;
    made.name = std::move(name);

    return made;
}

}

// The sign of `one` in the column of the states: ⧗ waiting, ✔ in place, → to be moved, ? to be
// decided, · unknown.
std::string_view standing_sign(Standing one) {
    switch (one) {
        case Standing::waiting: return "⧗";
        case Standing::placed: return "✔";
        case Standing::moving: return "→";
        case Standing::deciding: return "?";
        case Standing::unknown: return "·";
    }

    return "·";
}

// Whether `name` is that of a snapshot of a camera or a telephone (VID_20240512, IMG_1234,
// DSC01234, PXL_…, 20240512_183000), whose name says nothing of a film.
bool snapshot(std::string_view name) {
    const std::string lowered = tal::text::lowered(name);

    for (const std::string_view start : {"vid_", "vid-", "img_", "img-", "dsc", "mov_", "pxl_", "dji_", "gopr", "wp_"})
        if (lowered.starts_with(start)) return true;

    if (lowered.size() >= 15 && lowered[8] == '_')
        return std::all_of(lowered.begin(), lowered.begin() + 8, [](char one) { return one >= '0' && one <= '9'; }) &&
               std::all_of(lowered.begin() + 9, lowered.begin() + 15, [](char one) { return one >= '0' && one <= '9'; });

    return false;
}

// The length a description of a film (.nfo) gives in <runtime>, in minutes, as "2:29"; nothing
// without one.
std::string runtime_of(std::string_view nfo) {
    const std::size_t open = nfo.find("<runtime>");

    if (open == std::string_view::npos) return {};

    const std::size_t from = open + 9;
    const std::size_t close = nfo.find("</runtime>", from);

    if (close == std::string_view::npos) return {};

    int minutes = 0;
    bool any = false;

    for (std::size_t at = from; at < close; ++at) {
        const char one = nfo[at];

        if (one == ' ' || one == '\t') continue;

        if (one < '0' || one > '9' || minutes > 100000) return {};

        minutes = minutes * 10 + (one - '0');
        any = true;
    }

    if (!any || minutes == 0) return {};

    const int rest = minutes % 60;

    return std::to_string(minutes / 60) + ":" + (rest < 10 ? "0" : "") + std::to_string(rest);
}

// The recognition of the entries of folders of the library at `root` of `files`, which holds as
// `library` says, from what the disk says: each film or folder of one by its name, where the layout
// of its server puts it, and its length from its description. It goes in the background and tells
// `Recognizing` as it goes and when it ends.
Recognition::Recognition(tal::Port<tal::fs::Files> files, tal::Path root, Library library) : files_(std::move(files)), root_(std::move(root)), library_(library) {}

// Recognizes the entries of `folder`, `entries` as they stand: what was recognized of them before
// stays (another folder starts anew), those gone go, and those not yet recognized wait for their
// turn, which comes in the background.
void Recognition::start(const tal::Path& folder, const std::vector<tal::fs::Entry>& entries) {
    if (!folder.same(folder_)) results_.clear();

    folder_ = folder;

    std::map<std::string, Recognized> kept;
    std::vector<tal::fs::Entry> waiting;

    for (const tal::fs::Entry& one : entries) {
        if (!recognizable(one)) continue;

        const std::string name{one.where.name()};
        const auto found = results_.find(name);
        const bool known = found != results_.end() && found->second.standing != Standing::waiting;

        kept[name] = known ? found->second : Recognized{};

        if (!known) waiting.push_back(one);
    }

    results_ = std::move(kept);
    ++generation_;
    works_.cancel();
    running_ = !waiting.empty();

    if (running_) works_.run(recognizing(std::move(waiting), generation_));

    rang();
}

// Gives up recognizing: what waits stays waiting.
void Recognition::stop() {
    if (!running_) return;

    ++generation_;
    works_.cancel();
    running_ = false;
    rang();
}

// What was recognized of the entry `name` of the folder, or nothing for one that is not recognized.
const Recognized* Recognition::of(std::string_view name) const {
    const auto found = results_.find(std::string{name});

    return found == results_.end() ? nullptr : &found->second;
}

// How many entries stand as `one`.
std::size_t Recognition::counted(Standing one) const {
    return static_cast<std::size_t>(std::count_if(results_.begin(), results_.end(), [one](const auto& held) { return held.second.standing == one; }));
}

// How many entries are recognized already.
std::size_t Recognition::done() const { return results_.size() - counted(Standing::waiting); }

// Recognizes `waiting` one after another, telling each; nothing once another start or a stop came
// (`generation`). An entry that cannot be read is unknown.
tal::Task<void> Recognition::recognizing(std::vector<tal::fs::Entry> waiting, std::uint64_t generation) {
    for (tal::fs::Entry& one : waiting) {
        Recognized made;

        try {
            made = co_await examined(one);
        } catch (const tal::Trouble&) {
            made = Recognized{Standing::unknown};
        }

        if (generation != generation_) co_return;

        if (const auto found = results_.find(std::string{one.where.name()}); found != results_.end()) found->second = std::move(made);

        rang();
    }

    running_ = false;
    rang();
}

// What the disk says of `one`: a folder by the film or the series in it, a film by its name.
tal::Task<Recognized> Recognition::examined(tal::fs::Entry one) {
    if (folder_like(one)) co_return co_await foldered(one.where);

    Recognized made = standing_of(named(one.where), under(root_, one.where), one.where, library_.server);

    if (made.standing != Standing::unknown) made.length = co_await length_of(one.where);

    co_return made;
}

// What the disk says of the folder `folder`: the largest film in it, by its name and its folder's;
// else the episodes in the folders in it (its seasons), counted, the first by its name; else
// nothing known.
tal::Task<Recognized> Recognition::foldered(tal::Path folder) {
    const std::vector<tal::fs::Entry> inside = co_await files_->list(folder);
    std::optional<tal::fs::Entry> largest;

    for (const tal::fs::Entry& one : inside)
        if (!folder_like(one) && video(one.where.name()) && (!largest || one.size > largest->size)) largest = one;

    if (largest) {
        Recognized made = standing_of(named(largest->where), under(root_, largest->where), largest->where, library_.server);

        if (made.standing != Standing::unknown) made.length = co_await length_of(largest->where);

        co_return made;
    }

    std::vector<tal::Path> seasons;

    for (const tal::fs::Entry& one : inside)
        if (folder_like(one)) seasons.push_back(one.where);

    std::sort(seasons.begin(), seasons.end(), [](const tal::Path& one, const tal::Path& other) { return one.text() < other.text(); });

    std::optional<tal::Path> first;
    std::size_t episodes = 0;

    for (const tal::Path& season : seasons) {
        const std::vector<tal::fs::Entry> found = co_await files_->list(season);
        std::vector<tal::Path> films;

        for (const tal::fs::Entry& one : found)
            if (!folder_like(one) && video(one.where.name())) films.push_back(one.where);

        std::sort(films.begin(), films.end(), [](const tal::Path& one, const tal::Path& other) { return one.text() < other.text(); });
        episodes += films.size();

        if (!first && !films.empty()) first = films.front();
    }

    if (!first) co_return Recognized{Standing::unknown};

    Named name = named(*first);

    if (!name.season) co_return Recognized{Standing::unknown};

    Recognized made = standing_of(std::move(name), under(root_, *first), *first, library_.server);

    made.episodes = episodes;

    if (made.standing != Standing::unknown) made.length = said::shelf::episodes(episodes, std::to_string(episodes));

    co_return made;
}

// The length of the film `video` from its description beside it: the one of its name, else
// movie.nfo; nothing without either.
tal::Task<std::string> Recognition::length_of(tal::Path video) {
    for (const tal::Path& nfo : {video.parent() / (std::string{video.stem()} + ".nfo"), video.parent() / "movie.nfo"}) {
        std::string text;

        try {
            const tal::Bytes bytes = co_await files_->read(nfo);

            text = tal::text::of(bytes);
        } catch (const tal::Trouble&) {
            continue;
        }

        if (std::string length = runtime_of(text); !length.empty()) co_return length;
    }

    co_return std::string{};
}

// Tells `Recognizing`.
void Recognition::rang() {
    Recognizing told;

    bell_.ring(told);
}

}
