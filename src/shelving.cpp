#include "shelving.hpp"

#include <algorithm>
#include <regex>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/meta.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "evidence.hpp"
#include "said.hpp"

namespace twa {

namespace {

// How many films are asked of the sources between two writings of what they answered.
constexpr std::size_t kept_every = 25;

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
    made.edition = edition_marked(file.stem());

    return made;
}

// The text between the first <`tag`> (or one with attributes) and its end in `nfo`, without the
// spaces around it; empty without one.
std::string element_of(std::string_view nfo, std::string_view tag) {
    const std::string open = "<" + std::string{tag};
    std::size_t at = 0;

    while ((at = nfo.find(open, at)) != std::string_view::npos) {
        const std::size_t after = at + open.size();

        if (after < nfo.size() && (nfo[after] == '>' || nfo[after] == ' ')) break;

        at = after;
    }

    if (at == std::string_view::npos) return {};

    const std::size_t from = nfo.find('>', at);
    const std::size_t to = from == std::string_view::npos ? from : nfo.find("</" + std::string{tag} + ">", from);

    if (to == std::string_view::npos) return {};

    std::string_view inside = nfo.substr(from + 1, to - from - 1);

    while (!inside.empty() && (inside.front() == ' ' || inside.front() == '\t' || inside.front() == '\n' || inside.front() == '\r')) inside.remove_prefix(1);

    while (!inside.empty() && (inside.back() == ' ' || inside.back() == '\t' || inside.back() == '\n' || inside.back() == '\r')) inside.remove_suffix(1);

    return std::string{inside};
}

// The extension of the file `relative` (a path parted by "/"), without its dot; empty without one.
std::string_view extension_in(std::string_view relative) {
    const std::size_t slash = relative.rfind('/');
    const std::size_t dot = relative.rfind('.');

    return dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash) ? std::string_view{} : relative.substr(dot + 1);
}

// Writes what the sources answered to `one`, which lives as long as the writing goes.
tal::Task<void> keeping(std::shared_ptr<Inquiry> one) { co_await one->kept(); }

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
    const std::optional<std::chrono::minutes> minutes = minutes_of(nfo);

    return minutes ? clock_of(*minutes) : std::string{};
}

// The minutes a description of a film (.nfo) gives in <runtime>; none without them, for what is no
// number of minutes and for none at all.
std::optional<std::chrono::minutes> minutes_of(std::string_view nfo) {
    const std::string inside = element_of(nfo, "runtime");
    long long minutes = 0;

    if (inside.empty() || inside.size() > 6) return std::nullopt;

    for (const char one : inside) {
        if (one < '0' || one > '9') return std::nullopt;

        minutes = minutes * 10 + (one - '0');
    }

    if (minutes == 0) return std::nullopt;

    return std::chrono::minutes{minutes};
}

// The year a description of a film (.nfo) gives: <year>, else the year of <premiered> or of
// <releasedate>; none for a year a film on the disk `now` cannot have.
std::optional<int> year_of(std::string_view nfo, int now) {
    for (const std::string_view tag : {"year", "premiered", "releasedate"}) {
        const std::string inside = element_of(nfo, tag);
        int year = 0;

        if (inside.size() < 4 || !std::all_of(inside.begin(), inside.begin() + 4, [](char one) { return one >= '0' && one <= '9'; })) continue;

        for (std::size_t at = 0; at < 4; ++at) year = year * 10 + (inside[at] - '0');

        if (inside.size() > 4 && inside[4] >= '0' && inside[4] <= '9') continue;

        if (plausible_year(year, now)) return year;
    }

    return std::nullopt;
}

