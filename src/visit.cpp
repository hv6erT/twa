#include "twa/visit.hpp"

#include <algorithm>
#include <exception>
#include <optional>
#include <utility>

#include "talcite/base64.hpp"
#include "talcite/beacon.hpp"
#include "talcite/channel.hpp"
#include "talcite/digest.hpp"
#include "talcite/json.hpp"
#include "talcite/stream.hpp"
#include "talcite/trouble.hpp"
#include "twa/friend.hpp"

// **Biorący** (S1b): rozmowa z udostępniającym po jego stronie. Przywitanie jawne — wersje, etykieta,
// znak tego komputera — odpowiedź albo odmowa z powodem (`Refused`), potem uzgodnienie klucza na
// słowie; złe słowo to odmowa `denied`. W kanale jedno pytanie naraz: las (`opened`, sprawdzony
// twardo przez `checked`) i kawałki (`read`): paczki po kolei, każda z miejscem, numerem pliku
// i SHA-256 zgodnymi z tym, o co pytano, a całość dokładnie tak długa, jak wynika z lasu.
//
// **Znajomy** (S2c) przychodzi tą samą drogą, tylko w przywitaniu zamiast etykiety niesie znak
// przyjaźni, a klucz uzgadnia drogą z długim kluczem (`called`). W rozmowie na zaproszeniu biorący
// może poprosić o znajomość (`befriend`) — wraca druga połowa klucza i adresy udostępniającego.
//
// `Refused` to jedyny własny wyjątek w twa i niesie to, po co jest: powód odmowy do pokazania
// (nieznane, wygasłe, wyczerpane, wstrzymane, odwołane, za dużo prób, za dużo osób, złe słowo,
// zmieniony plik). Zerwana rozmowa i krzywa odpowiedź to zwykłe `talcite::Trouble`.
namespace twa::share {

namespace {

using talcite::json::Array;
using talcite::json::Object;
using talcite::json::Value;

constexpr talcite::net::Patience joining_patience{10'000};
constexpr talcite::net::Patience greeting_patience{10'000};
constexpr talcite::net::Patience shaking_patience{20'000};
constexpr talcite::net::Patience answer_patience{60'000};

std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

Value listed(const std::vector<std::string>& these) {
    Array made;

    for (const std::string& one : these) made.push_back(Value{one});

    return Value{std::move(made)};
}

// Nasz port serwera (gdy jest) i adresy — druga strona doda do nich adres, z którego przyszliśmy.
void told(Object& head, const Bearings& ours) {
    if (ours.port) head.push_back(talcite::json::Member{"port", Value{static_cast<std::int64_t>(*ours.port)}});

    head.push_back(talcite::json::Member{"reaches", listed(ours.reaches)});
}

std::vector<std::string> texts_of(const Value* list) {
    std::vector<std::string> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const Value& one : *list->array())
        if (one.string() != nullptr) made.push_back(*one.string());

    return made;
}

// Przywitanie, odpowiedź i uzgodnienie klucza: wspólne dla zaproszenia i znajomego. Nieudane
// uzgodnienie po przyjętym przywitaniu to złe słowo albo zły klucz — `denied`.
talcite::Promise<talcite::net::Channel> joined(talcite::net::Address where, Value hello,
                                               std::shared_ptr<talcite::net::Handshake> shaking,
                                               talcite::Seam<talcite::CipherProvider> cipher, codecs::Json json) {
    return talcite::net::Stream::connect(std::move(where), joining_patience)
        .then([json, hello = std::move(hello), shaking, cipher](talcite::net::Stream stream) {
            return greet(stream, json, hello, greeting_patience)
                .then([stream, json] { return greeted(stream, json, greeting_patience); })
                .then([stream, shaking, cipher](const Value& answer) {
                    if (const Value* why = talcite::json::member(answer, "refused"); why != nullptr) throw Refused{text_of(why)};

                    const Value* version = talcite::json::member(answer, "version");

                    if (version == nullptr || version->integer() == nullptr || *version->integer() != wire_version)
                        throw Refused{"version"};

                    talcite::Promise<talcite::net::Channel> opening =
                        talcite::net::Channel::opened(stream, shaking, cipher, shaking_patience);

                    return talcite::Promise<void>::all_settled(opening).then([opening]() mutable {
                        try {
                            return opening.await();
                        } catch (const std::exception&) {
                            throw Refused{"denied"};
                        }
                    });
                });
        });
}

}

Refused::Refused(std::string reason) : std::runtime_error("Refused: " + reason), reason_(std::move(reason)) {}

// Zaproszenie bez adresu: pytanie majaka w tej sieci o etykietę. Odpowiedź daje port serwera,
// a adres — nadawca odpowiedzi. Odpowiedź spoza kształtu wypada; ten sam adres raz.
talcite::Promise<std::vector<talcite::net::Address>> nearby(std::string label, std::uint16_t beacon, codecs::Json json,
                                                            talcite::net::Patience patience,
                                                            std::vector<talcite::net::Address> to) {
    return talcite::net::Beacon::sought(beacon, beacon_tag(label), patience, std::move(to))
        .then([json](const std::vector<talcite::net::Sighting>& seen) {
            std::vector<talcite::net::Address> made;

            for (const talcite::net::Sighting& one : seen) {
                const std::optional<std::uint16_t> port = unbeaconed(json, one.payload);

                if (!port) continue;

                talcite::net::Address where = one.from;

                where.port(*port);

                if (std::find(made.begin(), made.end(), where) == made.end()) made.push_back(where);
            }

            return made;
        });
}

struct Visit::Held {
    talcite::net::Channel channel;
    codecs::Json json;
    std::int64_t numbered = 0;
    std::optional<std::vector<Shared>> forest;

    Held(talcite::net::Channel given, codecs::Json coder) : channel(std::move(given)), json(std::move(coder)) {}

    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;

    ~Held() { channel.close(); }

    // Odpowiedź na pytanie numer `number`: koperta z tym numerem; odmowa i błąd od razu jako wyjątek.
    Envelope answered(const talcite::Bytes& message, std::int64_t number) const {
        Envelope made = unenveloped(json, message);

        const Value* echo = talcite::json::member(made.head, "n");

        if (echo == nullptr || echo->integer() == nullptr || *echo->integer() != number)
            throw talcite::Trouble{"The answer belongs to another question."};

        if (const Value* why = talcite::json::member(made.head, "refused"); why != nullptr) throw Refused{text_of(why)};

        if (const Value* why = talcite::json::member(made.head, "error"); why != nullptr)
            throw talcite::Trouble{"The other side did not understand: " + text_of(why) + "."};

        return made;
    }

    static talcite::Promise<Value> asked(std::shared_ptr<Held> self, Object head);

    static talcite::Promise<talcite::Bytes> packets(std::shared_ptr<Held> self, std::int64_t number, std::uint64_t index,
                                                    std::uint64_t at, std::uint64_t end, talcite::Bytes made) {
        return self->channel.receive(answer_patience)
            .then([self, number, index, at, end, made = std::move(made)](const talcite::Bytes& message) mutable
                      -> talcite::Promise<talcite::Bytes> {
                Envelope letter = self->answered(message, number);

                if (const Value* finished = talcite::json::member(letter.head, "done"); finished != nullptr) {
                    if (at != end) throw talcite::Trouble{"The piece ended too early."};

                    return talcite::Promise<talcite::Bytes>{[made = std::move(made)](auto resolve, auto) mutable {
                        resolve(std::move(made));
                    }};
                }

                const Value* told_index = talcite::json::member(letter.head, "i");
                const Value* told_at = talcite::json::member(letter.head, "at");

                if (told_index == nullptr || told_index->integer() == nullptr ||
                    static_cast<std::uint64_t>(*told_index->integer()) != index || told_at == nullptr ||
                    told_at->integer() == nullptr || *told_at->integer() < 0 || static_cast<std::uint64_t>(*told_at->integer()) != at)
                    throw talcite::Trouble{"A packet came out of place."};

                if (letter.body.empty() || letter.body.size() > packet_size || letter.body.size() > end - at)
                    throw talcite::Trouble{"A packet has the wrong size."};

                if (text_of(talcite::json::member(letter.head, "sha256")) != hex_of(talcite::summed(talcite::Sum::sha256, letter.body)))
                    throw talcite::Trouble{"A packet does not match its sum."};

                const std::uint64_t next = at + letter.body.size();

                made.insert(made.end(), letter.body.begin(), letter.body.end());

                return packets(self, number, index, next, end, std::move(made));
            });
    }
};

talcite::Promise<Visit> Visit::made(talcite::net::Address where, Code code, std::string person,
                                    std::shared_ptr<const Agreements> agreements,
                                    talcite::Seam<talcite::CipherProvider> cipher, codecs::Json json) {
    if (!agreements) return talcite::Promise<Visit>{[](auto, auto reject) { reject("A visit needs a way to agree on a key."); }};

    Value hello{Object{{"versions", Value{Array{Value{wire_version}, Value{wire_version}}}},
                       {"label", Value{code.label}},
                       {"person", Value{std::move(person)}}}};

    return joined(std::move(where), std::move(hello),
                  agreements->made(talcite::net::Side::calling, code.word, context_of(code.label)), cipher, json)
        .then([json](talcite::net::Channel channel) { return Visit{std::make_shared<Held>(std::move(channel), json)}; });
}

talcite::Promise<Visit> Visit::called(talcite::net::Address where, Kin kin, std::string person,
                                      talcite::Seam<talcite::CipherProvider> cipher, codecs::Json json) {
    Value hello{Object{{"versions", Value{Array{Value{wire_version}, Value{wire_version}}}},
                       {"friend", Value{kin.id}},
                       {"person", Value{std::move(person)}}}};

    std::shared_ptr<talcite::net::Handshake> shaking =
        talcite::net::keyed(talcite::net::Side::calling, std::move(kin.key), context_of(friend_label(kin.id)), cipher);

    return joined(std::move(where), std::move(hello), std::move(shaking), cipher, json)
        .then([json](talcite::net::Channel channel) { return Visit{std::make_shared<Held>(std::move(channel), json)}; });
}

// Las zaproszenia albo — u znajomego — las jego skrzynki.
talcite::Promise<std::vector<Shared>> Visit::opened(std::optional<std::string> box) const {
    const std::shared_ptr<Held> self = held_;

    if (!self) return talcite::Promise<std::vector<Shared>>{[](auto, auto reject) { reject("The visit is closed."); }};

    Object head{{"ask", Value{"open"}}};

    if (box) head.push_back(talcite::json::Member{"box", Value{*box}});

    return Held::asked(self, std::move(head)).then([self](const Value& head) {
            const Value* forest = talcite::json::member(head, "forest");

            if (forest == nullptr) throw talcite::Trouble{"The answer has no forest."};

            std::vector<Shared> made = checked(*forest);

            self->forest = made;

            return made;
        });
}

// Kawałek pliku: od `from`, najwyżej `much` bajtów (i najwyżej osiem mebibajtów naraz). Długość
// wynika z lasu, więc najpierw `opened`.
talcite::Promise<talcite::Bytes> Visit::read(std::uint64_t index, std::uint64_t from, std::uint64_t much) const {
    const std::shared_ptr<Held> self = held_;

    if (!self) return talcite::Promise<talcite::Bytes>{[](auto, auto reject) { reject("The visit is closed."); }};

    if (!self->forest || index >= self->forest->size() || from > (*self->forest)[index].size || much == 0)
        return talcite::Promise<talcite::Bytes>{[](auto, auto reject) { reject("Nothing like that to read."); }};

    const std::uint64_t end = std::min((*self->forest)[index].size, from + std::min<std::uint64_t>(much, widest_read));
    const std::int64_t number = ++self->numbered;

    const Value ask{Object{{"n", Value{number}},
                           {"ask", Value{"read"}},
                           {"i", Value{static_cast<std::int64_t>(index)}},
                           {"from", Value{static_cast<std::int64_t>(from)}},
                           {"much", Value{static_cast<std::int64_t>(much)}}}};

    return self->channel.send(enveloped(self->json, ask), answer_patience).then([self, number, index, from, end] {
        return Held::packets(self, number, index, from, end, {});
    });
}

// Pytanie z jedną odpowiedzią: koperta z numerem, odpowiedź z tym numerem albo wyjątek.
talcite::Promise<Value> Visit::Held::asked(std::shared_ptr<Held> self, Object head) {
    const std::int64_t number = ++self->numbered;

    head.push_back(talcite::json::Member{"n", Value{number}});

    return self->channel.send(enveloped(self->json, Value{std::move(head)}), answer_patience)
        .then([self] { return self->channel.receive(answer_patience); })
        .then([self, number](const talcite::Bytes& message) { return self->answered(message, number).head; });
}

// Prośba o znajomość: znak przyjaźni, nasza połowa klucza i adresy; wraca połowa drugiej strony.
talcite::Promise<Befriended> Visit::befriend(std::string id, talcite::Bytes half, Bearings ours) const {
    const std::shared_ptr<Held> self = held_;

    if (!self) return talcite::Promise<Befriended>{[](auto, auto reject) { reject("The visit is closed."); }};

    Object head{{"ask", Value{"befriend"}}, {"id", Value{std::move(id)}}, {"half", Value{talcite::base64(half)}}};

    told(head, ours);

    return Held::asked(self, std::move(head))
        .then([](const Value& head) {
            std::optional<talcite::Bytes> half = talcite::unbase64(text_of(talcite::json::member(head, "half")));

            if (!half || half->size() != friend_key_size) throw talcite::Trouble{"The other half of the key is missing."};

            return Befriended{std::move(*half), texts_of(talcite::json::member(head, "reaches"))};
        });
}

talcite::Promise<std::vector<std::string>> Visit::pinged(Bearings ours) const {
    const std::shared_ptr<Held> self = held_;

    if (!self) return talcite::Promise<std::vector<std::string>>{[](auto, auto reject) { reject("The visit is closed."); }};

    Object head{{"ask", Value{"ping"}}};

    told(head, ours);

    return Held::asked(self, std::move(head)).then([](const Value& head) {
        return texts_of(talcite::json::member(head, "reaches"));
    });
}

talcite::Promise<void> Visit::unfriend() const {
    const std::shared_ptr<Held> self = held_;

    if (!self) return talcite::Promise<void>{[](auto, auto reject) { reject("The visit is closed."); }};

    return Held::asked(self, Object{{"ask", Value{"unfriend"}}}).then([](const Value&) {});
}

// Pytanie spoza zwykłych (skrzynki znajomego): odpowiedź albo odmowa jako wyjątek.
talcite::Promise<Value> Visit::asked(Object head) const {
    const std::shared_ptr<Held> self = held_;

    if (!self) return talcite::Promise<Value>{[](auto, auto reject) { reject("The visit is closed."); }};

    return Held::asked(self, std::move(head));
}

void Visit::close() {
    if (!held_) return;

    // Zamknięty kanał udostępniający słyszy od razu i kończy sesję — pożegnanie nie jest potrzebne.
    held_->channel.close();
    held_.reset();
}

}
