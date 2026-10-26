#include "twa/invitation.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <map>
#include <memory>
#include <utility>

#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/random.hpp"

#include "keeping.hpp"
#include "text.hpp"
#include "fields.hpp"

// An invitation, the network-free core. A scope (items, folders or files), a key of the form
// label-word, validity and limits: time, files, data, persons, speed. The label is public and picks
// the invitation among the active ones; the word has 48 bits and is the secret checked by the key
// agreement (PAKE), so it never goes over the network. There are three alphabets to choose from:
// letters and digits without the characters confused when dictated (0 and o, 1, l and i), letters
// only, and digits only.
//
// The state is computed from facts and not stored: revoked, paused, expired (the time is up),
// exhausted (files or data), stalled after attempts (five failed handshakes in ten minutes stop the
// label for ten minutes; with 48 bits guessing over the network has no chance anyway, and this
// settles the matter) or active. A person is the taker's computer id, which does not change; the
// limit of persons counts distinct ids.
//
// Storage: invitations in invitations.json, the words separately in secrets.json, readable only
// by the owner and on Windows also encrypted with the account key (`talcite::shielded`). Without
// its word an invitation can no longer open anything, so after a lost secrets file it comes back
// revoked. Beside them, the daemon's listening port in port.json, the same after every start as
// long as it is free.
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::int64_t version = 1;

constexpr std::size_t label_length = 4;

constexpr std::chrono::minutes patience_after_failures{10};

constexpr std::uint32_t failures_allowed = 5;

constexpr std::size_t log_kept = 500;

// Lines of the log in one answer to twa (`logged`).
constexpr std::size_t log_page = 100;

constexpr std::string_view mixed_symbols = "23456789abcdefghjkmnpqrstuvwxyz";
constexpr std::string_view letter_symbols = "abcdefghjkmnpqrstuvwxyz";
constexpr std::string_view digit_symbols = "0123456789";

// The characters of an alphabet.
std::string_view symbols(Alphabet one) {
    switch (one) {
        case Alphabet::mixed: return mixed_symbols;
        case Alphabet::letters: return letter_symbols;
        case Alphabet::digits: return digit_symbols;
    }

    return mixed_symbols;
}

// How many characters of the word give at least 48 bits: 31^10, 23^11 and 10^15, each above 2^48.
std::size_t word_length(Alphabet one) {
    switch (one) {
        case Alphabet::mixed: return 10;
        case Alphabet::letters: return 11;
        case Alphabet::digits: return 15;
    }

    return 10;
}

// Random characters drawn uniformly from the whole alphabet: a byte at or above the last full
// multiple of the alphabet's size is dropped, otherwise the first characters would come up more
// often.
std::string drawn(std::string_view from, std::size_t much) {
    const std::size_t base = from.size();
    const std::size_t limit = 256 - 256 % base;

    std::string made;

    while (made.size() < much) {
        for (const std::byte one : talcite::random(much * 2)) {
            const auto value = std::to_integer<std::size_t>(one);

            if (value >= limit) continue;

            made += from[value % base];

            if (made.size() == much) break;
        }
    }

    return made;
}

constexpr std::array<std::pair<Alphabet, std::string_view>, 3> alphabets{
    {{Alphabet::mixed, "mixed"}, {Alphabet::letters, "letters"}, {Alphabet::digits, "digits"}}};

// The value with this name in the table, or nothing.
template <typename Enum, std::size_t Much>
std::optional<Enum> parsed(const std::array<std::pair<Enum, std::string_view>, Much>& table, std::string_view said) {
    for (const auto& [one, name] : table)
        if (name == said) return one;

    return std::nullopt;
}

// The name of a value in the table; the first name when the value is not there.
template <typename Enum, std::size_t Much>
std::string_view named(const std::array<std::pair<Enum, std::string_view>, Much>& table, Enum which) {
    for (const auto& [one, name] : table)
        if (one == which) return name;

    return table.front().second;
}

