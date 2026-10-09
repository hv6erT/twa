#include "twa/visit.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "talcite/address.hpp"
#include "talcite/base64.hpp"
#include "talcite/channel.hpp"
#include "talcite/bytes.hpp"
#include "talcite/digest.hpp"
#include "talcite/fs.hpp"
#include "talcite/handshake.hpp"
#include "talcite/json.hpp"
#include "talcite/listener.hpp"
#include "talcite/random.hpp"
#include "talcite/seam.hpp"
#include "twa/codecs.hpp"
#include "twa/daemon.hpp"
#include "twa/friend.hpp"
#include "twa/invitation.hpp"
#include "twa/link.hpp"
#include "twa/wire.hpp"

#include "giving.hpp"
#include "proving.hpp"
#include "stage.hpp"

// **Udostępnianie między komputerami** (S1b): demon z serwerem na pętli zwrotnej i biorący po
// drugiej stronie, przez prawdziwe TCP, prawdziwe uzgodnienie (CPace na słowie, jak w programie)
// i prawdziwe szyfry systemu. Rozmowa z demonem idzie gniazdem lokalnym, więc system bez nich
// (Wine) próby z demonem pomija.

namespace {

namespace stdfs = std::filesystem;

using namespace twa::share;
using namespace sharing;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

using namespace std::chrono_literals;

}

// --- Koperta i las od obcego --------------------------------------------------------------------

TRIAL("Udostępnianie: koperta niesie nagłówek i treść, krzywa to odmowa") {
    const twa::codecs::Json json = twa::codecs::json();

    const talcite::Bytes made = enveloped(json, Value{Object{{"n", Value{1}}}}, talcite::bytes("treść"));
    const Envelope back = unenveloped(json, made);

    ought(talcite::json::member(back.head, "n") != nullptr && *talcite::json::member(back.head, "n") == Value{1});
    same(text(back.body), std::string{"treść"});

    const Envelope bare = unenveloped(json, enveloped(json, Value{Object{}}));

    ought(bare.body.empty());

    threw(static_cast<void>(unenveloped(json, talcite::Bytes{std::byte{0}, std::byte{0}})));
    threw(static_cast<void>(unenveloped(json, talcite::Bytes{std::byte{0}, std::byte{0}, std::byte{0}, std::byte{9}, std::byte{'{'}})));
    threw(static_cast<void>(
        unenveloped(json, talcite::Bytes{std::byte{0xff}, std::byte{0xff}, std::byte{0xff}, std::byte{0xff}, std::byte{'{'}})));
    threw(static_cast<void>(unenveloped(json, enveloped(json, Value{Array{}}))));

    same(context_of("k7mx"), std::string{"twa share 1 k7mx"});
    same(hex_of(talcite::Bytes{std::byte{0}, std::byte{0xab}, std::byte{0x10}}), std::string{"00ab10"});
}

