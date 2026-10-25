#include "twa/fetch.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <exception>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <utility>

#include "talcite/address.hpp"
#include "talcite/fs.hpp"
#include "talcite/random.hpp"
#include "twa/box.hpp"

#include "den.hpp"
#include "keeping.hpp"

// A download from an invitation: the receiving side, the core without the network. An order
// remembers the key (label and word), the addresses the user gave (empty means look for the other
// side with a beacon in this network), the library it is meant for, and the forest from the sharing
// side, file by file with how many bytes have been verified so far; a resume starts from there, also
// after the computer restarts.
//
// Where it lies before it reaches the library: `.twa/fetched/<id>` in the library, under the paths
// from the forest (strictly checked, `checked`). Not `.twa/incoming`: leftovers older than a day are
// cleaned up there, and a download can take longer. Only a drop in puts the thing into the library,
// with its own layout and its own NFO, once the user confirms it.
//
// The stage comes from facts, as in an invitation: cancelled by the user, done, refused for good (a
// wrong key; an invitation revoked, expired, used up or unknown), paused, waiting. A passing
// refusal (paused on the sharing side, too many tries, too many people, a broken network) stays as
// a trouble and does not change the stage; the daemon tries again.
//
// From a friend's box (`pulled`): the same download, only with the shared secret (`kin`) instead
// of a key, the box's forest (`box`) instead of the invitation's, and only the chosen files from
// it (`only`). There is no word, so nothing to forget.
//
// The word lives only as long as it is needed: a finished order zeroes it, and the record keeps the
// words apart, as invitations do (readable only by the owner, on Windows encrypted with the account
// key).
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::int64_t version = 1;

constexpr std::size_t most_reaches = 16;

constexpr std::size_t longest_host = 253;

constexpr std::size_t person_length = 16;

// The string in a JSON value, or an empty one when the value is missing or not a string.
std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

// Whether a JSON value is the boolean true; anything else counts as false.
bool flag_of(const Value* one) { return one != nullptr && one->boolean() != nullptr && *one->boolean(); }

// A non-negative JSON integer, or nothing.
std::optional<std::uint64_t> whole(const Value* one) {
    if (one == nullptr || one->integer() == nullptr || *one->integer() < 0) return std::nullopt;

    return static_cast<std::uint64_t>(*one->integer());
}

// Whether this is a host name as in DNS: letters, digits, dots and hyphens, labels of 1 to 63
// characters with no hyphen at either end, 253 characters at most.
bool named_host(std::string_view host) {
    if (host.empty() || host.size() > longest_host) return false;

    std::size_t at = 0;

    while (at <= host.size()) {
        const std::size_t end = std::min(host.find('.', at), host.size());
        const std::string_view part = host.substr(at, end - at);

        if (part.empty() || part.size() > 63 || part.front() == '-' || part.back() == '-') return false;

        for (const char one : part)
            if (!(std::isalnum(static_cast<unsigned char>(one)) != 0 || one == '-')) return false;

        at = end + 1;
    }

    return true;
}

// One address with a port: `[IPv6]:port`, `IPv4:port` or `name:port`, the port from 1 to 65535.
// The result has a single form: a numeric address as `Address::spelled` writes it, a name in lower
// case. Nothing when the text is none of these.
std::optional<std::string> reach_of(std::string_view one) {
    std::string_view host;
    std::string_view port;

    if (one.starts_with('[')) {
        const std::size_t close = one.find(']');

        if (close == std::string_view::npos || close + 1 >= one.size() || one[close + 1] != ':') return std::nullopt;

        host = one.substr(0, close + 1);
        port = one.substr(close + 2);
    } else {
        const std::size_t colon = one.rfind(':');

        if (colon == std::string_view::npos || one.find(':') != colon) return std::nullopt;

        host = one.substr(0, colon);
        port = one.substr(colon + 1);
    }

    if (port.empty() || port.size() > 5 || !std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; }))
        return std::nullopt;

    const int number = std::stoi(std::string{port});

    if (number < 1 || number > 65535) return std::nullopt;

    try {
        const talcite::net::Address numeric{host, static_cast<std::uint16_t>(number)};

        return numeric.spelled();
    } catch (const std::exception&) {
    }

    if (!named_host(host)) return std::nullopt;

    std::string lowered{host};

    for (char& each : lowered) each = static_cast<char>(std::tolower(static_cast<unsigned char>(each)));

    return lowered + ":" + std::string{port};
}