// --- storage -------------------------------------------------------------------------------------

// An unsigned count as a JSON integer.
Value number(std::uint64_t one) { return Value{static_cast<std::int64_t>(one)}; }

// A moment stored as seconds since the epoch, or nothing.
std::optional<std::chrono::sys_seconds> moment(const Value* one) {
    if (one == nullptr || one->integer() == nullptr) return std::nullopt;

    return std::chrono::sys_seconds{std::chrono::seconds{*one->integer()}};
}

// A moment as seconds since the epoch, for storage.
Value seconds_of(std::chrono::sys_seconds when) { return Value{static_cast<std::int64_t>(when.time_since_epoch().count())}; }

// The scope as a JSON array of portable paths.
Array scope_of(const std::vector<stdfs::path>& scope) {
    Array made;

    for (const stdfs::path& each : scope) made.push_back(Value{talcite::fs::stored(each)});

    return made;
}

// The limits for storage; a limit that is not set is left out.
Object limits_of(const Limits& limits) {
    Object made;

    if (limits.until) made.push_back(Member{"until", seconds_of(*limits.until)});
    if (limits.files) made.push_back(Member{"files", number(*limits.files)});
    if (limits.bytes) made.push_back(Member{"bytes", number(*limits.bytes)});
    if (limits.persons) made.push_back(Member{"persons", number(*limits.persons)});
    if (limits.speed) made.push_back(Member{"speed", number(*limits.speed)});

    return made;
}

// The scope back from its stored array; entries that are not strings are skipped.
std::vector<stdfs::path> scope_from(const Value* scope) {
    std::vector<stdfs::path> made;

    if (scope != nullptr && scope->array() != nullptr)
        for (const Value& each : *scope->array())
            if (each.string() != nullptr) made.push_back(talcite::fs::restored(*each.string()));

    return made;
}

// A stored count narrowed to 32 bits, saturating at the largest value.
std::uint32_t narrowed(std::uint64_t one) { return static_cast<std::uint32_t>(std::min<std::uint64_t>(one, 0xffffffffu)); }

// The limits back from storage. Without a limits object the defaults stay (one person); an object
// without a persons entry means no limit of persons.
Limits limits_from(const Value* limits) {
    Limits made;

    if (limits == nullptr || limits->object() == nullptr) return made;

    made.until = moment(talcite::json::member(*limits, "until"));
    made.files = whole(talcite::json::member(*limits, "files"));
    made.bytes = whole(talcite::json::member(*limits, "bytes"));

    const std::optional<std::uint64_t> persons = whole(talcite::json::member(*limits, "persons"));

    made.persons = persons ? std::optional<std::uint32_t>{narrowed(*persons)} : std::nullopt;
    made.speed = whole(talcite::json::member(*limits, "speed"));

    return made;
}

}

// The media kinds as a comma-separated list of their words.
std::string media_of(const std::vector<shelf::Media>& media) {
    std::string made;

    for (const shelf::Media each : media) {
        if (!made.empty()) made += ',';

        made += shelf::media_word(each);
    }

    return made;
}

// The media kinds from a comma-separated list; an unknown one is dropped, the rest stay.
std::vector<shelf::Media> media_from(std::string_view media) {
    std::vector<shelf::Media> made;

    for (std::size_t at = 0; at < media.size();) {
        const std::size_t end = std::min(media.find(',', at), media.size());

        if (const std::optional<shelf::Media> each = shelf::media_named(media.substr(at, end - at)))
            made.push_back(*each);

        at = end + 1;
    }

    return made;
}

// The kinds shared by default: usually a film is shared with its subtitles, posters and card.
std::vector<shelf::Media> usual_media() {
    return {shelf::Media::video, shelf::Media::subtitle, shelf::Media::image, shelf::Media::nfo};
}

