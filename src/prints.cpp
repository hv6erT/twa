#include "prints.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <span>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/crypto.hpp"
#include "tal/executor.hpp"
#include "tal/task.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "evidence.hpp"
#include "incoming.hpp"
#include "library.hpp"
#include "moments.hpp"
#include "shelving.hpp"

namespace twa {

namespace {

// Feeds `sum` the bytes `part`, where it is run: on the pool, as `print_of` runs it, so that
// summing a large file leaves the loop free.
tal::Task<void> feed_summing(tal::crypto::Summing& sum, std::span<const std::byte> part) {
    sum.feed(part);

    co_return;
}

// The version of prints.json this twa writes.
constexpr std::int64_t prints_version = 1;

// The piece of a file read at once for the print of all of it.
constexpr std::uint64_t whole_piece = std::uint64_t{8} << 20;

// `bytes` as lower-case hexadecimal digits.
std::string hexed(const tal::Bytes& bytes) {
    std::string made;

    for (const std::byte one : bytes) {
        char pair[3];

        (void)std::snprintf(pair, sizeof pair, "%02x", std::to_integer<unsigned>(one));
        made += pair;
    }

    return made;
}

// The text at `name` in `one`, or empty.
std::string text_at(const tal::json::Value& one, std::string_view name) {
    const tal::json::Value* found = one.find(name);

    return found != nullptr && found->kind() == tal::json::Kind::string ? found->string() : std::string{};
}

// The whole number at `name` in `one`, or none.
std::optional<std::int64_t> number_at(const tal::json::Value& one, std::string_view name) {
    const tal::json::Value* found = one.find(name);

    return found != nullptr && found->kind() == tal::json::Kind::integer ? std::optional<std::int64_t>{found->integer()} : std::nullopt;
}

// `one` as prints.json keeps it.
tal::json::Value printed_saved(const Printed& one) {
    tal::json::Value made = tal::json::Value::object();

    made.put("size", static_cast<std::int64_t>(one.print.size));
    made.put("samples", one.print.samples);

    if (!one.print.whole.empty()) made.put("whole", one.print.whole);

    made.put("place", one.place);
    made.put("when", static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::seconds>(one.when.time_since_epoch()).count()));
    made.put("title", one.title);

    if (one.year) made.put("year", *one.year);

    if (one.season) made.put("season", *one.season);

    if (one.episode) made.put("episode", *one.episode);

    return made;
}

// The print `record` holds (`printed_saved`), or none for what is not one.
std::optional<Printed> printed_read(const tal::json::Value& record) {
    if (record.kind() != tal::json::Kind::object) return std::nullopt;

    const std::optional<std::int64_t> size = number_at(record, "size");
    Printed made;

    made.print.samples = text_at(record, "samples");
    made.place = text_at(record, "place");

    if (!size || *size < 0 || made.print.samples.empty() || made.place.empty()) return std::nullopt;

    made.print.size = static_cast<std::uint64_t>(*size);
    made.print.whole = text_at(record, "whole");
    made.when = moment_of(std::chrono::seconds{number_at(record, "when").value_or(0)}).value_or(std::chrono::system_clock::time_point{});
    made.title = text_at(record, "title");

    if (const std::optional<std::int64_t> year = number_at(record, "year")) made.year = static_cast<int>(*year);

    if (const std::optional<std::int64_t> season = number_at(record, "season")) made.season = static_cast<int>(*season);

    if (const std::optional<std::int64_t> episode = number_at(record, "episode")) made.episode = static_cast<int>(*episode);

    return made;
}

}

// The file of the prints of the library at `root`, in its `.twa`.
tal::Path prints_file(const tal::Path& root) { return root / std::string{den} / "prints.json"; }

