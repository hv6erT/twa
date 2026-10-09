#include "serving.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include "talcite/base64.hpp"
#include "talcite/channel.hpp"
#include "talcite/digest.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/listener.hpp"
#include "talcite/random.hpp"
#include "talcite/time.hpp"
#include "talcite/trouble.hpp"
#include "twa/mailbox.hpp"

// **Serwer udostępniania w demonie** (S1b). Słucha na porcie TCP i obsługuje biorących: jawne
// przywitanie (wersja, etykieta, znak komputera), stan zaproszenia i osoby, uzgodnienie klucza na
// słowie, potem pytania w kanale szyfrowanym — las (`open`) i kawałki plików (`read`).
//
// **Każdy krok na pętli demona.** Gniazdo i dysk kończą się w puli, a stan zaproszeń zmienia tylko
// wątek pętli — ciąg dalszy każdego kroku wraca więc przez `on(loop)`, a sesja trzyma swój bieżący
// ciąg (`working`), który odkłada ten sam wątek pętli, zanim pętla ruszy dalej.
//
// **Stan sprawdzany przy każdej paczce.** Odwołanie, wstrzymanie, wygaśnięcie i wyczerpanie działają
// od razu, także na trwające pobieranie — następna paczka już nie pójdzie. Nieudane uzgodnienie to
// nieudana próba zaproszenia (`failed`), więc pięć prób w dziesięć minut wstrzymuje etykietę.
//
// **Pliki tylko z lasu.** Las liczy się raz na sesję, z zakresu zaproszenia: zwykłe pliki, bez
// dowiązań (przejście przez katalog za nie nie schodzi), bez `.twa`, bez kopii w toku, tylko rodzaje
// z zaproszenia. Biorący prosi o plik numerem; przed kawałkiem sprawdzamy, że plik ma ten sam rozmiar
// i czas co w lesie — zmieniony to odmowa, bo kawałki starej i nowej treści nie złożą się w nic.
//
// Granica prędkości zaproszenia (bajty na sekundę) to przerwa po każdej paczce, w jednej sesji.
//
// **Znajomi** (S2c). W rozmowie na zaproszeniu, które na to pozwala, biorący może poprosić
// o znajomość (`befriend`): każda strona dokłada połowę klucza przyjaźni, a udostępniający zapisuje
// znajomego pod nazwą zaproszenia. Znajomy przychodzi potem z samym znakiem przyjaźni w przywitaniu
// i uzgadnia klucz drogą z długim kluczem (`keyed`); w kanale mówi, gdzie go szukać (`ping`), albo
// kończy znajomość (`unfriend`). Nieudane uzgodnienie znajomego to tylko koniec rozmowy — długiego
// klucza nie da się zgadywać, więc nie ma czego liczyć.
//
// **Skrzynki ze znajomym** (S2d) idą tą samą rozmową: propozycja (`box`), zgoda (`box-agreed`),
// zamknięcie (`box-closed`), wiadomość „mam coś nowego" (`news`), a dla strony, do której płynie —
// las skrzynki (`open` ze znakiem skrzynki) i kawałki (`read`) bez granic zaproszenia. Las tylko ze
// skrzynki zgodzonej z tym znajomym i tylko w kierunku, w którym płynie — skrzynka odbiorcza nic
// nie daje.
namespace twa::share {

namespace {

namespace stdfs = std::filesystem;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

constexpr talcite::net::Patience greeting_patience{10'000};
constexpr talcite::net::Patience shaking_patience{20'000};
constexpr talcite::net::Patience idle_patience{300'000};
constexpr talcite::net::Patience sending_patience{60'000};

constexpr std::size_t most_visitors = 16;

constexpr std::size_t longest_person = 64;

std::chrono::sys_seconds now() { return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()); }

std::string text_of(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

std::optional<std::uint64_t> whole(const Value* one) {
    if (one == nullptr || one->integer() == nullptr || *one->integer() < 0) return std::nullopt;

    return static_cast<std::uint64_t>(*one->integer());
}

// Znak komputera biorącego: litery, cyfry i kreski, nie za długi — trafia do dziennika.
bool decent_person(const std::string& one) {
    return !one.empty() && one.size() <= longest_person && std::all_of(one.begin(), one.end(), [](char each) {
        return (each >= 'a' && each <= 'z') || (each >= 'A' && each <= 'Z') || (each >= '0' && each <= '9') || each == '-';
    });
}

std::string_view word_of(Verdict one) {
    switch (one) {
        case Verdict::granted: return "granted";
        case Verdict::paused: return "paused";
        case Verdict::revoked: return "revoked";
        case Verdict::expired: return "expired";
        case Verdict::exhausted: return "exhausted";
        case Verdict::stalled: return "stalled";
        case Verdict::crowded: return "crowded";
    }

    return "revoked";
}

talcite::Promise<void> done() {
    return talcite::Promise<void>{[](auto resolve, auto) { resolve(); }};
}

talcite::Promise<bool> stop() {
    return talcite::Promise<bool>{[](auto resolve, auto) { resolve(false); }};
}

// Nazwa do pokazania dla jednego korzenia zakresu: jego własna nazwa, a przy powtórce — z numerem.
stdfs::path named_root(const stdfs::path& root, std::set<std::string>& taken) {
    const stdfs::path base = root.filename().empty() ? root.parent_path().filename() : root.filename();

    stdfs::path made = base;

    for (int number = 2; !taken.insert(talcite::fs::stored(made)).second; ++number)
        made = stdfs::path{talcite::fs::stored(base) + " (" + std::to_string(number) + ")"};

    return made;
}

talcite::Promise<std::vector<Placed>> gathered(std::vector<stdfs::path> scope, std::vector<shelf::Media> media,
                                               std::size_t at, std::vector<Placed> made, std::set<std::string> taken) {
    if (at == scope.size())
        return talcite::Promise<std::vector<Placed>>{[made = std::move(made)](auto resolve, auto) mutable { resolve(std::move(made)); }};

    const stdfs::path root = scope[at];

    return talcite::fs::entry(root).then(
        [scope = std::move(scope), media, at, made = std::move(made), taken = std::move(taken), root](
            talcite::fs::Entry one) mutable -> talcite::Promise<std::vector<Placed>> {
            const stdfs::path shown_root = named_root(root, taken);

            // Plik wprost w zakresie.
            if (one.kind == talcite::fs::Kind::file) {
                if (std::find(media.begin(), media.end(), shelf::media(root)) != media.end())
                    made.push_back(Placed{Shared{made.size(), shown_root, one.size, one.modified, shelf::media(root)}, root});

                return gathered(std::move(scope), std::move(media), at + 1, std::move(made), std::move(taken));
            }

            if (one.reach != talcite::fs::Kind::folder)
                return gathered(std::move(scope), std::move(media), at + 1, std::move(made), std::move(taken));

            return mail::listed(root, media).then(
                [scope = std::move(scope), media, at, made = std::move(made), taken = std::move(taken), root,
                 shown_root](const mail::Listing& found) mutable {
                    for (const auto& [relative, file] : found) {
                        if (made.size() >= widest_forest) break;

                        made.push_back(Placed{Shared{made.size(), shown_root / relative, file.stamp.size, file.stamp.changed,
                                                     shelf::media(relative)},
                                              root / relative});
                    }

                    return gathered(std::move(scope), std::move(media), at + 1, std::move(made), std::move(taken));
                });
        });
}

std::vector<std::string> texts_of(const Value* list) {
    std::vector<std::string> made;

    if (list == nullptr || list->array() == nullptr) return made;

    for (const Value& one : *list->array())
        if (one.string() != nullptr) made.push_back(*one.string());

    return made;
}

Value listed(const std::vector<std::string>& these) {
    Array made;

    for (const std::string& one : these) made.push_back(Value{one});

    return Value{std::move(made)};
}

// Gdzie szukać znajomego: adres, z którego naprawdę przyszedł, z portem jego serwera (port, z którego
// dzwoni, jest chwilowy), a za nim to, co sam mówi o swoich adresach.
std::vector<std::string> told_by(const talcite::net::Address& peer, const Value& head) {
    std::vector<std::string> made;

    const Value* port = talcite::json::member(head, "port");

    if (port != nullptr && port->integer() != nullptr && *port->integer() > 0 && *port->integer() <= 65535 && peer.held()) {
        talcite::net::Address there = peer.unmapped();

        there.port(static_cast<std::uint16_t>(*port->integer()));
        made.push_back(there.spelled());
    }

    for (std::string& one : texts_of(talcite::json::member(head, "reaches"))) made.push_back(std::move(one));

    return made;
}

// Las skrzynki: jej pliki pod ścieżkami względem jej korzenia, z rodzajem i znakiem uruchamialnego.
talcite::Promise<std::vector<Placed>> boxed_forest(stdfs::path here, std::vector<shelf::Media> media) {
    return mail::listed(here, media).then([here](const mail::Listing& found) {
        std::vector<Placed> made;

        for (const auto& [relative, file] : found) {
            if (made.size() >= widest_forest) break;

            Shared one{made.size(), relative, file.stamp.size, file.stamp.changed, shelf::media(relative)};

            one.runnable = file.runnable;
            made.push_back(Placed{std::move(one), here / relative});
        }

        return made;
    });
}

struct Visitor {
    talcite::net::Stream stream;
    talcite::net::Channel channel;
    std::string id;
    std::string kin;
    std::string box;
    std::string person;
    std::optional<std::vector<Placed>> forest;
    std::optional<talcite::Promise<void>> working;
};

}

// Las zaproszenia: korzenie zakresu po kolei, każdy pod swoją nazwą; najwyżej `widest_forest` plików.
// Korzeń, którego nie ma albo który nie jest ani plikiem, ani katalogiem, nic nie wnosi.
talcite::Promise<std::vector<Placed>> forested(std::vector<stdfs::path> scope, std::vector<shelf::Media> media) {
    return gathered(std::move(scope), std::move(media), 0, {}, {});
}

struct Server::Held : std::enable_shared_from_this<Server::Held> {
    Keeper& keeper;
    Serving how;
    codecs::Json json;
    talcite::Loop& loop;

    talcite::net::Listener gate;
    talcite::net::Address mine;
    std::map<int, std::shared_ptr<Visitor>> visitors;
    int numbered = 0;
    std::optional<talcite::Promise<void>> accepting;
    bool closed = false;

    Held(Keeper& given, Serving serving, codecs::Json coder, talcite::Loop& on)
        : keeper(given), how(std::move(serving)), json(std::move(coder)), loop(on) {}

    std::shared_ptr<Visitor> visitor(int number) {
        const auto found = visitors.find(number);

        return found == visitors.end() ? nullptr : found->second;
    }

    void accepted() {
        const std::weak_ptr<Held> weak = weak_from_this();

        talcite::Promise<void> next = gate.accept(talcite::net::Patience{0})
                                          .on(loop)
                                          .then([weak](talcite::net::Stream one) {
                                              const std::shared_ptr<Held> self = weak.lock();

                                              if (!self || self->closed) return;

                                              self->welcomed(std::move(one));
                                              self->accepted();
                                          })
                                          .fail([](const std::exception&) {});

        accepting.emplace(next);
        next.start();
    }

    void dropped(int number) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return;

        one->channel.close();
        one->stream.close();
        visitors.erase(number);
    }

    // Krok sesji: ciąg, który kończy się na pętli, a jego porażka zamyka sesję.
    void stepped(int number, talcite::Promise<void> step) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return;

        const std::weak_ptr<Held> weak = weak_from_this();

        talcite::Promise<void> next = step.on(loop).fail([weak, number](const std::exception&) {
            if (const std::shared_ptr<Held> self = weak.lock()) self->dropped(number);
        });

        one->working.emplace(next);
        next.start();
    }

    void welcomed(talcite::net::Stream stream) {
        if (visitors.size() >= most_visitors) {
            stream.close();

            return;
        }

        const int number = ++numbered;

        visitors.emplace(number, std::make_shared<Visitor>(Visitor{stream, {}, {}, {}, {}, {}, std::nullopt, std::nullopt}));

        const std::weak_ptr<Held> weak = weak_from_this();

        stepped(number, greeted(stream, json, greeting_patience).on(loop).then([weak, number](Value hello) {
            if (const std::shared_ptr<Held> self = weak.lock()) self->introduced(number, hello);
        }));
    }

    // Odmowa przed uzgodnieniem: jawna ramka z powodem i koniec.
    void refused(int number, std::string_view why) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return;

        const std::weak_ptr<Held> weak = weak_from_this();

        stepped(number, talcite::Promise<void>::all_settled(
                            greet(one->stream, json, Value{Object{{"refused", Value{std::string{why}}}}}, greeting_patience))
                            .on(loop)
                            .then([weak, number] {
                                if (const std::shared_ptr<Held> self = weak.lock()) self->dropped(number);
                            }));
    }

    void introduced(int number, const Value& hello) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return;

        const Value* versions = talcite::json::member(hello, "versions");
        const std::string label = text_of(talcite::json::member(hello, "label"));
        const std::string person = text_of(talcite::json::member(hello, "person"));

        const talcite::json::Array* range = versions != nullptr ? versions->array() : nullptr;

        if (range == nullptr || range->size() != 2 || (*range)[0].integer() == nullptr || (*range)[1].integer() == nullptr ||
            *(*range)[0].integer() > wire_version || *(*range)[1].integer() < wire_version) {
            refused(number, "version");

            return;
        }

        const std::string kin = text_of(talcite::json::member(hello, "friend"));

        if ((label.empty() == kin.empty()) || !decent_person(person)) {
            refused(number, "bad");

            return;
        }

        if (!kin.empty()) return kindred(number, kin, person);

        Invitation* invitation = keeper.labelled(label);

        if (invitation == nullptr) {
            refused(number, "unknown");

            return;
        }

        const Verdict verdict = continued(*invitation, person, now(), nullptr);

        if (verdict != Verdict::granted) {
            refused(number, word_of(verdict));

            return;
        }

        if (invitation->code.word.empty() || !how.agreements) {
            refused(number, "revoked");

            return;
        }

        one->id = invitation->id;
        one->person = person;

        shaken(number, how.agreements->made(talcite::net::Side::answering, invitation->code.word, context_of(label)));
    }