// A new random key in the alphabet, with a label that is not among the `taken` ones.
Key coined(Alphabet alphabet, const std::set<std::string>& taken) {
    const std::string_view from = symbols(alphabet);

    Key made;

    do {
        made.label = drawn(from, label_length);
    } while (taken.count(made.label) != 0);

    made.word = drawn(from, word_length(alphabet));

    return made;
}

// The key for showing and dictating: the label, then the word in groups of five.
std::string spelled(const Key& key) {
    std::string made = key.label;

    for (std::size_t at = 0; at < key.word.size(); at += 5) made += "-" + key.word.substr(at, 5);

    return made;
}

// A key as someone typed it: case and spaces do not matter, and hyphens only separate the label
// from the rest. The lengths and the characters must fit one of the alphabets.
std::optional<Key> heard(std::string_view said) {
    std::string clean;

    for (const char one : said) {
        if (one == ' ' || one == '\t') continue;

        clean += one >= 'A' && one <= 'Z' ? static_cast<char>(one - 'A' + 'a') : one;
    }

    const std::size_t cut = clean.find('-');

    if (cut == std::string::npos) return std::nullopt;

    Key made;

    made.label = clean.substr(0, cut);

    for (const char one : clean.substr(cut + 1))
        if (one != '-') made.word += one;

    for (const auto& [alphabet, name] : alphabets) {
        const std::string_view from = symbols(alphabet);

        const auto fits_in = [&from](const std::string& text) {
            return std::all_of(text.begin(), text.end(), [&from](char one) { return from.find(one) != std::string_view::npos; });
        };

        if (made.label.size() == label_length && made.word.size() == word_length(alphabet) && fits_in(made.label) &&
            fits_in(made.word))
            return made;
    }

    return std::nullopt;
}

// A new invitation from a request: a random id and a key whose label differs from those of the
// `others`.
Invitation fresh(Proposal proposal, const std::vector<Invitation>& others, std::chrono::sys_seconds now) {
    std::set<std::string> taken;

    for (const Invitation& one : others) taken.insert(one.key.label);

    Invitation made;

    made.id = hexed(talcite::random(8));
    made.name = std::move(proposal.name);
    made.scope = std::move(proposal.scope);
    made.media = std::move(proposal.media);
    made.made = now;
    made.limits = proposal.limits;
    made.alphabet = proposal.alphabet;
    made.friendship = proposal.friendship;
    made.key = coined(proposal.alphabet, taken);

    return made;
}

// The state of an invitation at `now`, computed from its facts; the first that applies wins:
// revoked, paused, expired, exhausted, stalled, otherwise active.
State state(const Invitation& one, std::chrono::sys_seconds now) {
    if (one.revoked) return State::revoked;

    if (one.paused) return State::paused;

    if (one.limits.until && *one.limits.until <= now) return State::expired;

    if ((one.limits.files && one.use.files >= *one.limits.files) || (one.limits.bytes && one.use.bytes >= *one.limits.bytes))
        return State::exhausted;

    if (one.use.failures >= failures_allowed && one.use.failed && now - *one.use.failed < patience_after_failures)
        return State::stalled;

    return State::active;
}

// Whether this computer may start taking now. A person who has taken before comes back without
// being counted a second time.
Verdict admitted(const Invitation& one, std::string_view person, std::chrono::sys_seconds now) {
    switch (state(one, now)) {
        case State::revoked: return Verdict::revoked;
        case State::paused: return Verdict::paused;
        case State::expired: return Verdict::expired;
        case State::exhausted: return Verdict::exhausted;
        case State::stalled: return Verdict::stalled;
        case State::active: break;
    }

    const bool known = std::find(one.use.persons.begin(), one.use.persons.end(), person) != one.use.persons.end();

    if (!known && one.limits.persons && one.use.persons.size() >= *one.limits.persons) return Verdict::crowded;

    return Verdict::granted;
}

