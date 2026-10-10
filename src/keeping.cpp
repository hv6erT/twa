#include "keeping.hpp"

#include <exception>
#include <utility>

#include "talcite/base64.hpp"
#include "talcite/fs.hpp"
#include "talcite/shield.hpp"
#include "twa/rewrite.hpp"

// Writing the sharing state to disk, shared by invitations and downloads. Every file goes through a
// rename (`Rewrite`), so an interrupted write leaves the previous version; a missing file reads as
// empty, not as an error. Code words live apart, in a file only the owner can read, and where the
// system has an account key (DPAPI on Windows) they are also encrypted with it (`talcite::shielded`).
// A word that cannot be read (a file from another account, a damaged one) is simply dropped; the
// caller knows what that means for its own record.
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

}

// The JSON text of a whole sharing record, ending with a newline.
talcite::Bytes encoded(const codecs::Json& json, const Value& all) {
    talcite::Bytes made = json.encoded(all);

    made.push_back(std::byte{'\n'});

    return made;
}

// Replaces the file at `where` with `made` through a `Rewrite`, giving it `rights` if set. On failure
// the temporary file is dropped and the old file stays.
talcite::Promise<void> rewritten(stdfs::path where, talcite::Bytes made, std::optional<stdfs::perms> rights) {
    const Rewrite one{std::move(where), Rewrite::Way::automatic, rights};

    return one.open()
        .then([one, made = std::move(made)] { return one.write(made); })
        .then([one] { return one.seal(); })
        .fail([one](const std::exception&) { one.drop(); });
}

// The contents of the file at `where`, or no bytes when the file does not exist.
talcite::Promise<talcite::Bytes> read_or_empty(stdfs::path where) {
    return talcite::fs::exists(where).then([where](bool there) {
        return there ? talcite::fs::read(where)
                     : talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};
    });
}

// The code-word file: each word in base64, encrypted with the account key when the system has one;
// `shielded` records whether it was, so that reading knows what to undo.
talcite::Bytes hidden(const codecs::Json& json, std::int64_t version, const std::map<std::string, std::string>& words) {
    const bool shielding = talcite::shielding();

    Object listed;

    for (const auto& [id, word] : words) {
        const talcite::Bytes plain = talcite::bytes(word);

        listed.push_back(Member{id, Value{talcite::base64(shielding ? talcite::shielded(plain) : plain)}});
    }

    return encoded(json, Value{Object{{"version", Value{version}}, {"shielded", Value{shielding}}, {"words", Value{std::move(listed)}}}});
}

// Reads back what `hidden` wrote. A file that is not JSON gives no words; a word that is not base64
// or cannot be decrypted is left out.
std::map<std::string, std::string> unhidden(const codecs::Json& json, const talcite::Bytes& got) {
    std::map<std::string, std::string> made;

    Value all;

    try {
        all = json.decoded(got);
    } catch (const std::exception&) {
        return made;
    }

    const Value* words = talcite::json::member(all, "words");
    const Value* shield = talcite::json::member(all, "shielded");
    const bool shielded = shield != nullptr && shield->boolean() != nullptr && *shield->boolean();

    if (words == nullptr || words->object() == nullptr) return made;

    for (const Member& one : *words->object()) {
        std::optional<talcite::Bytes> kept = one.value.string() != nullptr ? talcite::unbase64(*one.value.string()) : std::nullopt;

        try {
            if (kept && shielded) kept = talcite::unshielded(*kept);
        } catch (const std::exception&) {
            kept.reset();
        }

        if (kept) made.emplace(one.name, talcite::text(*kept));
    }

    return made;
}

// Marks a file that came from someone else as downloaded from the Internet (Mark-of-the-Web). On
// Windows this is the Zone.Identifier stream with the Internet zone: Windows warns when the file is
// run, and Defender and SmartScreen know where it came from. It never fails: a disk without streams
// (FAT, a network share) just does not get the mark. Other systems have no such mark, so nothing
// happens there.
talcite::Promise<void> zoned(stdfs::path where) {
#ifdef _WIN32
    stdfs::path stream = std::move(where);

    stream += L":Zone.Identifier";

    talcite::Promise<void> marking = talcite::fs::open(stream, talcite::fs::Mode::truncate).then([](talcite::fs::File file) {
        return file.write(0, talcite::bytes("[ZoneTransfer]\r\nZoneId=3\r\n")).then([file](std::size_t) mutable { file.close(); });
    });

    return talcite::Promise<void>::all_settled(marking);
#else
    static_cast<void>(where);

    return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
#endif
}

}