// The print of the file `file` of `files`: its size and the SHA-256 of its samples, as the same
// bytes are told in B6 (`same_bytes`: the start, the middle and the end, 1 MiB each; a small file
// whole); with `whole`, also the SHA-256 of all of it, read a piece at a time. The bytes are summed
// on the pool (`feed_summing`).
tal::Task<Print> print_of(tal::Port<tal::fs::Files> files, tal::Path file, bool whole) {
    const std::optional<tal::fs::Entry> entry = co_await files->look(file);

    if (!entry) throw tal::Trouble{tal::Kind::missing, "There is no " + file.text() + ".", file.text()};

    Print made;

    made.size = entry->size;

    std::vector<std::pair<std::uint64_t, std::uint64_t>> pieces;

    if (made.size <= 3 * sample_bytes) pieces.emplace_back(0, made.size);
    else pieces = {{0, sample_bytes}, {made.size / 2 - sample_bytes / 2, sample_bytes}, {made.size - sample_bytes, sample_bytes}};

    tal::crypto::Summing samples{tal::crypto::Sum::sha256};

    for (const auto& [from, much] : pieces) {
        const std::optional<tal::Bytes> part = co_await files->read(file, tal::fs::Range{from, much});

        if (!part) throw tal::Trouble{tal::Kind::missing, "There is no " + file.text() + ".", file.text()};

        tal::Task<void> feeding = tal::elsewhere(tal::pool(), feed_summing(samples, *part));

        co_await std::move(feeding);
    }

    made.samples = hexed(samples.done());

    if (!whole) co_return made;

    tal::crypto::Summing all{tal::crypto::Sum::sha256};

    for (std::uint64_t at = 0; at < made.size; at += whole_piece) {
        const std::optional<tal::Bytes> part = co_await files->read(file, tal::fs::Range{at, std::min(whole_piece, made.size - at)});

        if (!part) throw tal::Trouble{tal::Kind::missing, "There is no " + file.text() + ".", file.text()};

        tal::Task<void> feeding = tal::elsewhere(tal::pool(), feed_summing(all, *part));

        co_await std::move(feeding);
    }

    made.whole = hexed(all.done());

    co_return made;
}

// Whether `one` and `other` are prints of the same bytes: the same size and samples, and the same
// whole where both have it.
bool same_print(const Print& one, const Print& other) {
    return one.size == other.size && one.samples == other.samples && (one.whole.empty() || other.whole.empty() || one.whole == other.whole);
}

// The key a print is kept under: its size and samples.
std::string print_key(const Print& one) { return std::to_string(one.size) + ":" + one.samples; }

// The prints of the library at `root` of `files`, read once asked (`read`).
Prints::Prints(tal::Port<tal::fs::Files> files, tal::Path root) : files_(std::move(files)), root_(std::move(root)) {}

// Reads the prints of the library, the first time it is asked; a file that is not there, or not
// one of prints, gives none (prints are a cache of what the files say, never their only copy).
tal::Task<void> Prints::read() {
    if (read_) co_return;

    read_ = true;
    held_ = co_await on_disk();
}

// The prints of files of `size` bytes.
std::vector<const Printed*> Prints::sized(std::uint64_t size) const {
    std::vector<const Printed*> made;

    for (const Printed& one : held_)
        if (one.print.size == size) made.push_back(&one);

    return made;
}

// The print kept of the same bytes as `print` (`same_print`), or none.
const Printed* Prints::of(const Print& print) const {
    const auto found = std::find_if(held_.begin(), held_.end(), [&print](const Printed& one) { return same_print(one.print, print); });

    return found == held_.end() ? nullptr : &*found;
}

// The print kept for the place `place` under the library, or none.
const Printed* Prints::at(const std::string& place) const {
    const auto found = std::find_if(held_.begin(), held_.end(), [&place](const Printed& one) { return one.place == place; });

    return found == held_.end() ? nullptr : &*found;
}

// Keeps `one`, in place of the print of the same bytes (its whole kept when `one` has none) and of
// the print there was at its place (another file there now); written by `write`.
void Prints::keep(Printed one) {
    const std::string key = print_key(one.print);

    for (const Printed& held : held_)
        if (print_key(held.print) == key && one.print.whole.empty()) one.print.whole = held.print.whole;

    std::erase_if(held_, [&key, &one](const Printed& held) { return print_key(held.print) == key || held.place == one.place; });
    held_.push_back(std::move(one));
    changed_.insert(key);
}

// Writes the prints kept anew to the library's file: read again first, those another twa wrote
// meanwhile kept beside these, this twa's own over theirs (by the same bytes or the same place);
// beside the file first and then renamed onto it, so a write cut short leaves the one there was.
tal::Task<void> Prints::write() {
    if (changed_.empty()) co_return;

    std::vector<Printed> merged = co_await on_disk();
    std::vector<const Printed*> mine;

    for (const Printed& one : held_)
        if (changed_.contains(print_key(one.print))) mine.push_back(&one);

    std::erase_if(merged, [&mine](const Printed& theirs) {
        return std::any_of(mine.begin(), mine.end(), [&theirs](const Printed* one) { return print_key(one->print) == print_key(theirs.print) || one->place == theirs.place; });
    });

    for (const Printed* one : mine) merged.push_back(*one);

    tal::json::Value list = tal::json::Value::array();

    for (const Printed& one : merged) list.push(printed_saved(one));

    tal::json::Value record = tal::json::Value::object();

    record.put("version", prints_version);
    record.put("prints", std::move(list));

    const tal::Path file = prints_file(root_);

    co_await files_->make(file.parent());
    co_await files_->write(file, tal::bytes(tal::json::written(record, true)), tal::fs::Writing{tal::fs::Conflict::replace, true});
    held_ = std::move(merged);
    changed_.clear();
}