TRIAL("Udostępnianie: las od obcego sprawdzany twardo") {
    const std::vector<Shared> good{
        Shared{0, stdfs::path{"Heat (1995)"} / "Heat.mkv", 10, std::chrono::sys_seconds{std::chrono::seconds{5}}, twa::shelf::Media::video},
        Shared{1, stdfs::path{"Heat (1995)"} / "Heat.srt", 3, std::chrono::sys_seconds{std::chrono::seconds{6}},
               twa::shelf::Media::subtitle}};

    ought(checked(described(good)) == good);

    const auto one = [](std::string path, std::string media, std::int64_t index = 0, std::int64_t size = 1) {
        return Value{Array{Value{Object{{"i", Value{index}},
                                        {"path", Value{std::move(path)}},
                                        {"size", Value{size}},
                                        {"changed", Value{0}},
                                        {"media", Value{std::move(media)}}}}}};
    };

    ought(checked(one("a/b.mkv", "video")).size() == 1);

    threw(static_cast<void>(checked(one("../b.mkv", "video"))));
    threw(static_cast<void>(checked(one("a/../b.mkv", "video"))));
    threw(static_cast<void>(checked(one("/b.mkv", "video"))));
    threw(static_cast<void>(checked(one("a//b.mkv", "video"))));
    threw(static_cast<void>(checked(one("a\\b.mkv", "video"))));
    threw(static_cast<void>(checked(one("C:b.mkv", "video"))));
    threw(static_cast<void>(checked(one("a/./b.mkv", "video"))));
    threw(static_cast<void>(checked(one("a/b\n.mkv", "video"))));
    threw(static_cast<void>(checked(one(".twa/b.mkv", "video"))));
    threw(static_cast<void>(checked(one("a/" + std::string(256, 'x') + ".mkv", "video"))));
    threw(static_cast<void>(checked(one("b.exe", "video"))));
    threw(static_cast<void>(checked(one("b.mkv", "subtitle"))));
    threw(static_cast<void>(checked(one("b.mkv", "nieznany"))));
    threw(static_cast<void>(checked(one("b.mkv", "video", 1))));
    threw(static_cast<void>(checked(one("b.mkv", "video", 0, -1))));
    threw(static_cast<void>(checked(one("b.mkv", "video", 0, std::int64_t{1} << 51))));
    threw(static_cast<void>(checked(Value{Object{}})));

    std::string deep;

    for (int each = 0; each < 33; ++each) deep += "a/";

    threw(static_cast<void>(checked(one(deep + "b.mkv", "video"))));

    // Ta sama ścieżka dwa razy — także różniąca się samą wielkością liter.
    Value twice = one("a/b.mkv", "video");

    twice.array()->push_back(one("A/B.mkv", "video", 1).array()->front());

    threw(static_cast<void>(checked(twice)));

    Value many{Array{}};

    for (std::size_t each = 0; each <= widest_forest; ++each)
        many.array()->push_back(one("p" + std::to_string(each) + ".mkv", "video", static_cast<std::int64_t>(each)).array()->front());

    threw(static_cast<void>(checked(many)));
}

// --- Demon i biorący -----------------------------------------------------------------------------

TRIAL("Udostępnianie: biorący dostaje las i pliki co do bajtu, a zaproszenie liczy pliki, dane i osobę") {
    const Film film = filmed("twa-dzielenie-calosc");
    const Giving giving{film.root};

    const auto [id, code] = giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 2, std::nullopt}));

    const Visit visit = giving.visit(code).timeout(patience).await();

    const std::vector<Shared> forest = visit.opened().timeout(patience).await();

    same(forest.size(), std::size_t{2});

    if (forest.size() != 2) return;

    ought(forest[0].shown == stdfs::path{"Heat (1995)"} / "Heat.mkv");
    same(forest[0].size, std::uint64_t{2'500'000});
    ought(forest[0].media == twa::shelf::Media::video);
    ought(forest[1].shown == stdfs::path{"Heat (1995)"} / "Heat.srt");

    same(text(visit.read(0, 0, widest_read).timeout(patience).await()), film.video);
    same(text(visit.read(0, 1'500'000, widest_read).timeout(patience).await()), film.video.substr(1'500'000));
    same(text(visit.read(0, 1'000, 10).timeout(patience).await()), film.video.substr(1'000, 10));
    same(text(visit.read(1, 0, widest_read).timeout(patience).await()), film.subtitles);
    ought(visit.read(0, 2'500'000, 1).timeout(patience).await().empty());

    // Czego w lesie nie ma, o to biorący nawet nie pyta.
    threw(static_cast<void>(visit.read(2, 0, 1).await()));
    threw(static_cast<void>(visit.read(0, 2'500'001, 1).await()));

    // Las drugi raz — ten sam, policzony raz na sesję.
    ought(visit.opened().timeout(patience).await() == forest);

    const std::optional<Invitation> after = giving.invitation(id);

    ought(after.has_value());

    if (!after) return;

    same(after->use.files, std::uint64_t{2});
    same(after->use.bytes, std::uint64_t{2'500'000 + 1'000'000 + 10 + film.subtitles.size()});
    ought(after->use.persons == std::vector<std::string>{"komputer-ani"});
    same(after->log.size(), std::size_t{2});
    ought(!after->log.empty() && after->log.front().who == "komputer-ani" &&
          stdfs::path{after->log.front().what} == stdfs::path{"Heat (1995)"} / "Heat.mkv");

    // Druga osoba mieści się w granicy dwóch, trzecia już nie.
    const Visit second = giving.visit(code, "komputer-bartka").timeout(patience).await();

    same(second.opened().timeout(patience).await().size(), std::size_t{2});
    same(refusal(giving.visit(code, "komputer-celiny")), std::string{"crowded"});
}

