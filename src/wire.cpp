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

// **Udostępnianie między komputerami — to, co oba końce muszą wiedzieć tak samo** (S1b).
//
// Rozmowa zaczyna się jawnie: biorący przedstawia się jedną ramką (wersje, które zna, etykieta
// zaproszenia, stały znak swojego komputera), udostępniający odpowiada wersją albo powodem odmowy.
// Dopiero potem uzgodnienie klucza na słowie — droga ze szwu `Agreements`, w rozmowie CPace, w próbach
// cokolwiek — i kanał szyfrowany. Kontekst uzgodnienia wiąże wersję i etykietę.
//
// W kanale każda wiadomość to koperta: długość nagłówka w czterech bajtach, nagłówek JSON i treść
// binarna (kawałek pliku). Biorący pyta o las (`open`: pliki z rozmiarem, czasem i rodzajem, każdy
// pod numerem) i o kawałki (`read`: numer, od którego bajtu, ile); kawałek idzie paczkami po
// mebibajcie, każda z SHA-256 w nagłówku, żeby biorący przy wznawianiu wiedział, co ma dobre.
// Pliki adresuje numer serwera, nigdy nazwa — nazwa od obcego służy tylko do pokazania i ułożenia,
// a biorący sprawdza las twardo (`checked`), zanim cokolwiek z niego weźmie.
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

std::string lowered(std::string text) {
    for (char& one : text)
        if (one >= 'A' && one <= 'Z') one = static_cast<char>(one - 'A' + 'a');

    return text;
}

// Ścieżka do pokazania zawsze z ukośnikiem — biorący może stać na innym systemie.
std::string slashed(const stdfs::path& relative) {
    std::string made;

    for (const stdfs::path& part : relative) {
        if (!made.empty()) made += '/';

        made += talcite::fs::stored(part);
    }

    return made;
}

// Część ścieżki od obcego: niepusta, nie `.` ani `..`, bez ukośników obu rodzajów, dwukropka
// i znaków sterujących (żaden z nich nie przeżyje drogi na dysk Windows), nie za długa.
bool decent(const std::string& part) {
    if (part.empty() || part == "." || part == ".." || part.size() > longest_name) return false;

    return std::none_of(part.begin(), part.end(), [](char one) {
        const auto code = static_cast<unsigned char>(one);

        return code < 0x20 || code == 0x7f || one == '/' || one == '\\' || one == ':';
    });
}

std::optional<std::uint64_t> whole(const Value* one) {
    if (one == nullptr || one->integer() == nullptr || *one->integer() < 0) return std::nullopt;

    return static_cast<std::uint64_t>(*one->integer());
}

[[noreturn]] void refused(const std::string& why) { throw talcite::Trouble{"The shared forest is malformed: " + why + "."}; }

// Słowo zaproszenia jako hasło CPace, kontekst z wersją i etykietą (`context_of`).
class Paced : public Agreements {
public:
    explicit Paced(talcite::Seam<talcite::CipherProvider> cipher) : cipher_(std::move(cipher)) {}

    [[nodiscard]] std::shared_ptr<talcite::net::Handshake> made(talcite::net::Side side, const std::string& word,
                                                                const std::string& context) const override {
        return talcite::net::cpace(side, talcite::bytes(word), context, cipher_);
    }

private:
    talcite::Seam<talcite::CipherProvider> cipher_;
};

}

std::string context_of(const std::string& label) { return "twa share " + std::to_string(wire_version) + " " + label; }

std::shared_ptr<const Agreements> paced(talcite::Seam<talcite::CipherProvider> cipher) {
    return std::make_shared<Paced>(std::move(cipher));
}

// Majak w sieci lokalnej: znacznik to skrót kontekstu (wersja i etykieta), nie sama etykieta —
// majak ich nie zna, a obcy w sieci widzi tylko skrót. Odpowiedź: wersja i port serwera; adres
// pytający bierze z nadawcy odpowiedzi.
talcite::Bytes beacon_tag(const std::string& label) {
    return talcite::summed(talcite::Sum::sha256, talcite::bytes(context_of(label)));
}