// The prints the library's file holds now; none when there is none or it is not one.
tal::Task<std::vector<Printed>> Prints::on_disk() const {
    std::vector<Printed> made;
    tal::json::Value record;

    try {
        const std::optional<tal::Bytes> bytes = co_await files_->read(prints_file(root_));

        if (!bytes) co_return made;

        record = tal::json::parsed(tal::text::of(*bytes));
    } catch (const tal::Trouble&) {
        co_return made;
    }

    const tal::json::Value* list = record.kind() == tal::json::Kind::object ? record.find("prints") : nullptr;

    for (std::size_t at = 0; list != nullptr && list->kind() == tal::json::Kind::array && at < list->size(); ++at)
        if (std::optional<Printed> one = printed_read(list->at(at))) made.push_back(std::move(*one));

    co_return made;
}

// A printer of what twa puts in libraries, on `files`, its prints stamped by `clock`.
Printer::Printer(tal::Port<tal::fs::Files> files, tal::Port<tal::Clock> clock) : files_(std::move(files)), clock_(std::move(clock)) {}

// Prints the films `journal` notes as put somewhere from now on (`Noted`): moved, copied, renamed,
// tidied, come in.
void Printer::follow(const std::shared_ptr<Journal>& journal) {
    heard_ = tal::Hooks{};

    if (journal == nullptr) return;

    heard_.add(journal->on<Noted>([this](Noted& what) {
        std::vector<Operation::Trace> traces;

        for (const Journal::Step& one : what.record.steps)
            if ((one.trace.deed == Operation::Deed::moved || one.trace.deed == Operation::Deed::copied) && video(one.trace.to.name())) traces.push_back(one.trace);

        if (!traces.empty()) queue(std::move(traces));
    }));
}

// Puts `traces` after those waiting, printed one batch after another (`drain`).
void Printer::queue(std::vector<Operation::Trace> traces) {
    waiting_.push_back(std::move(traces));

    if (draining_) return;

    draining_ = true;
    works_.run(drain());
}

// Prints the batches waiting, the oldest first; a batch that fails is passed (prints are a cache).
tal::Task<void> Printer::drain() {
    while (!waiting_.empty()) {
        std::vector<Operation::Trace> traces = std::move(waiting_.front());

        waiting_.erase(waiting_.begin());

        try {
            co_await print(std::move(traces));
        } catch (const tal::Trouble&) {
        }
    }

    draining_ = false;
}

// The print of every film `traces` put in a library, kept in that library with what its place
// says of it (the title, the year, the episode, as the layout named it) and written, a library
// at a time; a film outside every library, or one that cannot be read, is passed.
tal::Task<void> Printer::print(std::vector<Operation::Trace> traces) {
    std::vector<std::unique_ptr<Prints>> stores;
    const int now = this_year(clock_);
    ShelfFinder finder{files_};

    for (const Operation::Trace& one : traces) {
        std::optional<std::pair<tal::Path, Shelf>> found;

        try {
            found = co_await finder.of(one.to.parent());
        } catch (const tal::Trouble&) {
        }

        if (!found || found->second.found != Found::library || found->second.library.holding != Holding::films) continue;

        const tal::Path root = found->first;
        auto store = std::find_if(stores.begin(), stores.end(), [&root](const std::unique_ptr<Prints>& held) { return held->root().same(root); });

        if (store == stores.end()) {
            stores.push_back(std::make_unique<Prints>(files_, root));
            co_await stores.back()->read();
            store = stores.end() - 1;
        }

        Printed made;

        try {
            made.print = co_await print_of(files_, one.to);
        } catch (const tal::Trouble&) {
            continue;
        }

        const Named name = named(one.to, now);

        made.place = under(root, one.to);
        made.when = clock_->calendar();
        made.title = name.title;
        made.year = name.year;
        made.season = name.season;
        made.episode = name.episode;
        (*store)->keep(std::move(made));
    }

    for (const std::unique_ptr<Prints>& one : stores) co_await one->write();
}

}