TRIAL("Udostępnianie: złe słowo to odmowa, a pięć prób wstrzymuje etykietę") {
    const Film film = filmed("twa-dzielenie-slowo");
    const Giving giving{film.root};

    const auto [id, code] = giving.invited(proposed_for(film));

    Code wrong = code;

    wrong.word = wrong.word == "2222222222" ? "3333333333" : "2222222222";

    for (int each = 0; each < 5; ++each) same(refusal(giving.visit(wrong)), std::string{"denied"});

    // Biorący wie o złym słowie przed udostępniającym (to on pierwszy widzi obcy znacznik i zrywa),
    // więc licznik prób dochodzi chwilę później.
    std::optional<Invitation> after = giving.invitation(id);

    for (int each = 0; each < 100 && !(after && after->use.failures == 5); ++each) {
        std::this_thread::sleep_for(20ms);

        after = giving.invitation(id);
    }

    ought(after && after->use.failures == 5);
    ought(after && !after->log.empty() && after->log.back().what == "failed handshake");

    same(refusal(giving.visit(code)), std::string{"stalled"});

    same(refusal(giving.visit(Code{"zzzz", code.word})), std::string{"unknown"});
    same(refusal(giving.visit(code, "zły znak!")), std::string{"bad"});
}

// Adres podany biorącemu ma działać po ponownym uruchomieniu komputera: demon wstaje na tym samym
// porcie, a gdy ten jest zajęty — na innym, i ten zapamiętuje.
TRIAL("Udostępnianie: demon wraca na swój port, a zajęty zmienia na nowy") {
    const stdfs::path root = nooked("twa-dzielenie-port");

    std::uint16_t first = 0;

    {
        const Giving giving{root};

        first = giving.address().port();
    }

    ought(first != 0);

    {
        const Giving giving{root};

        same(giving.address().port(), first);
    }

    std::uint16_t second = 0;

    {
        talcite::net::Listener squatter{talcite::net::Address::loopback(talcite::net::Family::four, first)};

        const Giving giving{root};

        second = giving.address().port();

        ought(second != first);
    }

    {
        const Giving giving{root};

        same(giving.address().port(), second);
    }

    // Port podany wprost: ten, i bez pamięci — następny start bez niego wraca do zapamiętanego.
    std::uint16_t given = 0;

    {
        talcite::net::Listener probe{talcite::net::Address::loopback(talcite::net::Family::four, 0)};

        given = probe.mine().port();

        probe.close();
    }

    {
        const Giving giving{root, Arranged{given}};

        same(giving.address().port(), given);
    }

    const Giving giving{root};

    same(giving.address().port(), second);
}

TRIAL("Udostępnianie: wstrzymanie, zmieniony plik i odwołanie działają od razu, w trakcie sesji") {
    const Film film = filmed("twa-dzielenie-wtrakcie");
    const Giving giving{film.root};

    const auto [id, code] = giving.invited(proposed_for(film));

    const Visit visit = giving.visit(code).timeout(patience).await();

    same(visit.opened().timeout(patience).await().size(), std::size_t{2});

    same(giving.state("pause", id), std::string{"paused"});
    same(refusal(visit.read(0, 0, 10)), std::string{"paused"});
    same(refusal(giving.visit(code)), std::string{"paused"});

    same(giving.state("resume", id), std::string{"active"});
    same(text(visit.read(0, 0, 10).timeout(patience).await()), film.video.substr(0, 10));

    // Plik zmieniony po policzeniu lasu: inny czas zapisu to inna treść.
    stdfs::last_write_time(film.folder / "Heat.srt", stdfs::last_write_time(film.folder / "Heat.srt") + std::chrono::seconds{30});

    same(refusal(visit.read(1, 0, 10)), std::string{"changed"});

    same(giving.state("revoke", id), std::string{"revoked"});
    same(refusal(visit.read(0, 0, 10)), std::string{"revoked"});
    same(refusal(giving.visit(code)), std::string{"revoked"});
}