// The chosen files of a box download as JSON, in the stored form of paths.
Value only_of(const std::vector<stdfs::path>& only) {
    Array made;

    for (const stdfs::path& each : only) made.push_back(Value{talcite::fs::stored(each)});

    return Value{std::move(made)};
}

// The files of an order as JSON: the forest and, beside it, the verified bytes of each file.
Value described_files(const std::vector<Wanted>& files) {
    std::vector<Shared> forest;
    Array verified;

    for (const Wanted& one : files) {
        forest.push_back(one.shared);
        verified.push_back(Value{static_cast<std::int64_t>(one.verified)});
    }

    return Value{Object{{"forest", described(forest)}, {"verified", Value{std::move(verified)}}}};
}

// Reads back what `described_files` wrote. Nothing when the forest fails the check, the two lists
// differ in length, or a file claims more verified bytes than its size.
std::optional<std::vector<Wanted>> files_of(const Value* one) {
    if (one == nullptr) return std::nullopt;

    const Value* forest = talcite::json::member(*one, "forest");
    const Value* verified = talcite::json::member(*one, "verified");

    if (forest == nullptr || verified == nullptr || verified->array() == nullptr) return std::nullopt;

    std::vector<Shared> listed;

    try {
        listed = checked(*forest, false);
    } catch (const std::exception&) {
        return std::nullopt;
    }

    if (listed.size() != verified->array()->size()) return std::nullopt;

    std::vector<Wanted> made;

    for (std::size_t at = 0; at < listed.size(); ++at) {
        const std::optional<std::uint64_t> done = whole(&(*verified->array())[at]);

        if (!done || *done > listed[at].size) return std::nullopt;

        made.push_back(Wanted{listed[at], *done});
    }

    return made;
}

// Overwrites the word with zeros before emptying it, so that it does not linger in memory.
void wiped(std::string& word) {
    word.assign(word.size(), '\0');
    word.clear();
}

}

// The addresses the user typed, separated by commas, spaces, semicolons or line breaks, each in its
// single form and without repeats. Nothing when one of them is not an address or there are more
// than 16.
std::optional<std::vector<std::string>> reaches_of(std::string_view said) {
    std::vector<std::string> made;

    std::size_t at = 0;

    while (at < said.size()) {
        const std::size_t end = std::min(said.find_first_of(", ;\t\r\n", at), said.size());
        const std::string_view one = said.substr(at, end - at);

        at = end + 1;

        if (one.empty()) continue;

        const std::optional<std::string> reach = reach_of(one);

        if (!reach) return std::nullopt;

        if (std::find(made.begin(), made.end(), *reach) == made.end()) made.push_back(*reach);

        if (made.size() > most_reaches) return std::nullopt;
    }

    return made;
}