// Whether this file fits the invitation: its kind is on the list and it fits what is left of the
// limits.
bool fits(const Invitation& one, const stdfs::path& file, std::uint64_t size) {
    if (std::find(one.media.begin(), one.media.end(), shelf::media(file)) == one.media.end()) return false;

    if (one.limits.files && one.use.files + 1 > *one.limits.files) return false;

    if (one.limits.bytes && (size > *one.limits.bytes || one.use.bytes > *one.limits.bytes - size)) return false;

    return true;
}

// Counts files and bytes towards the limits and adds the person, if new, to those who have taken.
void charged(Invitation& one, std::string_view person, std::uint64_t files, std::uint64_t bytes) {
    if (std::find(one.use.persons.begin(), one.use.persons.end(), person) == one.use.persons.end())
        one.use.persons.emplace_back(person);

    one.use.files += files;
    one.use.bytes += bytes;
}

// A file started by this person: it counts once towards the limit of files and is recorded, so that
// the person can finish it, also in a later session and also when the invitation is already
// exhausted.
void started(Invitation& one, std::string_view person, const stdfs::path& file) {
    charged(one, person, 1, 0);

    one.use.begun.insert(Begun{std::string{person}, talcite::fs::stored(file)});
}

// Whether this person has already started this file; a lookup, since every packet asks.
bool resumed(const Invitation& one, std::string_view person, const stdfs::path& file) {
    return one.use.begun.contains(Begun{std::string{person}, talcite::fs::stored(file)});
}

// An invitation that has ended for good (revoked or expired) forgets which files were begun: nobody
// may finish them any more, and the record would only grow with every save and every event. An
// exhausted one keeps them, since its takers may still finish what they started.
void closed_out(Invitation& one, std::chrono::sys_seconds now) {
    const State now_in = state(one, now);

    if (now_in == State::revoked || now_in == State::expired) one.use.begun.clear();
}

// Admission with the right to finish: an exhausted invitation admits no new files, but a person who
// started something may come back for it, to the forest (`file` null: whether the person started
// anything at all) or to that one file. Pausing, revoking, expiry and failed attempts have no
// exceptions.
Verdict continued(const Invitation& one, std::string_view person, std::chrono::sys_seconds now, const stdfs::path* file) {
    const Verdict verdict = admitted(one, person, now);

    if (verdict != Verdict::exhausted) return verdict;

    // The files a person began stand together in the set, from the first one with that name on.
    const auto first = one.use.begun.lower_bound(Begun{std::string{person}, {}});
    const bool going = file != nullptr ? resumed(one, person, *file) : first != one.use.begun.end() && first->who == person;

    return going ? Verdict::granted : verdict;
}

// A failed handshake. Attempts are counted within ten minutes of the last one; after a quiet break
// the counter starts from zero.
void failed(Invitation& one, std::chrono::sys_seconds now) {
    if (one.use.failed && now - *one.use.failed >= patience_after_failures) one.use.failures = 0;

    ++one.use.failures;
    one.use.failed = now;
}

// Adds a line to the invitation's log, keeping only the newest `log_kept` lines.
void noted(Invitation& one, std::chrono::sys_seconds when, std::string who, std::string what) {
    one.log.push_back(Note{when, std::move(who), std::move(what)});

    if (one.log.size() > log_kept) one.log.erase(one.log.begin(), one.log.begin() + static_cast<std::ptrdiff_t>(one.log.size() - log_kept));
}