    // Znajomy z kluczem przyjaźni: nieznany albo bez klucza — odmowa jak nieznane zaproszenie.
    void kindred(int number, const std::string& id, const std::string& person) {
        const std::shared_ptr<Visitor> one = visitor(number);
        Friend* known = keeper.kin(id);

        if (!one) return;

        if (known == nullptr || bond(*known) != Bond::agreed) {
            refused(number, "unknown");

            return;
        }

        one->kin = id;
        one->person = person;

        shaken(number, talcite::net::keyed(talcite::net::Side::answering, known->key, context_of(friend_label(id)), how.cipher));
    }

    // Wersja jawnie, potem uzgodnienie klucza i kanał; nieudane uzgodnienie na zaproszeniu to próba.
    void shaken(int number, std::shared_ptr<talcite::net::Handshake> shaking) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return;

        const std::weak_ptr<Held> weak = weak_from_this();
        const talcite::net::Stream stream = one->stream;
        const talcite::Seam<talcite::CipherProvider> cipher = how.cipher;

        talcite::Promise<void> next =
            greet(stream, json, Value{Object{{"version", Value{wire_version}}}}, greeting_patience)
                .then([stream, shaking, cipher] { return talcite::net::Channel::opened(stream, shaking, cipher, shaking_patience); })
                .on(loop)
                .then([weak, number](talcite::net::Channel channel) {
                    const std::shared_ptr<Held> self = weak.lock();

                    if (!self) return;

                    if (const std::shared_ptr<Visitor> visitor = self->visitor(number)) {
                        visitor->channel = std::move(channel);

                        if (!visitor->kin.empty()) self->met(*visitor);
                    }

                    self->listened(number);
                })
                .fail([weak, number](const std::exception&) {
                    const std::shared_ptr<Held> self = weak.lock();

                    if (!self) return;

                    const std::shared_ptr<Visitor> visitor = self->visitor(number);

                    if (visitor && !visitor->channel.held()) self->mistrusted(*visitor);

                    self->dropped(number);
                });

