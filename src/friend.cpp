#include "twa/friend.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <map>
#include <memory>
#include <utility>

#include "talcite/base64.hpp"
#include "talcite/digest.hpp"
#include "talcite/fs.hpp"
#include "talcite/random.hpp"
#include "twa/fetch.hpp"
#include "twa/wire.hpp"

#include "keeping.hpp"
#include "text.hpp"
#include "fields.hpp"

// Friends (the core, without the network). One becomes a friend through an invitation that allows
// it, with the consent of both sides: the sharing side agreed by marking it in the invitation, the
// receiving side by asking. In the exchange over the invitation key (CPace) each side contributes
// 32 random bytes, and the shared secret is a hash of both halves and the friendship's id
// (`friend_secret`). From then on the two talk over the path keyed by the secret (`keyed`), with no
// invitation key and no expiry.
//
// The state follows from the facts: a request on its way (`asking`: the key is still there and the
// daemon retries after trouble), consent (`agreed`: there is a shared secret), or a permanent
// refusal (`refused`: with a reason to show).
//
// The fingerprint, for comparing aloud: ten bytes of a hash of the shared secret, written as
// sixteen characters without the letters that are easily confused. Both sides compute it from the
// same secret, so the same fingerprint on both sides means it is the same friendship.
//
// Storage works like downloads: the list in the clear, the secrets and words separately, readable
// by the owner only, and on Windows encrypted with the account's key. A friend without a secret
// (the secrets file was lost) comes back as the refusal "forgotten", to be removed and invited
// again.
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::int64_t version = 1;

constexpr std::size_t id_length = 32;

constexpr std::size_t longest_name = 200;

constexpr std::size_t longest_person = 64;

constexpr std::string_view print_symbols = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

// A moment stored as whole seconds since the epoch, or nothing when `one` is missing or not an integer.
std::optional<std::chrono::sys_seconds> moment(const Value* one) {
    if (one == nullptr || one->integer() == nullptr) return std::nullopt;

    return std::chrono::sys_seconds{std::chrono::seconds{*one->integer()}};
}

// A moment as whole seconds since the epoch, the way it is stored.
Value seconds_of(std::chrono::sys_seconds when) { return Value{static_cast<std::int64_t>(when.time_since_epoch().count())}; }

// Appends `what` preceded by its length as eight big-endian bytes, so that two different splits of
// the same concatenation give different hashes.
void framed(talcite::Bytes& into, const talcite::Bytes& what) {
    const std::uint64_t size = what.size();

    for (int shift = 56; shift >= 0; shift -= 8) into.push_back(static_cast<std::byte>((size >> shift) & 0xff));

    into.insert(into.end(), what.begin(), what.end());
}

// An address typed by the user or sent by the other side, in a single form, as in a download order.
// A malformed address, or text holding more than one, gives nothing.
std::optional<std::string> reach_of(const std::string& one) {
    const std::optional<std::vector<std::string>> parsed = reaches_of(one);

    if (!parsed || parsed->size() != 1) return std::nullopt;

    return parsed->front();
}

// The name under which the friend's shared secret is kept among the secrets.
std::string secret_of(const std::string& id) { return id + "/key"; }

// The name under which the word of the friend's key is kept among the secrets.
std::string word_of(const std::string& id) { return id + "/word"; }

// Byte `index` of the address, as a number.
unsigned at(const talcite::net::Address& one, std::size_t index) {
    return std::to_integer<unsigned>(one.bytes()[index]);
}

// How far the host of an address in its single form (`reach_of`) reaches: a numeric one by
// `span_of`, the name `localhost` and names under it nowhere, other names far.
Span span_of_spelled(const std::string& one) {
    const std::string host = one.substr(0, one.rfind(':'));

    if (host == "localhost" || host.ends_with(".localhost")) return Span::none;

    try {
        return span_of(talcite::net::Address{host, 1});
    } catch (const std::exception&) {
        return Span::far;
    }
}

}

// The state of a friendship, derived from the facts: a refusal wins, then a full-size secret.
Bond bond(const Friend& one) {
    if (!one.refusal.empty()) return Bond::refused;

    if (one.secret.size() == friend_secret_size) return Bond::agreed;

    return Bond::asking;
}

// The state's name as stored and sent.
std::string_view named(Bond one) {
    switch (one) {
        case Bond::asking: return "asking";
        case Bond::agreed: return "agreed";
        case Bond::refused: return "refused";
    }

    return "asking";
}

// A new random friend id: `id_length` lowercase hexadecimal digits.
std::string friend_id() { return hexed(talcite::random(id_length / 2)); }

// Whether `id` looks like an id made by `friend_id`.
bool decent_friend_id(std::string_view id) {
    return id.size() == id_length &&
           std::all_of(id.begin(), id.end(), [](char one) { return (one >= '0' && one <= '9') || (one >= 'a' && one <= 'f'); });
}