TRIAL("Udostępnianie: granica plików, rodzaje z zaproszenia i prędkość") {
    const Film film = filmed("twa-dzielenie-granice");
    const Giving giving{film.root};

    Proposal only_video = proposed_for(film, Limits{std::nullopt, 1, std::nullopt, 1, std::nullopt});

    only_video.media = {twa::shelf::Media::video, twa::shelf::Media::subtitle};

    const auto [id, code] = giving.invited(only_video);

    const Visit visit = giving.visit(code).timeout(patience).await();

    same(visit.opened().timeout(patience).await().size(), std::size_t{2});
    same(text(visit.read(0, 0, 10).timeout(patience).await()), film.video.substr(0, 10));

    // Ten sam plik dalej wolno, drugi — już nie.
    same(text(visit.read(0, 10, 10).timeout(patience).await()), film.video.substr(10, 10));
    same(refusal(visit.read(1, 0, 10)), std::string{"exhausted"});

    // Zaczęty plik da się dokończyć w następnej sesji, choć zaproszenie jest już wyczerpane; nowej
    // osoby wyczerpane zaproszenie nie wpuszcza wcale.
    {
        const Visit again = giving.visit(code).timeout(patience).await();

        same(again.opened().timeout(patience).await().size(), std::size_t{2});
        same(text(again.read(0, 20, 10).timeout(patience).await()), film.video.substr(20, 10));
        same(refusal(again.read(1, 0, 10)), std::string{"exhausted"});
    }

    same(refusal(giving.visit(code, "komputer-bartka")), std::string{"exhausted"});

    // Same napisy: las bez wideo.
    Proposal subtitles = proposed_for(film);

    subtitles.media = {twa::shelf::Media::subtitle};

    const auto [other_id, other_code] = giving.invited(subtitles);

    const Visit reader = giving.visit(other_code).timeout(patience).await();
    const std::vector<Shared> forest = reader.opened().timeout(patience).await();

    same(forest.size(), std::size_t{1});
    ought(!forest.empty() && forest.front().media == twa::shelf::Media::subtitle);

    // Cztery mebibajty na sekundę: dwie paczki to co najmniej pół sekundy przerw.
    const auto [slow_id, slow_code] = giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 4u << 20}));

    const Visit slow = giving.visit(slow_code).timeout(patience).await();

    same(slow.opened().timeout(patience).await().size(), std::size_t{2});

    const auto started = std::chrono::steady_clock::now();

    same(text(slow.read(0, 0, 2u << 20).timeout(patience).await()), film.video.substr(0, 2u << 20));
    ought(std::chrono::steady_clock::now() - started >= 450ms);
}

