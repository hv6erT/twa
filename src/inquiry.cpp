#include "inquiry.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <iterator>
#include <utility>

#include "tal/bytes.hpp"
#include "tal/text.hpp"
#include "tal/trouble.hpp"

#include "library.hpp"

namespace twa {

namespace {

using tal::json::Kind;
using tal::json::Value;

// The name of the folder in `.twa` that keeps what the sources answered.
constexpr std::string_view replies_folder = "sources";

// How the file of the answers marks its make, so that another make is not read as this one.
constexpr int replies_version = 1;

// The string at `name` in `one`, or empty.
std::string text_at(const Value& one, std::string_view name) {
    const Value* found = one.kind() == Kind::object ? one.find(name) : nullptr;

    return found != nullptr && found->kind() == Kind::string ? found->string() : std::string{};
}

// The strings of `many`, as an array.
Value strings(const std::vector<std::string>& many) {
    Value made = Value::array();

    for (const std::string& one : many) made.push(one);

    return made;
}

// The strings of the array at `name` in `one`, skipping what is not a string.
std::vector<std::string> strings_at(const Value& one, std::string_view name) {
    const Value* found = one.find(name);
    std::vector<std::string> made;

    if (found == nullptr || found->kind() != Kind::array) return made;

    for (std::size_t at = 0; at < found->size(); ++at)
        if (found->at(at).kind() == Kind::string) made.push_back(found->at(at).string());

    return made;
}

// Every title of `one`, normalized: its title, its original title and its others.
std::vector<std::string> titles_of(const Candidate& one) {
    std::vector<std::string> made;

    for (const std::string* title : {&one.title, &one.original})
        if (!title->empty()) made.push_back(normalized(*title));

    for (const std::string& title : one.others)
        if (!title.empty()) made.push_back(normalized(title));

    return made;
}

}

// The key under which the answer to `asked` is kept: its form and its title normalized, since the
// sources are asked by the title alone and the year is weighed afterwards.
std::string asked_key(const Query& asked) { return std::string{asked.form == Form::series ? "series:" : "film:"} + normalized(asked.title); }

// The key under which the answer to the number `known` of a film or a series (`form`) is kept.
std::string asked_key(Form form, const Identity& known) { return std::string{form == Form::series ? "series#" : "film#"} + known.kind + ":" + known.id; }

// The file of what `source` answered for the library at `root`, in its `.twa`.
tal::Path replies_file(const tal::Path& root, std::string_view source) { return root / den / replies_folder / (std::string{source} + ".json"); }

// `one` as the file of the answers keeps it.
Value candidate_saved(const Candidate& one) {
    Value made = Value::object();
    Value years = Value::array();

    for (const int year : one.years) years.push(year);

    made.put("source", one.source);
    made.put("id", one.id);
    made.put("form", one.form == Form::series ? "series" : "film");
    made.put("title", one.title);

    if (!one.original.empty()) made.put("original", one.original);

    if (!one.others.empty()) made.put("others", strings(one.others));

    made.put("years", std::move(years));

    if (one.runtime) made.put("runtime", one.runtime->count());

    if (!one.thumbnail.empty()) made.put("thumbnail", one.thumbnail);

    if (one.episodes) made.put("episodes", *one.episodes);

    if (!one.also_at.empty()) made.put("also_at", strings(one.also_at));

    if (!one.numbers.empty()) {
        std::vector<std::string> numbers;

        for (const Identity& number : one.numbers) numbers.push_back(number.kind + ":" + number.id);

        made.put("numbers", strings(numbers));
    }

    return made;
}

// The candidate in `record` (`candidate_saved`), or none for what is not one: one without a source,
// a number or a title.
std::optional<Candidate> candidate_read(const Value& record) {
    if (record.kind() != Kind::object) return std::nullopt;

    Candidate made;

    made.source = text_at(record, "source");
    made.id = text_at(record, "id");
    made.form = text_at(record, "form") == "series" ? Form::series : Form::film;
    made.title = text_at(record, "title");
    made.original = text_at(record, "original");
    made.others = strings_at(record, "others");
    made.thumbnail = text_at(record, "thumbnail");
    made.also_at = strings_at(record, "also_at");

    for (const std::string& number : strings_at(record, "numbers"))
        if (const std::size_t colon = number.find(':'); colon != std::string::npos && colon > 0 && colon + 1 < number.size())
            made.numbers.push_back(Identity{number.substr(0, colon), number.substr(colon + 1)});

    if (const Value* episodes = record.find("episodes"); episodes != nullptr && episodes->kind() == Kind::integer && episodes->integer() > 0 && episodes->integer() < 100000)
        made.episodes = static_cast<int>(episodes->integer());

    if (made.source.empty() || made.id.empty() || made.title.empty()) return std::nullopt;

    if (const Value* years = record.find("years"); years != nullptr && years->kind() == Kind::array)
        for (std::size_t at = 0; at < years->size(); ++at)
            if (years->at(at).kind() == Kind::integer) made.years.push_back(static_cast<int>(years->at(at).integer()));

    if (const Value* runtime = record.find("runtime"); runtime != nullptr && runtime->kind() == Kind::integer && runtime->integer() > 0)
        made.runtime = std::chrono::minutes{runtime->integer()};

    return made;
}

// `one` as the file of the answers keeps it: the film, who directed it, its genres, what it is
// about and its numbers.
Value details_saved(const Details& one) {
    Value made = Value::object();
    Value known = Value::array();

    for (const Identity& number : one.known) {
        Value each = Value::object();

        each.put("kind", number.kind);
        each.put("id", number.id);
        known.push(std::move(each));
    }

    made.put("film", candidate_saved(one.film));
    made.put("directors", strings(one.directors));
    made.put("genres", strings(one.genres));
    made.put("plot", one.plot);
    made.put("known", std::move(known));

    return made;
}

// The details in `record` (`details_saved`), or none for what is not such.
std::optional<Details> details_read(const Value& record) {
    if (record.kind() != Kind::object) return std::nullopt;

    const Value* film = record.find("film");
    std::optional<Candidate> candidate = film != nullptr ? candidate_read(*film) : std::nullopt;

    if (!candidate) return std::nullopt;

    Details made;

    made.film = std::move(*candidate);
    made.directors = strings_at(record, "directors");
    made.genres = strings_at(record, "genres");
    made.plot = text_at(record, "plot");

    if (const Value* known = record.find("known"); known != nullptr && known->kind() == Kind::array)
        for (std::size_t at = 0; at < known->size(); ++at)
            if (std::string id = text_at(known->at(at), "id"); !id.empty()) made.known.push_back(Identity{text_at(known->at(at), "kind"), std::move(id)});

    return made;
}

// `one` as the file of the answers keeps it: its numbers, names, years, date, label, catalogue
// number, country, medium and discs, and its tracks each with its disc, number, title, artist,
// length in seconds, recording and ISRCs.
Value release_saved(const AlbumRelease& one) {
    Value made = Value::object();
    Value tracks = Value::array();

    for (const Released& track : one.tracks) {
        Value each = Value::object();

        each.put("disc", track.disc);
        each.put("number", track.number);
        each.put("title", track.title);
        each.put("artist", track.artist);

        if (track.length) each.put("length_ms", static_cast<std::int64_t>(track.length->count()));

        each.put("recording", track.recording_id);

        if (!track.isrcs.empty()) {
            Value codes = Value::array();

            for (const std::string& code : track.isrcs) codes.push(code);

            each.put("isrcs", std::move(codes));
        }

        tracks.push(std::move(each));
    }

    made.put("source", one.source);
    made.put("id", one.id);
    made.put("group", one.group_id);
    made.put("title", one.title);
    made.put("artist", one.artist);
    made.put("artist_id", one.artist_id);

    if (one.year) made.put("year", *one.year);

    if (one.first_year) made.put("first_year", *one.first_year);

    made.put("date", one.date);
    made.put("label", one.label);
    made.put("catalog", one.catalog);
    made.put("country", one.country);
    made.put("medium", one.medium);
    made.put("discs", one.discs);

    if (!one.group_title.empty()) made.put("group_title", one.group_title);

    if (!one.disambiguation.empty()) made.put("disambiguation", one.disambiguation);

    if (!one.status.empty()) made.put("status", one.status);

    if (!one.barcode.empty()) made.put("barcode", one.barcode);

    made.put("tracks", std::move(tracks));

    return made;
}

// The release `record` holds (`release_saved`), or none for what is not one.
std::optional<AlbumRelease> release_read(const Value& record) {
    if (record.kind() != Kind::object || text_at(record, "id").empty()) return std::nullopt;

    const auto whole = [](const Value& one, std::string_view name) {
        const Value* found = one.find(name);

        return found != nullptr && found->kind() == Kind::integer ? std::optional<int>{static_cast<int>(found->integer())} : std::nullopt;
    };
    AlbumRelease made;

    made.source = text_at(record, "source");
    made.id = text_at(record, "id");
    made.group_id = text_at(record, "group");
    made.title = text_at(record, "title");
    made.artist = text_at(record, "artist");
    made.artist_id = text_at(record, "artist_id");
    made.year = whole(record, "year");
    made.first_year = whole(record, "first_year");
    made.date = text_at(record, "date");
    made.label = text_at(record, "label");
    made.catalog = text_at(record, "catalog");
    made.country = text_at(record, "country");
    made.medium = text_at(record, "medium");
    made.discs = whole(record, "discs").value_or(1);
    made.group_title = text_at(record, "group_title");
    made.disambiguation = text_at(record, "disambiguation");
    made.status = text_at(record, "status");
    made.barcode = text_at(record, "barcode");

    if (const Value* tracks = record.find("tracks"); tracks != nullptr && tracks->kind() == Kind::array)
        for (std::size_t at = 0; at < tracks->size(); ++at) {
            const Value& each = tracks->at(at);
            Released track;

            track.disc = whole(each, "disc").value_or(1);
            track.number = whole(each, "number").value_or(0);
            track.title = text_at(each, "title");
            track.artist = text_at(each, "artist");

            if (const std::optional<int> length = whole(each, "length_ms")) track.length = std::chrono::milliseconds{*length};
            else if (const std::optional<int> seconds = whole(each, "length")) track.length = std::chrono::seconds{*seconds};

            track.recording_id = text_at(each, "recording");

            if (const Value* codes = each.find("isrcs"); codes != nullptr && codes->kind() == Kind::array)
                for (std::size_t code = 0; code < codes->size(); ++code)
                    if (codes->at(code).kind() == Kind::string) track.isrcs.push_back(codes->at(code).string());

            made.tracks.push_back(std::move(track));
        }

    return made;
}

// What `source` answered for the library at `root` of `files`, kept in its `.twa`
// (`replies_file`): each question with the candidates it got and the day it was asked.
Replies::Replies(tal::Port<tal::fs::Files> files, tal::Path root, std::string source) : files_(std::move(files)), root_(std::move(root)), source_(std::move(source)) {}

// Reads the file of the answers; one there is not, or one that cannot be read or is not of this
// make, gives no answers, to be asked again (the file is a cache, never the only copy of anything).
tal::Task<void> Replies::read() {
    held_.clear();
    changed_ = false;

    Value record;

    try {
        const std::optional<tal::Bytes> bytes = co_await files_->read(replies_file(root_, source_));

        if (!bytes) co_return;

        record = tal::json::parsed(tal::text::of(*bytes));
    } catch (const tal::Trouble&) {
        co_return;
    }

    const Value* version = record.find("version");
    const Value* asked = record.find("asked");

    if (version == nullptr || version->kind() != Kind::integer || version->integer() != replies_version) co_return;

    if (asked == nullptr || asked->kind() != Kind::object) co_return;

    for (const std::string& key : asked->names()) {
        const Value& one = *asked->find(key);
        const Value* candidates = one.find("candidates");
        Reply answer;

        if (candidates == nullptr || candidates->kind() != Kind::array) continue;

        answer.asked = text_at(one, "asked");

        if (const Value* value = one.find("value")) answer.value = *value;

        for (std::size_t at = 0; at < candidates->size(); ++at)
            if (std::optional<Candidate> candidate = candidate_read(candidates->at(at))) answer.candidates.push_back(std::move(*candidate));

        held_[key] = std::move(answer);
    }
}

// The answer kept for the question `key`, or none.
const Reply* Replies::of(const std::string& key) const {
    const auto found = held_.find(key);

    return found == held_.end() ? nullptr : &found->second;
}

// Keeps `given` as the answer to the question `key`, over the one there was.
void Replies::keep(const std::string& key, Reply given) {
    held_[key] = std::move(given);
    changed_ = true;
}

// Writes the answers kept, when they changed, to their file: beside it first and then renamed onto
// it (the atomic write of the files), so a write cut short leaves the file there was whole. What
// is kept while it writes waits for the next write; a write that fails leaves them changed.
tal::Task<void> Replies::write() {
    if (!changed_) co_return;

    Value record = Value::object();
    Value asked = Value::object();

    for (const auto& [key, answer] : held_) {
        Value one = Value::object();
        Value candidates = Value::array();

        for (const Candidate& candidate : answer.candidates) candidates.push(candidate_saved(candidate));

        one.put("asked", answer.asked);
        one.put("candidates", std::move(candidates));

        if (answer.value.kind() != Kind::null) one.put("value", answer.value);
        asked.put(key, std::move(one));
    }

    record.put("version", replies_version);
    record.put("source", source_);
    record.put("asked", std::move(asked));

    const tal::Path file = replies_file(root_, source_);

    changed_ = false;

    try {
        co_await files_->make(file.parent());
        co_await files_->write(file, tal::bytes(tal::json::written(record, true)), tal::fs::Writing{tal::fs::Conflict::replace, true});
    } catch (const tal::Trouble&) {
        changed_ = true;
        throw;
    }
}

// The candidate the sources speak for the most, or none when they gave none.
const Candidate* Consulted::best() const { return judged.best < candidates.size() ? &candidates[judged.best] : nullptr; }

// Whether `one` and `other`, of two sources, are the same film or series: of one form, a title of
// one the same as a title of the other once normalized, and their years a year apart at most (the
// premieres of countries differ) where both know any.
bool same_film(const Candidate& one, const Candidate& other) {
    if (one.form != other.form) return false;

    const std::vector<std::string> titles = titles_of(one);
    const std::vector<std::string> others = titles_of(other);
    const bool named = std::any_of(titles.begin(), titles.end(), [&others](const std::string& title) { return std::find(others.begin(), others.end(), title) != others.end(); });

    if (!named) return false;

    if (one.years.empty() || other.years.empty()) return true;

    for (const int year : one.years)
        for (const int theirs : other.years)
            if (year - theirs <= 1 && theirs - year <= 1) return true;

    return false;
}

// `one` with what `other` (the same film, of a source asked later) adds: the titles and years it
// lacks, its runtime, its picture and its count of episodes where it has none, the sources that
// know it besides its own (`also_at`) and the numbers it has elsewhere; its source and number stay
// its own.
Candidate merged(Candidate one, const Candidate& other) {
    std::vector<std::string> known = titles_of(one);

    for (const std::string* title : {&other.title, &other.original})
        if (!title->empty() && std::find(known.begin(), known.end(), normalized(*title)) == known.end()) {
            one.others.push_back(*title);
            known.push_back(normalized(*title));
        }

    for (const std::string& title : other.others)
        if (!title.empty() && std::find(known.begin(), known.end(), normalized(title)) == known.end()) {
            one.others.push_back(title);
            known.push_back(normalized(title));
        }

    for (const int year : other.years)
        if (std::find(one.years.begin(), one.years.end(), year) == one.years.end()) one.years.push_back(year);

    std::sort(one.years.begin(), one.years.end());

    if (!one.runtime) one.runtime = other.runtime;

    if (one.thumbnail.empty()) one.thumbnail = other.thumbnail;

    if (!one.episodes) one.episodes = other.episodes;

    std::vector<std::string> theirs{other.source};

    theirs.insert(theirs.end(), other.also_at.begin(), other.also_at.end());

    for (const std::string& source : theirs)
        if (source != one.source && std::find(one.also_at.begin(), one.also_at.end(), source) == one.also_at.end()) one.also_at.push_back(source);

    for (const Identity& number : other.numbers)
        if (std::find(one.numbers.begin(), one.numbers.end(), number) == one.numbers.end()) one.numbers.push_back(number);

    return one;
}

// What the sources `sources` say of the films of the library at `root` of `files`, asked in their
// order (the first the most trusted) and kept in the library (`Replies`), so that a question is
// asked once; the year of `clock` bounds the years a file can have.
Inquiry::Inquiry(tal::Port<tal::fs::Files> files, tal::Path root, std::vector<std::shared_ptr<Source>> sources, tal::Port<tal::Clock> clock)
    : files_(std::move(files)), root_(std::move(root)), sources_(std::move(sources)), clock_(std::move(clock)), now_(this_year(clock_)), asked_(sources_.size(), 0), refused_(sources_.size()) {
    for (const std::shared_ptr<Source>& one : sources_) replies_.push_back(std::make_unique<Replies>(files_, root_, std::string{one->id()}));
}

// Whether the source `at` is asked for `what`: when it offers it and has not refused for want of a
// key; the refusal it gave then stands for its failure (`failed`).
bool Inquiry::askable(std::size_t at, Offering what, std::optional<tal::Trouble>& failed) const {
    if (!sources_[at]->offers(what)) return false;

    if (refused_[at]) {
        failed = *refused_[at];

        return false;
    }

    return true;
}

// The trouble `why` of the source `at` as a failure (`failed`), but for what it does not support;
// a refusal for want of a key (no answer of a server behind it) kept, so that the source is asked
// no more.
void Inquiry::note_failure(std::size_t at, const tal::Trouble& why, std::optional<tal::Trouble>& failed) {
    if (why.kind() == tal::Kind::unsupported) return;

    failed = why;

    if (why.kind() == tal::Kind::refused && why.code() == 0) refused_[at] = why;
}

// How many questions the source `source` answered so far, from its answers kept or anew.
std::size_t Inquiry::asked(std::string_view source) const {
    for (std::size_t at = 0; at < sources_.size(); ++at)
        if (sources_[at]->id() == source) return asked_[at];

    return 0;
}

// What the sources say of the film on the disk of which `clues` tell, of the form `form`. Numbers
// of it the disk knows (`known`, from its description) are asked first, source by source, and the
// first that a source knows settles it. Else its title is asked, source after source (its other
// title, `also`, when the title finds nothing there); the
// candidates of each join those of the sources before (the same film of two sources counting once,
// `same_film`), weighed together with "none of them" (`judged`), and once one is certain the
// sources after are not asked. A source that fails (no network, a key refused, too many questions)
// is silent and the next one is asked; `again` asks anew what was answered before.
tal::Task<Consulted> Inquiry::consulted(Clues clues, Form form, std::vector<Identity> known, bool again) {
    co_await open_kept();

    Consulted made;

    for (const Identity& number : known)
        for (std::size_t at = 0; at < sources_.size(); ++at) {
            std::vector<Candidate> found;

            try {
                found = co_await answer_of(at, asked_key(form, number), form, std::nullopt, number, again);
            } catch (const tal::Trouble&) {
                made.silent.push_back(std::string{sources_[at]->id()});

                continue;
            }

            if (found.empty()) continue;

            made.answered.push_back(std::string{sources_[at]->id()});
            made.candidates = {found.front()};
            made.judged = Judged{0, 1.0, {1.0}, {weighed(clues, found.front(), now_)}, Verdict::certain};
            made.identified = true;

            co_return made;
        }

    if (clues.title.empty()) co_return made;

    for (std::size_t at = 0; at < sources_.size(); ++at) {
        std::vector<Candidate> found;

        try {
            tal::Task<std::vector<Candidate>> asking = heard(at, clues, form, again);

            found = co_await std::move(asking);

            if (found.empty() && !clues.also.empty()) {
                Clues other = clues;

                other.title = clues.also.front();

                tal::Task<std::vector<Candidate>> asking_again = heard(at, std::move(other), form, again);

                found = co_await std::move(asking_again);
            }
        } catch (const tal::Trouble&) {
            made.silent.push_back(std::string{sources_[at]->id()});

            continue;
        }

        join(made, at, found, clues);

        if (made.judged.verdict == Verdict::certain) break;
    }

    co_return made;
}

// What the source at `source` finds by the number `number` of a work of the form `form`
// (`Source::identified`): its answer kept when there is one and not `again`, else asked and kept.
// Its trouble passes on (the source is silent then).
tal::Task<std::vector<Candidate>> Inquiry::identified(std::size_t source, Form form, Identity number, bool again) {
    co_await open_kept();

    tal::Task<std::vector<Candidate>> asking = answer_of(source, asked_key(form, number), form, std::nullopt, number, again);

    co_return co_await std::move(asking);
}

// What the source at `source` gives for the title and the year `clues` tell of, of the form
// `form`: its answer kept when there is one and not `again`, else asked and kept. Its trouble
// passes on (the source is silent then).
tal::Task<std::vector<Candidate>> Inquiry::heard(std::size_t source, Clues clues, Form form, bool again) {
    co_await open_kept();

    const Query query{form, clues.title, clues.year};
    tal::Task<std::vector<Candidate>> asking = answer_of(source, asked_key(query), form, query, std::nullopt, again);

    co_return co_await std::move(asking);
}

// `made` with the answer `found` of the source at `source`: the source answered, its candidates
// joined to those of the sources before (the same film of two sources counting once, `same_film`,
// `merged`), all weighed anew against `clues` (`judged`).
void Inquiry::join(Consulted& made, std::size_t source, const std::vector<Candidate>& found, const Clues& clues) const {
    made.answered.push_back(std::string{sources_[source]->id()});

    for (const Candidate& one : found) {
        const auto same = std::find_if(made.candidates.begin(), made.candidates.end(), [&one](const Candidate& held) { return same_film(held, one); });

        if (same != made.candidates.end()) *same = merged(std::move(*same), one);
        else made.candidates.push_back(one);
    }

    made.judged = judged(clues, made.candidates, now_);
}

// What the sources say in detail of the film or the series (`form`) known by `known`: the first
// source, in their order, that knows one of its numbers; kept with the answers. None when none
// knows it; a source that fails or gives no details is passed; when every one asked failed, the
// last trouble is thrown.
tal::Task<std::optional<Details>> Inquiry::details(Form form, std::vector<Identity> known) {
    co_await open_kept();

    std::optional<tal::Trouble> failed;
    bool answered = false;

    for (const Identity& number : known)
        for (std::size_t at = 0; at < sources_.size(); ++at) {
            if (!askable(at, Offering::details, failed)) continue;

            std::optional<Value> got;

            try {
                got = co_await valued(at, asked_key(form, number) + "#details", Asking::details, form, number);
            } catch (const tal::Trouble& why) {
                note_failure(at, why, failed);

                continue;
            }

            answered = true;

            if (!got || got->kind() != Kind::array || got->size() == 0) continue;

            if (std::optional<Details> made = details_read(got->at(0))) co_return made;
        }

    if (!answered && failed) throw *failed;

    co_return std::nullopt;
}

// The episodes of the series known by `known`, from the first source that has them, kept with the
// answers (asked anew when those kept are older than `fresh` days, given); none when none has them;
// the last trouble when every source failed.
tal::Task<std::vector<Telecast>> Inquiry::telecasts(std::vector<Identity> known, std::optional<std::chrono::days> fresh) {
    co_await open_kept();

    std::optional<tal::Trouble> failed;
    bool answered = false;

    for (const Identity& number : known)
        for (std::size_t at = 0; at < sources_.size(); ++at) {
            if (!askable(at, Offering::telecasts, failed)) continue;

            std::optional<Value> got;

            try {
                got = co_await valued(at, asked_key(Form::series, number) + "#episodes", Asking::telecasts, Form::series, number, fresh);
            } catch (const tal::Trouble& why) {
                note_failure(at, why, failed);

                continue;
            }

            answered = true;

            if (!got || got->kind() != Kind::array || got->size() == 0) continue;

            std::vector<Telecast> made;

            for (std::size_t one = 0; one < got->size(); ++one) {
                const Value& each = got->at(one);
                const Value* season = each.find("season");
                const Value* episode = each.find("number");

                if (season == nullptr || episode == nullptr || season->kind() != Kind::integer || episode->kind() != Kind::integer) continue;

                const Value* runtime = each.find("runtime");
                const bool timed = runtime != nullptr && runtime->kind() == Kind::integer && runtime->integer() > 0 && runtime->integer() < 1440;

                made.push_back(Telecast{static_cast<int>(season->integer()), static_cast<int>(episode->integer()), text_at(each, "title"),
                                        timed ? std::optional<std::chrono::minutes>{runtime->integer()} : std::nullopt, day_read(text_at(each, "aired"))});
            }

            co_return made;
        }

    if (!answered && failed) throw *failed;

    co_return std::vector<Telecast>{};
}

// Every release of the group `group` with its tracks, from the first source that has them, kept
// with the answers and asked anew when those kept are older than `fresh`; none when none has them;
// the last trouble when every source failed.
tal::Task<std::vector<AlbumRelease>> Inquiry::editions(std::string group, std::chrono::days fresh) {
    co_await open_kept();

    const std::string key = "editions:" + group;
    const std::chrono::sys_days now = std::chrono::floor<std::chrono::days>(clock_->calendar());
    std::optional<tal::Trouble> failed;

    for (std::size_t at = 0; at < sources_.size(); ++at) {
        if (!askable(at, Offering::editions, failed)) continue;

        const Reply* kept_before = replies_[at]->of(key);
        const std::optional<std::chrono::sys_days> asked = kept_before != nullptr ? day_read(kept_before->asked) : std::nullopt;
        Value got = kept_before != nullptr ? kept_before->value : Value{};

        if (kept_before == nullptr || !asked || now - *asked > fresh) {
            std::vector<AlbumRelease> found;

            try {
                tal::Task<std::vector<AlbumRelease>> asking = sources_[at]->editions(group);

                found = co_await std::move(asking);
            } catch (const tal::Trouble& why) {
                note_failure(at, why, failed);

                continue;
            }

            got = Value::array();

            for (const AlbumRelease& one : found) got.push(release_saved(one));

            replies_[at]->keep(key, Reply{{}, today(), got});
        }

        ++asked_[at];

        std::vector<AlbumRelease> made;

        for (std::size_t one = 0; got.kind() == Kind::array && one < got.size(); ++one)
            if (std::optional<AlbumRelease> release = release_read(got.at(one))) made.push_back(std::move(*release));

        co_return made;
    }

    if (failed) throw *failed;

    co_return std::vector<AlbumRelease>{};
}

// The editions of the book `asked` that the sources of books know, asked in their order, every one of
// them, their answers kept, and joined into one list (`editions_joined`): how many each gave, which
// were silent and why the last of them was.
tal::Task<BooksHeard> Inquiry::books(BookAsked asked) {
    co_await open_kept();

    const std::string key = std::string{asked.holding == Holding::audiobooks ? "audiobook:" : "ebook:"} + author_key(asked.author) + "/" + tal::text::folded(asked.title);
    BooksHeard made;

    for (std::size_t at = 0; at < sources_.size(); ++at) {
        std::optional<tal::Trouble> failed;

        if (!sources_[at]->offers(Offering::books)) continue;

        const std::string id{sources_[at]->id()};

        if (!askable(at, Offering::books, failed)) {
            made.silent.push_back(id);
            made.why = failed ? std::string{failed->what()} : std::string{};

            continue;
        }

        const Reply* kept_before = replies_[at]->of(key);
        std::vector<BookEdition> found;

        if (kept_before != nullptr) {
            const Value& list = kept_before->value;

            for (std::size_t one = 0; list.kind() == Kind::array && one < list.size(); ++one)
                if (std::optional<BookEdition> edition = edition_read(list.at(one))) found.push_back(std::move(*edition));
        } else {
            try {
                tal::Task<std::vector<BookEdition>> asking = sources_[at]->books(asked);

                found = co_await std::move(asking);
            } catch (const tal::Trouble& why) {
                note_failure(at, why, failed);
                made.silent.push_back(id);
                made.why = why.what();

                continue;
            }

            Value list = Value::array();

            for (const BookEdition& one : found) list.push(edition_saved(one));

            replies_[at]->keep(key, Reply{{}, today(), std::move(list)});
        }

        ++asked_[at];
        made.answered.emplace_back(id, found.size());
        made.editions.insert(made.editions.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
    }

    made.editions = editions_joined(std::move(made.editions));

    co_return made;
}

// The series of comics of the name `series` that the sources of comics know, asked in their order,
// every one of them, their answers kept: how many each gave, which were silent and why the last of
// them was.
tal::Task<ComicsHeard> Inquiry::comics(std::string series) {
    co_await open_kept();

    const std::string key = "comics:" + words_key(series);
    ComicsHeard made;

    for (std::size_t at = 0; at < sources_.size(); ++at) {
        std::optional<tal::Trouble> failed;

        if (!sources_[at]->offers(Offering::comics)) continue;

        const std::string id{sources_[at]->id()};

        if (!askable(at, Offering::comics, failed)) {
            made.silent.push_back(id);
            made.why = failed ? std::string{failed->what()} : std::string{};

            continue;
        }

        const Reply* kept_before = replies_[at]->of(key);
        std::vector<ComicEdition> found;

        if (kept_before != nullptr) {
            const Value& list = kept_before->value;

            for (std::size_t one = 0; list.kind() == Kind::array && one < list.size(); ++one)
                if (std::optional<ComicEdition> edition = comic_edition_read(list.at(one))) found.push_back(std::move(*edition));
        } else {
            try {
                tal::Task<std::vector<ComicEdition>> asking = sources_[at]->comics(series);

                found = co_await std::move(asking);
            } catch (const tal::Trouble& why) {
                note_failure(at, why, failed);
                made.silent.push_back(id);
                made.why = why.what();

                continue;
            }

            Value list = Value::array();

            for (const ComicEdition& one : found) list.push(comic_edition_saved(one));

            replies_[at]->keep(key, Reply{{}, today(), std::move(list)});
        }

        ++asked_[at];
        made.answered.emplace_back(id, found.size());
        made.editions.insert(made.editions.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
    }

    co_return made;
}

// The numbers of the film known by `known` and of its collection (`Source::collected`), from the
// first source that knows collections and the film, kept with the answers and asked again once
// older than `fresh`; none when none does; the last trouble when every source failed.
tal::Task<Collected> Inquiry::collected(std::vector<Identity> known, std::chrono::days fresh) {
    co_await open_kept();

    const std::chrono::sys_days now = std::chrono::floor<std::chrono::days>(clock_->calendar());
    std::optional<tal::Trouble> failed;

    for (const Identity& number : known)
        for (std::size_t at = 0; at < sources_.size(); ++at) {
            if (!askable(at, Offering::collections, failed)) continue;

            const std::string key = "collected:" + number.kind + ":" + number.id;
            const Reply* kept_before = replies_[at]->of(key);
            const std::optional<std::chrono::sys_days> asked = kept_before != nullptr ? day_read(kept_before->asked) : std::nullopt;
            Value got = kept_before != nullptr ? kept_before->value : Value{};

            if (kept_before == nullptr || !asked || now - *asked > fresh) {
                Collected found;

                try {
                    tal::Task<Collected> asking = sources_[at]->collected(number);

                    found = co_await std::move(asking);
                } catch (const tal::Trouble& why) {
                    note_failure(at, why, failed);

                    continue;
                }

                got = Value::object();
                got.put("film", found.film);
                got.put("collection", found.collection);
                replies_[at]->keep(key, Reply{{}, today(), got});
            }

            ++asked_[at];

            Collected made{text_at(got, "film"), text_at(got, "collection")};

            if (!made.film.empty()) co_return made;
        }

    if (failed) throw *failed;

    co_return Collected{};
}

// The studio albums of the artist `artist` (`Source::discography`), from the first source of albums,
// kept with the answers and asked again once older than `fresh`; none when no source has albums;
// the last trouble when every source failed.
tal::Task<std::vector<StudioAlbum>> Inquiry::discography(std::string artist, std::chrono::days fresh) {
    co_await open_kept();

    const std::string key = "discography:" + artist;
    const std::chrono::sys_days now = std::chrono::floor<std::chrono::days>(clock_->calendar());
    std::optional<tal::Trouble> failed;

    for (std::size_t at = 0; at < sources_.size(); ++at) {
        if (!askable(at, Offering::discographies, failed)) continue;

        const Reply* kept_before = replies_[at]->of(key);
        const std::optional<std::chrono::sys_days> asked = kept_before != nullptr ? day_read(kept_before->asked) : std::nullopt;
        Value got = kept_before != nullptr ? kept_before->value : Value{};

        if (kept_before == nullptr || !asked || now - *asked > fresh) {
            std::vector<StudioAlbum> found;

            try {
                tal::Task<std::vector<StudioAlbum>> asking = sources_[at]->discography(artist);

                found = co_await std::move(asking);
            } catch (const tal::Trouble& why) {
                note_failure(at, why, failed);

                continue;
            }

            got = Value::array();

            for (const StudioAlbum& one : found) {
                Value each = Value::object();

                each.put("id", one.id);
                each.put("title", one.title);

                if (one.year) each.put("year", static_cast<std::int64_t>(*one.year));

                each.put("rating", one.rating);
                each.put("votes", static_cast<std::int64_t>(one.votes));
                each.put("releases", static_cast<std::int64_t>(one.releases));
                got.push(std::move(each));
            }

            replies_[at]->keep(key, Reply{{}, today(), got});
        }

        ++asked_[at];

        std::vector<StudioAlbum> made;

        for (std::size_t one = 0; got.kind() == Kind::array && one < got.size(); ++one) {
            const Value& each = got.at(one);
            StudioAlbum album;

            album.id = text_at(each, "id");
            album.title = text_at(each, "title");

            if (const Value* year = each.find("year"); year != nullptr && year->kind() == Kind::integer) album.year = static_cast<int>(year->integer());

            if (const Value* rating = each.find("rating"); rating != nullptr && (rating->kind() == Kind::number || rating->kind() == Kind::integer))
                album.rating = rating->kind() == Kind::number ? rating->number() : static_cast<double>(rating->integer());

            if (const Value* votes = each.find("votes"); votes != nullptr && votes->kind() == Kind::integer && votes->integer() > 0) album.votes = static_cast<std::uint32_t>(votes->integer());

            if (const Value* releases = each.find("releases"); releases != nullptr && releases->kind() == Kind::integer && releases->integer() > 0)
                album.releases = static_cast<std::uint32_t>(releases->integer());

            if (!album.id.empty()) made.push_back(std::move(album));
        }

        co_return made;
    }

    if (failed) throw *failed;

    co_return std::vector<StudioAlbum>{};
}

// The name of the person known by `person` (`Source::person_named`), from the first source that
// knows people and names them, kept with the answers and asked again once older than `fresh`; none
// when none names them; the last trouble when every source failed.
tal::Task<std::string> Inquiry::person_named(Identity person, std::chrono::days fresh) {
    co_await open_kept();

    const std::string key = "person:" + person.kind + ":" + person.id;
    const std::chrono::sys_days now = std::chrono::floor<std::chrono::days>(clock_->calendar());
    std::optional<tal::Trouble> failed;

    for (std::size_t at = 0; at < sources_.size(); ++at) {
        if (!askable(at, Offering::people, failed)) continue;

        const Reply* kept_before = replies_[at]->of(key);
        const std::optional<std::chrono::sys_days> asked = kept_before != nullptr ? day_read(kept_before->asked) : std::nullopt;
        Value got = kept_before != nullptr ? kept_before->value : Value{};

        if (kept_before == nullptr || !asked || now - *asked > fresh) {
            std::string found;

            try {
                tal::Task<std::string> asking = sources_[at]->person_named(person);

                found = co_await std::move(asking);
            } catch (const tal::Trouble& why) {
                note_failure(at, why, failed);

                continue;
            }

            got = Value::object();
            got.put("name", found);
            replies_[at]->keep(key, Reply{{}, today(), got});
        }

        ++asked_[at];

        if (std::string name = text_at(got, "name"); !name.empty()) co_return name;
    }

    if (failed) throw *failed;

    co_return std::string{};
}

// The collection numbered `id` with its parts (`Source::collection`), from the first source that
// knows it, kept with the answers and asked again once older than `fresh`; none when none knows
// it; the last trouble when every source failed.
tal::Task<std::optional<FilmCollection>> Inquiry::collection(std::string id, std::chrono::days fresh) {
    co_await open_kept();

    const std::string key = "collection:" + id;
    const std::chrono::sys_days now = std::chrono::floor<std::chrono::days>(clock_->calendar());
    std::optional<tal::Trouble> failed;

    for (std::size_t at = 0; at < sources_.size(); ++at) {
        if (!askable(at, Offering::collections, failed)) continue;

        const Reply* kept_before = replies_[at]->of(key);
        const std::optional<std::chrono::sys_days> asked = kept_before != nullptr ? day_read(kept_before->asked) : std::nullopt;
        Value got = kept_before != nullptr ? kept_before->value : Value{};

        if (kept_before == nullptr || !asked || now - *asked > fresh) {
            std::optional<FilmCollection> found;

            try {
                tal::Task<std::optional<FilmCollection>> asking = sources_[at]->collection(id);

                found = co_await std::move(asking);
            } catch (const tal::Trouble& why) {
                note_failure(at, why, failed);

                continue;
            }

            got = Value{};

            if (found) {
                got = Value::object();
                got.put("name", found->name);

                Value parts = Value::array();

                for (const CollectionPart& part : found->parts) {
                    Value each = Value::object();

                    each.put("id", part.id);
                    each.put("title", part.title);

                    if (part.released) each.put("released", day_written(*part.released));

                    each.put("rating", part.rating);
                    each.put("votes", static_cast<std::int64_t>(part.votes));
                    parts.push(std::move(each));
                }

                got.put("parts", std::move(parts));
            }

            replies_[at]->keep(key, Reply{{}, today(), got});
        }

        ++asked_[at];

        if (got.kind() != Kind::object) continue;

        FilmCollection made;

        made.id = id;
        made.name = text_at(got, "name");

        if (const Value* parts = got.find("parts"); parts != nullptr && parts->kind() == Kind::array)
            for (std::size_t one = 0; one < parts->size(); ++one) {
                const Value& each = parts->at(one);
                CollectionPart part;

                part.id = text_at(each, "id");
                part.title = text_at(each, "title");
                part.released = day_read(text_at(each, "released"));

                if (const Value* rating = each.find("rating"); rating != nullptr && (rating->kind() == Kind::number || rating->kind() == Kind::integer))
                    part.rating = rating->kind() == Kind::number ? rating->number() : static_cast<double>(rating->integer());

                if (const Value* votes = each.find("votes"); votes != nullptr && votes->kind() == Kind::integer && votes->integer() > 0)
                    part.votes = static_cast<std::uint32_t>(std::min<std::int64_t>(votes->integer(), 0xFFFFFFFF));

                if (!part.id.empty()) made.parts.push_back(std::move(part));
            }

        co_return made;
    }

    if (failed) throw *failed;

    co_return std::nullopt;
}

// The posters of the film or the series (`form`) known by `known` (`pictures`).
tal::Task<std::vector<Poster>> Inquiry::posters(Form form, std::vector<Identity> known) { co_return co_await pictures(form, std::move(known), Asking::posters); }

// The backgrounds of the film or the series (`form`) known by `known` (`pictures`).
tal::Task<std::vector<Poster>> Inquiry::backdrops(Form form, std::vector<Identity> known) { co_return co_await pictures(form, std::move(known), Asking::backdrops); }

// The pictures `what` (posters or backgrounds) of the film or the series (`form`) known by
// `known`, from the first source that has any, kept with the answers; none when none has them; the
// last trouble when every source failed.
tal::Task<std::vector<Poster>> Inquiry::pictures(Form form, std::vector<Identity> known, Asking what) {
    co_await open_kept();

    std::optional<tal::Trouble> failed;
    bool answered = false;

    for (const Identity& number : known)
        for (std::size_t at = 0; at < sources_.size(); ++at) {
            if (!askable(at, what == Asking::backdrops ? Offering::backdrops : Offering::posters, failed)) continue;

            std::optional<Value> got;

            try {
                got = co_await valued(at, asked_key(form, number) + (what == Asking::backdrops ? "#backdrops" : "#posters"), what, form, number);
            } catch (const tal::Trouble& why) {
                note_failure(at, why, failed);

                continue;
            }

            answered = true;

            if (!got || got->kind() != Kind::array || got->size() == 0) continue;

            std::vector<Poster> made;

            for (std::size_t one = 0; one < got->size(); ++one) {
                const Value& each = got->at(one);
                const Value* wide = each.find("wide");
                const Value* high = each.find("high");

                made.push_back(Poster{text_at(each, "small"), text_at(each, "large"), text_at(each, "language"), wide != nullptr && wide->kind() == Kind::integer ? static_cast<int>(wide->integer()) : 0,
                                      high != nullptr && high->kind() == Kind::integer ? static_cast<int>(high->integer()) : 0});
            }

            co_return made;
        }

    if (!answered && failed) throw *failed;

    co_return std::vector<Poster>{};
}

// The releases of the album `asked` (its artist and title, else the titles of its tracks; its
// table of contents, the releases it is named by, its barcode and catalogue number) from the first
// source that knows albums, the answer kept with the others; none when it has none; the last
// trouble when every source that knows albums failed.
tal::Task<std::vector<AlbumRelease>> Inquiry::releases(AlbumAsked asked) {
    co_await open_kept();

    std::string key = "album:" + normalized(asked.artist) + "/" + normalized(asked.album);

    if (asked.album.empty())
        for (const std::string& title : asked.titles) key += "|" + normalized(title);

    if (!asked.disc.empty()) key += "#disc:" + asked.disc;

    for (const std::string& id : asked.releases) key += "#" + id;

    for (const std::string& id : asked.groups) key += "#group:" + id;

    for (const std::string& address : asked.addresses) key += "#address:" + address;

    if (!asked.barcode.empty()) key += "#barcode:" + barcode_normalized(asked.barcode);

    if (!asked.catalog.empty()) key += "#catalog:" + catalog_normalized(asked.catalog);

    std::optional<tal::Trouble> failed;

    for (std::size_t at = 0; at < sources_.size(); ++at) {
        if (!askable(at, Offering::releases, failed)) continue;

        const Reply* kept_before = replies_[at]->of(key);
        Value got = kept_before != nullptr ? kept_before->value : Value{};

        if (kept_before == nullptr) {
            std::vector<AlbumRelease> found;

            try {
                tal::Task<std::vector<AlbumRelease>> asking = sources_[at]->releases(asked);

                found = co_await std::move(asking);
            } catch (const tal::Trouble& why) {
                note_failure(at, why, failed);

                continue;
            }

            got = Value::array();

            for (const AlbumRelease& one : found) got.push(release_saved(one));

            replies_[at]->keep(key, Reply{{}, today(), got});
        }

        ++asked_[at];

        std::vector<AlbumRelease> made;

        for (std::size_t one = 0; got.kind() == Kind::array && one < got.size(); ++one)
            if (std::optional<AlbumRelease> release = release_read(got.at(one))) made.push_back(std::move(*release));

        co_return made;
    }

    if (failed) throw *failed;

    co_return std::vector<AlbumRelease>{};
}

// The front covers of the album known by `known` (its release, then its group of releases), from
// the first source that has any, kept with the answers; none when none has them; the last trouble
// when every source failed.
tal::Task<std::vector<Poster>> Inquiry::covers(std::vector<Identity> known) {
    co_await open_kept();

    std::optional<tal::Trouble> failed;
    bool answered = false;

    for (const Identity& number : known)
        for (std::size_t at = 0; at < sources_.size(); ++at) {
            if (!askable(at, Offering::covers, failed)) continue;

            std::optional<Value> got;

            try {
                got = co_await valued(at, "cover#" + number.kind + ":" + number.id, Asking::covers, Form::film, number);
            } catch (const tal::Trouble& why) {
                note_failure(at, why, failed);

                continue;
            }

            answered = true;

            if (!got || got->kind() != Kind::array || got->size() == 0) continue;

            std::vector<Poster> made;

            for (std::size_t one = 0; one < got->size(); ++one) made.push_back(Poster{text_at(got->at(one), "small"), text_at(got->at(one), "large"), {}, 0, 0});

            co_return made;
        }

    if (!answered && failed) throw *failed;

    co_return std::vector<Poster>{};
}

// Writes what the sources answered anew to the files of the library; a file that cannot be written
// is passed (the answers are asked again another time). Asked to keep while it writes, as several
// ask at once, it writes once more after, so that one write never overtakes another.
tal::Task<void> Inquiry::keep() {
    if (keeping_) {
        kept_again_ = true;

        co_return;
    }

    keeping_ = true;

    do {
        kept_again_ = false;

        for (const std::unique_ptr<Replies>& one : replies_) {
            try {
                co_await one->write();
            } catch (const tal::Trouble&) {
            }
        }
    } while (kept_again_);

    keeping_ = false;
}

// Reads the answers kept, the first time it is asked; those who ask while they are read wait for
// them, so that nobody asks the sources of what is kept. A read given up (its asker stopped) lets
// the next who waits read them.
tal::Task<void> Inquiry::open_kept() {
    while (opening_ && !opened_) {
        tal::Pending<void> waiting;

        openers_.push_back(waiting);
        co_await waiting.task();
    }

    if (opened_) co_return;

    struct Opening {
        Inquiry& owner;

        ~Opening() {
            owner.opening_ = false;

            for (tal::Pending<void>& one : std::exchange(owner.openers_, {})) one.settle();
        }
    };

    opening_ = true;

    const Opening opening{*this};

    for (const std::unique_ptr<Replies>& one : replies_) co_await one->read();

    opened_ = true;
}

// The candidates the source at `source` gives for the question `key`: a title (`query`) or a
// number (`known`) of a film or a series (`form`); the answer kept when there is one and not
// `again`, else asked and kept with the day. Its trouble passes on, and nothing is kept then.
tal::Task<std::vector<Candidate>> Inquiry::answer_of(std::size_t source, std::string key, Form form, std::optional<Query> query, std::optional<Identity> known, bool again) {
    if (!again)
        if (const Reply* kept_before = replies_[source]->of(key)) {
            ++asked_[source];

            co_return kept_before->candidates;
        }

    std::vector<Candidate> found;

    if (query) {
        tal::Task<std::vector<Candidate>> asking = sources_[source]->sought(*query);

        found = co_await std::move(asking);
    } else if (known) {
        tal::Task<std::vector<Candidate>> asking = sources_[source]->identified(form, *known);

        found = co_await std::move(asking);
    }

    replies_[source]->keep(key, Reply{found, today()});
    ++asked_[source];

    co_return found;
}

// What the source at `source` answers to the question `key` of what `what` asks (the details, the
// episodes, the posters or the covers) of `known` (a film or a series, `form`; an album), as JSON:
// the answer kept when there is one (and, with `fresh`, kept no more than that many days ago), else
// asked and kept with the day. Its trouble passes on, and
// nothing is kept then; nor are episodes with a season whose episodes are unknown (a telecast
// numbered 0), so that it is asked again.
tal::Task<std::optional<Value>> Inquiry::valued(std::size_t source, std::string key, Asking what, Form form, Identity known, std::optional<std::chrono::days> fresh) {
    if (const Reply* kept_before = replies_[source]->of(key)) {
        const std::optional<std::chrono::sys_days> asked = day_read(kept_before->asked);
        const bool stale = fresh && (!asked || std::chrono::floor<std::chrono::days>(clock_->calendar()) - *asked > *fresh);

        if (!stale) co_return std::optional<Value>{kept_before->value};
    }

    Value made = Value::array();
    bool whole = true;

    if (what == Asking::details) {
        tal::Task<std::vector<Details>> asking = sources_[source]->described(form, known);
        const std::vector<Details> got = co_await std::move(asking);

        for (const Details& one : got) made.push(details_saved(one));
    } else if (what == Asking::telecasts) {
        tal::Task<std::vector<Telecast>> asking = sources_[source]->telecasts(known);
        const std::vector<Telecast> got = co_await std::move(asking);

        for (const Telecast& one : got) {
            Value each = Value::object();

            if (one.number == 0) whole = false;

            each.put("season", one.season);
            each.put("number", one.number);
            each.put("title", one.title);

            if (one.runtime) each.put("runtime", static_cast<std::int64_t>(one.runtime->count()));

            if (one.aired) each.put("aired", day_written(*one.aired));

            made.push(std::move(each));
        }
    } else {
        std::vector<Poster> got;

        if (what == Asking::covers) {
            tal::Task<std::vector<Poster>> asking = sources_[source]->covers(known);

            got = co_await std::move(asking);
        } else if (what == Asking::backdrops) {
            tal::Task<std::vector<Poster>> asking = sources_[source]->backdrops(form, known);

            got = co_await std::move(asking);
        } else {
            tal::Task<std::vector<Poster>> asking = sources_[source]->posters(form, known);

            got = co_await std::move(asking);
        }

        for (const Poster& one : got) {
            Value each = Value::object();

            each.put("small", one.small);
            each.put("large", one.large);
            each.put("language", one.language);
            each.put("wide", one.wide);
            each.put("high", one.high);
            made.push(std::move(each));
        }
    }

    if (whole) replies_[source]->keep(key, Reply{{}, today(), made});

    co_return std::optional<Value>{std::move(made)};
}

// The day of the clock, as "2026-11-28".
std::string Inquiry::today() const {
    const std::chrono::year_month_day day{std::chrono::floor<std::chrono::days>(clock_->calendar())};
    char made[16];

    (void)std::snprintf(made, sizeof made, "%04d-%02u-%02u", static_cast<int>(day.year()), static_cast<unsigned>(day.month()), static_cast<unsigned>(day.day()));

    return made;
}

}