// The numbers of the film that a description (.nfo) gives, of TMDB and of IMDb, each once: those of
// Kodi (<uniqueid type="tmdb">, <tmdbid>, <imdbid>, <id>tt…</id>) and the addresses of their pages
// that the descriptions of releases carry (imdb.com/title/tt…, themoviedb.org/movie/…).
std::vector<Identity> identities_of(std::string_view nfo) {
    const std::string text{nfo};
    std::vector<Identity> made;
    const auto add = [&made](std::string kind, std::string id) {
        Identity one{std::move(kind), std::move(id)};

        if (!one.id.empty() && std::find(made.begin(), made.end(), one) == made.end()) made.push_back(std::move(one));
    };
    const std::regex tmdb{R"(<uniqueid[^>]*type\s*=\s*"tmdb"[^>]*>\s*(\d{1,9})\s*<|<tmdbid>\s*(\d{1,9})\s*<|themoviedb\.org/(?:movie|tv)/(\d{1,9}))", std::regex::icase};
    const std::regex imdb{R"(<uniqueid[^>]*type\s*=\s*"imdb"[^>]*>\s*(tt\d{7,9})\s*<|<imdbid>\s*(tt\d{7,9})\s*<|<id>\s*(tt\d{7,9})\s*<|imdb\.com/title/(tt\d{7,9}))", std::regex::icase};

    for (const auto& [pattern, kind] : {std::pair{&tmdb, "tmdb"}, std::pair{&imdb, "imdb"}})
        for (auto at = std::sregex_iterator{text.begin(), text.end(), *pattern}; at != std::sregex_iterator{}; ++at)
            for (std::size_t group = 1; group < at->size(); ++group)
                if ((*at)[group].matched) add(kind, tal::text::lowered((*at)[group].str()));

    return made;
}

// `length` as hours and minutes, the seconds rounded: "2:49".
std::string clock_of(std::chrono::seconds length) {
    const long long minutes = (length.count() + 30) / 60;
    const long long rest = minutes % 60;

    return std::to_string(minutes / 60) + ":" + (rest < 10 ? "0" : "") + std::to_string(rest);
}

// Whether the sources are to be asked of `one`: one to be decided, or to be moved without a number
// of its film from its description, that has a title and was not asked yet.
bool Recognized::askable() const {
    if (consulted || name.title.empty()) return false;

    return standing == Standing::deciding || (standing == Standing::moving && known.empty());
}

// What the disk says of the film, for weighing what the sources say: its title, its year (the one
// of its description before the one of its name, counted once), whether its name marks another cut,
// and its length (the file's own, else the runtime of its description).
Clues Recognized::clues() const {
    Clues made;

    made.title = name.title;
    made.year = described_year ? described_year : name.year;
    made.edition = edition;
    made.length = duration;

    if (!made.length && runtime) made.length = std::chrono::duration_cast<std::chrono::seconds>(*runtime);

    return made;
}

// `one` with what the sources said of it (`said`): kept for the decision, and when one film is
// certain, named by it where the layout of `server` puts it. The title stays as the disk has it
// when it is the source's (or the source's without its subtitle), else it is the source's; the
// year stays when it is one of the source's years, else it is the first (the premiere). Its length
// is the source's when the disk knows none.
Recognized settled(Recognized one, Consulted said, Server server) {
    one.consulted = std::move(said);

    const Consulted& known = *one.consulted;
    const Candidate* best = known.best();

    if (best == nullptr || known.judged.verdict != Verdict::certain || known.judged.best >= known.judged.weighings.size()) return one;

    const Weighing& weighing = known.judged.weighings[known.judged.best];
    Named name = one.name;

    if (name.title.empty() || (weighing.name_fit != NameFit::same && weighing.name_fit != NameFit::shortened)) name.title = best->title;

    if (!(name.year && weighing.year_fit == YearFit::same) && !best->years.empty()) name.year = best->years.front();

    if (name.title.empty()) return one;

    one.target = placed(name, server, extension_in(one.now));
    one.standing = one.now == one.target ? Standing::placed : Standing::moving;
    one.name = std::move(name);

    if (one.length.empty() && best->runtime) one.length = clock_of(*best->runtime);

    return one;
}

