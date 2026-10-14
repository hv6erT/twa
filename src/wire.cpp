#include "twa/wire.hpp"

#include <algorithm>
#include <exception>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>

#include "talcite/digest.hpp"
#include "talcite/fs.hpp"
#include "talcite/trouble.hpp"
#include "twa/talk.hpp"

#include "den.hpp"
#include "names.hpp"

// Sharing between computers: what both ends must know in the same way.
//
// The exchange starts in the clear: the taker introduces itself with one frame (the versions it
// knows, the invitation's label, the permanent mark of its computer), and the sharer answers with a
// version or a reason for refusing. Only then come the key agreement on the word (taken from the
// `Agreements` seam: CPace in real use, anything in tests) and the encrypted channel. The agreement
// context binds the version and the label.
//
// In the channel every message is an envelope: the length of the head in four bytes, a JSON head and
// a binary body (a piece of a file). The taker asks for the forest (open: the files with size, time
// and kind, each under a number) and for pieces (read: number, starting byte, how many); a piece
// travels in parcels of one mebibyte, each with its SHA-256 in the head, which the taker checks as
// the parcel arrives; what it has intact on resuming is what it wrote and synced to the disk before
// recording it. Files are addressed by the server's number, never by name:
// a name from a stranger is only for showing and arranging, and the taker checks the forest strictly
// (`checked`) before it takes anything from it.
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr std::uint64_t biggest_file = std::uint64_t{1} << 50;

constexpr std::size_t longest_name = 255;

constexpr std::size_t deepest = 32;

// The text with ASCII capitals made lowercase, for comparing names the way Windows does.
std::string lowered(std::string text) {
    for (char& one : text)
        if (one >= 'A' && one <= 'Z') one = static_cast<char>(one - 'A' + 'a');

    return text;
}

// Path parts joined with forward slashes, as a forest spells a path.
std::string joined(const std::vector<std::string>& parts) {
    std::string made;

    for (const std::string& part : parts) {
        if (!made.empty()) made += '/';

        made += part;
    }

    return made;
}

// A path for showing, always with forward slashes, since the taker may run on another system.
std::string slashed(const stdfs::path& relative) {
    std::string made;

    for (const stdfs::path& part : relative) {
        if (!made.empty()) made += '/';

        made += talcite::fs::stored(part);
    }

    return made;
}

// Whether a path part from a stranger is acceptable: not `.` or `..`, not longer than
// `longest_name` bytes, and a name every system can keep as it is (`portable`): on a Windows taker
// NUL.mkv writes into nothing, "a." and "a" become one file, and a question mark makes every
// write fail.
bool decent(const std::string& part) {
    if (part == "." || part == ".." || part.size() > longest_name) return false;

    return shelf::portable(part);
}

// A non-negative JSON integer, or nothing for a missing, non-integer or negative value.
std::optional<std::uint64_t> whole(const Value* one) {
    if (one == nullptr || one->integer() == nullptr || *one->integer() < 0) return std::nullopt;

    return static_cast<std::uint64_t>(*one->integer());
}

// Rejects the whole forest, saying why.
[[noreturn]] void refused(const std::string& why) { throw talcite::Trouble{"The shared forest is malformed: " + why + "."}; }

// Uses the invitation's word as the CPace password, with the context carrying the version and the
// label (`context_of`).
class Paced : public Agreements {
public:
    // Agreements made with the given cipher provider.
    explicit Paced(talcite::Seam<talcite::CipherProvider> cipher) : cipher_(std::move(cipher)) {}

    // A CPace handshake for one side of the exchange.
    [[nodiscard]] std::shared_ptr<talcite::net::Handshake> made(talcite::net::Side side, const std::string& word,
                                                                const std::string& context) const override {
        return talcite::net::cpace(side, talcite::bytes(word), context, cipher_);
    }

private:
    talcite::Seam<talcite::CipherProvider> cipher_;
};

}