// The friendship's label for the beacon and the key agreement context. It lies in a different space
// from invitation labels, because those contain no hyphen.
std::string friend_label(const std::string& id) { return "friend-" + id; }

// The shared secret: SHA-256 of a fixed tag followed by the id and both sides' random halves, each
// framed with its length.
talcite::Bytes friend_secret(const std::string& id, const talcite::Bytes& calling, const talcite::Bytes& answering) {
    talcite::Bytes all = talcite::bytes("twa friend key 1");

    framed(all, talcite::bytes(id));
    framed(all, calling);
    framed(all, answering);

    return talcite::summed(talcite::Sum::sha256, all);
}

// The fingerprint of a shared secret, for comparing aloud: sixteen characters from `print_symbols`
// in four groups of four separated by hyphens.
std::string fingerprint(const talcite::Bytes& key) {
    talcite::Bytes all = talcite::bytes("twa friend print 1");

    framed(all, key);

    const talcite::Bytes sum = talcite::summed(talcite::Sum::sha256, all);

    // Ten bytes are 80 bits: sixteen characters of five bits each.
    std::string made;
    std::uint32_t pending = 0;
    int bits = 0;

    for (std::size_t at = 0; at < 10; ++at) {
        pending = (pending << 8) | static_cast<std::uint32_t>(sum[at]);
        bits += 8;

        while (bits >= 5) {
            bits -= 5;

            if (!made.empty() && made.size() % 5 == 4) made += '-';

            made += print_symbols[(pending >> bits) & 0x1f];
        }
    }

    return made;
}

// A friend's addresses: the newly told ones first, then the earlier ones, without repeats or
// malformed ones, at most `most_friend_reaches`.
std::vector<std::string> remembered(const std::vector<std::string>& before, const std::vector<std::string>& told) {
    std::vector<std::string> made;

    for (const std::vector<std::string>* list : {&told, &before})
        for (const std::string& each : *list) {
            const std::optional<std::string> one = reach_of(each);

            if (!one || std::find(made.begin(), made.end(), *one) != made.end()) continue;

            if (made.size() == most_friend_reaches) return made;

            made.push_back(*one);
        }

    return made;
}

// How far an address reaches. IPv4: private networks and carrier-grade shared addresses
// (100.64.0.0/10, also used by overlay networks such as Tailscale) are near; link-local, loopback
// and zero reach nowhere; the rest is far, reachable from the world. IPv6: unique local addresses
// (fc00::/7) are near; global ones (2000::/3) are far; the rest, including link-local addresses,
// which are useless without the link's scope number on the other side, reach nowhere. An IPv4
// address mapped into IPv6 counts as IPv4.
Span span_of(const talcite::net::Address& given) {
    const talcite::net::Address one = given.unmapped();

    if (one.family() == talcite::net::Family::four) {
        const unsigned a = at(one, 0);
        const unsigned b = at(one, 1);

        if (a == 0 || a == 127 || (a == 169 && b == 254) || a >= 224) return Span::none;

        if (a == 10 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168) || (a == 100 && b >= 64 && b <= 127))
            return Span::near;

        return Span::far;
    }

    if (one.family() == talcite::net::Family::six) {
        const unsigned a = at(one, 0);

        if ((a & 0xfe) == 0xfc) return Span::near;

        if ((a & 0xe0) == 0x20) return Span::far;
    }

    return Span::none;
}

// What the other side says about its own addresses, as far as we take it: malformed ones are
// dropped, and so are those that reach nowhere (loopback, link-local, `localhost`) unless the
// address we really met it at reaches nowhere too, that is it runs on this very computer. Without
// that, a friend could make our daemon call ports inside our own computer.
std::vector<std::string> heeded(const talcite::net::Address& met, const std::vector<std::string>& said) {
    const bool beside = met.held() && span_of(met) == Span::none;

    std::vector<std::string> made;

    for (const std::string& each : said) {
        const std::optional<std::string> one = reach_of(each);

        if (one && (beside || span_of_spelled(*one) != Span::none)) made.push_back(*one);
    }

    return made;
}

// A new friend in the asking state, made when the user asks for a friendship with an invitation's
// key at the given addresses.
Friend asked_for(Key key, std::vector<std::string> reaches, std::string name, std::chrono::sys_seconds now) {
    Friend made;

    made.id = friend_id();
    made.name = std::move(name);
    made.key = std::move(key);
    made.reaches = std::move(reaches);
    made.made = now;

    return made;
}