// The recognition of the entries of folders of the library at `root` of `files`, which holds as
// `library` says, from what the disk says: each film or folder of one by its name, where the layout
// of its server puts it, and its length from its description or the file; the year of `clock`
// bounds the years a name can have. Then the sources given (`consult`) are asked of those the disk
// does not settle (`Recognized::askable`, `Inquiry`). It goes in the background and tells
// `Recognizing` as it goes and when it ends.
Recognition::Recognition(tal::Port<tal::fs::Files> files, tal::Path root, Library library, tal::Port<tal::Clock> clock)
    : files_(std::move(files)), root_(std::move(root)), library_(library), clock_(std::move(clock)), now_(this_year(clock_)) {}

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
    keep_replies();
    ++generation_;
    works_.cancel();
    asking_ = false;
    running_ = !waiting.empty();

    if (running_) works_.run(recognizing(std::move(waiting), generation_));
    else begin_asking(false);

    rang();
}

// Gives up recognizing or asking the sources: what waits stays waiting, what the sources answered
// stays and is kept in the library.
void Recognition::stop() {
    if (!running_ && !asking_) return;

    keep_replies();
    ++generation_;
    works_.cancel();
    running_ = false;
    asking_ = false;
    rang();
}

// Whether the sources were asked and none answered: no network, or no key, or every one refused.
bool Recognition::silent() const {
    if (inquiry_ == nullptr || asking_) return false;

    bool any = false;

    for (const auto& [name, one] : results_) {
        if (!one.consulted) continue;

        if (!one.consulted->answered.empty() || one.consulted->silent.empty()) return false;

        any = true;
    }

    return any;
}

// The sources to ask, in their order (the first the most trusted), those turned off left out; an
// inquiry anew when they changed, which asks of what the disk does not settle once the disk is
// read. None asks nothing.
void Recognition::consult(std::vector<std::shared_ptr<Source>> sources) {
    if (sources == sources_) return;

    if (asking_) stop();

    sources_ = std::move(sources);
    inquiry_ = sources_.empty() ? nullptr : std::make_shared<Inquiry>(files_, root_, sources_, clock_);

    if (!running_) begin_asking(false);

    rang();
}

// "Ask the sources again": what is not certain yet asked again of every source, past the answers
// kept.
void Recognition::ask_again() {
    if (running_ || inquiry_ == nullptr) return;

    if (asking_) stop();

    begin_asking(true);
    rang();
}

// Asks the sources, in the background, of what the disk does not settle (`again`: of what is not
// certain, anew); nothing without sources or with nothing to ask.
void Recognition::begin_asking(bool again) {
    if (inquiry_ == nullptr) return;

    ++generation_;
    works_.run(consulting(generation_, again));
}

// Writes what the sources answered so far, in the background, past an end of the asking.
void Recognition::keep_replies() {
    if (inquiry_ != nullptr && asking_) saving_.run(keeping(inquiry_));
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

    if (inquiry_ != nullptr) co_await consulting(generation, false);
}

// Asks the sources of every entry the disk does not settle (`Recognized::askable`; `again`: of
// every one not certain, past the answers kept), one after another, each settled by what they said
// (`settled`) and told; what was answered is written to the library now and then and at the end.
// Nothing once another start or a stop came (`generation`).
tal::Task<void> Recognition::consulting(std::uint64_t generation, bool again) {
    const std::shared_ptr<Inquiry> inquiry = inquiry_;
    std::vector<std::string> names;

    for (const auto& [name, one] : results_) {
        const bool unsure = one.consulted && one.consulted->judged.verdict != Verdict::certain && one.standing != Standing::placed;

        if (one.askable() || (again && unsure)) names.push_back(name);
    }

    if (inquiry == nullptr || names.empty()) co_return;

    asking_ = true;
    to_ask_ = names.size();
    asked_ = 0;
    rang();

    for (const std::string& name : names) {
        const auto found = results_.find(name);

        if (found == results_.end()) continue;

        const Recognized before = found->second;
        Consulted said;

        try {
            said = co_await inquiry->consulted(before.clues(), before.form(), before.known, again);
        } catch (const tal::Trouble&) {
        }

        if (generation != generation_) co_return;

        if (const auto still = results_.find(name); still != results_.end()) still->second = settled(before, std::move(said), library_.server);

        ++asked_;

        if (asked_ % kept_every == 0) co_await inquiry->kept();

        if (generation != generation_) co_return;

        rang();
    }

    co_await inquiry->kept();

    if (generation != generation_) co_return;

    asking_ = false;
    rang();
}