namespace {

// Udostępniający podstawiony w próbie: przywitanie, uzgodnienie i kanał jak prawdziwy, a potem
// odpowiedzi z góry ułożone — także takie, jakich prawdziwy nie wyśle.

// Uzgodnienie podstawionych końców wprost z talcite, nie przez `paced`: hasłem jest słowo kodu,
// kontekstem — wersja rozmowy i etykieta. Tak próba widzi, co naprawdę idzie do CPace u biorącego
// i u udostępniającego.
std::shared_ptr<talcite::net::Handshake> spoken(talcite::net::Side side, const Code& code) {
    return talcite::net::cpace(side, talcite::bytes(code.word), "twa share 1 " + code.label, ciphers());
}
struct Script {
    Value forest;
    std::vector<std::pair<Object, talcite::Bytes>> replies;
    bool echo_wrong = false;
};

std::string faked(const talcite::net::Listener& gate, const Code& code, Script script) {
    const twa::codecs::Json json = twa::codecs::json();

    try {
        talcite::net::Stream stream = gate.accept(patience).await();

        static_cast<void>(greeted(stream, json, patience).await());

        greet(stream, json, Value{Object{{"version", Value{wire_version}}}}, patience).await();

        const talcite::net::Channel channel =
            talcite::net::Channel::opened(stream, spoken(talcite::net::Side::answering, code),
                                          ciphers(), patience)
                .await();

        const Envelope open = unenveloped(json, channel.receive(patience).await());
        const Value number = *talcite::json::member(open.head, "n");

        channel.send(enveloped(json, Value{Object{{"n", number}, {"forest", script.forest}}}), patience).await();

        const Envelope read = unenveloped(json, channel.receive(patience).await());
        const Value asked = *talcite::json::member(read.head, "n");

        for (auto& [head, body] : script.replies) {
            Object full = head;

            full.insert(full.begin(), Member{"n", script.echo_wrong ? Value{999} : asked});

            channel.send(enveloped(json, Value{std::move(full)}, body), patience).await();
        }

        static_cast<void>(channel.receive(2000ms).await());
    } catch (const std::exception&) {
    }

    return "ended";
}

Value one_file(std::int64_t size) {
    return described(std::vector<Shared>{
        Shared{0, "a.mkv", static_cast<std::uint64_t>(size), std::chrono::sys_seconds{}, twa::shelf::Media::video}});
}

Object packet(std::int64_t index, std::int64_t at, const talcite::Bytes& body) {
    return Object{{"i", Value{index}}, {"at", Value{at}}, {"sha256", Value{hex_of(talcite::summed(talcite::Sum::sha256, body))}}};
}

// Udostępniający podstawiony na prośbę o znajomość: odpowiada połową klucza podanej długości.
// Wynik — długość połowy, którą biorący przyjął, albo jego odmowa.
std::string halved(std::size_t much) {
    const Code code{"abcd", "abcdefghjk"};
    const talcite::net::Listener gate{talcite::net::Address::loopback(talcite::net::Family::four, 0)};

    auto giving = std::async(std::launch::async, [&gate, code, much] {
        const twa::codecs::Json json = twa::codecs::json();

        try {
            talcite::net::Stream stream = gate.accept(patience).await();

            static_cast<void>(greeted(stream, json, patience).await());

            greet(stream, json, Value{Object{{"version", Value{wire_version}}}}, patience).await();

            const talcite::net::Channel channel =
                talcite::net::Channel::opened(stream, spoken(talcite::net::Side::answering, code), ciphers(), patience).await();

            const Envelope asked = unenveloped(json, channel.receive(patience).await());

            channel.send(enveloped(json, Value{Object{{"n", *talcite::json::member(asked.head, "n")},
                                                      {"half", Value{talcite::base64(talcite::random(much))}}}}),
                         patience)
                .await();

            static_cast<void>(channel.receive(2000ms).await());
        } catch (const std::exception&) {
        }
    });

    std::string made;

    try {
        const Visit visit = Visit::made(gate.mine(), code, "komputer-ani", agreed(), ciphers(), twa::codecs::json())
                                .timeout(patience)
                                .await();

        made = std::to_string(visit.befriend(friend_id(), talcite::random(friend_key_size), Bearings{}).timeout(patience).await().half.size());
    } catch (const std::exception& why) {
        made = std::string{"odmowa: "} + why.what();
    }

    static_cast<void>(giving.wait_for(patience));

    return made;
}

// Biorący wobec podstawionego: las przyjęty, kawałek odrzucony (albo przyjęty, gdy wszystko gra).
std::string taken(Script script) {
    const Code code{"abcd", "abcdefghjk"};
    const talcite::net::Listener gate{talcite::net::Address::loopback(talcite::net::Family::four, 0)};

    auto giving = std::async(std::launch::async, [&gate, code, script] { return faked(gate, code, script); });

    std::string made;

    try {
        const Visit visit = Visit::made(gate.mine(), code, "komputer-ani", agreed(), ciphers(), twa::codecs::json())
                                .timeout(patience)
                                .await();

        static_cast<void>(visit.opened().timeout(patience).await());

        made = text(visit.read(0, 0, 10).timeout(patience).await());
    } catch (const std::exception& why) {
        made = std::string{"odmowa: "} + why.what();
    }

    static_cast<void>(giving.wait_for(patience));

    return made;
}

}

