#include "keeping.hpp"

#include <exception>
#include <utility>

#include "talcite/base64.hpp"
#include "talcite/fs.hpp"
#include "talcite/shield.hpp"
#include "twa/rewrite.hpp"

// **Zapis stanu udostępniania.** Każdy plik idzie przez przemianowanie (`Rewrite`), więc przerwany
// zapis zostawia poprzednią wersję; brak pliku to pustka, nie błąd. Słowa kodów leżą osobno, w pliku
// tylko dla właściciela, a tam, gdzie system ma klucz konta (DPAPI na Windows), dodatkowo
// zaszyfrowane nim (`talcite::shielded`). Słowo, którego nie da się odczytać (plik z innego konta,
// popsuty), po prostu wypada — wołający wie, co to znaczy dla jego zapisu.
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

}

talcite::Bytes encoded(const codecs::Json& json, const Value& all) {
    talcite::Bytes made = json.encoded(all);

    made.push_back(std::byte{'\n'});

    return made;
}

talcite::Promise<void> rewritten(stdfs::path where, talcite::Bytes made, std::optional<stdfs::perms> rights) {
    const Rewrite one{std::move(where), Rewrite::Way::automatic, rights};

    return one.open()
        .then([one, made = std::move(made)] { return one.write(made); })
        .then([one] { return one.seal(); })
        .fail([one](const std::exception&) { one.drop(); });
}

talcite::Promise<talcite::Bytes> read_or_empty(stdfs::path where) {
    return talcite::fs::exists(where).then([where](bool there) {
        return there ? talcite::fs::read(where)
                     : talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};
    });
}

talcite::Bytes hidden(const codecs::Json& json, std::int64_t version, const std::map<std::string, std::string>& words) {
    const bool shielding = talcite::shielding();

    Object listed;

    for (const auto& [id, word] : words) {
        const talcite::Bytes plain = talcite::bytes(word);

        listed.push_back(Member{id, Value{talcite::base64(shielding ? talcite::shielded(plain) : plain)}});
    }

    return encoded(json, Value{Object{{"version", Value{version}}, {"shielded", Value{shielding}}, {"words", Value{std::move(listed)}}}});
}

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

// **Znak pochodzenia z sieci** (Mark-of-the-Web, S2d): na Windows strumień `Zone.Identifier` ze
// strefą Internet — Windows ostrzeże przy uruchomieniu, a Defender i SmartScreen wiedzą, skąd plik.
// Na innych systemach takiego znaku nie ma, więc nic.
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