// The context of the key agreement: the protocol version and the invitation's label, so that both
// ends agree only when they speak the same version about the same invitation.
std::string context_of(const std::string& label) { return "twa share " + std::to_string(wire_version) + " " + label; }

// The key agreements used outside tests: CPace.
std::shared_ptr<const Agreements> paced(talcite::Seam<talcite::CipherProvider> cipher) {
    return std::make_shared<Paced>(std::move(cipher));
}

// The tag a beacon in the local network looks for: the hash of the context (version and label), not
// the label itself. The beacon does not know them, and a stranger in the network sees only the hash.
// The answer carries the version and the server's port; the asker takes the address from the
// answer's sender.
talcite::Bytes beacon_tag(const std::string& label) {
    return talcite::summed(talcite::Sum::sha256, talcite::bytes(context_of(label)));
}

// The beacon's answer: the protocol version and the server's port, as JSON.
talcite::Bytes beaconed(const codecs::Json& json, std::uint16_t port) {
    return json.encoded(Value{Object{{"version", Value{wire_version}}, {"port", Value{static_cast<std::int64_t>(port)}}}});
}

// The server's port from a beacon's answer, or nothing when the answer is not JSON, speaks another
// version or carries a port outside 1 to 65535.
std::optional<std::uint16_t> unbeaconed(const codecs::Json& json, const talcite::Bytes& payload) {
    Value told;

    try {
        told = json.decoded(payload);
    } catch (const std::exception&) {
        return std::nullopt;
    }

    const Value* version = talcite::json::member(told, "version");
    const Value* port = talcite::json::member(told, "port");

    if (version == nullptr || version->integer() == nullptr || *version->integer() != wire_version || port == nullptr ||
        port->integer() == nullptr || *port->integer() <= 0 || *port->integer() > 65535)
        return std::nullopt;

    return static_cast<std::uint16_t>(*port->integer());
}

// An envelope: the head's length in four bytes (big-endian), the head, the body. The channel limits
// the whole message (four mebibytes), so the head has no separate limit here.
talcite::Bytes enveloped(const codecs::Json& json, const Value& head, const talcite::Bytes& body) {
    const talcite::Bytes told = json.encoded(head);

    const auto much = static_cast<std::uint32_t>(told.size());

    talcite::Bytes made{std::byte(much >> 24), std::byte((much >> 16) & 0xff), std::byte((much >> 8) & 0xff),
                        std::byte(much & 0xff)};

    made.insert(made.end(), told.begin(), told.end());
    made.insert(made.end(), body.begin(), body.end());

    return made;
}

// Opens an envelope. Throws when the message is shorter than its declared head or the head is not a
// JSON object.
Envelope unenveloped(const codecs::Json& json, const talcite::Bytes& message) {
    if (message.size() < 4) throw talcite::Trouble{"The message has no head."};

    std::size_t much = 0;

    for (std::size_t at = 0; at < 4; ++at) much = (much << 8) | std::to_integer<std::size_t>(message[at]);

    if (much > message.size() - 4) throw talcite::Trouble{"The message head is cut."};

    const auto start = message.begin() + 4;

    Envelope made{json.decoded(talcite::Bytes(start, start + static_cast<std::ptrdiff_t>(much))),
                  talcite::Bytes(start + static_cast<std::ptrdiff_t>(much), message.end())};

    if (made.head.object() == nullptr) throw talcite::Trouble{"The message head is not an object."};

    return made;
}