// Plik zmieniony w trakcie kawałka: paczki już poszły, ale koniec kawałka mówi o zmianie, więc
// biorący nie złoży kawałka z dwóch różnych treści.
TRIAL("Udostępnianie: zmiana pliku w trakcie kawałka to odmowa na jego końcu") {
    const Film film = filmed("twa-dzielenie-zmiana-w-trakcie");
    const Giving giving{film.root};
    const auto [id, code] =
        giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 4u << 20}));

    const Visit visit = giving.visit(code).timeout(patience).await();

    same(visit.opened().timeout(patience).await().size(), std::size_t{2});

    talcite::Promise<talcite::Bytes> reading = visit.read(0, 0, 2u << 20);

    reading.start();

    std::this_thread::sleep_for(100ms);

    written(film.folder / "Heat.mkv", film.video + "dopisane");

    same(refusal(reading), std::string{"changed"});
}

TRIAL("Udostępnianie: biorący nie ufa paczkom udostępniającego") {
    const talcite::Bytes ten = talcite::bytes("0123456789");
    const talcite::Bytes five = talcite::bytes("01234");
    const talcite::Bytes rest = talcite::bytes("56789");

    // Wszystko gra — dwie paczki i koniec.
    same(taken(Script{one_file(10), {{packet(0, 0, five), five}, {packet(0, 5, rest), rest}, {Object{{"done", Value{true}}}, {}}}}),
         std::string{"0123456789"});

    const auto refused_here = [](const std::string& got) { return got.rfind("odmowa: ", 0) == 0; };

    // Paczka nie na swoim miejscu, z cudzego pliku, z cudzą sumą, za duża, koniec za wcześnie,
    // odpowiedź na cudze pytanie.
    // Każda zła odpowiedź jest pełna — gdyby biorący przepuścił wadę, dostałby dziesięć bajtów.
    const Object finished{{"done", Value{true}}};

    ought(refused_here(taken(Script{one_file(10), {{packet(0, 5, rest), rest}, {packet(0, 0, five), five}, {finished, {}}}})));
    ought(refused_here(taken(Script{one_file(10), {{packet(1, 0, five), five}, {packet(1, 5, rest), rest}, {finished, {}}}})));

    Object wrong_sum = packet(0, 0, five);

    wrong_sum.back().value = Value{hex_of(talcite::summed(talcite::Sum::sha256, rest))};

    ought(refused_here(taken(Script{one_file(10), {{wrong_sum, five}, {packet(0, 5, rest), rest}, {finished, {}}}})));
    ought(refused_here(taken(Script{one_file(4), {{packet(0, 0, five), five}}})));
    ought(refused_here(taken(Script{one_file(10), {{packet(0, 0, five), five}, {Object{{"done", Value{true}}}, {}}}})));
    ought(refused_here(taken(Script{one_file(10), {{packet(0, 0, ten), ten}, {Object{{"done", Value{true}}}, {}}}, true})));

    // Odmowa z powodem dochodzi jako `Refused` z tym powodem.
    const std::string why = taken(Script{one_file(10), {{Object{{"refused", Value{"changed"}}}, {}}}});

    ought(why.find("changed") != std::string::npos);

    // Krzywy las nie przechodzi wcale.
    ought(refused_here(taken(Script{Value{Array{Value{Object{{"i", Value{0}}, {"path", Value{"../a.mkv"}}}}}}, {}})));
}