// A friend as a JSON object for the list, without the secret and the key's word, which are kept
// apart.
Value described(const Friend& one) {
    Array reaches;

    for (const std::string& each : one.reaches) reaches.push_back(Value{each});

    Object made{{"id", Value{one.id}},
                {"name", Value{one.name}},
                {"mine", Value{one.mine}},
                {"label", Value{one.key.label}},
                {"reaches", Value{std::move(reaches)}},
                {"person", Value{one.person}},
                {"made", seconds_of(one.made)},
                {"refusal", Value{one.refusal}},
                {"trouble", Value{one.trouble}}};

    if (one.seen) made.push_back(Member{"seen", seconds_of(*one.seen)});

    return Value{std::move(made)};
}

// A friend read from storage or from the other side, without the secret and the word. An entry
// without a proper id gives nothing; overlong names are cut short.
std::optional<Friend> friend_of(const Value& one) {
    Friend made;

    made.id = text_of(talcite::json::member(one, "id"));

    if (!decent_friend_id(made.id)) return std::nullopt;

    made.name = text_of(talcite::json::member(one, "name")).substr(0, longest_name);
    made.mine = flag_of(talcite::json::member(one, "mine"));
    made.key.label = text_of(talcite::json::member(one, "label"));
    made.person = text_of(talcite::json::member(one, "person")).substr(0, longest_person);
    made.made = moment(talcite::json::member(one, "made")).value_or(std::chrono::sys_seconds{});
    made.seen = moment(talcite::json::member(one, "seen"));
    made.refusal = text_of(talcite::json::member(one, "refusal"));
    made.trouble = text_of(talcite::json::member(one, "trouble"));

    std::vector<std::string> told;

    if (const Value* reaches = talcite::json::member(one, "reaches"); reaches != nullptr && reaches->array() != nullptr)
        for (const Value& each : *reaches->array())
            if (each.string() != nullptr) told.push_back(*each.string());

    made.reaches = remembered({}, told);

    return made;
}

// Reads the friends from `folder`: the list from friends.json and the keys and words from
// friend-secrets.json. A missing or unreadable list, or one of another version, gives no friends;
// duplicate ids are skipped.
talcite::Promise<std::vector<Friend>> recalled_friends(stdfs::path folder, codecs::Json json) {
    const auto secrets = std::make_shared<talcite::Bytes>();

    return read_or_empty(folder / "friend-secrets.json")
        .then([folder, secrets](talcite::Bytes got) {
            *secrets = std::move(got);

            return read_or_empty(folder / "friends.json");
        })
        .then([json, secrets](const talcite::Bytes& got) {
            std::vector<Friend> made;

            Value all;

            try {
                if (!got.empty()) all = json.decoded(got);
            } catch (const std::exception&) {
            }

            const Value* number = talcite::json::member(all, "version");
            const Value* list = talcite::json::member(all, "friends");

            if (number == nullptr || number->integer() == nullptr || *number->integer() != version || list == nullptr ||
                list->array() == nullptr)
                return made;

            const std::map<std::string, std::string> kept = unhidden(json, *secrets);

            for (const Value& each : *list->array()) {
                std::optional<Friend> one = friend_of(each);

                if (!one || std::any_of(made.begin(), made.end(), [&one](const Friend& other) { return other.id == one->id; }))
                    continue;

                if (const auto key = kept.find(secret_of(one->id)); key != kept.end())
                    if (std::optional<talcite::Bytes> bytes = talcite::unbase64(key->second); bytes && bytes->size() == friend_secret_size)
                        one->secret = std::move(*bytes);

                if (const auto word = kept.find(word_of(one->id)); word != kept.end()) one->key.word = word->second;

                // Without a secret and without a word there is neither a friendship nor a request,
                // only an entry to remove.
                if (bond(*one) == Bond::asking && one->key.word.empty()) one->refusal = "forgotten";

                made.push_back(std::move(*one));
            }

            return made;
        });
}

// Writes the friends into `folder`: first the secrets file, readable by the owner only, then the
// list. An encoding failure rejects the promise before anything is written.
talcite::Promise<void> kept_friends(stdfs::path folder, codecs::Json json, std::vector<Friend> these) {
    talcite::Bytes open;
    talcite::Bytes secret;

    try {
        Array list;
        std::map<std::string, std::string> secrets;

        for (const Friend& one : these) {
            list.push_back(described(one));

            if (one.secret.size() == friend_secret_size) secrets.emplace(secret_of(one.id), talcite::base64(one.secret));

            if (!one.key.word.empty()) secrets.emplace(word_of(one.id), one.key.word);
        }

        open = encoded(json, Value{Object{{"version", Value{version}}, {"friends", Value{std::move(list)}}}});
        secret = hidden(json, version, secrets);
    } catch (...) {
        return talcite::failed<void>(std::current_exception());
    }

    return talcite::fs::make_folder(folder)
        .then([folder, secret = std::move(secret)] { return rewritten(folder / "friend-secrets.json", secret, owner_only); })
        .then([folder, open = std::move(open)] { return rewritten(folder / "friends.json", open, std::nullopt); });
}

}