// The forest as the sharer sends it, made into one `checked` accepts on the other side, since one
// file it refuses would make the taker refuse the whole forest. For an invitation the shown path is
// only for showing and arranging (files go by number), so every part of it is spelled the way the
// library spells titles (`spelled`): a name a Windows taker could not keep, "Heat?.mkv" on a Linux
// sharer, goes as "Heat_.mkv" instead of not at all, and paths that would then meet, also where
// case is not told apart, get a number before the extension of their last part. A mailbox compares
// the two sides by path, so its forest must show the disk as it is (`Naming::exact`): there such a
// file is left out rather than renamed, since a renamed copy would come back as a new file. A path
// deeper than the taker accepts, one with a part too long, and one whose kind the spelling changed
// are left out either way. The numbers are given again in order, and the result tells for each file
// sent which file of the given forest it is.
std::vector<std::size_t> sendable(std::vector<Shared>& forest, Naming naming) {
    std::vector<Shared> made;
    std::vector<std::size_t> kept;
    std::set<std::string> seen;

    for (std::size_t at = 0; at < forest.size(); ++at) {
        Shared one = forest[at];

        std::vector<std::string> parts;

        for (const stdfs::path& part : one.shown) {
            const std::string stored = talcite::fs::stored(part);

            parts.push_back(naming == Naming::spelled ? shelf::spelled(stored) : stored);
        }

        if (parts.empty() || parts.size() > deepest) continue;

        if (naming == Naming::exact && seen.contains(lowered(joined(parts)))) continue;

        const std::string last = parts.back();
        const std::size_t dot = last.rfind('.');

        for (int number = 2; seen.contains(lowered(joined(parts))); ++number)
            parts.back() = dot == std::string::npos || dot == 0
                               ? last + " (" + std::to_string(number) + ")"
                               : last.substr(0, dot) + " (" + std::to_string(number) + ")" + last.substr(dot);

        stdfs::path shown;

        for (const std::string& part : parts) shown /= talcite::fs::restored(part);

        const bool fitting = std::all_of(parts.begin(), parts.end(), [](const std::string& part) { return decent(part); });

        if (!fitting || shelf::inside_den(shown) || shelf::media(shown) != one.media) continue;

        seen.insert(lowered(joined(parts)));

        one.shown = std::move(shown);
        one.index = made.size();

        made.push_back(std::move(one));
        kept.push_back(at);
    }

    forest = std::move(made);

    return kept;
}

// The forest as the sharer sends it: for each file its number, slash-separated path, size, change
// time in seconds, media kind and, for a runnable file only, the x flag.
Value described(const std::vector<Shared>& forest) {
    Array made;

    for (const Shared& one : forest) {
        Object each{{"i", Value{static_cast<std::int64_t>(one.index)}},
                    {"path", Value{slashed(one.shown)}},
                    {"size", Value{static_cast<std::int64_t>(one.size)}},
                    {"changed", Value{static_cast<std::int64_t>(one.changed.time_since_epoch().count())}},
                    {"media", Value{std::string{shelf::media_word(one.media)}}}};

        if (one.runnable) each.push_back(Member{"x", Value{true}});

        made.push_back(Value{std::move(each)});
    }

    return Value{std::move(made)};
}

