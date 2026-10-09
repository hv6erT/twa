#include "twa/friend.hpp"

#include <algorithm>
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

// **Znajomi** (S2c, rdzeń bez sieci). Znajomym zostaje się przez zaproszenie, które na to pozwala,
// i za zgodą obu stron: udostępniający zgodził się, zaznaczając to w zaproszeniu, biorący — prosząc.
// W rozmowie na kodzie zaproszenia (CPace) każda strona dokłada 32 losowe bajty, a klucz przyjaźni
// to skrót obu połówek i znaku przyjaźni (`friend_key`). Od tej chwili rozmowa idzie drogą
// z długim kluczem (`keyed`), bez kodu i bez ważności.
//
// **Stan z faktów**: prośba w drodze (`asking` — kod jeszcze jest, demon ponawia po kłopocie),
// zgoda (`agreed` — jest klucz) albo odmowa na stałe (`refused` — z powodem do pokazania).
//
// **Odcisk** do porównania na głos: dziesięć bajtów skrótu klucza w szesnastu znakach bez liter,
// które się mylą. Obie strony liczą go z tego samego klucza, więc ten sam odcisk po obu stronach
// znaczy, że to ta sama przyjaźń.
//
// **Zapis** jak pobrania: wykaz jawnie, a klucze i słowa osobno, tylko dla właściciela, na Windows
// zaszyfrowane kluczem konta. Znajomy bez klucza (plik sekretów zgubiony) wraca jako odmowa
// `forgotten` — do usunięcia i ponownego zaproszenia.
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

std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

bool flag_of(const Value* one) { return one != nullptr && one->boolean() != nullptr && *one->boolean(); }

std::optional<std::chrono::sys_seconds> moment(const Value* one) {
    if (one == nullptr || one->integer() == nullptr) return std::nullopt;

    return std::chrono::sys_seconds{std::chrono::seconds{*one->integer()}};
}

Value seconds_of(std::chrono::sys_seconds when) { return Value{static_cast<std::int64_t>(when.time_since_epoch().count())}; }

// Napis z długością przed nim — dwa różne podziały tej samej sklejki dają różne skróty.
void framed(talcite::Bytes& into, const talcite::Bytes& what) {
    const std::uint64_t size = what.size();

    for (int shift = 56; shift >= 0; shift -= 8) into.push_back(static_cast<std::byte>((size >> shift) & 0xff));

    into.insert(into.end(), what.begin(), what.end());
}

// Adres od człowieka albo od drugiej strony w jednej postaci, jak w zleceniu; krzywy wypada.
std::optional<std::string> reach_of(const std::string& one) {
    const std::optional<std::vector<std::string>> parsed = reaches_of(one);

    if (!parsed || parsed->size() != 1) return std::nullopt;

    return parsed->front();
}

std::string secret_of(const std::string& id) { return id + "/key"; }

std::string word_of(const std::string& id) { return id + "/word"; }

}

Bond bond(const Friend& one) {
    if (!one.refusal.empty()) return Bond::refused;

    if (one.key.size() == friend_key_size) return Bond::agreed;

    return Bond::asking;
}

std::string_view named(Bond one) {
    switch (one) {
        case Bond::asking: return "asking";
        case Bond::agreed: return "agreed";
        case Bond::refused: return "refused";
    }

    return "asking";
}

std::string friend_id() { return hex_of(talcite::random(id_length / 2)); }

bool decent_friend_id(std::string_view id) {
    return id.size() == id_length &&
           std::all_of(id.begin(), id.end(), [](char one) { return (one >= '0' && one <= '9') || (one >= 'a' && one <= 'f'); });
}

// Etykieta przyjaźni dla majaka i kontekstu uzgodnienia: inna przestrzeń niż etykiety zaproszeń,
// bo te nie mają kreski.
std::string friend_label(const std::string& id) { return "friend-" + id; }