TRIAL("Udostępnianie: za długie przywitanie zrywa rozmowę, a wstrzymanie i odwołanie łapią i las, i paczki") {
    const Film film = filmed("twa-dzielenie-wpol");
    const Giving giving{film.root};

    // Przywitanie ponad cztery kilobajty — udostępniający kończy rozmowę, nie czyta dalej.
    talcite::net::Stream greedy = talcite::net::Stream::connect(giving.address(), patience).await();

    greedy.write(talcite::Bytes{std::byte{0}, std::byte{0}, std::byte{0x13}, std::byte{0x88}}, patience).await();

    ought(greedy.read(16, patience).await().empty());

    const auto [id, code] = giving.invited(proposed_for(film, Limits{std::nullopt, std::nullopt, std::nullopt, 1, 2u << 20}));

    const Visit visit = giving.visit(code).timeout(patience).await();

    // Biorący, który nie sprawdza sam, o co pyta: kawałek spoza pliku, plik spoza lasu, kawałek
    // przed lasem i pytanie nieznane — udostępniający odmawia każdego, a rozmowa trwa.
    {
        const twa::codecs::Json json = twa::codecs::json();

        talcite::net::Stream stream = talcite::net::Stream::connect(giving.address(), patience).await();

        greet(stream, json,
              Value{Object{{"versions", Value{Array{Value{wire_version}, Value{wire_version}}}},
                           {"label", Value{code.label}},
                           {"person", Value{"komputer-ani"}}}},
              patience)
            .await();

        ought(talcite::json::member(greeted(stream, json, patience).await(), "version") != nullptr);

        const talcite::net::Channel channel =
            talcite::net::Channel::opened(stream, spoken(talcite::net::Side::calling, code),
                                          ciphers(), patience)
                .await();

        const auto asked = [&](Object head) {
            channel.send(enveloped(json, Value{std::move(head)}), patience).await();

            return unenveloped(json, channel.receive(patience).await()).head;
        };

        const auto error_of = [](const Value& head) { return text_of(talcite::json::member(head, "error")); };

        same(error_of(asked(Object{{"n", Value{1}}, {"ask", Value{"read"}}, {"i", Value{0}}, {"from", Value{0}}, {"much", Value{1}}})),
             std::string{"bad"});

        ought(talcite::json::member(asked(Object{{"n", Value{2}}, {"ask", Value{"open"}}}), "forest") != nullptr);

        same(error_of(asked(Object{{"n", Value{3}}, {"ask", Value{"read"}}, {"i", Value{0}}, {"from", Value{2'500'001}}, {"much", Value{1}}})),
             std::string{"bad"});
        same(error_of(asked(Object{{"n", Value{4}}, {"ask", Value{"read"}}, {"i", Value{2}}, {"from", Value{0}}, {"much", Value{1}}})),
             std::string{"bad"});
        same(error_of(asked(Object{{"n", Value{5}}, {"ask", Value{"read"}}, {"i", Value{0}}, {"from", Value{0}}, {"much", Value{0}}})),
             std::string{"bad"});
        same(error_of(asked(Object{{"n", Value{6}}, {"ask", Value{"fly"}}})), std::string{"unknown-ask"});
    }

    same(giving.state("pause", id), std::string{"paused"});
    same(refusal(visit.opened()), std::string{"paused"});
    same(giving.state("resume", id), std::string{"active"});

    same(visit.opened().timeout(patience).await().size(), std::size_t{2});

    // Cztery paczki przy dwóch mebibajtach na sekundę to dwie sekundy; odwołanie po chwili łapie
    // pobieranie w połowie.
    auto reading = std::async(std::launch::async, [&visit] { return refusal(visit.read(0, 0, 4u << 20)); });

    std::this_thread::sleep_for(600ms);

    same(giving.state("revoke", id), std::string{"revoked"});
    same(reading.get(), std::string{"revoked"});
}

TRIAL("Udostępnianie: biorący wobec podstawionego — połowa klucza przyjaźni tylko pełna") {
    same(halved(friend_key_size), std::to_string(friend_key_size));
    same(halved(friend_key_size / 2), std::string{"odmowa: The other half of the key is missing."});
}