// The sharer's forest, checked before the taker takes anything from it: numbers in order, relative
// paths made of acceptable parts, nothing inside .twa, no repeats (also none that differ only in
// letter case, which Windows does not tell apart), a kind that matches the extension as we judge
// it, and a sane size. A single flaw rejects the whole forest: a sharer that is wrong in one place
// deserves no trust in the others.
std::vector<Shared> checked(const Value& forest, bool gapless) {
    const talcite::json::Array* list = forest.array();

    if (list == nullptr) refused("not a list");

    if (list->size() > widest_forest) refused("too many files");

    std::vector<Shared> made;
    std::set<std::string> seen;

    for (const Value& each : *list) {
        Shared one;

        const std::optional<std::uint64_t> index = whole(talcite::json::member(each, "i"));
        const std::optional<std::uint64_t> size = whole(talcite::json::member(each, "size"));
        const Value* path = talcite::json::member(each, "path");
        const Value* changed = talcite::json::member(each, "changed");
        const Value* media = talcite::json::member(each, "media");

        // A forest from the exchange is numbered consecutively; a stored order from a mailbox keeps
        // only the chosen files, so its numbers grow but with gaps.
        if (!index || (gapless ? *index != made.size() : !made.empty() && *index <= made.back().index)) refused("files out of order");

        if (!size || *size > biggest_file) refused("a size out of range");

        if (path == nullptr || path->string() == nullptr) refused("a file without a path");

        if (changed == nullptr || changed->integer() == nullptr) refused("a file without a time");

        if (media == nullptr || media->string() == nullptr) refused("a file without a kind");

        const std::string& told = *path->string();

        std::size_t parts = 0;

        for (std::size_t at = 0; at <= told.size();) {
            const std::size_t end = std::min(told.find('/', at), told.size());
            const std::string part = told.substr(at, end - at);

            if (!decent(part)) refused("a path part that cannot be a name");

            one.shown /= talcite::fs::restored(part);
            ++parts;
            at = end + 1;
        }

        if (parts > deepest) refused("a path too deep");

        if (shelf::inside_den(one.shown)) refused("a path into .twa");

        const std::optional<shelf::Media> kind = shelf::media_named(*media->string());

        if (!kind || *kind != shelf::media(one.shown)) refused("a kind that does not match the name");

        if (!seen.insert(lowered(told)).second) refused("a path given twice");

        one.index = *index;
        one.size = *size;
        one.changed = std::chrono::sys_seconds{std::chrono::seconds{*changed->integer()}};
        one.media = *kind;

        const Value* runnable = talcite::json::member(each, "x");

        one.runnable = runnable != nullptr && runnable->boolean() != nullptr && *runnable->boolean();

        made.push_back(std::move(one));
    }

    return made;
}

// The bytes as lowercase hexadecimal digits.
std::string hex_of(const talcite::Bytes& bytes) {
    static constexpr char digits[] = "0123456789abcdef";

    std::string made;

    for (const std::byte one : bytes) {
        made += digits[std::to_integer<unsigned>(one) >> 4];
        made += digits[std::to_integer<unsigned>(one) & 15];
    }

    return made;
}

// Reads exactly as many bytes as needed and not one more: after the greeting the encrypted channel
// takes over the same stream, and a byte read too far would be lost from its key agreement.
talcite::Promise<talcite::Bytes> exactly(talcite::net::Stream stream, std::size_t much, talcite::net::Patience patience) {
    if (much == 0) return talcite::ready(talcite::Bytes{});

    return stream.read(much, patience).then([stream, much, patience](talcite::Bytes got) -> talcite::Promise<talcite::Bytes> {
        if (got.empty()) throw talcite::Trouble{"The other side left in the middle of the greeting."};

        if (got.size() == much) return talcite::ready(talcite::Bytes(got));

        return exactly(stream, much - got.size(), patience).then([got](talcite::Bytes rest) {
            talcite::Bytes made = got;

            made.insert(made.end(), rest.begin(), rest.end());

            return made;
        });
    });
}

// Reads one clear greeting frame: its length (at most `widest_greeting`, 4096 bytes) and the JSON.
talcite::Promise<Value> greeted(talcite::net::Stream stream, codecs::Json json, talcite::net::Patience patience) {
    return exactly(stream, 4, patience).then([stream, json, patience](const talcite::Bytes& head) {
        std::size_t much = 0;

        for (const std::byte one : head) much = (much << 8) | std::to_integer<std::size_t>(one);

        if (much == 0 || much > widest_greeting) throw talcite::Trouble{"The greeting is too long."};

        return exactly(stream, much, patience).then([json](const talcite::Bytes& body) { return json.decoded(body); });
    });
}

// Sends one clear greeting frame. An encoding failure comes back as a rejected promise, not as an
// exception.
talcite::Promise<void> greet(talcite::net::Stream stream, const codecs::Json& json, const Value& what,
                             talcite::net::Patience patience) {
    talcite::Bytes made;

    try {
        made = framed(json.encoded(what));
    } catch (...) {
        return talcite::failed<void>(std::current_exception());
    }

    return stream.write(std::move(made), patience);
}

}