talcite::Bytes beaconed(const codecs::Json& json, std::uint16_t port) {
    return json.encoded(Value{Object{{"version", Value{wire_version}}, {"port", Value{static_cast<std::int64_t>(port)}}}});
}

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

// Koperta: długość nagłówka w czterech bajtach, nagłówek, treść. Całość ogranicza kanał (cztery
// mebibajty), więc nagłówek nie ma tu osobnej granicy poza tą.
talcite::Bytes enveloped(const codecs::Json& json, const Value& head, const talcite::Bytes& body) {
    const talcite::Bytes told = json.encoded(head);

    const auto much = static_cast<std::uint32_t>(told.size());

    talcite::Bytes made{std::byte(much >> 24), std::byte((much >> 16) & 0xff), std::byte((much >> 8) & 0xff),
                        std::byte(much & 0xff)};

    made.insert(made.end(), told.begin(), told.end());
    made.insert(made.end(), body.begin(), body.end());

    return made;
}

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

// Las od udostępniającego, sprawdzony, zanim biorący cokolwiek z niego weźmie: numery po kolei,
// ścieżki względne z przyzwoitych części, bez `.twa`, bez powtórzeń (także różniących się samą
// wielkością liter — Windows ich nie rozróżni), rodzaj zgodny z rozszerzeniem liczonym u nas,
// rozmiar w granicach rozsądku. Jedna wada odrzuca cały las: udostępniający, który się myli w
// jednym miejscu, nie zasługuje na zaufanie w pozostałych.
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

        // Las z rozmowy ma numery po kolei; zapisane zlecenie ze skrzynki trzyma tylko wybrane pliki,
        // więc numery rosną, ale z przerwami.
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

std::string hex_of(const talcite::Bytes& bytes) {
    static constexpr char digits[] = "0123456789abcdef";

    std::string made;

    for (const std::byte one : bytes) {
        made += digits[std::to_integer<unsigned>(one) >> 4];
        made += digits[std::to_integer<unsigned>(one) & 15];
    }

    return made;
}

// Dokładnie tyle bajtów, ile trzeba — ani jednego więcej: po przywitaniu ten sam strumień bierze
// kanał szyfrowany, a bajt przeczytany za daleko przepadłby mu z uzgodnienia.
talcite::Promise<talcite::Bytes> exactly(talcite::net::Stream stream, std::size_t much, talcite::net::Patience patience) {
    if (much == 0) return talcite::Promise<talcite::Bytes>{[](auto resolve, auto) { resolve(talcite::Bytes{}); }};

    return stream.read(much, patience).then([stream, much, patience](talcite::Bytes got) -> talcite::Promise<talcite::Bytes> {
        if (got.empty()) throw talcite::Trouble{"The other side left in the middle of the greeting."};

        if (got.size() == much) return talcite::Promise<talcite::Bytes>{[got](auto resolve, auto) { resolve(got); }};

        return exactly(stream, much - got.size(), patience).then([got](talcite::Bytes rest) {
            talcite::Bytes made = got;

            made.insert(made.end(), rest.begin(), rest.end());

            return made;
        });
    });
}

// Jedna jawna ramka przywitania: długość, najwyżej cztery kilobajty, i JSON.
talcite::Promise<Value> greeted(talcite::net::Stream stream, codecs::Json json, talcite::net::Patience patience) {
    return exactly(stream, 4, patience).then([stream, json, patience](const talcite::Bytes& head) {
        std::size_t much = 0;

        for (const std::byte one : head) much = (much << 8) | std::to_integer<std::size_t>(one);

        if (much == 0 || much > widest_greeting) throw talcite::Trouble{"The greeting is too long."};

        return exactly(stream, much, patience).then([json](const talcite::Bytes& body) { return json.decoded(body); });
    });
}

talcite::Promise<void> greet(talcite::net::Stream stream, const codecs::Json& json, const Value& what,
                             talcite::net::Patience patience) {
    talcite::Bytes made;

    try {
        made = framed(json.encoded(what));
    } catch (...) {
        return talcite::Promise<void>{[why = std::current_exception()](auto, auto reject) { reject(why); }};
    }

    return stream.write(std::move(made), patience);
}

}
