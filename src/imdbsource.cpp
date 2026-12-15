#include "imdbsource.hpp"

#include <algorithm>
#include <charconv>
#include <utility>

#include "tal/http.hpp"
#include "tal/trouble.hpp"

#include "said.hpp"

namespace twa {

namespace {

// The most titles IMDb answers with.
constexpr std::size_t found_most = 20;

// A request of `method` to IMDb's file `name`, as twa asks.
tal::net::Request asking(std::string_view name, std::string method) {
    tal::net::Request made;

    made.method = std::move(method);
    made.url = *tal::net::Url::parsed(std::string{imdb_address} + std::string{name});
    made.headers.push_back(tal::net::Header{"User-Agent", std::string{user_agent}});

    return made;
}

}

// A title of IMDb as a candidate of the source "imdb": its title, the original and the others, the
// year it began, its length, and for a series how many episodes IMDb numbers.
Candidate imdb_candidate(const ImdbTitle& one) {
    Candidate made;

    made.source = "imdb";
    made.id = one.id;
    made.form = one.form;
    made.title = one.title;
    made.original = one.original == one.title ? std::string{} : one.original;
    made.others = one.others;
    made.runtime = one.runtime;

    if (one.start) made.years.push_back(*one.start);

    if (one.form == Form::series && one.episodes > 0) made.episodes = static_cast<int>(one.episodes);

    return made;
}

// IMDb as a source, through twa's index of IMDb's files read through `files`; it answers nothing
// until it is placed (`place`) where an index stands.
ImdbSource::ImdbSource(tal::Port<tal::fs::Files> files) : files_(std::move(files)) {}

// The index stands in `folder` from now on; the one open is let go.
void ImdbSource::place(tal::Path folder) {
    if (folder == folder_) return;

    folder_ = std::move(folder);
    forget_index();
}

// The index or the crew was written anew, or taken away: the next question opens them again.
void ImdbSource::forget_index() {
    index_.reset();
    crew_.reset();
    missing_ = false;
    crew_missing_ = false;
}

// The index, opened at the first question; none where it is not, or is not twa's index, until it
// is written anew.
tal::Task<std::shared_ptr<ImdbIndex>> ImdbSource::index() {
    if (index_ != nullptr || missing_ || folder_.empty()) co_return index_;

    try {
        const tal::Path file = folder_ / std::string{imdb_index_name};
        const std::optional<tal::fs::Entry> there = co_await files_->look(file);

        if (there) index_ = co_await ImdbIndex::opened(files_, file);

        missing_ = !there;
    } catch (const tal::Trouble&) {
        missing_ = true;
    }

    co_return index_;
}

// The crew of IMDb's films (`ImdbCrew`), opened at the first question; none where its file is not,
// or is not twa's, until it is written anew.
tal::Task<std::shared_ptr<ImdbCrew>> ImdbSource::crew() {
    if (crew_ != nullptr || crew_missing_ || folder_.empty()) co_return crew_;

    try {
        const tal::Path file = folder_ / std::string{imdb_crew_name};
        const std::optional<tal::fs::Entry> there = co_await files_->look(file);

        if (there) crew_ = co_await ImdbCrew::opened(files_, file);

        crew_missing_ = !there;
    } catch (const tal::Trouble&) {
        crew_missing_ = true;
    }

    co_return crew_;
}

// The films or series (as `asked` says) whose titles are the one asked, else hold its words, the
// most voted first; nothing without an index.
tal::Task<std::vector<Candidate>> ImdbSource::sought(Query asked) {
    std::vector<Candidate> made;
    const std::shared_ptr<ImdbIndex> held = co_await index();

    if (held == nullptr) co_return made;

    for (const ImdbTitle& one : co_await held->sought(asked.form, asked.title, asked.year, found_most)) made.push_back(imdb_candidate(one));

    co_return made;
}

// The title of IMDb `known` names, when it is of `form`; nothing for another number.
tal::Task<std::vector<Candidate>> ImdbSource::identified(Form form, Identity known) {
    std::vector<Candidate> made;

    if (known.kind != "imdb") co_return made;

    const std::optional<ImdbTitle> one = co_await titled(known.id);

    if (one && one->form == form) made.push_back(imdb_candidate(*one));

    co_return made;
}

// The episodes of the series of IMDb `known` names, by season and number, with their titles where
// IMDb gives more than a number, and their lengths.
tal::Task<std::vector<Telecast>> ImdbSource::telecasts(Identity known) {
    std::vector<Telecast> made;

    if (known.kind != "imdb") co_return made;

    const std::shared_ptr<ImdbIndex> held = co_await index();

    if (held == nullptr) co_return made;

    for (const ImdbEpisode& one : co_await held->episodes(known.id)) made.push_back(Telecast{one.season, one.number, one.title, one.runtime});

    co_return made;
}

// The title `id` of IMDb with its rating, none without an index or a title of that id.
tal::Task<std::optional<ImdbTitle>> ImdbSource::titled(std::string id) {
    const std::shared_ptr<ImdbIndex> held = co_await index();

    if (held == nullptr) co_return std::nullopt;

    co_return co_await held->found(std::move(id));
}

// How many titles of the index have 10 000 votes and more, then how many of them have each genre
// (`ImdbIndex::genres`); none without an index or of one without genres.
tal::Task<std::vector<std::uint32_t>> ImdbSource::genres_counted() {
    const std::shared_ptr<ImdbIndex> held = co_await index();

    if (held == nullptr) co_return std::vector<std::uint32_t>{};

    co_return held->genres();
}

// The sizes of IMDb's files `names`, as its server says them to HEAD; none when it does not answer
// with all of them.
tal::Task<std::optional<std::vector<std::uint64_t>>> imdb_sizes(tal::Port<Web> web, std::vector<std::string_view> names) {
    std::vector<std::uint64_t> made;

    for (const std::string_view name : names) {
        tal::net::Response got;

        try {
            got = co_await web->fetched(asking(name, "HEAD"));
        } catch (const tal::Trouble&) {
            co_return std::nullopt;
        }

        const std::string* length = got.header("content-length");
        std::uint64_t much = 0;

        if (got.status < 200 || got.status >= 300 || length == nullptr) co_return std::nullopt;

        const auto [end, why] = std::from_chars(length->data(), length->data() + length->size(), much);

        if (why != std::errc{} || end != length->data() + length->size()) co_return std::nullopt;

        made.push_back(much);
    }

    co_return made;
}

// The fetching of IMDb's files `names` into `folder` through `web` and `files`, of the sizes
// `sizes`, then the making of the index of IMDb's four files and of the crew of title.crew (with
// name.basics) of those among them, dated `date`.
ImdbFetching::ImdbFetching(tal::Port<Web> web, tal::Port<tal::fs::Files> files, tal::Path folder, std::vector<std::string_view> names, std::vector<std::uint64_t> sizes, std::string date)
    : web_(std::move(web)), files_(std::move(files)), folder_(std::move(folder)), names_(std::move(names)), sizes_(std::move(sizes)), date_(std::move(date)) {
    sizes_.resize(names_.size(), 0);
}

// "IMDb", as the queue names it.
std::string ImdbFetching::name() const { return said::sources::imdb(); }

// Where the files come from.
std::string ImdbFetching::origin() const { return tal::net::Url::parsed(std::string{imdb_address}).value_or(tal::net::Url{}).host; }

// Each file, then the index.
std::vector<std::string> ImdbFetching::steps() const {
    std::vector<std::string> made;

    for (const std::string_view name : names_) made.emplace_back(name);

    made.push_back(said::sources::imdb_index());

    return made;
}

// The sizes of the files, then all of them again, which the index reads.
std::vector<std::uint64_t> ImdbFetching::sizes() const {
    std::vector<std::uint64_t> made = sizes_;
    std::uint64_t all = 0;

    for (const std::uint64_t one : sizes_) all += one;

    made.push_back(all);

    return made;
}

// A pause cuts a download short; the index rests where it is.
bool ImdbFetching::cut(std::size_t step) const { return step < names_.size(); }

// The file `at` fetched into the folder, going on from where a download cut short stood; the last
// step makes the index of IMDb's four files when they came, then the crew when title.crew came
// (with the names when name.basics came too), and the files then go.
tal::Task<void> ImdbFetching::step(std::size_t at, std::shared_ptr<tal::Progress> progress, std::shared_ptr<tal::Pause> pause) {
    try {
        co_await files_->make(folder_);
    } catch (const tal::Trouble&) {
    }

    if (at < names_.size()) {
        const std::string_view name = names_[at];
        const tal::net::Response got = co_await web_->downloaded(asking(name, "GET"), folder_ / std::string{name}, progress);

        if (got.status < 200 || got.status >= 300) throw tal::Trouble{tal::Kind::broken, said::sources::imdb_refused(std::to_string(got.status)), std::string{name}, got.status};

        co_return;
    }

    const auto fetched = [this](std::string_view name) { return std::find(names_.begin(), names_.end(), name) != names_.end(); };

    if (fetched(imdb_files[0])) co_await build_imdb(files_, folder_, date_, progress.get(), pause.get());

    if (fetched(imdb_crew_file)) co_await build_imdb_crew(files_, folder_, date_, fetched(imdb_names_file), progress.get(), pause.get());

    for (const std::string_view name : names_) {
        try {
            co_await files_->remove(folder_ / std::string{name});
        } catch (const tal::Trouble&) {
        }
    }
}

}
