#include "twa/daemon.hpp"

#include <chrono>
#include <cstdlib>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "talcite/bytes.hpp"
#include "talcite/child.hpp"
#include "talcite/fs.hpp"
#include "talcite/json.hpp"
#include "talcite/listener.hpp"
#include "talcite/promise.hpp"
#include "talcite/stream.hpp"
#include "twa/codecs.hpp"
#include "twa/invitation.hpp"
#include "twa/link.hpp"
#include "twa/talk.hpp"

#include "proving.hpp"
#include "stage.hpp"

#ifndef _WIN32
#include <csignal>
#include <cstring>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

// **Demon udostępniania i rozmowa z nim** (S1b). Demon biegnie na własnym wątku, z własną pętlą,
// jak w osobnym procesie; twa rozmawia z nim przez prawdziwe gniazdo lokalne. Na końcu prawdziwy
// program `twad` budzony przez `Link::summoned`. Na Windows bez AF_UNIX i w Wine gniazdem jest rura
// nazwana, więc próby biegną wszędzie.

namespace {

namespace stdfs = std::filesystem;

using namespace twa::share;

using talcite::json::Array;
using talcite::json::Member;
using talcite::json::Object;
using talcite::json::Value;

using namespace std::chrono_literals;

const Pace brisk{std::chrono::milliseconds{60'000}, std::chrono::milliseconds{20}};

// Każde czekanie w tych próbach ma termin: demon, który zgubił odpowiedź, ma oblać próbę, a nie ją
// zawiesić.
constexpr std::chrono::milliseconds patience{5000};

// Demon na własnym wątku. Próba, która padła w połowie, nie może zawisnąć na końcu: przy
// sprzątaniu demon, który jeszcze stoi, dostaje prośbę o koniec.
class Running {
public:
    explicit Running(Place place, Pace pace = brisk)
        : place_(std::move(place)),
          ended_(std::async(std::launch::async, [place = place_, pace] { return served(place, twa::codecs::json(), pace); })) {}

    Running(const Running&) = delete;
    Running& operator=(const Running&) = delete;

    ~Running() {
        if (over(0ms)) return;

        try {
            if (const std::optional<Link> link = Link::reached(place_.runtime, twa::codecs::json()).await())
                static_cast<void>(link->asked("quit").timeout(patience).await());
        } catch (const std::exception&) {
        }
    }

    [[nodiscard]] bool over(std::chrono::milliseconds within) const {
        return !ended_.valid() || ended_.wait_for(within) == std::future_status::ready;
    }

    [[nodiscard]] Ending ended() { return ended_.get(); }

private:
    Place place_;
    std::future<Ending> ended_;
};

Place placed(const stdfs::path& root) { return Place{root / "stan", root / "ulotny"}; }

// Demon wstaje na swoim wątku; pukamy, aż odpowie.
Link linked(const stdfs::path& runtime) {
    const auto until = std::chrono::steady_clock::now() + 5s;

    while (std::chrono::steady_clock::now() < until) {
        if (std::optional<Link> got = Link::reached(runtime, twa::codecs::json()).await()) return *got;

        std::this_thread::sleep_for(20ms);
    }

    throw std::runtime_error("demon nie wstał");
}

// Odmowa, a nie termin: obietnica, która nie rozstrzyga się wcale, też kończy się wyjątkiem
// (`Overdue`), ale to jest cisza, a nie odmowa.
template <typename T>
bool refused(talcite::Promise<T> one) {
    try {
        static_cast<void>(one.timeout(patience).await());
    } catch (const talcite::Overdue&) {
        return false;
    } catch (const std::exception&) {
        return true;
    }

    return false;
}

Answer ask(const Link& link, std::string what, Object with = {}) {
    return link.asked(std::move(what), std::move(with)).timeout(patience).await();
}

const Value* at(const Answer& one, const char* name) {
    return one.ok ? talcite::json::member(*one.ok, name) : nullptr;
}

std::string text(const Value* one) { return one != nullptr && one->string() != nullptr ? *one->string() : std::string{}; }

std::string state_of(const Answer& one) {
    const Value* invitation = at(one, "invitation");

    return invitation != nullptr ? text(talcite::json::member(*invitation, "state")) : std::string{};
}

Object about(const std::string& id) { return Object{{"invitation", Value{id}}}; }

Proposal proposal(const stdfs::path& root) {
    return Proposal{"Dla Ani", {root / "filmy"}, usual_media(), Limits{}, Alphabet::digits};
}

struct Pair {
    talcite::net::Listener gate;
    talcite::net::Stream server;
    talcite::net::Stream client;
};

Pair paired(const std::string& name) {
    const stdfs::path where = nooked("twa-rozmowa-" + name) / "r.sock";

    Pair made;

    made.gate = talcite::net::Listener{talcite::net::Address::local(talcite::fs::to_string(where))};

    auto meeting = made.gate.accept(2000ms);
    auto joining = talcite::net::Stream::connect(talcite::net::Address::local(talcite::fs::to_string(where)), 2000ms);

    made.server = meeting.await();
    made.client = joining.await();

    return made;
}

}

// --- Ramki ----------------------------------------------------------------------------------------

TRIAL("Rozmowa: ramka to długość i treść, po kawałku i po kilka naraz") {
    const talcite::Bytes one = framed(talcite::bytes("abc"));

    same(one.size(), std::size_t{7});
    ought(one[0] == std::byte{0} && one[1] == std::byte{0} && one[2] == std::byte{0} && one[3] == std::byte{3});

    talcite::Bytes pending;

    ought(!unframed(pending));

    // Po bajcie: pełna dopiero z ostatnim.
    for (std::size_t each = 0; each + 1 < one.size(); ++each) {
        pending.push_back(one[each]);

        ought(!unframed(pending));
    }

    pending.push_back(one.back());

    ought(unframed(pending) == std::optional{talcite::bytes("abc")});
    ought(pending.empty());

    // Dwie i pół ramki naraz: dwie wychodzą, reszta czeka.
    const talcite::Bytes big = framed(talcite::Bytes(300, std::byte{7}));

    pending = one;
    pending.insert(pending.end(), big.begin(), big.end());
    pending.insert(pending.end(), one.begin(), one.begin() + 5);

    ought(unframed(pending) == std::optional{talcite::bytes("abc")});
    ought(unframed(pending) == std::optional{talcite::Bytes(300, std::byte{7})});
    ought(!unframed(pending));
    same(pending.size(), std::size_t{5});

    // Pusta treść to też ramka.
    talcite::Bytes empty = framed({});

    ought(unframed(empty) == std::optional{talcite::Bytes{}});

    // Ramka ponad mebibajt — ani do wysłania, ani do przyjęcia; na krawędzi jeszcze tak.
    threw(static_cast<void>(framed(talcite::Bytes(widest_frame + 1))));
    same(framed(talcite::Bytes(widest_frame)).size(), widest_frame + 4);

    talcite::Bytes huge{std::byte{0}, std::byte{0x10}, std::byte{0}, std::byte{1}};

    threw(static_cast<void>(unframed(huge)));

    talcite::Bytes edge{std::byte{0}, std::byte{0x10}, std::byte{0}, std::byte{0}};

    ought(!unframed(edge));
}

TRIAL("Rozmowa: wiadomości idą po kolei, koniec po ramce to pustka, urwana ramka to odmowa") {
    Pair both = paired("kolejnosc");

    const Talk server{both.server, twa::codecs::json()};
    Talk client{both.client, twa::codecs::json()};

    // Tysiąc wiadomości bez czekania na żadną — kolejność wołań jest kolejnością na drucie. Czyta
    // osobny wątek: gniazdo lokalne liczy każdy mały zapis z narzutem, więc bez czytającego
    // zapełnia się po kilkuset i pisanie słusznie staje.
    auto reading = std::async(std::launch::async, [server] {
        for (int each = 0; each < 1000; ++each) {
            const std::optional<Value> got = server.heard().timeout(patience).await();

            const Value* number = got ? talcite::json::member(*got, "n") : nullptr;

            if (number == nullptr || number->integer() == nullptr || *number->integer() != each) return each;
        }

        return 1000;
    });

    std::optional<talcite::Promise<void>> last;

    for (int each = 0; each < 1000; ++each) last.emplace(client.said(Value{Object{{"n", Value{each}}}}));

    last->timeout(patience).await();

    ought(reading.wait_for(patience) == std::future_status::ready);
    same(reading.get(), 1000);

    ought(client.kindred() == server.kindred());

    // Druga kopia uchwytu tej samej rozmowy: zamknięcie jednej zrywa obie.
    const Talk twin = client;

    client.close();

    ought(!server.heard().timeout(patience).await().has_value());

    threw(client.said(Value{1}).await());
    // Odmowa od razu, nie cisza do terminu: kolejka zerwanej rozmowy nikogo już nie obudzi.
    ought(refused(twin.said(Value{1})));
    threw(client.heard().timeout(patience).await());

    // Urwana ramka: trzy bajty treści z czterech, potem koniec.
    Pair cut = paired("urwana");

    const Talk listener{cut.server, twa::codecs::json()};

    talcite::Bytes half = framed(talcite::bytes("[1,2]"));

    half.pop_back();

    cut.client.write(half, 2000ms).await();
    cut.client.close();

    threw(listener.heard().timeout(patience).await());
}

// Demon podstawiony w próbie: brama w miejscu gniazda i ręczne odpowiedzi — tak widać, co `Link`
// robi z odpowiedzią bez wyniku i z zalewem zdarzeń, których prawdziwy demon nie wyśle.
TRIAL("Rozmowa z demonem: odpowiedź bez wyniku to odmowa, a zdarzeń czeka najwyżej tysiąc") {
    const stdfs::path runtime = nooked("twa-rozmowa-podstawiona");

    const talcite::net::Listener gate{talcite::net::Address::local(talcite::fs::to_string(socket_in(runtime)))};

    auto meeting = gate.accept(patience);

    const std::optional<Link> link = Link::reached(runtime, twa::codecs::json()).timeout(patience).await();

    ought(link.has_value());

    if (!link) return;

    Talk daemon{meeting.await(), twa::codecs::json()};

    // Tysiąc i jedno zdarzenie, zanim ktokolwiek zapyta — najstarsze przepada.
    std::optional<talcite::Promise<void>> last;

    for (int each = 0; each < 1001; ++each)
        last.emplace(daemon.said(Value{Object{{"event", Value{"tick"}}, {"n", Value{each}}}}));

    last->timeout(patience).await();

    // Pytanie po zdarzeniach: gdy przyjdzie odpowiedź, zdarzenia już leżą w kolejce.
    auto asking = link->asked("hello");

    asking.start();

    const std::optional<Value> question = daemon.heard().timeout(patience).await();

    ought(question.has_value());

    const Value* number = question ? talcite::json::member(*question, "id") : nullptr;

    ought(number != nullptr && question && text(talcite::json::member(*question, "ask")) == "hello");

    // Odpowiedź bez wyniku i bez powodu — odmowa `bad`; odpowiedź z cudzym numerem — pomijana.
    daemon.said(Value{Object{{"re", Value{std::int64_t{999}}}, {"ok", Value{Object{}}}}}).timeout(patience).await();
    daemon.said(Value{Object{{"re", number != nullptr ? *number : Value{}}}}).timeout(patience).await();

    const Answer answer = asking.timeout(patience).await();

    ought(!answer.ok.has_value());
    same(answer.error, std::string{"bad"});

    const Value first = link->told().timeout(patience).await();

    ought(talcite::json::member(first, "n") != nullptr && *talcite::json::member(first, "n") == Value{1});

    // Wiadomość bez numeru odpowiedzi i bez zdarzenia nie trafia nigdzie.
    daemon.said(Value{Object{{"coś", Value{1}}}}).timeout(patience).await();

    int counted = 1;

    for (; counted < 1000; ++counted) {
        const Value next = link->told().timeout(patience).await();

        if (talcite::json::member(next, "n") == nullptr || *talcite::json::member(next, "n") != Value{counted + 1}) break;
    }

    same(counted, 1000);

    // Koniec rozmowy po stronie demona: czekający na zdarzenie i pytający bez odpowiedzi dostają
    // odmowę.
    auto waiting = link->told();
    auto pending = link->asked("list");

    waiting.start();
    pending.start();

    ought(daemon.heard().timeout(patience).await().has_value());

    daemon.close();

    ought(refused(waiting));
    ought(refused(pending));
}

// --- Demon --------------------------------------------------------------------------------------

TRIAL("Demon: powitanie, druga kopia na blokadzie, koniec na prośbę") {
    const stdfs::path root = nooked("twa-demon-blokada");
    const Place place = placed(root);

    Running one{place};

    const Link link = linked(place.runtime);

    const Answer hello = ask(link, "hello");

    ought(hello.ok.has_value() && hello.error.empty());
    ought(at(hello, "version") != nullptr && *at(hello, "version") == Value{talk_version});

    // Druga kopia: blokada zajęta, koniec od razu, a pierwsza dalej odpowiada.
    ought(served(place, twa::codecs::json(), brisk) == Ending::already);
    ought(ask(link, "hello").ok.has_value());

    const Answer bye = ask(link, "quit");

    ought(bye.ok.has_value());
    ought(one.over(5s));
    ought(one.ended() == Ending::finished);

    // Po końcu: gniazda nie ma, rozmowa odmawia, a blokada jest wolna dla następnej kopii. Plik
    // gniazda znika z ostatnim uchwytem, a ostatni puszcza przyjmowanie kończące się w puli — chwilę
    // po końcu demona, więc tu na to czekamy.
    const auto until = std::chrono::steady_clock::now() + 5s;

    while (stdfs::exists(socket_in(place.runtime)) && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(10ms);

    ought(!stdfs::exists(socket_in(place.runtime)));
    threw(link.told().timeout(patience).await());
    threw(link.asked("hello").timeout(patience).await());

    Running two{place};
    const Link again = linked(place.runtime);

    ought(ask(again, "quit").ok.has_value());
    ought(two.over(5s));
}

TRIAL("Demon: zaproszenie przez rozmowę — kod, stan, zdarzenie u drugiego rozmówcy i zapis") {
    const stdfs::path root = nooked("twa-demon-zaproszenia");
    const Place place = placed(root);

    {
        Running one{place};

        const Link mine = linked(place.runtime);
        const Link other = linked(place.runtime);

        // Drugi rozmówca jest już u demona, zanim padnie zmiana.
        ought(ask(other, "hello").ok.has_value());
        ought(ask(mine, "hello").ok.has_value());

        const Answer made = ask(mine, "invite", Object{{"proposal", described(proposal(root))}});

        ought(made.ok.has_value());

        const std::optional<Code> code = heard(text(at(made, "code")));

        ought(code.has_value() && code->word.size() == 15);

        const std::optional<Invitation> invitation =
            at(made, "invitation") != nullptr ? understood(*at(made, "invitation")) : std::nullopt;

        ought(invitation.has_value());

        if (!invitation || !code) return;

        same(invitation->name, std::string{"Dla Ani"});
        ought(invitation->scope == std::vector<stdfs::path>{root / "filmy"});
        ought(invitation->code.label == code->label);
        ought(invitation->code.word.empty());
        same(state_of(made), std::string{"active"});

        // Zdarzenie dostają obaj — także ten, kto zmienił.
        for (const Link* each : {&other, &mine}) {
            const Value event = each->told().timeout(patience).await();

            same(text(talcite::json::member(event, "event")), std::string{"invitations"});

            const Value* list = talcite::json::member(event, "invitations");

            ought(list != nullptr && list->array() != nullptr && list->array()->size() == 1);
        }

        const Answer listed = ask(other, "list");
        const Value* list = at(listed, "invitations");

        ought(list != nullptr && list->array() != nullptr && list->array()->size() == 1);
        ought(list != nullptr && list->array() != nullptr && !list->array()->empty() &&
              text(talcite::json::member(list->array()->front(), "state")) == "active");

        same(text(at(ask(other, "code", about(invitation->id)), "code")), spelled(*code));

        same(state_of(ask(mine, "pause", about(invitation->id))), std::string{"paused"});
        same(state_of(ask(mine, "resume", about(invitation->id))), std::string{"active"});

        Object past = about(invitation->id);

        past.push_back(Member{"until", Value{std::int64_t{1000}}});

        same(state_of(ask(mine, "extend", past)), std::string{"expired"});

        Object endless = about(invitation->id);

        endless.push_back(Member{"until", Value{nullptr}});

        same(state_of(ask(mine, "extend", endless)), std::string{"active"});

        Object wrong = about(invitation->id);

        wrong.push_back(Member{"until", Value{"jutro"}});

        same(ask(mine, "extend", wrong).error, std::string{"bad"});
        same(ask(mine, "extend", about(invitation->id)).error, std::string{"bad"});

        same(state_of(ask(mine, "revoke", about(invitation->id))), std::string{"revoked"});

        // Odwołane zostaje odwołane, a słowa już nie pokaże.
        same(ask(mine, "code", about(invitation->id)).error, std::string{"revoked"});
        same(ask(mine, "resume", about(invitation->id)).error, std::string{"revoked"});
        same(ask(mine, "extend", endless).error, std::string{"revoked"});

        ought(ask(mine, "quit").ok.has_value());
        ought(one.over(5s));
    }

    // Na dysku: odwołane, bez słowa.
    const std::vector<Invitation> kept_ones = recalled(place.state, twa::codecs::json()).await();

    same(kept_ones.size(), std::size_t{1});
    ought(!kept_ones.empty() && kept_ones.front().revoked && kept_ones.front().code.word.empty());

    // Następny demon czyta zapis; zapomniane znika z listy i z dysku.
    {
        Running two{place};
        const Link mine = linked(place.runtime);

        const Answer listed = ask(mine, "list");
        const Value* list = at(listed, "invitations");

        ought(list != nullptr && list->array() != nullptr && list->array()->size() == 1);

        ought(ask(mine, "forget", about(kept_ones.front().id)).ok.has_value());

        const Answer emptied = ask(mine, "list");
        const Value* after = at(emptied, "invitations");

        ought(after != nullptr && after->array() != nullptr && after->array()->empty());

        same(ask(mine, "forget", about(kept_ones.front().id)).error, std::string{"unknown"});

        ought(ask(mine, "quit").ok.has_value());
        ought(two.over(5s));
    }

    ought(recalled(place.state, twa::codecs::json()).await().empty());
}

TRIAL("Demon: pytanie spoza rozmowy dostaje odmowę, a rozmowa trwa") {
    const stdfs::path root = nooked("twa-demon-odmowy");
    const Place place = placed(root);

    Running one{place};

    const Link link = linked(place.runtime);

    same(ask(link, "fly").error, std::string{"unknown-ask"});
    same(ask(link, "invite").error, std::string{"bad"});
    same(ask(link, "invite", Object{{"proposal", Value{Object{{"name", Value{"bez zakresu"}}}}}}).error, std::string{"bad"});
    same(ask(link, "pause", about("nie-ma-takiego")).error, std::string{"unknown"});
    same(ask(link, "code").error, std::string{"unknown"});

    // Bez pytania i nie obiekt: odmowa z numerem, jaki przyszedł — albo bez numeru.
    std::optional<talcite::net::Stream> raw;

    for (int tries = 0; tries < 50 && !raw; ++tries) {
        try {
            raw = talcite::net::Stream::connect(
                      talcite::net::Address::local(talcite::fs::to_string(socket_in(place.runtime))), 2000ms)
                      .await();
        } catch (const std::exception&) {
            std::this_thread::sleep_for(20ms);
        }
    }

    ought(raw.has_value());

    if (!raw) return;

    const Talk talk{*raw, twa::codecs::json()};

    talk.said(Value{Object{{"id", Value{7}}}}).await();

    const std::optional<Value> no_ask = talk.heard().timeout(patience).await();

    ought(no_ask && talcite::json::member(*no_ask, "re") != nullptr && *talcite::json::member(*no_ask, "re") == Value{7});
    ought(no_ask && text(talcite::json::member(*no_ask, "error")) == "bad");

    talk.said(Value{Array{Value{1}, Value{2}}}).await();

    const std::optional<Value> not_object = talk.heard().timeout(patience).await();

    ought(not_object && talcite::json::member(*not_object, "re") != nullptr &&
          talcite::json::member(*not_object, "re")->type() == talcite::json::Type::null);
    ought(not_object && text(talcite::json::member(*not_object, "error")) == "bad");

    ought(ask(link, "hello").ok.has_value());

    // Ramka ponad mebibajt zrywa tę jedną rozmowę; demon i reszta rozmówców zostają.
    talcite::net::Stream greedy = talcite::net::Stream::connect(
                                      talcite::net::Address::local(talcite::fs::to_string(socket_in(place.runtime))), 2000ms)
                                      .await();

    greedy.write(talcite::Bytes{std::byte{0}, std::byte{0x20}, std::byte{0}, std::byte{0}}, 2000ms).await();

    ought(greedy.read(16, 5000ms).await().empty());
    ought(ask(link, "hello").ok.has_value());

    ought(ask(link, "quit").ok.has_value());
    ought(one.over(5s));
}

TRIAL("Demon: kończy po ciszy, ale nie póki ktoś rozmawia albo zaproszenie jest czynne") {
    const stdfs::path root = nooked("twa-demon-cisza");
    const Place place = placed(root);
    const Pace quick{std::chrono::milliseconds{300}, std::chrono::milliseconds{20}};

    {
        Running one{place, quick};

        Link link = linked(place.runtime);

        std::this_thread::sleep_for(700ms);

        ought(!one.over(0ms));
        ought(ask(link, "hello").ok.has_value());

        link.close();

        ought(one.over(5s));
    }

    // Czynne zaproszenie trzyma demona bez rozmówców; wstrzymane — nie.
    kept(place.state, twa::codecs::json(), {fresh(proposal(root), {}, std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()))})
        .await();

    {
        Running two{place, quick};

        Link link = linked(place.runtime);

        const Answer listed = ask(link, "list");
        const Value* list = at(listed, "invitations");

        ought(list != nullptr && list->array() != nullptr && list->array()->size() == 1);

        const std::string id =
            list != nullptr && list->array() != nullptr && !list->array()->empty()
                ? text(talcite::json::member(list->array()->front(), "id"))
                : std::string{};

        link.close();

        std::this_thread::sleep_for(700ms);

        ought(!two.over(0ms));

        link = linked(place.runtime);

        same(state_of(ask(link, "pause", about(id))), std::string{"paused"});

        link.close();

        ought(two.over(5s));
    }
}

#ifndef _WIN32

// Zmienna środowiska na czas jednej próby i z powrotem.
class Varied {
public:
    Varied(const char* name, const std::string& value) : name_(name) {
        if (const char* was = std::getenv(name)) was_ = std::string{was};

        ::setenv(name, value.c_str(), 1);
    }

    ~Varied() {
        if (was_) ::setenv(name_, was_->c_str(), 1);
        else ::unsetenv(name_);
    }

    Varied(const Varied&) = delete;
    Varied& operator=(const Varied&) = delete;

private:
    const char* name_;
    std::optional<std::string> was_;
};

template <typename Fn>
bool eventually(Fn holds) {
    const auto until = std::chrono::steady_clock::now() + patience;

    while (!holds()) {
        if (std::chrono::steady_clock::now() >= until) return false;

        std::this_thread::sleep_for(10ms);
    }

    return true;
}

// Wpis startu przy logowaniu idzie za tym, czy coś jest czynne: staje z czynnym zaproszeniem,
// schodzi przy wstrzymaniu i odwołaniu, zostaje po końcu na prośbę, gdy zaproszenie dalej czeka.
// Wpis po poprzednim demonie, gdy nic nie jest czynne, schodzi od razu.
TRIAL("Demon: przy logowaniu wstaje, póki coś jest czynne") {
    const stdfs::path root = nooked("twa-demon-logowanie");
    const Varied config{"XDG_CONFIG_HOME", talcite::fs::to_string(root / "config")};
    const stdfs::path entry = root / "config" / "autostart" / "twad.desktop";

    Place place = placed(root);

    place.again = daemon_in("/opt/twa");

    stdfs::create_directories(entry.parent_path());
    std::ofstream{entry} << "[Desktop Entry]\nExec=/stary/twad\n";

    std::string id;

    {
        Running one{place};

        const Link link = linked(place.runtime);

        ought(eventually([&entry] { return !stdfs::exists(entry); }));

        const Answer made = ask(link, "invite", Object{{"proposal", described(proposal(root))}});
        const Value* invitation = at(made, "invitation");

        id = invitation != nullptr ? text(talcite::json::member(*invitation, "id")) : std::string{};

        ought(eventually([&entry] { return stdfs::exists(entry); }));

        std::ifstream input{entry, std::ios::binary};
        const std::string inside{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

        ought(inside.find("Exec=/opt/twa/twad\n") != std::string::npos);

        ought(state_of(ask(link, "pause", about(id))) == "paused");
        ought(eventually([&entry] { return !stdfs::exists(entry); }));

        ought(state_of(ask(link, "resume", about(id))) == "active");
        ought(eventually([&entry] { return stdfs::exists(entry); }));

        ought(ask(link, "quit").ok.has_value());
        ought(one.over(5s));
    }

    ought(stdfs::exists(entry));

    {
        Running two{place};

        const Link link = linked(place.runtime);

        ought(state_of(ask(link, "revoke", about(id))) == "revoked");
        ought(eventually([&entry] { return !stdfs::exists(entry); }));

        // Zaproszenie, które wygasa samo, bez żadnej zmiany: wpis schodzi z upływem czasu.
        Proposal brief = proposal(root);

        brief.limits.until = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()) + std::chrono::seconds{2};

        ought(ask(link, "invite", Object{{"proposal", described(brief)}}).ok.has_value());
        ought(eventually([&entry] { return stdfs::exists(entry); }));
        ought(eventually([&entry] { return !stdfs::exists(entry); }));

        ought(ask(link, "quit").ok.has_value());
        ought(two.over(5s));
    }

    // Bez polecenia do startu demon wpisu nie dotyka wcale.
    std::ofstream{entry} << "[Desktop Entry]\nExec=/obcy\n";

    {
        Running three{placed(root)};

        const Link link = linked(place.runtime);

        ought(ask(link, "list").ok.has_value());
        ought(ask(link, "quit").ok.has_value());
        ought(three.over(5s));
    }

    ought(stdfs::exists(entry));
}

// Ustawienie z twa: wyłączone — wpis schodzi mimo czynnego zaproszenia; włączone — wraca.
// Demon z wyłączonym ustawieniem od startu wpisu nie stawia wcale.
TRIAL("Demon: ustawienie startu przy logowaniu zmienione w twa działa od razu") {
    const stdfs::path root = nooked("twa-demon-ustawienie");
    const Varied config{"XDG_CONFIG_HOME", talcite::fs::to_string(root / "config")};
    const stdfs::path entry = root / "config" / "autostart" / "twad.desktop";

    Place place = placed(root);

    place.again = daemon_in("/opt/twa");

    {
        Running one{place};

        const Link link = linked(place.runtime);

        ought(ask(link, "invite", Object{{"proposal", described(proposal(root))}}).ok.has_value());
        ought(eventually([&entry] { return stdfs::exists(entry); }));

        same(ask(link, "autostart").error, std::string{"bad"});
        same(ask(link, "autostart", Object{{"on", Value{"tak"}}}).error, std::string{"bad"});

        const Answer off = ask(link, "autostart", Object{{"on", Value{false}}});
        const Value* said = at(off, "autostart");

        ought(said != nullptr && said->boolean() != nullptr && !*said->boolean());
        ought(eventually([&entry] { return !stdfs::exists(entry); }));

        ought(ask(link, "autostart", Object{{"on", Value{true}}}).ok.has_value());
        ought(eventually([&entry] { return stdfs::exists(entry); }));

        ought(ask(link, "quit").ok.has_value());
        ought(one.over(5s));
    }

    stdfs::remove(entry);

    place.autostart = false;

    {
        Running two{place};

        const Link link = linked(place.runtime);

        ought(ask(link, "list").ok.has_value());

        // Wpis stawiałby obrót pętli zaraz po starcie; chwila wystarczy, żeby go zobaczyć.
        std::this_thread::sleep_for(300ms);

        ought(!stdfs::exists(entry));
        ought(ask(link, "quit").ok.has_value());
        ought(two.over(5s));
    }

    ought(!stdfs::exists(entry));
}

// Prawdziwy program: katalog ulotny i katalog ustawień ze zmiennych środowiska, jak u każdego
// użytkownika Linuksa — tylko podstawione.
TRIAL("Demon: twa budzi program twad, a gdy go nie ma albo milczy — odmowa") {
    const stdfs::path root = nooked("twa-demon-program");
    const stdfs::path xdg = root / "xdg";

    stdfs::create_directories(xdg);
    stdfs::permissions(xdg, stdfs::perms::owner_all, stdfs::perm_options::replace);

    const stdfs::path runtime = xdg / "twa";

    talcite::Command daemon;

    daemon.program = TWA_DAEMON;
    daemon.where = root;
    daemon.environment = {talcite::Variable{"XDG_RUNTIME_DIR", talcite::fs::to_string(xdg)},
                          talcite::Variable{"XDG_CONFIG_HOME", talcite::fs::to_string(root / "config")}};

    const Link link = Link::summoned(runtime, twa::codecs::json(), daemon, 5s).timeout(10s).await();

    ought(ask(link, "hello").ok.has_value());

    // Drugie wołanie zastaje demona i nie budzi drugiego.
    const Link again = Link::summoned(runtime, twa::codecs::json(), daemon, 5s).timeout(10s).await();

    ought(ask(again, "hello").ok.has_value());

    ought(ask(link, "quit").ok.has_value());

    const auto until = std::chrono::steady_clock::now() + 5s;

    while (stdfs::exists(socket_in(runtime)) && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(20ms);

    ought(!stdfs::exists(socket_in(runtime)));
    ought(stdfs::exists(root / "config" / "twa"));

    // Programu nie ma — odmowa od razu; program jest, ale nie słucha — odmowa po cierpliwości.
    talcite::Command missing = daemon;

    missing.program = root / "nie-ma-takiego";

    threw(Link::summoned(runtime, twa::codecs::json(), missing, 1s).timeout(patience).await());

    talcite::Command silent = daemon;

    silent.program = "/bin/true";

    const auto started = std::chrono::steady_clock::now();

    threw(Link::summoned(runtime, twa::codecs::json(), silent, 300ms).timeout(patience).await());

    // Odmowa po cierpliwości, nie po terminie próby.
    const auto waited_for = std::chrono::steady_clock::now() - started;

    ought(waited_for >= 300ms && waited_for < 3s);
}

// Pod adresem demona słucha ktoś inny: twa z nim nie rozmawia — do demona idą kody zaproszeń.
// Być kimś innym umie tylko administrator, więc bez tych praw próba się pomija.
TRIAL("Rozmowa z demonem: pod adresem demona ktoś inny — twa się nie łączy") {
    if (::geteuid() != 0) {
        std::cout << "        bez praw administratora nie da się być kimś innym — próba pominięta\n";

        return;
    }

    const stdfs::path runtime = nooked("twa-rozmowa-obcy");
    const std::string path = talcite::fs::to_string(socket_in(runtime));

    ::chmod(talcite::fs::to_string(runtime).c_str(), 0777);

    const pid_t child = ::fork();

    if (child == 0) {
        if (::setgid(65534) != 0 || ::setuid(65534) != 0) ::_exit(3);

        // Bez wyjścia prób: dziecko nie trzyma rur, na które czeka ten, kto puścił próby.
        for (const int one : {0, 1, 2}) ::close(one);

        const int one = ::socket(AF_UNIX, SOCK_STREAM, 0);

        sockaddr_un where{};

        where.sun_family = AF_UNIX;

        std::memcpy(where.sun_path, path.c_str(), path.size() + 1);

        if (::bind(one, reinterpret_cast<sockaddr*>(&where), sizeof where) != 0 || ::listen(one, 4) != 0) ::_exit(4);

        for (;;) {
            const int talk = ::accept(one, nullptr, nullptr);

            if (talk >= 0) ::close(talk);
        }
    }

    // Dziecko schodzi zawsze, także gdy próba padnie w połowie — inaczej trzymałoby wyjście prób.
    struct Ended {
        pid_t child;

        ~Ended() {
            ::kill(child, SIGKILL);

            int status = 0;

            ::waitpid(child, &status, 0);
        }
    } const ended{child};

    ought(eventually([&path] { return stdfs::exists(path); }));
    ought(!Link::reached(runtime, twa::codecs::json()).timeout(patience).await().has_value());
}

#endif