        one->working.emplace(next);
        next.start();
    }

    // Znajomy, z którym właśnie uzgodniliśmy klucz: ostatnia rozmowa teraz, bez kłopotu.
    void met(const Visitor& one) {
        Friend* known = keeper.kin(one.kin);

        if (known == nullptr) return;

        known->seen = now();
        known->trouble.clear();
        keeper.friended();
    }

    // Nieudane uzgodnienie: słowo nie to (albo ktoś zgaduje). Liczy się jako próba zaproszenia;
    // znajomy zaproszenia nie ma, więc u niego nie liczy się nic.
    void mistrusted(const Visitor& one) {
        Invitation* invitation = keeper.identified(one.id);

        if (invitation == nullptr) return;

        failed(*invitation, now());
        noted(*invitation, now(), one.person, "failed handshake");
        keeper.touched();
    }

    void listened(int number) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return;

        const std::weak_ptr<Held> weak = weak_from_this();

        stepped(number, one->channel.receive(idle_patience)
                            .on(loop)
                            .then([weak, number](const talcite::Bytes& message) -> talcite::Promise<void> {
                                const std::shared_ptr<Held> self = weak.lock();

                                return self ? self->asked(number, message) : done();
                            })
                            .on(loop)
                            .then([weak, number] {
                                if (const std::shared_ptr<Held> self = weak.lock()) self->listened(number);
                            }));
    }

    talcite::Promise<void> replied(const Visitor& one, Object head, const talcite::Bytes& body = {}) {
        return one.channel.send(enveloped(json, Value{std::move(head)}, body), sending_patience);
    }

    talcite::Promise<void> asked(int number, const talcite::Bytes& message) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return done();

        const Envelope letter = unenveloped(json, message);

        const Value* request = talcite::json::member(letter.head, "n");
        const std::string ask = text_of(talcite::json::member(letter.head, "ask"));

        const Value echo = request != nullptr ? *request : Value{};

        if (ask == "bye") throw talcite::Trouble{"The visitor said goodbye."};

        if (!one->kin.empty()) return kin_asked(number, echo, ask, letter.head);

        Invitation* invitation = keeper.identified(one->id);

        const Verdict verdict = invitation != nullptr ? continued(*invitation, one->person, now(), nullptr) : Verdict::revoked;

        if (verdict != Verdict::granted) return replied(*one, Object{{"n", echo}, {"refused", Value{std::string{word_of(verdict)}}}});

        if (ask == "open") return opened(number, echo);

        if (ask == "read") return read(number, echo, letter.head);

        if (ask == "befriend") return befriend(*one, *invitation, echo, letter.head);

        return replied(*one, Object{{"n", echo}, {"error", Value{"unknown-ask"}}});
    }

    // Prośba o znajomość: tylko na zaproszeniu, które na nią pozwala, ze świeżym znakiem przyjaźni
    // i pełną połową klucza. Znajomy dostaje nazwę zaproszenia — człowiek zmieni ją u siebie.
    talcite::Promise<void> befriend(const Visitor& one, Invitation& invitation, Value echo, const Value& head) {
        if (!invitation.friendship) return replied(one, Object{{"n", echo}, {"refused", Value{"no-friendship"}}});

        const std::string id = text_of(talcite::json::member(head, "id"));
        const std::optional<talcite::Bytes> half = talcite::unbase64(text_of(talcite::json::member(head, "half")));

        if (!decent_friend_id(id) || !half || half->size() != friend_key_size || keeper.kin(id) != nullptr)
            return replied(one, Object{{"n", echo}, {"error", Value{"bad"}}});

        const talcite::Bytes mine = talcite::random(friend_key_size);

        Friend made;

        made.id = id;
        made.name = invitation.name;
        made.person = one.person;
        made.made = now();
        made.seen = made.made;
        made.key = friend_key(id, *half, mine);
        made.reaches = remembered({}, told_by(one.stream.peer(), head));

        noted(invitation, now(), one.person, "befriended");
        keeper.touched();
        keeper.befriended(std::move(made));

        return replied(one, Object{{"n", echo}, {"half", Value{talcite::base64(mine)}}, {"reaches", listed(keeper.bearings().reaches)}});
    }

    // Pytania znajomego. Znajomość zakończona w trakcie (usunięty u nas) kończy też rozmowę.
    talcite::Promise<void> kin_asked(int number, Value echo, const std::string& ask, const Value& head) {
        const std::shared_ptr<Visitor> held = visitor(number);

        if (!held) return done();

        const Visitor& one = *held;

        Friend* known = keeper.kin(one.kin);

        if (known == nullptr) throw talcite::Trouble{"The friendship has ended."};

        if (ask == "ping") {
            known->reaches = remembered(known->reaches, told_by(one.stream.peer(), head));
            keeper.friended();

            return replied(one, Object{{"n", echo}, {"reaches", listed(keeper.bearings().reaches)}});
        }

        if (ask == "unfriend") {
            const std::string id = one.kin;

            return replied(one, Object{{"n", echo}, {"done", Value{true}}}).on(loop).then([weak = weak_from_this(), id] {
                if (const std::shared_ptr<Held> self = weak.lock()) self->keeper.unfriended(id);
            });
        }

        if (ask == "box" || ask == "box-agreed" || ask == "box-closed" || ask == "news") return box_asked(one, echo, ask, head);

        if (ask == "open") return box_opened(number, echo, text_of(talcite::json::member(head, "box")));

        if (ask == "read") return read(number, echo, head);

        return replied(one, Object{{"n", echo}, {"error", Value{"unknown-ask"}}});
    }

    // Skrzynka, z której ten znajomy może brać: zgodzona z nim i płynąca od nas do niego.
    [[nodiscard]] Box* giving_box(const Visitor& one, const std::string& id) {
        Box* found = keeper.box(id);

        if (found == nullptr || found->kin != one.kin || found->course != Course::agreed || !mail::flows(found->kind, mail::Side::here))
            return nullptr;

        return found;
    }

    talcite::Promise<void> box_asked(const Visitor& one, Value echo, const std::string& ask, const Value& head) {
        const std::string id = text_of(talcite::json::member(head, "id"));

        if (ask == "box") {
            const std::optional<mail::Kind> kind = mail::kind_named(text_of(talcite::json::member(head, "kind")));

            if (!decent_friend_id(id) || !kind || keeper.box(id) != nullptr)
                return replied(one, Object{{"n", echo}, {"error", Value{"bad"}}});

            Box made;

            made.id = id;
            made.kin = one.kin;
            made.name = text_of(talcite::json::member(head, "name")).substr(0, 200);
            made.kind = mirrored(*kind);
            made.media = media_from(text_of(talcite::json::member(head, "media")));
            made.course = Course::proposed;

            keeper.suggested(std::move(made));

            return replied(one, Object{{"n", echo}, {"done", Value{true}}});
        }

        Box* found = keeper.box(id);

        if (found == nullptr || found->kin != one.kin) return replied(one, Object{{"n", echo}, {"refused", Value{"unknown"}}});

        if (ask == "box-closed") {
            keeper.unboxed(id);

            return replied(one, Object{{"n", echo}, {"done", Value{true}}});
        }

        if (ask == "box-agreed") {
            if (found->course != Course::offered) return replied(one, Object{{"n", echo}, {"refused", Value{"unknown"}}});

            found->course = Course::agreed;
        }

        if (ask == "news") found->news = true;

        found->trouble.clear();
        keeper.boxed();

        return replied(one, Object{{"n", echo}, {"done", Value{true}}});
    }

    talcite::Promise<void> box_opened(int number, Value echo, const std::string& id) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return done();

        const Box* found = giving_box(*one, id);

        if (found == nullptr) return replied(*one, Object{{"n", echo}, {"refused", Value{"unknown"}}});

        one->box = id;

        return boxed_forest(found->here, found->media)
            .on(loop)
            .then([weak = weak_from_this(), number, echo](std::vector<Placed> made) -> talcite::Promise<void> {
                const std::shared_ptr<Held> self = weak.lock();
                const std::shared_ptr<Visitor> visitor = self ? self->visitor(number) : nullptr;

                if (!visitor) return done();

                std::vector<Shared> shown;

                for (const Placed& each : made) shown.push_back(each.shared);

                visitor->forest = std::move(made);

                return self->replied(*visitor, Object{{"n", echo}, {"forest", described(shown)}});
            });
    }

    talcite::Promise<void> opened(int number, Value echo) {
        const std::shared_ptr<Visitor> one = visitor(number);
        Invitation* invitation = one ? keeper.identified(one->id) : nullptr;

        if (!one || invitation == nullptr) return done();

        // Osoba wchodzi do granicy osób z pierwszym lasem.
        charged(*invitation, one->person, 0, 0);
        keeper.touched();

        const auto answer = [weak = weak_from_this(), number, echo]() -> talcite::Promise<void> {
            const std::shared_ptr<Held> self = weak.lock();
            const std::shared_ptr<Visitor> visitor = self ? self->visitor(number) : nullptr;

            if (!visitor || !visitor->forest) return done();

            std::vector<Shared> shown;

            for (const Placed& each : *visitor->forest) shown.push_back(each.shared);

            return self->replied(*visitor, Object{{"n", echo}, {"forest", described(shown)}});
        };

        if (one->forest) return answer();

        return forested(invitation->scope, invitation->media)
            .on(loop)
            .then([weak = weak_from_this(), number, answer](std::vector<Placed> made) {
                const std::shared_ptr<Held> self = weak.lock();
                const std::shared_ptr<Visitor> visitor = self ? self->visitor(number) : nullptr;

                if (visitor) visitor->forest = std::move(made);

                return answer();
            });
    }

    talcite::Promise<void> read(int number, Value echo, const Value& head) {
        const std::shared_ptr<Visitor> one = visitor(number);

        if (!one) return done();

        const std::optional<std::uint64_t> index = whole(talcite::json::member(head, "i"));
        const std::optional<std::uint64_t> from = whole(talcite::json::member(head, "from"));
        const std::optional<std::uint64_t> much = whole(talcite::json::member(head, "much"));

        if (!one->forest || !index || !from || !much || *index >= one->forest->size() || *much == 0 ||
            *from > (*one->forest)[*index].shared.size)
            return replied(*one, Object{{"n", echo}, {"error", Value{"bad"}}});

        const Placed placed = (*one->forest)[*index];
        const std::uint64_t end = std::min(placed.shared.size, *from + std::min<std::uint64_t>(*much, widest_read));

        // Ze skrzynki znajomego bez granic zaproszenia; z zaproszenia — z nimi.
        bool fresh = false;

        if (one->kin.empty()) {
            Invitation* invitation = keeper.identified(one->id);

            if (invitation == nullptr) return done();

            // Pierwszy kawałek pliku dla tej osoby liczy plik do granic — i wtedy sprawdza, czy się mieści.
            // Plik już zaczęty (także w poprzedniej sesji) można dokończyć.
            fresh = !resumed(*invitation, one->person, placed.shared.shown);

            if (fresh && !fits(*invitation, placed.shared.shown, placed.shared.size))
                return replied(*one, Object{{"n", echo}, {"refused", Value{"exhausted"}}});
        }

        const std::weak_ptr<Held> weak = weak_from_this();

        return talcite::fs::entry(placed.where)
            .on(loop)
            .then([weak, number, echo, placed, from = *from, end, fresh](talcite::fs::Entry now_is)
                      -> talcite::Promise<void> {
                const std::shared_ptr<Held> self = weak.lock();
                const std::shared_ptr<Visitor> visitor = self ? self->visitor(number) : nullptr;

                if (!visitor) return done();

                if (now_is.kind != talcite::fs::Kind::file || now_is.size != placed.shared.size ||
                    now_is.modified != placed.shared.changed)
                    return self->replied(*visitor, Object{{"n", echo}, {"refused", Value{"changed"}}});

                if (fresh) {
                    Invitation* invitation = self->keeper.identified(visitor->id);

                    if (invitation == nullptr) return done();

                    started(*invitation, visitor->person, placed.shared.shown);
                    noted(*invitation, share::now(), visitor->person, talcite::fs::to_string(placed.shared.shown));
                    self->keeper.touched();
                }

                return talcite::fs::open(placed.where)
                    .on(self->loop)
                    .then([weak, number, echo, placed, from, end](talcite::fs::File file) {
                        const std::shared_ptr<Held> self = weak.lock();

                        return self ? self->packets(number, echo, placed.shared, file, from, end) : done();
                    });
            });
    }

    // Kawałek paczkami: stan przed każdą, SHA-256 w nagłówku, dane liczone do granic, przerwa wg
    // prędkości. Koniec kawałka mówi `done`, zapis zaproszenia idzie raz, po kawałku.
    talcite::Promise<void> packets(int number, Value echo, Shared shared, talcite::fs::File file, std::uint64_t at,
                                   std::uint64_t end) {
        const std::shared_ptr<Visitor> one = visitor(number);
        Invitation* invitation = one ? keeper.identified(one->id) : nullptr;

        if (!one) return done();

        // Koniec kawałka: plik zmieniony w trakcie mógł dać paczki po części ze starej, po części z nowej
        // treści, więc zamiast `done` idzie wtedy `changed` — biorący tego kawałka nie policzy.
        if (at >= end) {
            keeper.touched();

            const std::weak_ptr<Held> weak = weak_from_this();

            return talcite::fs::entry(file.where())
                .on(loop)
                .then([weak, number, echo, shared](const talcite::fs::Entry& now_is) -> talcite::Promise<void> {
                    const std::shared_ptr<Held> self = weak.lock();
                    const std::shared_ptr<Visitor> visitor = self ? self->visitor(number) : nullptr;

                    if (!visitor) return done();

                    const bool same = now_is.kind == talcite::fs::Kind::file && now_is.size == shared.size &&
                                      now_is.modified == shared.changed;

                    return self->replied(*visitor, same ? Object{{"n", echo}, {"done", Value{true}}}
                                                        : Object{{"n", echo}, {"refused", Value{"changed"}}});
                });
        }

        // Skrzynka zamknięta albo odwrócona w trakcie — następna paczka już nie idzie.
        if (!one->kin.empty()) {
            if (giving_box(*one, one->box) == nullptr) return replied(*one, Object{{"n", echo}, {"refused", Value{"unknown"}}});
        } else {
            const Verdict verdict =
                invitation != nullptr ? continued(*invitation, one->person, share::now(), &shared.shown) : Verdict::revoked;

            if (verdict != Verdict::granted) {
                keeper.touched();

                return replied(*one, Object{{"n", echo}, {"refused", Value{std::string{word_of(verdict)}}}});
            }
        }

        const std::uint64_t speed = invitation != nullptr ? invitation->limits.speed.value_or(0) : 0;
        const auto much = static_cast<std::size_t>(std::min<std::uint64_t>(packet_size, end - at));
        const std::weak_ptr<Held> weak = weak_from_this();

        return file.read(at, much)
            .then([](talcite::Bytes got) { return std::pair{talcite::summed(talcite::Sum::sha256, got), std::move(got)}; })
            .on(loop)
            .then([weak, number, echo, index = shared.index, at, much, speed](std::pair<talcite::Bytes, talcite::Bytes> got)
                      -> talcite::Promise<bool> {
                const std::shared_ptr<Held> self = weak.lock();
                const std::shared_ptr<Visitor> visitor = self ? self->visitor(number) : nullptr;

                if (!visitor) return stop();

                // Plik krótszy niż w lesie — zmienił się pod nami.
                if (got.second.size() != much)
                    return self->replied(*visitor, Object{{"n", echo}, {"refused", Value{"changed"}}}).then([] { return false; });

                if (Invitation* invitation = self->keeper.identified(visitor->id))
                    charged(*invitation, visitor->person, 0, much);

                talcite::Promise<void> sent = self->replied(*visitor,
                                                            Object{{"n", echo},
                                                                   {"i", Value{static_cast<std::int64_t>(index)}},
                                                                   {"at", Value{static_cast<std::int64_t>(at)}},
                                                                   {"sha256", Value{hex_of(got.first)}}},
                                                            got.second);

                if (speed == 0) return sent.then([] { return true; });

                const auto pause = std::chrono::milliseconds{static_cast<std::int64_t>(much * 1000 / speed)};

                return sent.then([pause] { return talcite::Time::later(pause); }).then([] { return true; });
            })
            .on(loop)
            .then([weak, number, echo, shared, file, at, much, end](bool going) {
                const std::shared_ptr<Held> self = weak.lock();

                return self && going ? self->packets(number, echo, shared, file, at + much, end) : done();
            });
    }
};

Server::Server(Keeper& keeper, Serving how, codecs::Json json, talcite::Loop& loop)
    : held_(std::make_shared<Held>(keeper, std::move(how), std::move(json), loop)) {
    held_->gate = talcite::net::Listener{held_->how.where};
    held_->mine = held_->gate.mine();
    held_->accepted();
}

const talcite::net::Address& Server::mine() const { return held_->mine; }

std::size_t Server::visiting() const { return held_->visitors.size(); }

void Server::close() {
    if (!held_ || held_->closed) return;

    held_->closed = true;
    held_->gate.close();

    for (auto& [number, one] : held_->visitors) {
        one->channel.close();
        one->stream.close();
    }

    held_->visitors.clear();
}

}