namespace {

// A line of the log as JSON: when, who and what.
Value described(const Note& one) { return Value{Array{seconds_of(one.when), Value{one.who}, Value{one.what}}}; }

// An invitation as JSON without the word: whole for storage; for the talk (`whole` false) with only
// the newest line of the log (`logged` gives the rest), and without the records of begun files and
// of who became a friend, which only the server needs.
Value written(const Invitation& one, bool whole) {
    Array persons;

    for (const std::string& each : one.use.persons) persons.push_back(Value{each});

    Array log;

    for (auto at = whole || one.log.empty() ? one.log.begin() : one.log.end() - 1; at != one.log.end(); ++at) log.push_back(described(*at));

    Object use{{"files", number(one.use.files)}, {"bytes", number(one.use.bytes)}, {"persons", Value{std::move(persons)}},
               {"failures", number(one.use.failures)}};

    if (one.use.failed) use.push_back(Member{"failed", seconds_of(*one.use.failed)});

    if (whole) {
        Array begun;

        for (const Begun& each : one.use.begun) begun.push_back(Value{Array{Value{each.who}, Value{each.what}}});

        use.push_back(Member{"begun", Value{std::move(begun)}});

        Array befriended;

        for (const std::string& each : one.use.befriended) befriended.push_back(Value{each});

        if (!befriended.empty()) use.push_back(Member{"befriended", Value{std::move(befriended)}});
    }

    return Value{Object{{"id", Value{one.id}},
                        {"name", Value{one.name}},
                        {"scope", Value{scope_of(one.scope)}},
                        {"media", Value{media_of(one.media)}},
                        {"made", seconds_of(one.made)},
                        {"limits", Value{limits_of(one.limits)}},
                        {"use", Value{std::move(use)}},
                        {"paused", Value{one.paused}},
                        {"revoked", Value{one.revoked}},
                        {"alphabet", Value{std::string{named(alphabets, one.alphabet)}}},
                        {"label", Value{one.key.label}},
                        {"log", Value{std::move(log)}},
                        {"friendship", Value{one.friendship}}}};
}

}

// An invitation for storage: everything except the word.
Value described(const Invitation& one) { return written(one, true); }

// An invitation for the talk with twa: what the screen shows, small enough for a frame however long
// the invitation has been in use.
Value summarized(const Invitation& one) { return written(one, false); }

// A page of the invitation's log, oldest first, from line `from` on, with how many lines there are
// in all: at most `log_page` lines, so that a page fits into a frame even with long file names.
Value logged(const Invitation& one, std::size_t from) {
    Array page;

    for (std::size_t at = from; at < one.log.size() && page.size() < log_page; ++at) page.push_back(described(one.log[at]));

    return Value{Object{{"log", Value{std::move(page)}}, {"logged", number(one.log.size())}}};
}