// What a message with an invitation holds (the key window's Copy, pasted into Accept or Add a
// friend): the first word that is a key, and every word that is an address with its port, in order
// and without repeats. Words are split at spaces, commas and semicolons, and lose the punctuation
// around them (a full stop at the end of the sentence, quotes, brackets but those of an IPv6 host).
// The words of the sentence itself mean nothing here, so a message in any language is read the
// same.
Handed handed(std::string_view message) {
    Handed made;

    constexpr std::string_view around = ".:\"'()<>";

    // „ “ ” « » ’ in UTF-8.
    constexpr std::array<std::string_view, 6> quotes{"\xe2\x80\x9e", "\xe2\x80\x9c", "\xe2\x80\x9d",
                                                     "\xc2\xab",     "\xc2\xbb",     "\xe2\x80\x99"};

    const auto trimmed = [&](std::string_view& word) {
        for (const std::string_view one : quotes) {
            if (word.starts_with(one)) {
                word.remove_prefix(one.size());

                return true;
            }

            if (word.ends_with(one)) {
                word.remove_suffix(one.size());

                return true;
            }
        }

        if (!word.empty() && around.find(word.back()) != std::string_view::npos) {
            word.remove_suffix(1);

            return true;
        }

        if (!word.empty() && around.find(word.front()) != std::string_view::npos) {
            word.remove_prefix(1);

            return true;
        }

        return false;
    };

    std::size_t at = 0;

    while (at < message.size()) {
        const std::size_t end = std::min(message.find_first_of(" ,;\t\r\n", at), message.size());

        std::string_view word = message.substr(at, end - at);

        at = end + 1;

        while (trimmed(word)) {
        }

        if (word.empty()) continue;

        if (!made.key)
            if (std::optional<Key> key = heard(word)) {
                made.key = std::move(key);

                continue;
            }

        if (const std::optional<std::string> reach = reach_of(word))
            if (std::find(made.reaches.begin(), made.reaches.end(), *reach) == made.reaches.end()) made.reaches.push_back(*reach);
    }

    return made;
}

// A new order for a download from an invitation key, with a fresh random id.
Fetch ordered(Key key, std::vector<std::string> reaches, stdfs::path library, std::chrono::sys_seconds now) {
    Fetch made;

    made.id = hex_of(talcite::random(8));
    made.key = std::move(key);
    made.reaches = std::move(reaches);
    made.library = std::move(library);
    made.made = now;

    return made;
}

// A new order for a download from a friend's box, limited to `only` when that is not empty.
Fetch pulled(std::string kin, std::string box, std::vector<std::string> reaches, stdfs::path here, std::vector<stdfs::path> only,
             std::chrono::sys_seconds now) {
    Fetch made;

    made.id = hex_of(talcite::random(8));
    made.kin = std::move(kin);
    made.box = std::move(box);
    made.reaches = std::move(reaches);
    made.library = std::move(here);
    made.only = std::move(only);
    made.made = now;

    return made;
}

// The stage of an order from its facts, in this precedence: cancelled, done, failed, paused, waiting.
Stage stage(const Fetch& one) {
    if (one.cancelled) return Stage::cancelled;

    if (one.done) return Stage::done;

    if (!one.refusal.empty()) return Stage::failed;

    if (one.paused) return Stage::paused;

    return Stage::waiting;
}

// The name of a stage, as twa and the record spell it.
std::string_view named(Stage one) {
    switch (one) {
        case Stage::waiting: return "waiting";
        case Stage::paused: return "paused";
        case Stage::done: return "done";
        case Stage::failed: return "failed";
        case Stage::cancelled: return "cancelled";
    }

    return "waiting";
}

// Whether a refusal is for good, so that trying again is pointless.
bool lasting(std::string_view refusal) {
    static const std::set<std::string_view> these{"unknown", "revoked", "expired", "exhausted", "denied", "version", "bad", "no-friendship"};

    return these.contains(refusal);
}

// How many bytes of the order have been verified so far.
std::uint64_t fetched_bytes(const Fetch& one) {
    std::uint64_t made = 0;

    for (const Wanted& each : one.files) made += each.verified;

    return made;
}

// How many bytes the whole order has.
std::uint64_t wanted_bytes(const Fetch& one) {
    std::uint64_t made = 0;

    for (const Wanted& each : one.files) made += each.shared.size;

    return made;
}