// What the disk says of `one`: a folder by the film or the series in it, a film by its name.
tal::Task<Recognized> Recognition::examined(tal::fs::Entry one) {
    if (folder_like(one)) co_return co_await foldered(one.where);

    Recognized made = standing_of(named(one.where, now_), under(root_, one.where), one.where, library_.server);

    std::vector<tal::Path> parts{one.where};

    if (made.standing != Standing::unknown) co_await described(made, one.where, std::move(parts));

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
        Recognized made = standing_of(named(largest->where, now_), under(root_, largest->where), largest->where, library_.server);
        std::vector<tal::Path> parts{largest->where};

        if (made.name.part) {
            parts.clear();

            for (const tal::fs::Entry& one : inside)
                if (!folder_like(one) && video(one.where.name()))
                    if (const Named other = named(one.where, now_); other.part && other.title == made.name.title) parts.push_back(one.where);
        }

        if (made.standing != Standing::unknown) co_await described(made, largest->where, std::move(parts));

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

    Named name = named(*first, now_);

    if (!name.season) co_return Recognized{Standing::unknown};

    Recognized made = standing_of(std::move(name), under(root_, *first), *first, library_.server);

    made.episodes = episodes;

    if (made.standing != Standing::unknown) {
        std::vector<tal::Path> parts{*first};

        co_await described(made, *first, std::move(parts));
        made.length = said::shelf::episodes(episodes, std::to_string(episodes));
    }

    co_return made;
}

// What `one`, the film `video` (of the parts `parts`, a film cut onto several files), learns of
// its description beside it (the one of its name, else movie.nfo): its runtime, its year and the
// numbers of its film at the sources; and of the files themselves, their length summed. Its length
// is the description's, else the files'. What cannot be read says nothing.
tal::Task<void> Recognition::described(Recognized& one, tal::Path video, std::vector<tal::Path> parts) {
    for (const tal::Path& nfo : {video.parent() / (std::string{video.stem()} + ".nfo"), video.parent() / "movie.nfo"}) {
        std::string text;

        try {
            const tal::Bytes bytes = co_await files_->read(nfo);

            text = tal::text::of(bytes);
        } catch (const tal::Trouble&) {
            continue;
        }

        one.runtime = minutes_of(text);
        one.described_year = year_of(text, now_);
        one.known = identities_of(text);

        break;
    }

    std::chrono::milliseconds summed{0};
    bool whole = !parts.empty();

    for (const tal::Path& part : parts) {
        std::optional<std::chrono::milliseconds> length;

        try {
            const tal::meta::Description told = co_await tal::meta::described(part, files_);

            length = told.properties.duration;
        } catch (const tal::Trouble&) {
        }

        if (!length) {
            whole = false;

            break;
        }

        summed += *length;
    }

    if (whole && summed.count() > 0) one.duration = std::chrono::duration_cast<std::chrono::seconds>(summed);

    if (one.runtime) one.length = clock_of(*one.runtime);
    else if (one.duration) one.length = clock_of(*one.duration);
}

// Tells `Recognizing`.
void Recognition::rang() {
    Recognizing told;

    bell_.ring(told);
}

}