talcite::Bytes friend_key(const std::string& id, const talcite::Bytes& calling, const talcite::Bytes& answering) {
    talcite::Bytes all = talcite::bytes("twa friend key 1");

    framed(all, talcite::bytes(id));
    framed(all, calling);
    framed(all, answering);

    return talcite::summed(talcite::Sum::sha256, all);
}

std::string fingerprint(const talcite::Bytes& key) {
    talcite::Bytes all = talcite::bytes("twa friend print 1");

    framed(all, key);

    const talcite::Bytes sum = talcite::summed(talcite::Sum::sha256, all);

    // Dziesięć bajtów to 80 bitów — szesnaście znaków po pięć bitów.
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

// Adresy znajomego: świeże z przodu, bez powtórek i krzywych, najwyżej `most_friend_reaches`.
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

Friend asked_for(Code code, std::vector<std::string> reaches, std::string name, std::chrono::sys_seconds now) {
    Friend made;

    made.id = friend_id();
    made.name = std::move(name);
    made.code = std::move(code);
    made.reaches = std::move(reaches);
    made.made = now;

    return made;
}

Value described(const Friend& one) {
    Array reaches;

    for (const std::string& each : one.reaches) reaches.push_back(Value{each});

    Object made{{"id", Value{one.id}},
                {"name", Value{one.name}},
                {"mine", Value{one.mine}},
                {"label", Value{one.code.label}},
                {"reaches", Value{std::move(reaches)}},
                {"person", Value{one.person}},
                {"made", seconds_of(one.made)},
                {"refusal", Value{one.refusal}},
                {"trouble", Value{one.trouble}}};

    if (one.seen) made.push_back(Member{"seen", seconds_of(*one.seen)});

    return Value{std::move(made)};
}

// Znajomy z zapisu albo z rozmowy, bez klucza i słowa. Wpis bez porządnego znaku wypada.
std::optional<Friend> friend_of(const Value& one) {
    Friend made;

    made.id = text_of(talcite::json::member(one, "id"));

    if (!decent_friend_id(made.id)) return std::nullopt;

    made.name = text_of(talcite::json::member(one, "name")).substr(0, longest_name);
    made.mine = flag_of(talcite::json::member(one, "mine"));
    made.code.label = text_of(talcite::json::member(one, "label"));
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
                    if (std::optional<talcite::Bytes> bytes = talcite::unbase64(key->second); bytes && bytes->size() == friend_key_size)
                        one->key = std::move(*bytes);

                if (const auto word = kept.find(word_of(one->id)); word != kept.end()) one->code.word = word->second;

                // Bez klucza i bez słowa nie ma ani przyjaźni, ani prośby — tylko wpis do usunięcia.
                if (bond(*one) == Bond::asking && one->code.word.empty()) one->refusal = "forgotten";

                made.push_back(std::move(*one));
            }

            return made;
        });
}

talcite::Promise<void> kept_friends(stdfs::path folder, codecs::Json json, std::vector<Friend> these) {
    talcite::Bytes open;
    talcite::Bytes secret;

    try {
        Array list;
        std::map<std::string, std::string> secrets;

        for (const Friend& one : these) {
            list.push_back(described(one));

            if (one.key.size() == friend_key_size) secrets.emplace(secret_of(one.id), talcite::base64(one.key));

            if (!one.code.word.empty()) secrets.emplace(word_of(one.id), one.code.word);
        }

        open = encoded(json, Value{Object{{"version", Value{version}}, {"friends", Value{std::move(list)}}}});
        secret = hidden(json, version, secrets);
    } catch (...) {
        return talcite::Promise<void>{[why = std::current_exception()](auto, auto reject) { reject(why); }};
    }

    return talcite::fs::make_folder(folder)
        .then([folder, secret = std::move(secret)] { return rewritten(folder / "friend-secrets.json", secret, owner_only); })
        .then([folder, open = std::move(open)] { return rewritten(folder / "friends.json", open, std::nullopt); });
}

}