// An invitation from storage or from a conversation, without the word. An entry without an id,
// without a label or with an unknown alphabet is dropped: with half of its data an invitation could
// open something nobody wanted.
std::optional<Invitation> understood(const Value& one) {
    Invitation made;

    made.id = text_of(talcite::json::member(one, "id"));
    made.key.label = text_of(talcite::json::member(one, "label"));

    const std::optional<Alphabet> alphabet = parsed(alphabets, text_of(talcite::json::member(one, "alphabet")));

    if (made.id.empty() || made.key.label.empty() || !alphabet) return std::nullopt;

    made.alphabet = *alphabet;
    made.name = text_of(talcite::json::member(one, "name"));
    made.scope = scope_from(talcite::json::member(one, "scope"));
    made.media = media_from(text_of(talcite::json::member(one, "media")));
    made.made = moment(talcite::json::member(one, "made")).value_or(std::chrono::sys_seconds{});
    made.limits = limits_from(talcite::json::member(one, "limits"));

    if (const Value* use = talcite::json::member(one, "use"); use != nullptr) {
        made.use.files = whole(talcite::json::member(*use, "files")).value_or(0);
        made.use.bytes = whole(talcite::json::member(*use, "bytes")).value_or(0);
        made.use.failures = narrowed(whole(talcite::json::member(*use, "failures")).value_or(0));
        made.use.failed = moment(talcite::json::member(*use, "failed"));

        if (const Value* persons = talcite::json::member(*use, "persons"); persons != nullptr && persons->array() != nullptr)
            for (const Value& each : *persons->array())
                if (each.string() != nullptr) made.use.persons.push_back(*each.string());

        if (const Value* begun = talcite::json::member(*use, "begun"); begun != nullptr && begun->array() != nullptr)
            for (const Value& each : *begun->array()) {
                const Array* pair = each.array();

                if (pair == nullptr || pair->size() != 2) continue;

                Begun one_begun{text_of(&pair->front()), text_of(&pair->back())};

                if (!one_begun.who.empty() && !one_begun.what.empty()) made.use.begun.insert(std::move(one_begun));
            }

        if (const Value* befriended = talcite::json::member(*use, "befriended"); befriended != nullptr && befriended->array() != nullptr)
            for (const Value& each : *befriended->array())
                if (each.string() != nullptr && !each.string()->empty()) made.use.befriended.insert(*each.string());
    }

    const Value* paused = talcite::json::member(one, "paused");
    const Value* revoked = talcite::json::member(one, "revoked");

    const Value* friendship = talcite::json::member(one, "friendship");

    made.paused = paused != nullptr && paused->boolean() != nullptr && *paused->boolean();
    made.revoked = revoked != nullptr && revoked->boolean() != nullptr && *revoked->boolean();
    made.friendship = friendship != nullptr && friendship->boolean() != nullptr && *friendship->boolean();

    if (const Value* log = talcite::json::member(one, "log"); log != nullptr && log->array() != nullptr)
        for (const Value& each : *log->array()) {
            if (each.array() == nullptr || each.array()->size() != 3) continue;

            const std::optional<std::chrono::sys_seconds> when = moment(&(*each.array())[0]);

            if (!when) continue;

            made.log.push_back(Note{*when, text_of(&(*each.array())[1]), text_of(&(*each.array())[2])});
        }

    return made;
}

// A request for an invitation: what twa asks for before the daemon assigns an id and a key.
Value described(const Proposal& one) {
    return Value{Object{{"name", Value{one.name}},
                        {"scope", Value{scope_of(one.scope)}},
                        {"media", Value{media_of(one.media)}},
                        {"limits", Value{limits_of(one.limits)}},
                        {"alphabet", Value{std::string{named(alphabets, one.alphabet)}}},
                        {"friendship", Value{one.friendship}}}};
}

// A request from a conversation. Without a scope (unless it is for friends) or with an unknown
// alphabet it is not a request; without a kinds entry it gets the usual kinds, without an alphabet
// entry letters and digits.
std::optional<Proposal> proposed(const Value& one) {
    Proposal made;

    if (const Value* alphabet = talcite::json::member(one, "alphabet"); alphabet != nullptr) {
        const std::optional<Alphabet> known = parsed(alphabets, text_of(alphabet));

        if (!known) return std::nullopt;

        made.alphabet = *known;
    }

    const Value* friendship = talcite::json::member(one, "friendship");

    made.name = text_of(talcite::json::member(one, "name"));
    made.scope = scope_from(talcite::json::member(one, "scope"));
    made.friendship = friendship != nullptr && friendship->boolean() != nullptr && *friendship->boolean();

    // Only an invitation to friendship may have no scope: by itself it shares nothing.
    if (made.scope.empty() && !made.friendship) return std::nullopt;

    const Value* media = talcite::json::member(one, "media");

    made.media = media != nullptr ? media_from(text_of(media)) : usual_media();
    made.limits = limits_from(talcite::json::member(one, "limits"));

    return made;
}

// The word for a state: what the daemon reports to twa, and the key of its text in the invitations
// window.
std::string_view named(State one) {
    switch (one) {
        case State::active: return "active";
        case State::paused: return "paused";
        case State::revoked: return "revoked";
        case State::expired: return "expired";
        case State::exhausted: return "exhausted";
        case State::stalled: return "stalled";
    }

    return "active";
}