// The folder an order downloads into. From a friend's box it goes to the box's staging folder
// (`staging_of`), where the box's drop in picks it up; otherwise to `.twa/fetched/<id>`.
stdfs::path fetching_in(const Fetch& one) {
    if (!one.box.empty()) return staging_in(one.library, one.box);

    return shelf::den_of(one.library) / "fetched" / talcite::fs::from_string(one.id);
}

// A new forest (a resume, a change at the source): a file that is the same in path, size, time and
// kind keeps what has been verified; every other file starts from zero. The number does not count:
// it is only the file's place in the sharer's list, which one file added in front shifts, while the
// bytes on disk lie under the path. The old files are found by path through a map, so that a forest
// of twenty thousand does not compare every file with every other. A box download keeps only the
// chosen files.
void relisted(Fetch& one, const std::vector<Shared>& forest) {
    const std::set<stdfs::path> chosen(one.only.begin(), one.only.end());

    std::map<stdfs::path, const Wanted*> known;

    for (const Wanted& each : one.files) known.emplace(each.shared.shown, &each);

    std::vector<Wanted> made;

    made.reserve(forest.size());

    for (const Shared& each : forest) {
        if (!chosen.empty() && !chosen.contains(each.shown)) continue;

        std::uint64_t kept = 0;

        if (const auto found = known.find(each.shown); found != known.end()) {
            Shared renumbered = found->second->shared;

            renumbered.index = each.index;

            if (renumbered == each) kept = found->second->verified;
        }

        made.push_back(Wanted{each, kept});
    }

    one.files = std::move(made);
    one.listed = true;
}

// Marks the order done, clears its trouble and zeroes its word.
void finished(Fetch& one) {
    one.done = true;
    one.trouble.clear();

    wiped(one.key.word);
}

// An order as JSON for the record, without the word.
Value described(const Fetch& one) {
    Array reaches;

    for (const std::string& each : one.reaches) reaches.push_back(Value{each});

    return Value{Object{{"id", Value{one.id}},
                        {"label", Value{one.key.label}},
                        {"reaches", Value{std::move(reaches)}},
                        {"library", Value{talcite::fs::stored(one.library)}},
                        {"made", Value{static_cast<std::int64_t>(one.made.time_since_epoch().count())}},
                        {"files", described_files(one.files)},
                        {"listed", Value{one.listed}},
                        {"paused", Value{one.paused}},
                        {"cancelled", Value{one.cancelled}},
                        {"done", Value{one.done}},
                        {"refusal", Value{one.refusal}},
                        {"trouble", Value{one.trouble}},
                        {"friend", Value{one.kin}},
                        {"box", Value{one.box}},
                        {"only", only_of(one.only)}}};
}

// An order read from the record, without the word. Without an id, a label (or, from a box, a
// friend and a box) or a library, or with a malformed forest or addresses, it is dropped whole.
std::optional<Fetch> fetch_of(const Value& one) {
    Fetch made;

    made.id = text_of(talcite::json::member(one, "id"));
    made.key.label = text_of(talcite::json::member(one, "label"));

    const std::string library = text_of(talcite::json::member(one, "library"));
    const Value* reaches = talcite::json::member(one, "reaches");
    const std::optional<std::uint64_t> when = whole(talcite::json::member(one, "made"));
    const std::optional<std::vector<Wanted>> files = files_of(talcite::json::member(one, "files"));

    made.kin = text_of(talcite::json::member(one, "friend"));
    made.box = text_of(talcite::json::member(one, "box"));

    // An order from a key has a label; one from a box has a friend and a box.
    const bool coded = made.kin.empty() && made.box.empty();

    if (made.id.empty() || (coded ? made.key.label.empty() : made.kin.empty() || made.box.empty()) || library.empty() ||
        reaches == nullptr || reaches->array() == nullptr || !when || !files)
        return std::nullopt;

    if (const Value* only = talcite::json::member(one, "only"); only != nullptr && only->array() != nullptr)
        for (const Value& each : *only->array())
            if (each.string() != nullptr) made.only.push_back(talcite::fs::restored(*each.string()));

    for (const Value& each : *reaches->array()) {
        const std::optional<std::string> reach = reach_of(text_of(&each));

        if (!reach) return std::nullopt;

        made.reaches.push_back(*reach);
    }

    made.library = talcite::fs::from_string(library);
    made.made = std::chrono::sys_seconds{std::chrono::seconds{static_cast<std::int64_t>(*when)}};
    made.files = *files;
    made.listed = flag_of(talcite::json::member(one, "listed"));
    made.paused = flag_of(talcite::json::member(one, "paused"));
    made.cancelled = flag_of(talcite::json::member(one, "cancelled"));
    made.done = flag_of(talcite::json::member(one, "done"));
    made.refusal = text_of(talcite::json::member(one, "refusal"));
    made.trouble = text_of(talcite::json::member(one, "trouble"));

    return made;
}