// The invitations from disk. Missing files mean no invitations; so does a broken invitations file,
// because there is no telling what it would refer to. An invitation without its word (the secrets
// file lost, or unreadable on this account) comes back revoked.
talcite::Promise<std::vector<Invitation>> recalled(stdfs::path folder, codecs::Json json) {
    const auto secrets = std::make_shared<talcite::Bytes>();

    return read_or_empty(folder / "secrets.json")
        .then([folder, secrets](talcite::Bytes got) {
            *secrets = std::move(got);

            return read_or_empty(folder / "invitations.json");
        })
        .then([json, secrets](const talcite::Bytes& got) {
            std::vector<Invitation> made;

            if (got.empty()) return made;

            Value all;

            try {
                all = json.decoded(got);
            } catch (const std::exception&) {
                return made;
            }

            const Value* number = talcite::json::member(all, "version");
            const Value* list = talcite::json::member(all, "invitations");

            if (number == nullptr || number->integer() == nullptr || *number->integer() != version || list == nullptr ||
                list->array() == nullptr)
                return made;

            const std::map<std::string, std::string> words = unhidden(json, *secrets);

            for (const Value& each : *list->array()) {
                std::optional<Invitation> one = understood(each);

                if (!one) continue;

                if (const auto word = words.find(one->id); word != words.end()) one->key.word = word->second;

                if (one->key.word.empty()) one->revoked = true;

                made.push_back(std::move(*one));
            }

            return made;
        });
}

// The invitations to disk: first the secrets (readable only by the owner), then the rest. A failure
// of the encoder or of the encryption rejects the promise.
talcite::Promise<void> kept(stdfs::path folder, codecs::Json json, std::vector<Invitation> these) {
    talcite::Bytes open;
    talcite::Bytes secret;

    try {
        Array list;
        std::map<std::string, std::string> words;

        for (const Invitation& one : these) {
            list.push_back(described(one));
            words.emplace(one.id, one.key.word);
        }

        open = encoded(json, Value{Object{{"version", Value{version}}, {"invitations", Value{std::move(list)}}}});
        secret = hidden(json, version, words);
    } catch (...) {
        return talcite::failed<void>(std::current_exception());
    }

    return talcite::fs::make_folder(folder)
        .then([folder, secret = std::move(secret)] { return rewritten(folder / "secrets.json", secret, owner_only); })
        .then([folder, open = std::move(open)] { return rewritten(folder / "invitations.json", open, std::nullopt); });
}

// The daemon's listening port from port.json, or nothing when the file is missing, broken, of
// another version or holds a port outside 1-65535.
talcite::Promise<std::optional<std::uint16_t>> recalled_port(stdfs::path folder, codecs::Json json) {
    return read_or_empty(folder / "port.json").then([json](const talcite::Bytes& got) -> std::optional<std::uint16_t> {
        if (got.empty()) return std::nullopt;

        Value all;

        try {
            all = json.decoded(got);
        } catch (const std::exception&) {
            return std::nullopt;
        }

        const Value* number = talcite::json::member(all, "version");
        const Value* port = talcite::json::member(all, "port");

        if (number == nullptr || number->integer() == nullptr || *number->integer() != version || port == nullptr ||
            port->integer() == nullptr || *port->integer() <= 0 || *port->integer() > 65535)
            return std::nullopt;

        return static_cast<std::uint16_t>(*port->integer());
    });
}

// Saves the daemon's listening port to port.json, so that the next start reuses it.
talcite::Promise<void> kept_port(stdfs::path folder, codecs::Json json, std::uint16_t port) {
    talcite::Bytes made;

    try {
        made = encoded(json, Value{Object{{"version", Value{version}}, {"port", Value{static_cast<std::int64_t>(port)}}}});
    } catch (...) {
        return talcite::failed<void>(std::current_exception());
    }

    return talcite::fs::make_folder(folder).then(
        [folder, made = std::move(made)] { return rewritten(folder / "port.json", made, std::nullopt); });
}

}