// The orders from disk. This computer's mark (for the sharing side it is the "person") is made on
// the first read and stays forever. An order from a key without its word that is neither done nor
// cancelled has no way to finish, so it comes back with the refusal `forgotten`. A record of another
// version reads as no orders.
talcite::Promise<Fetches> recalled_fetches(stdfs::path folder, codecs::Json json) {
    const auto secrets = std::make_shared<talcite::Bytes>();

    return read_or_empty(folder / "fetch-secrets.json")
        .then([folder, secrets](talcite::Bytes got) {
            *secrets = std::move(got);

            return read_or_empty(folder / "fetches.json");
        })
        .then([json, secrets](const talcite::Bytes& got) {
            Fetches made;

            Value all;

            try {
                if (!got.empty()) all = json.decoded(got);
            } catch (const std::exception&) {
            }

            const Value* number = talcite::json::member(all, "version");
            const Value* list = talcite::json::member(all, "fetches");

            made.person = text_of(talcite::json::member(all, "person"));

            const bool fitting = made.person.size() == person_length &&
                                 std::all_of(made.person.begin(), made.person.end(), [](char one) {
                                     return (one >= '0' && one <= '9') || (one >= 'a' && one <= 'f');
                                 });

            if (!fitting) made.person = hex_of(talcite::random(person_length / 2));

            if (number == nullptr || number->integer() == nullptr || *number->integer() != version || list == nullptr ||
                list->array() == nullptr)
                return made;

            const std::map<std::string, std::string> words = unhidden(json, *secrets);

            for (const Value& each : *list->array()) {
                std::optional<Fetch> one = fetch_of(each);

                if (!one) continue;

                if (const auto word = words.find(one->id); word != words.end()) one->key.word = word->second;

                if (one->kin.empty() && one->key.word.empty() && !one->done && !one->cancelled && one->refusal.empty())
                    one->refusal = "forgotten";

                made.all.push_back(std::move(*one));
            }

            return made;
        });
}

// Writes the orders to disk: the words first, into the owner-only secrets file, then the record.
// An order that cannot be encoded rejects the promise before anything is written.
talcite::Promise<void> kept_fetches(stdfs::path folder, codecs::Json json, Fetches these) {
    talcite::Bytes open;
    talcite::Bytes secret;

    try {
        Array list;
        std::map<std::string, std::string> words;

        for (const Fetch& one : these.all) {
            list.push_back(described(one));

            if (!one.key.word.empty()) words.emplace(one.id, one.key.word);
        }

        open = encoded(json, Value{Object{{"version", Value{version}},
                                          {"person", Value{these.person}},
                                          {"fetches", Value{std::move(list)}}}});
        secret = hidden(json, version, words);
    } catch (...) {
        return talcite::failed<void>(std::current_exception());
    }

    return talcite::fs::make_folder(folder)
        .then([folder, secret = std::move(secret)] { return rewritten(folder / "fetch-secrets.json", secret, owner_only); })
        .then([folder, open = std::move(open)] { return rewritten(folder / "fetches.json", open, std::nullopt); });
}

}
